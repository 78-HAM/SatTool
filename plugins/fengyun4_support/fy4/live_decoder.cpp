#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "live_decoder.h"
#include "jpeg_recovery.h"
#include "lrit_crypto.h"
#include "common/image/io.h"
#include "imgui/imgui_image.h"
#include "logger.h"
#include "satdump_vars.h"
#include <algorithm>
#include <charconv>
#include <csetjmp>
#include <cstdio>
#include <filesystem>
#include <fstream>

extern "C"
{
#include "libs/jpeg/jpeglib.h"
}
// The bundled legacy libjpeg header can define const as a macro.
#ifdef const
#undef const
#endif

#ifdef FY4_USE_HDF5
#include <hdf5.h>
#include <H5LTpublic.h>
#endif

namespace fy4::lrit
{
    namespace
    {
        using Bytes = std::vector<uint8_t>;
        using KeyMap = std::map<uint32_t, std::array<uint8_t, 8>>;
        using Clock = std::chrono::steady_clock;
        constexpr auto refresh_interval = std::chrono::seconds(2);

        std::string trim(std::string value)
        {
            const auto first = value.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
                return {};
            return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
        }

        KeyMap loadKeys(std::ifstream &input)
        {
            KeyMap keys;
            std::string line;
            bool first = true;
            while (std::getline(input, line))
            {
                if (first && line.compare(0, 3, "\xef\xbb\xbf") == 0)
                    line.erase(0, 3);
                first = false;
                line = trim(line);
                if (line.empty() || line.front() == '#')
                    continue;
                const auto split = line.find(':');
                if (split == std::string::npos)
                    continue;
                const auto number = trim(line.substr(0, split));
                uint32_t id = 0;
                auto parsed = std::from_chars(number.data(), number.data() + number.size(), id);
                if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size())
                    continue;
                const auto value = trim(line.substr(split + 1));
                std::array<uint8_t, 8> key{};
                const bool hex = value.compare(0, 4, "hex:") == 0;
                const bool ascii = value.compare(0, 6, "ascii:") == 0;
                const auto material = value.substr(hex ? 4 : ascii ? 6 : 0);
                if (!hex && material.size() == key.size())
                    std::copy(material.begin(), material.end(), key.begin());
                else if (!ascii && material.size() == 2 * key.size())
                {
                    bool valid = true;
                    for (size_t i = 0; i < key.size(); ++i)
                    {
                        unsigned byte = 0;
                        const auto *begin = material.data() + i * 2;
                        auto field = std::from_chars(begin, begin + 2, byte, 16);
                        valid &= field.ec == std::errc{} && field.ptr == begin + 2;
                        key[i] = uint8_t(byte);
                    }
                    if (!valid)
                        continue;
                }
                else
                    continue;
                keys[id] = key;
            }
            return keys;
        }

        std::string safeName(std::string name)
        {
            for (char &c : name)
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-'))
                    c = '_';
            if (name.size() > 180)
                name.resize(180);
            return name;
        }

        std::string productName(const std::string &name)
        {
            const auto level = name.find("_L");
            const auto after = level == std::string::npos ? std::string::npos : name.find('_', level + 2);
            if (after == std::string::npos)
                return "FY-4 LRIT";
            auto end = name.find('_', after + 1);
            if (end == std::string::npos)
                return "FY-4 LRIT";
            if (name.compare(after + 1, 8, "SWCI_MUL") == 0)
            {
                const auto projection = name.find('_', end + 1);
                const auto timestamp = projection == std::string::npos ? projection : name.find('_', projection + 1);
                if (timestamp != std::string::npos)
                    return name.substr(end + 1, timestamp - end - 1);
            }
            auto product = name.substr(after + 1, end - after - 1);
            while (!product.empty() && product.back() == '-')
                product.pop_back();
            return product.empty() ? "FY-4 LRIT" : product;
        }

        struct JPEGState
        {
            jpeg_error_mgr errors{};
            std::jmp_buf jump;
            jpeg_decompress_struct decoder{};
        };

        void jpegError(j_common_ptr info)
        {
            auto *state = reinterpret_cast<JPEGState *>(info->err);
            std::longjmp(state->jump, 1);
        }

