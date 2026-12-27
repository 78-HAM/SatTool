#include "module_bw3_decoder.h"
#include <algorithm>
#include <fstream>
#include <iterator>
#include "logger.h"
#include <filesystem>
#include "imgui/imgui.h"
#include "common/utils.h"
#include "core/exception.h"

namespace bluewalker3
{
    BW3DecoderModule::BW3DecoderModule(std::string input_file, std::string output_file_hint, nlohmann::json parameters) : ProcessingModule(input_file, output_file_hint, parameters),
                                                                                                                          d_cadu_size(parameters["cadu_size"].get<int>()),
                                                                                                                          d_payload_size(parameters["payload_size"].get<int>())
    {
        if (d_cadu_size < 21 || d_payload_size < 0 || d_payload_size > d_cadu_size - 21)
            throw satdump_exception("Invalid BlueWalker-3 CADU or payload size");
    }

    void BW3DecoderModule::process()
    {
        filesize = getFilesize(d_input_file);
        std::ifstream data_in(d_input_file, std::ios::binary);

        std::string directory = d_output_file_hint.substr(0, d_output_file_hint.rfind('/')) + "/";

        logger->info("Using input frames " + d_input_file);
        logger->info("Decoding to " + directory);

        time_t lastTime = 0;

        uint8_t *buffer = new uint8_t[d_cadu_size];

        std::vector<uint8_t> wip_pkt;
        std::vector<uint8_t> wip_pictures_stream;

        while (data_in.good())
        {
            // Read buffer
            data_in.read((char *)buffer, d_cadu_size);
            if (data_in.gcount() != d_cadu_size)
                break;

            uint8_t frame_type = buffer[5];

            // printf("MARKER %d\n", frame_type);

            if (frame_type == 217)
            {
                // uint16_t frm_id = buffer[18] << 8 | buffer[17];
                uint16_t ptr = buffer[20] << 8 | buffer[19];

                // printf("PTR %d %d\n", ptr, ptr2);

                if (ptr == d_payload_size)
                {
                    wip_pkt.insert(wip_pkt.end(), &buffer[21], &buffer[21 + d_payload_size]);
                }
                else if (ptr < d_payload_size)
                {
                    wip_pkt.insert(wip_pkt.end(), &buffer[21], &buffer[21 + ptr]);
                    if (wip_pkt.size() >= 8)
                        wip_pictures_stream.insert(wip_pictures_stream.end(), wip_pkt.begin() + 8, wip_pkt.end());

                    wip_pkt.clear();
                    wip_pkt.insert(wip_pkt.end(), &buffer[21 + ptr], &buffer[21 + d_payload_size]);
                }
            }

            progress = data_in.tellg();

            if (time(NULL) % 10 == 0 && lastTime != time(NULL))
            {
                lastTime = time(NULL);
                logger->info("Progress " + std::to_string(round(((double)progress / (double)filesize) * 1000.0) / 10.0) + "%%");
            }
        }

        delete[] buffer;
        data_in.close();

        const uint8_t jpeg_header[] = {0xff, 0xd8, 0xff, 0xe0};
        int img_cnt = 1;

        auto image_start = std::search(wip_pictures_stream.begin(), wip_pictures_stream.end(), std::begin(jpeg_header), std::end(jpeg_header));
        while (image_start != wip_pictures_stream.end())
        {
            auto next_image = std::search(image_start + sizeof(jpeg_header), wip_pictures_stream.end(), std::begin(jpeg_header), std::end(jpeg_header));
            logger->info("Writing image %d", img_cnt);
            std::ofstream raw_img(directory + "BlueWaker3_Cam_" + std::to_string(img_cnt++) + ".jpg", std::ios::binary);
            raw_img.write(reinterpret_cast<const char *>(&*image_start), next_image - image_start);
            image_start = next_image;
        }
    }

    void BW3DecoderModule::drawUI(bool window)
    {
        ImGui::Begin("BlueWalker-3 Decoder", NULL, window ? 0 : NOWINDOW_FLAGS);

        ImGui::ProgressBar((double)progress / (double)filesize, ImVec2(ImGui::GetContentRegionAvail().x, 20 * ui_scale));

        ImGui::End();
    }

    std::string BW3DecoderModule::getID()
    {
        return "bw3_decoder";
    }

    std::vector<std::string> BW3DecoderModule::getParameters()
    {
        return {};
    }

    std::shared_ptr<ProcessingModule> BW3DecoderModule::getInstance(std::string input_file, std::string output_file_hint, nlohmann::json parameters)
    {
        return std::make_shared<BW3DecoderModule>(input_file, output_file_hint, parameters);
    }
}
