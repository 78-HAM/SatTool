#include "snr_estimator.h"
#include <algorithm>
#include <cmath>

M2M4SNREstimator::M2M4SNREstimator(float alpha)
{
    d_y1 = 0;
    d_y2 = 0;

    d_signal = 0;
    d_noise = 0;

    d_alpha = alpha;
    d_beta = 1.0 - alpha;
}

void M2M4SNREstimator::update(complex_t *input, int size)
{
    if (size <= 0)
        return;

    for (int i = 0; i < size; i++)
    {
        float y1 = abs((std::complex<float>)input[i]) * abs((std::complex<float>)input[i]);
        float y2 = abs((std::complex<float>)input[i]) * abs((std::complex<float>)input[i]) * abs((std::complex<float>)input[i]) * abs((std::complex<float>)input[i]);

        if (!d_initialized)
        {
            d_y1 = y1;
            d_y2 = y2;
            d_initialized = true;
        }
        else
        {
            d_y1 = d_alpha * y1 + d_beta * d_y1;
            d_y2 = d_alpha * y2 + d_beta * d_y2;
        }
    }
}

float M2M4SNREstimator::snr()
{
    float y1_2 = d_y1 * d_y1;
    d_signal = sqrt(std::max<float>(0, 2 * y1_2 - d_y2));
    d_noise = std::max<float>(0, d_y1 - d_signal);

    if (!d_initialized || d_signal <= 0)
        return -100.0f;
    if (d_noise <= 0)
        return 100.0f;

    return 10.0f * log10(d_signal / d_noise);
}

float M2M4SNREstimator::signal()
{
    return d_signal > 0 ? 10.0f * log10(d_signal) : -100.0f;
}

float M2M4SNREstimator::noise()
{
    return d_noise > 0 ? 10.0f * log10(d_noise) : -100.0f;
}
