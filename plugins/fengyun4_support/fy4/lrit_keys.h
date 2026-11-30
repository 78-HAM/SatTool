#pragma once

#include <array>
#include <cstdint>
#include <istream>
#include <map>
#include <optional>

namespace fy4::lrit
{
    using Key = std::array<uint8_t, 8>;

    struct LRITKeys
    {
        std::map<uint32_t, Key> indexed;
        std::optional<Key> single;
        size_t invalid_lines = 0;

        const Key *find(uint32_t index) const;
        size_t size() const;
    };

    LRITKeys readLRITKeys(std::istream &input);
}
