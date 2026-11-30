#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace fy4::lrit
{
    using ByteGap = std::pair<size_t, size_t>;
    std::vector<uint8_t> recoverJPEG(const std::vector<uint8_t> &jpeg, const std::vector<ByteGap> &gaps,
                                     bool complete);
}
