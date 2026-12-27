#include "audio_sink.h"
#include "core/plugin.h"
#include "logger.h"
#include <algorithm>
#include <limits>

namespace audio
{
    std::map<std::string, std::function<std::shared_ptr<AudioSink>()>> sink_registry;

    AudioSink::AudioSink()
    {
    }

    class DummyAudioSink : public AudioSink
    {
    public:
        void set_samplerate(int) {}
        void start() {}
        void stop() {}

        void push_samples(int16_t *, int) {}

    public:
        static std::string getID() { return "dummy"; }
        static std::shared_ptr<AudioSink> getInstance() { return std::make_shared<DummyAudioSink>(); }
    };

    void registerSinks()
    {
        satdump::eventBus->fire_event<RegisterAudioSinkEvent>({sink_registry});
    }

    std::shared_ptr<AudioSink> get_default_sink()
    {
        if (sink_registry.count("portaudio"))
        {
            logger->info("Using PortAudio Sink");
            return sink_registry["portaudio"]();
        }
        else if (sink_registry.count("rtaudio"))
        {
            logger->info("Using RTAudio Sink");
            return sink_registry["rtaudio"]();
        }
        else
            return std::make_shared<DummyAudioSink>();
    }

    bool has_sink()
    {
        return sink_registry.size() > 0;
    }

    // https://github.com/cpuimage/resampler, just wanted something super basic
    int AudioSink::resample_s16(const int16_t *input, int16_t *output, int inSampleRate, int outSampleRate, int inputSize, int channels)
    {
        if (input == nullptr || inputSize <= 0 || inSampleRate <= 0 || outSampleRate <= 0 || channels <= 0)
            return 0;

        const uint64_t inputFrames = static_cast<uint64_t>(inputSize / channels);
        if (inputFrames == 0)
            return 0;
        const uint64_t outputFrames = inputFrames * static_cast<uint64_t>(outSampleRate) / static_cast<uint64_t>(inSampleRate);
        if (outputFrames > static_cast<uint64_t>(std::numeric_limits<int>::max()) / static_cast<uint64_t>(channels))
            return 0;
        const uint64_t outputSize = outputFrames * static_cast<uint64_t>(channels);
        if (output == NULL)
            return static_cast<int>(outputSize);

        const double stepDist = static_cast<double>(inSampleRate) / static_cast<double>(outSampleRate);
        for (uint64_t frame = 0; frame < outputFrames; frame++)
        {
            const double sourcePosition = std::min(static_cast<double>(frame) * stepDist, static_cast<double>(inputFrames - 1));
            const uint64_t leftFrame = std::min(static_cast<uint64_t>(sourcePosition), inputFrames - 1);
            const uint64_t rightFrame = std::min(leftFrame + 1, inputFrames - 1);
            const double fraction = sourcePosition - static_cast<double>(leftFrame);

            for (int c = 0; c < channels; c += 1)
            {
                const int16_t left = input[leftFrame * channels + c];
                const int16_t right = input[rightFrame * channels + c];
                *output++ = static_cast<int16_t>(left + (right - left) * fraction);
            }
        }
        return static_cast<int>(outputSize);
    }
}
