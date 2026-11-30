#include "module_s2udp_xrit_cadu_extractor.h"
#include "logger.h"
#include "imgui/imgui.h"
#include "common/codings/dvb-s2/bbframe_ts_parser.h"
#include "common/mpeg_ts/ts_header.h"
#include "common/mpeg_ts/ts_demux.h"
#include "common/utils.h"
#include <algorithm>
#include <array>

namespace xrit
{
    S2UDPxRITCADUextractor::S2UDPxRITCADUextractor(std::string input_file, std::string output_file_hint, nlohmann::json parameters) : ProcessingModule(input_file, output_file_hint, parameters)
    {
        pid_to_decode = d_parameters["pid"].get<int>();
        bbframe_size = d_parameters["bb_size"].get<int>();
    }

    std::vector<ModuleDataType> S2UDPxRITCADUextractor::getInputTypes()
    {
        return {DATA_FILE, DATA_STREAM};
    }

    std::vector<ModuleDataType> S2UDPxRITCADUextractor::getOutputTypes()
    {
        return {DATA_FILE, DATA_STREAM};
    }

    S2UDPxRITCADUextractor::~S2UDPxRITCADUextractor()
    {
    }

    void S2UDPxRITCADUextractor::process()
    {
        if (input_data_type == DATA_FILE)
            filesize = getFilesize(d_input_file);
        else
            filesize = 0;
        if (input_data_type == DATA_FILE)
            data_in = std::ifstream(d_input_file, std::ios::binary);
        if (output_data_type == DATA_FILE)
        {
            data_out = std::ofstream(d_output_file_hint + ".cadu", std::ios::binary);
            d_output_files.push_back(d_output_file_hint + ".cadu");
        }

        logger->info("Using input bbframes " + d_input_file);
        logger->info("Decoding to " + d_output_file_hint + ".cadu");

        time_t lastTime = 0;

        bool ts_input = d_parameters.contains("ts_input") ? d_parameters["ts_input"].get<bool>() : false;

        const bool with_quality = output_data_type == DATA_STREAM && d_parameters.value("fy4_cadu_quality", false);
        std::vector<uint8_t> bb_buffer(bbframe_size / 8);
        std::array<uint8_t, 2048> cadu{};
        uint8_t ts_frames[188 * 100];

        dvbs2::BBFrameTSParser ts_extractor(bbframe_size);

        // TS Stuff
        int ts_cnt = 0;
        mpeg_ts::TSHeader ts_header;
        mpeg_ts::TSDemux ts_demux;

        while (input_data_type == DATA_FILE ? !data_in.eof() : input_active.load())
        {
            if (ts_input)
            {
                // Read buffer
                if (input_data_type == DATA_FILE ? !data_in.read((char *)ts_frames, 188)
                                                 : input_fifo->read(ts_frames, 188) != 188)
                    break;
                ts_cnt = 1;
            }
            else
            {
                // Read buffer
                if (input_data_type == DATA_FILE ? !data_in.read((char *)bb_buffer.data(), bb_buffer.size())
                                                 : input_fifo->read(bb_buffer.data(), int(bb_buffer.size())) != int(bb_buffer.size()))
                    break;
                ts_cnt = with_quality ? ts_extractor.workWithCRC(bb_buffer.data(), ts_frames, sizeof(ts_frames))
                                      : ts_extractor.work(bb_buffer.data(), 1, ts_frames, sizeof(ts_frames));
            }

            for (int i = 0; i < ts_cnt; i++)
            {
                uint8_t *ts_frame = &ts_frames[i * 188];

                ts_header.parse(ts_frame);
                current_pid = ts_header.pid;

                std::vector<std::vector<uint8_t>> validity;
                auto frames = ts_demux.demux(ts_frame, pid_to_decode, with_quality ? &validity : nullptr);
                for (size_t index = 0; index < frames.size(); ++index)
                {
                    auto &payload = frames[index];
                    constexpr size_t offset = 40;
                    constexpr size_t length = 1024;
                    if (payload.size() < offset + length || payload[offset] != 0x1a ||
                        payload[offset + 1] != 0xcf || payload[offset + 2] != 0xfc || payload[offset + 3] != 0x1d)
                        continue;
                    if (output_data_type == DATA_FILE)
                        data_out.write((char *)payload.data() + offset, length);
                    else if (with_quality)
                    {
                        std::copy_n(payload.data() + offset, length, cadu.data());
                        std::copy_n(validity[index].data() + offset, length, cadu.data() + length);
                        if (output_fifo->write(cadu.data(), int(cadu.size())) < 0)
                            break;
                    }
                    else if (output_fifo->write(payload.data() + offset, length) < 0)
                        break;
                }
            }

            if (input_data_type == DATA_FILE)
                progress = data_in.tellg();

            if (filesize != 0 && time(NULL) % 10 == 0 && lastTime != time(NULL))
            {
                lastTime = time(NULL);
                logger->info("Progress " + std::to_string(round(((double)progress / (double)filesize) * 1000.0) / 10.0) + "%%");
            }
        }

        if (output_data_type == DATA_FILE)
            data_out.close();
        if (input_data_type == DATA_FILE)
            data_in.close();
    }

    void S2UDPxRITCADUextractor::drawUI(bool window)
    {
        ImGui::Begin("DVB-S2 UDP xRIT CADU Extractor", NULL, window ? 0 : NOWINDOW_FLAGS);
        ImGui::BeginGroup();
        {
            ImGui::Button("TS Status", {200 * ui_scale, 20 * ui_scale});
            {
                ImGui::Text("PID  : ");
                ImGui::SameLine();
                ImGui::TextColored(pid_to_decode == current_pid ? style::theme.green : style::theme.orange, UITO_C_STR(current_pid.load()));
            }
        }
        ImGui::EndGroup();

        if (!streamingInput)
            ImGui::ProgressBar(filesize ? double(progress) / double(filesize) : 0.0, ImVec2(ImGui::GetContentRegionAvail().x, 20 * ui_scale));

        ImGui::End();
    }

    std::string S2UDPxRITCADUextractor::getID()
    {
        return "s2_udp_cadu_extractor";
    }

    std::vector<std::string> S2UDPxRITCADUextractor::getParameters()
    {
        return {};
    }

    std::shared_ptr<ProcessingModule> S2UDPxRITCADUextractor::getInstance(std::string input_file, std::string output_file_hint, nlohmann::json parameters)
    {
        return std::make_shared<S2UDPxRITCADUextractor>(input_file, output_file_hint, parameters);
    }
}