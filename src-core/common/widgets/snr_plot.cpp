#include "core/style.h"
#include <array>
#include <cstring>
#include <cmath>
#include "snr_plot.h"
#include "themed_widgets.h"
#include <algorithm>

namespace widgets
{
    void SNRPlotViewer::record(float snr, uint64_t sample_count)
    {
        if (sample_count == 0 || !std::isfinite(snr) || snr <= -100.0f)
            return;

        std::lock_guard<std::mutex> lock(history_mutex);
        std::memmove(&snr_history[0], &snr_history[1], (200 - 1) * sizeof(float));
        std::memmove(&sample_weights[0], &sample_weights[1], (200 - 1) * sizeof(uint64_t));
        snr_history[199] = snr;
        sample_weights[199] = sample_count;
        history_count = std::min(200, history_count + 1);
    }

    void SNRPlotViewer::draw(float snr, float peak_snr)
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        ImGui::Text("SNR (dB) : ");
        ImGui::SameLine();
        ImGui::TextColored(snr > 2 ? snr > 10 ? style::theme.green : style::theme.orange : style::theme.red, "%0.3f", snr);

        ImGui::Text("Peak SNR (dB) : ");
        ImGui::SameLine();
        ImGui::TextColored(peak_snr > 2 ? peak_snr > 10 ? style::theme.green : style::theme.orange : style::theme.red, "%0.3f", peak_snr);

        float avg_snr = 0.0f;
        uint64_t total_samples = 0;
        for (int i = 200 - history_count; i < 200; i++)
        {
            avg_snr += snr_history[i] * sample_weights[i];
            total_samples += sample_weights[i];
        }
        if (total_samples > 0)
            avg_snr /= total_samples;

        ImGui::Text("Avg SNR (dB) : ");
        ImGui::SameLine();
        ImGui::TextColored(avg_snr > 2 ? avg_snr > 10 ? style::theme.green : style::theme.orange : style::theme.red, "%0.3f", avg_snr);

        widgets::ThemedPlotLines(style::theme.plot_bg.Value, "", snr_history, IM_ARRAYSIZE(snr_history), 0, "", -20.0f, 25.0f,
            ImVec2(200 * ui_scale, 50 * ui_scale));
    }
}
