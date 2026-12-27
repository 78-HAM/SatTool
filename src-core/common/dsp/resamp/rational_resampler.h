#pragma once

#include "common/dsp/block.h"
#include <vector>
#include "polyphase_bank.h"
#include <cstdint>

namespace dsp
{
    template <typename T>
    class RationalResamplerBlock : public Block<T, T>
    {
    private:
        // Settings
        int d_interpolation;
        int d_decimation;
        int d_ctr;
        int output_capacity = 0;
        std::mutex ratio_mutex;

        int64_t inc = 0;
        int outc = 0;

        // Buffer
        T *buffer = nullptr;

        // Taps
        PolyphaseBank pfb;

        void work();

    public:
        RationalResamplerBlock(std::shared_ptr<dsp::stream<T>> input, unsigned interpolation, unsigned decimation, std::vector<float> custom_taps = std::vector<float>());
        ~RationalResamplerBlock();

        int process(T *input, int nsamples, T *output);
        int process(T *input, int nsamples, T *output, int output_size);

        int get_max_output_size(int input_size);

        void set_ratio(unsigned interpolation, unsigned decimation, std::vector<float> custom_taps = std::vector<float>());
    };
}
