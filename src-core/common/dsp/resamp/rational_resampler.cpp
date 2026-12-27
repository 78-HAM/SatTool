#include "rational_resampler.h"
#include <numeric>
#include <algorithm>
#include <limits>
#include "common/dsp/filter/firdes.h"

namespace dsp
{
    template <typename T>
    RationalResamplerBlock<T>::RationalResamplerBlock(std::shared_ptr<dsp::stream<T>> input, unsigned interpolation, unsigned decimation, std::vector<float> custom_taps)
        : Block<T, T>(input)
    {
        set_ratio(interpolation, decimation, custom_taps);
    }

    template <typename T>
    RationalResamplerBlock<T>::~RationalResamplerBlock()
    {
        volk_free(buffer);
    }

    template <typename T>
    void RationalResamplerBlock<T>::set_ratio(unsigned interpolation, unsigned decimation, std::vector<float> custom_taps)
    {
        if (interpolation == 0 || decimation == 0)
            throw satdump_exception("Rational resampler ratios must be non-zero");
        const unsigned gcd = std::gcd(interpolation, decimation);
        interpolation /= gcd;
        decimation /= gcd;

        const unsigned max_count = std::numeric_limits<int>::max();
        const uint64_t required_capacity =
            (uint64_t(STREAM_BUFFER_SIZE) * interpolation + decimation - 1) / decimation;
        if (uint64_t(interpolation) + decimation > max_count || required_capacity > max_count)
            throw satdump_exception("Rational resampler ratio is too large");

        std::lock_guard<std::mutex> lock(ratio_mutex);
        if (output_capacity != 0 && this->input_stream && required_capacity > static_cast<uint64_t>(output_capacity))
            throw satdump_exception("Rational resampler ratio exceeds the connected output buffer");

        // Generate taps
        std::vector<float> rtaps = custom_taps.empty() ? firdes::design_resampler_filter_float(interpolation, decimation, 0.4) : custom_taps;
        pfb.init(rtaps, interpolation);
        T *new_buffer = create_volk_buffer<T>(STREAM_BUFFER_SIZE + pfb.ntaps);
        volk_free(buffer);
        buffer = new_buffer;

        if (output_capacity == 0)
        {
            output_capacity = std::max(STREAM_BUFFER_SIZE, static_cast<int>(required_capacity));
            if (output_capacity > STREAM_BUFFER_SIZE)
                this->output_stream = std::make_shared<dsp::stream<T>>(output_capacity);
        }

        d_interpolation = interpolation;
        d_decimation = decimation;
        inc = 0;
        d_ctr = 0;
    }

    template <typename T>
    int RationalResamplerBlock<T>::process(T *input, int nsamples, T *output)
    {
        std::lock_guard<std::mutex> lock(ratio_mutex);
        memcpy(&buffer[pfb.ntaps - 1], input, nsamples * sizeof(T));

        outc = 0;
        while (inc < nsamples)
        {
            if constexpr (std::is_same_v<T, float>)
                volk_32f_x2_dot_prod_32f(&output[outc++], &buffer[inc], pfb.taps[d_ctr], pfb.ntaps);
            if constexpr (std::is_same_v<T, complex_t>)
                volk_32fc_32f_dot_prod_32fc((lv_32fc_t *)&output[outc++], (lv_32fc_t *)&buffer[inc], pfb.taps[d_ctr], pfb.ntaps);
            d_ctr += this->d_decimation;
            inc += d_ctr / d_interpolation;
            d_ctr = d_ctr % d_interpolation;
        }

        inc -= nsamples;

        memmove(&buffer[0], &buffer[nsamples], pfb.ntaps * sizeof(T));

        return outc;
    }

    template <typename T>
    void RationalResamplerBlock<T>::work()
    {
        int nsamples = Block<T, T>::input_stream->read();
        if (nsamples <= 0)
        {
            Block<T, T>::input_stream->flush();
            return;
        }

        int outn = process(Block<T, T>::input_stream->readBuf, nsamples, Block<T, T>::output_stream->writeBuf);

        Block<T, T>::input_stream->flush();
        Block<T, T>::output_stream->swap(outn);
    }

    template class RationalResamplerBlock<complex_t>;
    template class RationalResamplerBlock<float>;
}
