#include "lrit_keys.h"
#include <algorithm>
#include <charconv>
#include <iterator>
#include <sstream>
#include <string>

namespace fy4::lrit
{
    namespace
    {
        std::string trim(std::string text)
        {
            const auto begin = text.find_first_not_of(" \t\r\n");
            if (begin == std::string::npos)
                return {};
            return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
        }

        std::string decodeText(std::string bytes)
        {
            if (bytes.compare(0, 3, "\xef\xbb\xbf") == 0)
                bytes.erase(0, 3);
            const bool little_endian = bytes.compare(0, 2, "\xff\xfe") == 0;
            if (!little_endian && bytes.compare(0, 2, "\xfe\xff") != 0)
                return bytes;

            std::string result;
            for (size_t i = 2; i + 1 < bytes.size(); i += 2)
            {
                const auto low = uint8_t(bytes[i + !little_endian]);
                const auto high = uint8_t(bytes[i + little_endian]);
                // Key syntax is ASCII. Preserve newlines and reject non-ASCII key bytes.
                result += high == 0 && low < 128 ? char(low) : '\xff';
            }
            return result;
        }

        std::optional<Key> readKey(std::string value)
        {
            auto lower = value.substr(0, 6);
            for (char &c : lower)
                if (c >= 'A' && c <= 'Z')
                    c = char(c + ('a' - 'A'));
            const bool hex = lower.compare(0, 4, "hex:") == 0;
            const bool ascii = lower == "ascii:";
            value = trim(value.substr(hex ? 4 : ascii ? 6 : 0));

            Key key{};
            if (!hex && value.size() == key.size() &&
                std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 32 && c < 127; }))
            {
                std::copy(value.begin(), value.end(), key.begin());
                return key;
            }
            if (ascii)
                return std::nullopt;

            value.erase(std::remove_if(value.begin(), value.end(), [](char c) { return c == ' ' || c == '\t'; }), value.end());
            if (value.compare(0, 2, "0x") == 0 || value.compare(0, 2, "0X") == 0)
                value.erase(0, 2);
            if (value.size() != key.size() * 2)
                return std::nullopt;
            for (size_t i = 0; i < key.size(); ++i)
            {
                unsigned byte = 0;
                const auto *begin = value.data() + i * 2;
                const auto parsed = std::from_chars(begin, begin + 2, byte, 16);
                if (parsed.ec != std::errc{} || parsed.ptr != begin + 2)
                    return std::nullopt;
                key[i] = uint8_t(byte);
            }
            return key;
        }
    }

    const Key *LRITKeys::find(uint32_t index) const
    {
        const auto entry = indexed.find(index);
        if (entry != indexed.end())
            return &entry->second;
        return single ? &*single : nullptr;
    }

    size_t LRITKeys::size() const
    {
        return indexed.size() + (single ? 1 : 0);
    }

    LRITKeys readLRITKeys(std::istream &input)
    {
        LRITKeys keys;
        std::istringstream lines(decodeText({std::istreambuf_iterator<char>(input), {}}));
        std::string line;
        size_t unindexed = 0;
        while (std::getline(lines, line))
        {
            line = trim(line);
            if (line.empty() || line.front() == '#')
                continue;

            const auto separator = line.find_first_of(":=");
            const std::string number = trim(line.substr(0, separator));
            uint32_t index = 0;
            const auto parsed = std::from_chars(number.data(), number.data() + number.size(), index);
            const bool has_index = separator != std::string::npos &&
                                   parsed.ec == std::errc{} && parsed.ptr == number.data() + number.size();
            const auto key = readKey(has_index ? trim(line.substr(separator + 1)) : line);
            if (!key)
                ++keys.invalid_lines;
            else if (has_index)
                keys.indexed[index] = *key;
            else
            {
                keys.single = key;
                ++unindexed;
            }
        }
        if (unindexed && (!keys.indexed.empty() || unindexed != 1))
        {
            keys.single.reset();
            keys.invalid_lines += unindexed;
        }
        return keys;
    }
}
