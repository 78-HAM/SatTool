#include "smart_resampler.h"
#include "logger.h"
#include <cmath>
#include <limits>

namespace dsp
{
    template <typename T>
    SmartResamplerBlock<T>::SmartResamplerBlock(std::shared_ptr<dsp::stream<T>> input, unsigned interpolation, unsigned decimation)
        : Block<T, T>(input),
          d_interpolation(interpolation),
          d_decimation(decimation),
          output_capacity(STREAM_BUFFER_SIZE)
    {
        if (interpolation == 0 || decimation == 0 ||
            interpolation > static_cast<unsigned>(std::numeric_limits<int>::max()) ||
            decimation > static_cast<unsigned>(std::numeric_limits<int>::max()))
            throw satdump_exception("Smart resampler ratios must be non-zero and fit in an integer");

        const uint64_t required_capacity =
            (uint64_t(STREAM_BUFFER_SIZE) * interpolation + decimation - 1) / decimation;
        if (required_capacity > static_cast<uint64_t>(std::numeric_limits<int>::max()))
            throw satdump_exception("Smart resampler output buffer is too large");

        output_capacity = std::max(STREAM_BUFFER_SIZE, static_cast<int>(required_capacity));
        if (output_capacity > Block<T, T>::output_stream->getCapacity())
            Block<T, T>::output_stream = std::make_shared<dsp::stream<T>>(output_capacity);

        if (d_decimation > d_interpolation)
        {
            use_decim = false;
            use_resamp = false;

            int best_power = floor(log2(decimation / interpolation));
            double rsamp_in = decimation;
            double fout = interpolation;

            if (best_power > 0)
            {
                int best_decim = std::min<int>(1 << best_power, PowerDecimatorBlock<T>::max_decim());
                rsamp_in = (double)decimation / (double)best_decim;
                pdecim = std::make_unique<PowerDecimatorBlock<T>>(nullptr, best_decim);
                power_decimation = best_decim;
                decim_buffer.resize(STREAM_BUFFER_SIZE);
                use_decim = true;
                // logger->info("Using Decim ratio %d", best_decim);
            }

            // logger->info("SampRate %f %f", rsamp_in, fout);

            if (rsamp_in != fout)
            {
                double t; // Ensure it's all integer
                while (modf(rsamp_in, &t) != 0 || modf(fout, &t) != 0)
                {
                    rsamp_in *= 10;
                    fout *= 10;
                }

                rresamp = std::make_unique<RationalResamplerBlock<T>>(nullptr, fout, rsamp_in);
                use_resamp = true;
                // logger->info("Using Rsamp %f / %f", fout, rsamp_in);
            }
        }
        else if (d_decimation < d_interpolation)
        {
            use_decim = false;
            use_resamp = true;

            rresamp = std::make_unique<RationalResamplerBlock<T>>(nullptr, interpolation, decimation);

            // logger->info("Using Rsamp %d / %d", interpolation, decimation);
        }
        else
        {
            use_decim = false;
            use_resamp = false;
        }
    }

    template <typename T>
    SmartResamplerBlock<T>::~SmartResamplerBlock()
    {
    }

    template <typename T>
    int SmartResamplerBlock<T>::process(T *input, int nsamples, T *output)
    {
        return process(input, nsamples, output, output_capacity);
    }

    template <typename T>
    int SmartResamplerBlock<T>::get_max_output_size(int input_size)
    {
        if (input_size < 0 || input_size > STREAM_BUFFER_SIZE)
            return -1;
        // Each stage can round up independently at a block boundary.
        const int decimated_size = static_cast<int>((int64_t(input_size) + power_decimation - 1) / power_decimation);
        return use_resamp ? rresamp->get_max_output_size(decimated_size) : decimated_size;
    }

    template <typename T>
    int SmartResamplerBlock<T>::process(T *input, int nsamples, T *output, int output_size)
    {
        if (nsamples < 0 || nsamples > STREAM_BUFFER_SIZE || output_size < 0 ||
            (nsamples > 0 && (input == nullptr || output == nullptr)))
            return -1;
        if (nsamples == 0)
            return 0;

        const int required_output = get_max_output_size(nsamples);
        if (required_output < 0 || required_output > output_size)
            return -1;

        if (use_decim && use_resamp)
        {
            nsamples = pdecim->process(input, nsamples, decim_buffer.data());
            nsamples = rresamp->process(decim_buffer.data(), nsamples, output, output_size);
        }
        else if (use_resamp)
        {
            nsamples = rresamp->process(input, nsamples, output, output_size);
        }
        else if (use_decim)
        {
            nsamples = pdecim->process(input, nsamples, decim_buffer.data());
            memcpy(output, decim_buffer.data(), nsamples * sizeof(T));
        }
        else
        {
            memcpy(output, input, nsamples * sizeof(T));
        }

        return nsamples;
    }

    template <typename T>
    void SmartResamplerBlock<T>::work()
    {
        int nsamples = Block<T, T>::input_stream->read();
        if (nsamples <= 0)
        {
            Block<T, T>::input_stream->flush();
            return;
        }

        int outn = process(Block<T, T>::input_stream->readBuf, nsamples, Block<T, T>::output_stream->writeBuf, output_capacity);
        if (outn < 0)
        {
            Block<T, T>::input_stream->flush();
            return;
        }

        Block<T, T>::input_stream->flush();
        Block<T, T>::output_stream->swap(outn);
    }

    template class SmartResamplerBlock<complex_t>;
    template class SmartResamplerBlock<float>;
}