        bool decodeJPEG(const Bytes &payload, image::Image &image, bool final)
        {
            // libjpeg uses longjmp. Keep the decoder state outside the stack
            // frame that can be rolled back and let libjpeg own the row buffer.
            auto state = std::make_unique<JPEGState>();
            auto &decoder = state->decoder;
            decoder.err = jpeg_std_error(&state->errors);
            state->errors.error_exit = jpegError;
            state->errors.output_message = [](j_common_ptr) {};
            if (setjmp(state->jump))
            {
                jpeg_destroy_decompress(&decoder);
                image.clear();
                return false;
            }
            jpeg_create_decompress(&decoder);
            jpeg_mem__src(&decoder, const_cast<uint8_t *>(payload.data()), static_cast<unsigned long>(payload.size()));
            if (jpeg_read_header(&decoder, TRUE) != JPEG_HEADER_OK || decoder.image_width == 0 ||
                decoder.image_height == 0 || uint64_t(decoder.image_width) * decoder.image_height > 64'000'000 ||
                (decoder.num_components != 1 && decoder.num_components != 3))
            {
                jpeg_destroy_decompress(&decoder);
                return false;
            }
            decoder.out_color_space = decoder.num_components == 1 ? JCS_GRAYSCALE : JCS_RGB;
            if (!final)
            {
                decoder.scale_num = 1;
                decoder.scale_denom = decoder.image_width > 1600 ? 4 : decoder.image_width > 800 ? 2 : 1;
            }
            jpeg_start_decompress(&decoder);
            const size_t width = decoder.output_width, height = decoder.output_height;
            const int channels = decoder.output_components;
            image.init(8, width, height, channels);
            JSAMPARRAY row = (*decoder.mem->alloc_sarray)(reinterpret_cast<j_common_ptr>(&decoder),
                                                         JPOOL_IMAGE, JDIMENSION(width * channels), 1);
            while (decoder.output_scanline < decoder.output_height)
            {
                const size_t y = decoder.output_scanline;
                if (jpeg_read_scanlines(&decoder, row, 1) != 1)
                    break;
                for (size_t x = 0; x < width; ++x)
                    for (int c = 0; c < channels; ++c)
                        image.set(c, y * width + x, row[0][x * channels + c]);
            }
            jpeg_finish_decompress(&decoder);
            jpeg_destroy_decompress(&decoder);
            return true;
        }

        bool decodeFHS(Bytes &payload, image::Image &image)
        {
#ifdef FY4_USE_HDF5
            hid_t file = -1, dataset = -1;
            H5E_BEGIN_TRY
            {
                file = H5LTopen_file_image(payload.data(), payload.size(),
                                          H5LT_FILE_IMAGE_DONT_COPY | H5LT_FILE_IMAGE_DONT_RELEASE);
                if (file >= 0)
                    dataset = H5Dopen2(file, "FHS", H5P_DEFAULT);
            }
            H5E_END_TRY;
            if (dataset < 0)
            {
                if (file >= 0)
                    H5Fclose(file);
                return false;
            }
            const hid_t space = H5Dget_space(dataset);
            hsize_t dims[2]{};
            if (space >= 0 && H5Sget_simple_extent_ndims(space) == 2)
                H5Sget_simple_extent_dims(space, dims, nullptr);
            const bool size_ok = dims[0] && dims[1] && dims[0] <= 8192 && dims[1] <= 8192;
            std::vector<int16_t> values(size_ok ? size_t(dims[0] * dims[1]) : 0);
            const bool read = size_ok && H5Dread(dataset, H5T_NATIVE_INT16, H5S_ALL, H5S_ALL, H5P_DEFAULT, values.data()) >= 0;
            if (space >= 0)
                H5Sclose(space);
            H5Dclose(dataset);
            H5Fclose(file);
            if (!read)
                return false;

            const size_t w = size_t(dims[1]), h = size_t(dims[0]);
            image.init(8, w, h, 3);
            for (size_t i = 0; i < values.size(); ++i)
            {
                const int code = values[i];
                const int gray = code >= 200 && code <= 220 ? 150 + (code - 200) * 3 :
                                 code == 100 || code == 150 ? 100 : code == 153 ? 60 : 0;
                for (int c = 0; c < 3; ++c)
                    image.set(c, i, gray);
            }
            // Give small fire clusters a visible extent in the downscaled preview.
            for (size_t i = 0; i < values.size(); ++i)
                if (values[i] == 10)
                {
                    const int x = int(i % w), y = int(i / w);
                    for (int dy = -5; dy <= 5; ++dy)
                        for (int dx = -5; dx <= 5; ++dx)
                            if (dx * dx + dy * dy <= 25 && x + dx >= 0 && y + dy >= 0 &&
                                x + dx < int(w) && y + dy < int(h))
                            {
                                const size_t j = size_t(y + dy) * w + (x + dx);
                                image.set(0, j, 255);
                                image.set(1, j, 55);
                                image.set(2, j, 0);
                            }
                }
            return true;
#else
            (void)payload;
            (void)image;
            return false;
#endif
        }

