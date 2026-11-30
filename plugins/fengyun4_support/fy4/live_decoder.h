#pragma once

#include "core/module.h"
#include "common/image/image.h"
#include "lrit_assembly.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <mutex>

namespace fy4::lrit
{
    class LiveDecoder : public ProcessingModule
    {
        struct FileProgress
        {
            std::string filename;
            std::string status;
            size_t received;
            size_t total;
        };

        using KeyMap = std::map<uint32_t, std::array<uint8_t, 8>>;
        KeyMap keys;
        std::string key_status;
        std::string capture_status;
        std::string result_status;
        std::mutex ui_mutex;
        std::vector<FileProgress> transfers;
        std::vector<uint32_t> pending_preview;
        std::string pending_label;
        bool pending_final = false;
        int pending_width = 0, pending_height = 0;
        unsigned int texture = 0;
        int texture_width = 0, texture_height = 0;
        std::string label;
        std::chrono::steady_clock::time_point next_display;

        std::string preview(const ReceivedFile &file, bool final, const std::filesystem::path &directory);
        void stageImage(image::Image &image, const std::string &product, bool final);

    public:
        LiveDecoder(std::string input, std::string output, nlohmann::json parameters);
        ~LiveDecoder();
        void process() override;
        void drawUI(bool window) override;
        std::vector<ModuleDataType> getInputTypes() override;
        std::vector<ModuleDataType> getOutputTypes() override;
        static std::string getID();
        std::string getIDM() override { return getID(); }
        static std::vector<std::string> getParameters();
        static std::shared_ptr<ProcessingModule> getInstance(std::string input, std::string output,
                                                            nlohmann::json parameters);
    };
}
