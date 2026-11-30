#include "lrit_assembly.h"
#include <algorithm>
#include <cstring>

namespace fy4::lrit
{
    namespace
    {
        constexpr size_t max_file_size = 50'000'000;
        constexpr size_t max_in_flight = 100'000'000;
        constexpr size_t mpdu_size = 1012;

        uint64_t number(const uint8_t *data, size_t count)
        {
            uint64_t value = 0;
            for (size_t i = 0; i < count; ++i)
                value = (value << 8) | data[i];
            return value;
        }

        bool known(const uint8_t *valid, size_t size)
        {
            return !valid || std::all_of(valid, valid + size, [](uint8_t byte) { return byte != 0; });
        }

        void parseHeader(ReceivedFile &file)
        {
            if (file.header_size || file.extent < 16 || !known(file.valid.data(), 16))
                return;
            const uint8_t *data = file.data.data();
            if (data[0] != 0 || number(data + 1, 2) != 16)
                return;
            const auto header = number(data + 4, 4);
            const auto bits = number(data + 8, 8);
            if (header < 16 || header > std::min<size_t>(file.data.size(), 65536) ||
                header > file.extent || bits > uint64_t(max_file_size) * 8 ||
                !known(file.valid.data(), size_t(header)))
                return;

            std::string name;
            uint32_t key = 0;
            bool encrypted = false;
            for (size_t off = 16; off + 3 <= header;)
            {
                const size_t len = size_t(number(data + off + 1, 2));
                if (len < 3 || len > header - off)
                    return;
                if (data[off] == 4)
                {
                    const char *begin = reinterpret_cast<const char *>(data + off + 3);
                    const char *end = begin + len - 3;
                    name.assign(begin, std::find(begin, end, '\0'));
                    // Some annotation records have a container trailer following the filename.
                    const auto suffix = name.find(".DAT");
                    if (suffix != std::string::npos)
                        name.resize(suffix + 4);
                    while (!name.empty() && name.back() == ' ')
                        name.pop_back();
                }
                else if (data[off] == 7 && len >= 6)
                {
                    encrypted = true;
                    key = data[off + 5];
                }
                off += len;
            }
            if (name.empty())
                return;
            file.header_size = size_t(header);
            file.payload_size = size_t((bits + 7) / 8);
            file.key_index = key;
            file.encrypted = encrypted;
            file.filename = std::move(name);
        }
    }

    void LRITAssembly::finish(Channel &channel, int apid, std::vector<ReceivedFile> &complete)
    {
        auto transfer = channel.files.find(apid);
        if (transfer == channel.files.end())
            return;
        auto &file = transfer->second.file;
        allocated -= file.data.size();
        if (file.header_size)
            complete.push_back(std::move(file));
        channel.files.erase(transfer);
        if (channel.packet.apid == apid)
            channel.packet = {};
    }

    void LRITAssembly::append(Channel &channel, uint32_t counter, const uint8_t *data, const uint8_t *valid,
                              size_t size, std::vector<ReceivedFile> &complete)
    {
        auto &packet = channel.packet;
        if (packet.apid < 0 || !packet.remaining || !size)
            return;
        const uint32_t distance = (counter - packet.counter) & 0xffffff;
        if (distance >= 0x800000)
            return;
        // A missing VCDU consumes an entire continuation zone at its original offset.
        const size_t skipped = distance > 0 ? size_t(distance - 1) * mpdu_size : 0;
        if (skipped >= packet.remaining)
        {
            if (packet.last)
                finish(channel, packet.apid, complete);
            else
                packet = {};
            return;
        }

        auto &file = channel.files.at(packet.apid).file;
        const size_t offset = packet.offset + skipped;
        const size_t room = file.data.size() > offset ? file.data.size() - offset : 0;
        const size_t count = std::min({size, packet.remaining - skipped, room});
        for (size_t i = 0; i < count; ++i)
        {
            if (!valid || valid[i])
            {
                file.data[offset + i] = data[i];
                file.received += file.valid[offset + i] == 0;
                file.valid[offset + i] = 1;
            }
        }
        if (count)
            file.extent = std::max(file.extent, offset + count);
        parseHeader(file);

        if (packet.last && (size >= packet.remaining - skipped || file.extent == file.data.size()))
            finish(channel, packet.apid, complete);
    }

