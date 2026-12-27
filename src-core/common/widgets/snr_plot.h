#pragma once

#include "imgui/imgui.h"
#include "complex"
#include <cstdint>
#include <mutex>

namespace widgets
{
    class SNRPlotViewer
    {
    private:
        float snr_history[200]{};
        uint64_t sample_weights[200]{};
        int history_count = 0;
        std::mutex history_mutex;

    public:
        void record(float snr, uint64_t sample_count);
        void draw(float snr = 1, float peak_snr = 1);
    };
}
