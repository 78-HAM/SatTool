#include "common/dsp/buffer.h"
#include "common/audio/audio_sink.h"
#include "common/dsp/resamp/rational_resampler.h"
#include "common/dsp/resamp/smart_resampler.h"
#include "common/image/image.h"
#include "logger.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace
{
    void require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void rejects(const std::function<void()> &operation)
    {
        bool rejected = false;
        try { operation(); }
        catch (const std::exception &) { rejected = true; }
        require(rejected, "Invalid parameters were accepted");
    }

    bool close(float a, float b) { return std::abs(a - b) < 0.00001f; }
    bool close(complex_t a, complex_t b) { return close(a.real, b.real) && close(a.imag, b.imag); }

    template <typename T> T sample(int index) { return T(std::sin(index * 0.23f)); }
    template <> complex_t sample<complex_t>(int index)
    {
        return complex_t(std::sin(index * 0.23f), std::cos(index * 0.17f));
    }

    template <typename T> void resampler()
    {
        std::vector<T> input(127);
        for (int i = 0; i < int(input.size()); ++i)
            input[i] = sample<T>(i);
        for (auto ratio : std::array<std::array<unsigned, 2>, 6>{{{1, 1}, {3, 2}, {2, 3}, {7, 1}, {1, 7}, {147, 160}}})
        {
            dsp::RationalResamplerBlock<T> whole(nullptr, ratio[0], ratio[1]);
            dsp::RationalResamplerBlock<T> chunks(nullptr, ratio[0], ratio[1]);
            const int capacity = whole.get_max_output_size(int(input.size()));
            const T guard = sample<T>(999);
            std::vector<T> output(capacity + 2, guard);
            require(whole.process(input.data(), int(input.size()), output.data() + 1, capacity - 1) == -1,
                    "Undersized output was accepted");
            require(close(output.front(), guard) && close(output.back(), guard), "Rejected call wrote output");
            const int count = whole.process(input.data(), int(input.size()), output.data() + 1, capacity);
            require(count >= 0 && count <= capacity, "Invalid resampler output count");
            require(close(output.front(), guard) && close(output.back(), guard), "Resampler overwrote output guards");
            std::vector<T> combined;
            for (int offset = 0; offset < int(input.size());)
            {
                const int length = std::min(1 + (offset * 7) % 19, int(input.size()) - offset);
                const int chunk_capacity = chunks.get_max_output_size(length);
                std::vector<T> chunk(chunk_capacity + 2, guard);
                const int written = chunks.process(input.data() + offset, length, chunk.data() + 1, chunk_capacity);
                require(written >= 0 && written <= chunk_capacity, "Invalid chunk count");
                require(close(chunk.front(), guard) && close(chunk.back(), guard), "Chunk overwrote output guards");
                combined.insert(combined.end(), chunk.begin() + 1, chunk.begin() + 1 + written);
                offset += length;
            }
            require(int(combined.size()) == count, "Chunking changed the sample count");
            for (int i = 0; i < count; ++i)
                require(close(combined[i], output[i + 1]), "Chunking changed the signal");
        }
    }

    void resampler_validation()
    {
        rejects([] { dsp::RationalResamplerBlock<float> r(nullptr, 0, 1); });
        rejects([] { dsp::RationalResamplerBlock<float> r(nullptr, 1, 0); });
        rejects([] { dsp::RationalResamplerBlock<float> r(nullptr, std::numeric_limits<unsigned>::max(), 1); });
        auto input = std::make_shared<dsp::stream<float>>();
        dsp::RationalResamplerBlock<float> r(input, 2, 1);
        require(r.output_stream->getCapacity() >= dsp::STREAM_BUFFER_SIZE * 2, "Connected output did not grow");
        rejects([&] { r.set_ratio(4, 1); });
        require(r.get_max_output_size(10) == 20, "Rejected ratio changed state");
        require(r.process(nullptr, 0, nullptr, 0) == 0, "Empty input was rejected");
        float in = 1, out = 2;
        require(r.process(nullptr, 1, &out, 1) == -1, "Null input accepted");
        require(r.process(&in, 1, nullptr, 1) == -1, "Null output accepted");
        require(r.process(&in, -1, &out, 1) == -1, "Negative sample count accepted");
        require(r.get_max_output_size(dsp::STREAM_BUFFER_SIZE + 1) == -1, "Oversized input accepted");
        r.set_ratio(1, 1);
        require(r.get_max_output_size(10) == 10, "Ratio update failed");
    }

    void smart_resampler()
    {
        rejects([] { dsp::SmartResamplerBlock<float> r(nullptr, 0, 1); });
        rejects([] { dsp::SmartResamplerBlock<float> r(nullptr, 1, 0); });
        rejects([] { dsp::SmartResamplerBlock<float> r(nullptr, std::numeric_limits<unsigned>::max(), 1); });
        std::vector<float> input(127, 0.5f);
        for (auto ratio : std::array<std::array<unsigned, 2>, 7>{{{1, 1}, {2, 1}, {1, 2}, {2, 5}, {147, 160}, {1, 16}, {2, 33}}})
        {
            dsp::SmartResamplerBlock<float> r(nullptr, ratio[0], ratio[1]);
            const int capacity = r.get_max_output_size(int(input.size()));
            std::vector<float> output(capacity + 2, -999.0f);
            require(r.process(input.data(), int(input.size()), output.data() + 1, capacity - 1) == -1,
                    "Smart resampler accepted undersized output");
            const int count = r.process(input.data(), int(input.size()), output.data() + 1, capacity);
            require(count >= 0 && count <= capacity, "Smart resampler returned invalid count");
            require(output.front() == -999.0f && output.back() == -999.0f, "Smart resampler overwrote guards");
            if (ratio[0] == ratio[1])
                for (int i = 0; i < count; ++i)
                    require(output[i + 1] == input[i], "Passthrough changed samples");
            // Tiny blocks exercise both decimator and rational phase carry.
            for (int length = 1; length <= 23; ++length)
            {
                const int bound = r.get_max_output_size(length);
                std::vector<float> chunk(bound + 2, -999.0f);
                const int written = r.process(input.data(), length, chunk.data() + 1, bound);
                require(written >= 0 && written <= bound, "Smart chunk exceeded its capacity");
                require(chunk.front() == -999.0f && chunk.back() == -999.0f, "Smart chunk overwrote guards");
            }
        }
    }

    void audio_resampler()
    {
        // The final upsampled phase must repeat the last complete input frame.
        const int16_t mono[] = {100, 200};
        std::array<int16_t, 6> output{{-999, -999, -999, -999, -999, -999}};
        require(audio::AudioSink::resample_s16(mono, nullptr, 1, 2, 2, 1) == 4, "Audio size query failed");
        require(audio::AudioSink::resample_s16(mono, output.data() + 1, 1, 2, 2, 1) == 4, "Audio upsampling failed");
        require(output == std::array<int16_t, 6>{{-999, 100, 150, 200, 200, -999}}, "Audio endpoint interpolation failed");
        const int16_t stereo[] = {10, 100, 30, 300, 12345};
        std::array<int16_t, 10> two_channels;
        two_channels.fill(-999);
        require(audio::AudioSink::resample_s16(stereo, two_channels.data() + 1, 1, 2, 5, 2) == 8,
                "Incomplete stereo frame was not discarded");
        require(two_channels == std::array<int16_t, 10>{{-999, 10, 100, 20, 200, 30, 300, 30, 300, -999}},
                "Audio resampling mixed channels or overran the last frame");
        require(audio::AudioSink::resample_s16(mono, nullptr, 0, 2, 2, 1) == 0, "Zero input rate accepted");
        require(audio::AudioSink::resample_s16(mono, nullptr, 1, 0, 2, 1) == 0, "Zero output rate accepted");
        require(audio::AudioSink::resample_s16(mono, nullptr, 1, 2, 2, 0) == 0, "Zero channels accepted");
        require(audio::AudioSink::resample_s16(mono, nullptr, 1, 2, -1, 1) == 0, "Negative audio size accepted");
        require(audio::AudioSink::resample_s16(mono, nullptr, 1, std::numeric_limits<int>::max(), 2, 1) == 0,
                "Audio output size overflow accepted");
    }

    void images()
    {
        for (int depth : {8, 16})
        {
            image::Image pixel(depth, 1, 1, 3);
            for (int channel = 0; channel < 3; ++channel)
                pixel.set(channel, 0, 42 + channel * 50);
            pixel.resize_bilinear(5, 7);
            for (int channel = 0; channel < 3; ++channel)
                for (size_t p = 0; p < 35; ++p)
                    require(pixel.get(channel, p) == 42 + channel * 50, "Single-pixel resize mixed channels");
            pixel.resize_bilinear(1, 1);
            require(pixel.get(2, 0) == 142, "One-pixel output changed corner");
            image::Image corners(depth, 2, 2, 1);
            corners.set(0, 10); corners.set(1, 70); corners.set(2, 130); corners.set(3, 190);
            corners.resize_bilinear(3, 3);
            require(corners.get(0) == 10 && corners.get(2) == 70 && corners.get(6) == 130 && corners.get(8) == 190,
                    "Bilinear resize did not preserve corners");
            require(std::abs(corners.get(4) - 100) <= 1, "Bilinear center has wrong value");
            rejects([&] { corners.resize_bilinear(0, 2); });
            corners = corners;
            require(corners.get(8) == 190, "Self-assignment lost pixels");
            corners = image::Image();
            require(corners.raw_data() == nullptr && corners.size() == 0, "Assigning empty image retained pixels");
        }
    }

    void ring_buffer()
    {
        dsp::RingBuffer<int> ring(31);
        std::vector<int> input(4099), output(input.size());
        std::iota(input.begin(), input.end(), 1);
        const auto &constant_input = input;
        int write_result = -1;
        std::thread producer([&] { write_result = ring.write(constant_input.data(), int(input.size())); });
        const int read_result = ring.read(output.data(), int(output.size()));
        producer.join();
        require(read_result == int(input.size()) && write_result == read_result && input == output,
                "Ring wraparound changed or lost samples");
        ring.init(31);
        int read_stop = 0;
        std::thread reader([&] { int sample = 0; read_stop = ring.read(&sample, 1); });
        ring.stopReader();
        reader.join();
        require(read_stop == -1, "Stopped reader remained blocked");
        ring.init(1);
        const int value = 5;
        require(ring.write(&value, 1) == 1, "Initial write failed");
        int write_stop = 0;
        std::thread writer([&] { write_stop = ring.write(&value, 1); });
        ring.stopWriter();
        writer.join();
        require(write_stop == -1, "Stopped writer remained blocked");
    }
}

int main(int argc, char **argv)
{
    initLogger();
    dsp::STREAM_BUFFER_SIZE = 1024;
    dsp::RING_BUF_SZ = 257;
    try
    {
        require(argc == 2, "Specify a regression case");
        const std::string test = argv[1];
        if (test == "resampler-float") resampler<float>();
        else if (test == "resampler-complex") resampler<complex_t>();
        else if (test == "resampler-validation") resampler_validation();
        else if (test == "smart-resampler") smart_resampler();
        else if (test == "audio-resampler") audio_resampler();
        else if (test == "image") images();
        else if (test == "ring-buffer") ring_buffer();
        else throw std::runtime_error("Unknown regression case");
        std::cout << "PASS: " << test << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