    void LRITAssembly::startPacket(Channel &channel, uint32_t counter, const uint8_t *data, const uint8_t *valid,
                                   size_t size, std::vector<ReceivedFile> &complete)
    {
        if (size < 6 || !known(valid, 6))
            return;
        const auto apid = int(number(data, 2) & 0x7ff);
        if (apid == 0x7ff)
            return;
        const auto flags = unsigned(data[2] >> 6);
        const auto seq = unsigned(number(data + 2, 2) & 0x3fff);
        const auto length = size_t(number(data + 4, 2) + 1);
        if (length < 2)
            return;

        const bool first = flags == 1 || flags == 3;
        const size_t prefix = first ? 16 : 6;
        if (first)
        {
            if (size < prefix || length < 12 || !known(valid, prefix))
                return;
            finish(channel, apid, complete);
            const auto declared = number(data + 8, 8);
            if (declared < 16 || declared > max_file_size || allocated + declared > max_in_flight)
                return;
            auto &transfer = channel.files[apid];
            transfer.first_sequence = seq;
            transfer.packet_stride = length - 2;
            transfer.file.data.resize(size_t(declared));
            transfer.file.valid.resize(size_t(declared));
            allocated += size_t(declared);
        }

        auto transfer = channel.files.find(apid);
        if (transfer == channel.files.end())
            return;
        const auto sequence = (seq - transfer->second.first_sequence) & 0x3fff;
        if (!first && sequence == 0)
            return;
        const size_t offset = first ? 0 : size_t(sequence) * transfer->second.packet_stride - 10;
        if (offset > transfer->second.file.data.size())
            return;
        const size_t payload = length - (first ? 12 : 2);
        channel.packet = {apid, counter, offset, payload, flags == 2 || flags == 3};
        append(channel, counter, data + prefix, valid ? valid + prefix : nullptr, std::min(size - prefix, payload), complete);
        if (channel.packet.apid >= 0)
        {
            const size_t copied = std::min(size - prefix, payload);
            channel.packet.offset += copied;
            channel.packet.remaining -= copied;
        }
    }

    std::vector<ReceivedFile> LRITAssembly::feed(const uint8_t *cadu, const uint8_t *validity)
    {
        std::vector<ReceivedFile> complete;
        if (std::memcmp(cadu, "\x1a\xcf\xfc\x1d", 4) != 0 || !known(validity, 12))
            return complete;
        const int vcid = cadu[5] & 0x3f;
        const auto pointer = size_t(number(cadu + 10, 2) & 0x7ff);
        if (vcid == 63 || (pointer != 0x7ff && pointer >= mpdu_size))
            return complete;

        const uint32_t counter = uint32_t(number(cadu + 6, 3));
        const auto *zone = cadu + 12;
        const auto *valid = validity ? validity + 12 : nullptr;
        auto &channel = channels[vcid];
        const uint32_t step = (counter - channel.last_counter) & 0xffffff;
        if (channel.started && (step == 0 || step >= 0x800000))
            return complete;
        channel.started = true;
        channel.last_counter = counter;
        if (channel.packet.apid >= 0 && counter != channel.packet.counter)
            append(channel, counter, zone, valid, pointer == 0x7ff ? mpdu_size : pointer, complete);
        if (pointer == 0x7ff)
            return complete;

        if (channel.packet.last)
            finish(channel, channel.packet.apid, complete);
        channel.packet = {};
        for (size_t offset = pointer; offset + 6 <= mpdu_size;)
        {
            if (!known(valid ? valid + offset : nullptr, 6))
                break;
            const size_t packet_size = size_t(number(zone + offset + 4, 2)) + 7;
            startPacket(channel, counter, zone + offset, valid ? valid + offset : nullptr,
                        std::min(packet_size, mpdu_size - offset), complete);
            if (packet_size > mpdu_size - offset)
                break;
            offset += packet_size;
        }
        return complete;
    }

    std::vector<const ReceivedFile *> LRITAssembly::active() const
    {
        std::vector<const ReceivedFile *> result;
        for (const auto &channel : channels)
            for (const auto &file : channel.second.files)
                if (file.second.file.header_size)
                    result.push_back(&file.second.file);
        return result;
    }
}
