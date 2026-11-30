#pragma once

#include <cstddef>
#include <cstdint>

namespace fy4::lrit
{
    // The caller owns the returned buffer. Length must be a multiple of eight.
    uint8_t *des_ecb_decrypt(const uint8_t *data, size_t len, const uint8_t key[8], size_t *out_len);
}