        bool writeBytes(const std::filesystem::path &path, const Bytes &bytes)
        {
            std::ofstream output(path, std::ios::binary);
            if (!output.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size())))
                return false;
            output.close();
            return bool(output);
        }
    }

    LiveDecoder::LiveDecoder(std::string input, std::string output, nlohmann::json parameters)
        : ProcessingModule(std::move(input), std::move(output), std::move(parameters))
    {
    }

    LiveDecoder::~LiveDecoder()
    {
        if (texture && deleteImageTexture)
            deleteImageTexture(texture);
    }

    std::vector<ModuleDataType> LiveDecoder::getInputTypes()
    {
        return {DATA_FILE, DATA_STREAM};
    }

    std::vector<ModuleDataType> LiveDecoder::getOutputTypes()
    {
        return {DATA_FILE};
    }

    std::string LiveDecoder::getID() { return "fy4_lrit_live_decoder"; }

    std::vector<std::string> LiveDecoder::getParameters() { return {"save_cadu"}; }

    std::shared_ptr<ProcessingModule> LiveDecoder::getInstance(std::string input, std::string output,
                                                             nlohmann::json parameters)
    {
        return std::make_shared<LiveDecoder>(std::move(input), std::move(output), std::move(parameters));
    }

    void LiveDecoder::stageImage(image::Image &image, const std::string &product, bool final)
    {
        const int max_dimension = 720;
        const auto size = std::max(image.width(), image.height());
        if (size > max_dimension)
            image.resize(std::max(1, int(image.width() * max_dimension / size)),
                         std::max(1, int(image.height() * max_dimension / size)));

        std::vector<uint32_t> rgba(image.width() * image.height());
        image::image_to_rgba(image, rgba.data());
        std::lock_guard<std::mutex> lock(ui_mutex);
        if (!final && pending_final)
            return;
        pending_final = final;
        pending_preview = std::move(rgba);
        pending_label = product;
        pending_width = int(image.width());
        pending_height = int(image.height());
    }

    std::string LiveDecoder::preview(const ReceivedFile &file, bool final, const std::filesystem::path &directory)
    {
        const auto key = keys.find(file.key_index);
        if (file.encrypted && key == keys.end())
            return "Missing key #" + std::to_string(file.key_index);
        const size_t available = (final ? file.data.size() : file.extent) - file.header_size;
        const size_t limit = file.encrypted ? std::min(available, (file.payload_size + 7) & ~size_t(7)) & ~size_t(7)
                                            : std::min(available, file.payload_size);
        if (limit < 4)
            return "Receiving";
        const auto start = file.data.data() + file.header_size;
        const auto *mask = file.valid.data() + file.header_size;
        Bytes payload(start, start + limit);
        std::vector<ByteGap> gaps;
        const size_t block = file.encrypted ? 8 : 1;
        for (size_t offset = 0; offset < limit; offset += block)
        {
            if (std::all_of(mask + offset, mask + offset + block, [](uint8_t byte) { return byte != 0; }))
                continue;
            std::fill_n(payload.data() + offset, block, uint8_t(0));
            if (!gaps.empty() && gaps.back().second == offset)
                gaps.back().second += block;
            else
                gaps.emplace_back(offset, offset + block);
        }
        if (file.encrypted)
        {
            size_t length = 0;
            std::unique_ptr<uint8_t[]> data(des_ecb_decrypt(payload.data(), payload.size(), key->second.data(), &length));
            if (!data)
                return "Decryption failed";
            payload.assign(data.get(), data.get() + std::min(length, file.payload_size));
            for (const auto &[begin, end] : gaps)
                if (begin < payload.size())
                    std::fill(payload.begin() + begin, payload.begin() + std::min(end, payload.size()), 0);
        }
        while (!gaps.empty() && gaps.back().first >= payload.size())
            gaps.pop_back();

        const bool jpeg = payload.size() >= 3 && payload[0] == 0xff && payload[1] == 0xd8 && payload[2] == 0xff;
        const bool hdf = payload.size() >= 8 && std::equal(payload.begin(), payload.begin() + 8,
                       reinterpret_cast<const uint8_t *>("\x89HDF\r\n\x1a\n"));
        const auto product = productName(file.filename);
        image::Image image;
        Bytes corrected;
        const Bytes *encoded = &payload;
        if (jpeg)
        {
            if (!gaps.empty() || final)
            {
                corrected = recoverJPEG(payload, gaps, final);
                if (!corrected.empty())
                    encoded = &corrected;
                else if (!gaps.empty())
                    return final ? "JPEG recovery failed" : "Receiving";
            }
            if (!decodeJPEG(*encoded, image, final))
                return final ? "JPEG decode failed" : "Receiving";
        }
        else if (hdf && product == "FHS")
        {
            if (!final)
                return "Receiving";
            if (!gaps.empty() || payload.size() != file.payload_size || !decodeFHS(payload, image))
                return "FHS decode failed";
        }
        else
            return final ? (file.encrypted ? "Unknown product or decryption failed" : "Unsupported image product") : "Receiving";

        if (final)
        {
            const auto name = safeName(std::filesystem::path(file.filename).stem().string());
            if (jpeg)
            {
                if (!writeBytes(directory / (name + ".jpg"), *encoded))
                    return "Unable to save image";
            }
            else
            {
                if (!writeBytes(directory / (name + ".hdf"), payload))
                    return "Unable to save product";
                image::save_png(image, (directory / (name + ".png")).string());
            }
        }
        stageImage(image, product, final);
        if (!final)
            return "Receiving";
        return gaps.empty() ? "Saved" : "Recovered image saved";
    }

    void LiveDecoder::process()
    {
        const auto session_directory = std::filesystem::path(d_output_file_hint).parent_path();
        const auto configured_directory = d_parameters.value("fy4_output_root", session_directory.string());
        const auto directory = std::filesystem::path(configured_directory) / "LRIT";
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (error)
            logger->error("Could not create FY-4 LRIT output directory: %s", error.message().c_str());

        const auto key_path = std::filesystem::path("resources") / "fy4" / "FY4_LRIT_KEY.txt";
        const auto installed_key = std::filesystem::path(satdump::RESPATH) / key_path;
        std::ifstream key_input;
#ifdef _WIN32
        std::wstring executable(32768, L'\0');
        const auto count = GetModuleFileNameW(nullptr, executable.data(), DWORD(executable.size()));
        if (count && count < executable.size())
        {
            executable.resize(count);
            auto bin = std::filesystem::path(executable).parent_path();
            key_input.open(bin / key_path);
            if (!key_input && bin.filename() == "bin")
            {
                key_input.clear();
                key_input.open(bin.parent_path() / key_path);
            }
        }
#endif
        if (!key_input.is_open())
        {
            key_input.clear();
            key_input.open(installed_key);
        }
        if (!key_input)
        {
            key_input.clear();
            key_input.open(key_path);
        }
        keys = loadKeys(key_input);
        if (keys.empty())
        {
            std::lock_guard<std::mutex> lock(ui_mutex);
            key_status = "Add your key file at resources/fy4/FY4_LRIT_KEY.txt";
            logger->warn("FY-4 LRIT keys missing or invalid");
        }

        std::ifstream input;
        std::ofstream capture;
        const bool streaming = input_data_type == DATA_STREAM;
        const bool quality = streaming && d_parameters.value("fy4_cadu_quality", false);
        const bool save = streaming && d_parameters.value("save_cadu", false);
        if (!streaming)
            input.open(std::filesystem::path(d_input_file), std::ios::binary);
        if (save)
        {
            const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::system_clock::now().time_since_epoch()).count();
            auto output = std::filesystem::path(d_output_file_hint);
            output += "-" + std::to_string(stamp) + ".cadu";
            capture.open(output, std::ios::binary);
            std::lock_guard<std::mutex> lock(ui_mutex);
            capture_status = capture ? "Recording " + output.filename().string() : "Unable to open CADU recording";
        }

        LRITAssembly assembly;
        std::array<uint8_t, 2048> frame{};
        const int frame_bytes = quality ? 2048 : 1024;
        auto next_preview = Clock::now();
        auto next_progress = Clock::now();
        while (!streaming || input_active.load())
        {
            const bool read = streaming ? input_fifo->read(frame.data(), frame_bytes) == frame_bytes
                                        : bool(input.read(reinterpret_cast<char *>(frame.data()), frame_bytes));
            if (!read)
                break;
            if (capture.is_open() && capture.good() && !capture.write(reinterpret_cast<const char *>(frame.data()), 1024))
            {
                std::lock_guard<std::mutex> lock(ui_mutex);
                capture_status = "CADU recording write failed";
            }

            for (const auto &file : assembly.feed(frame.data(), quality ? frame.data() + 1024 : nullptr))
            {
                const auto status = preview(file, true, directory);
                logger->info("FY-4 LRIT %s: %s", file.filename.c_str(), status.c_str());
                std::lock_guard<std::mutex> lock(ui_mutex);
                result_status = status + " " + file.filename;
            }
            const auto now = Clock::now();
            if (now >= next_progress)
            {
                next_progress = now + std::chrono::milliseconds(150);
                auto active = assembly.active();
                std::vector<FileProgress> values;
                for (const auto *file : active)
                    values.push_back({file->filename, file->encrypted && !keys.count(file->key_index) ?
                                      "Missing key #" + std::to_string(file->key_index) : "Receiving",
                                      file->received, file->data.size()});
                {
                    std::lock_guard<std::mutex> lock(ui_mutex);
                    transfers = std::move(values);
                }
                if (streaming && now >= next_preview && !active.empty())
                {
                    next_preview = now + refresh_interval;
                    for (const auto *file : active)
                    {
                        preview(*file, false, directory);
                        std::lock_guard<std::mutex> lock(ui_mutex);
                        if (!pending_preview.empty())
                            break;
                    }
                }
            }
        }
        std::lock_guard<std::mutex> lock(ui_mutex);
        transfers.clear();
    }

    void LiveDecoder::drawUI(bool window)
    {
        ImGui::Begin("FY-4 LRIT Live Decoder", nullptr, window ? 0 : NOWINDOW_FLAGS);
        std::vector<uint32_t> pixels;
        std::vector<FileProgress> progress;
        std::string key, recording, result;
        {
            std::lock_guard<std::mutex> lock(ui_mutex);
            const auto now = Clock::now();
            if (!pending_preview.empty() && now >= next_display)
            {
                pixels.swap(pending_preview);
                pending_final = false;
                texture_width = pending_width;
                texture_height = pending_height;
                label = pending_label;
                next_display = now + refresh_interval;
            }
            progress = transfers;
            key = key_status;
            recording = capture_status;
            result = result_status;
        }
        if (!pixels.empty())
        {
            if (!texture)
                texture = makeImageTexture();
            updateImageTexture(texture, pixels.data(), texture_width, texture_height);
        }
        if (texture)
        {
            if (ImGui::BeginTabBar("FY-4 product"))
            {
                if (ImGui::BeginTabItem(label.c_str()))
                {
                    const auto width = std::max(1.0f, std::min(float(texture_width), ImGui::GetContentRegionAvail().x));
                    ImGui::Image((void *)(intptr_t)texture, {width, width * texture_height / texture_width});
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        for (const auto &file : progress)
        {
            ImGui::TextWrapped("%s", file.filename.c_str());
            char details[128];
            const float fraction = file.total ? float(file.received) / float(file.total) : 0.0f;
            std::snprintf(details, sizeof(details), "%.1f kB / %.1f kB (%.1f%%)",
                          file.received / 1000.0, file.total / 1000.0, fraction * 100.0);
            ImGui::ProgressBar(fraction, ImVec2(-1, 0), details);
            if (file.status != "Receiving")
                ImGui::TextUnformatted(file.status.c_str());
        }
        for (const auto &status : {key, recording, result})
            if (!status.empty())
                ImGui::TextWrapped("%s", status.c_str());
        ImGui::End();
    }
}
