#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace fy4::lrit
{
    struct ReceivedFile
    {
        std::vector<uint8_t> data;
        std::vector<uint8_t> valid;
        size_t received = 0;
        size_t extent = 0;
        size_t header_size = 0;
        size_t payload_size = 0;
        uint32_t key_index = 0;
        bool encrypted = false;
        std::string filename;
    };

    class LRITAssembly
    {
        struct Packet
        {
            int apid = -1;
            uint32_t counter = 0;
            size_t offset = 0;
            size_t remaining = 0;
            bool last = false;
        };

        struct Transfer
        {
            ReceivedFile file;
            unsigned first_sequence = 0;
            size_t packet_stride = 0;
        };

        struct Channel
        {
            Packet packet;
            uint32_t last_counter = 0;
            bool started = false;
            std::map<int, Transfer> files;
        };

        std::map<int, Channel> channels;
        size_t allocated = 0;

        void finish(Channel &channel, int apid, std::vector<ReceivedFile> &complete);
        void append(Channel &channel, uint32_t counter, const uint8_t *data, const uint8_t *valid,
                    size_t size, std::vector<ReceivedFile> &complete);
        void startPacket(Channel &channel, uint32_t counter, const uint8_t *data, const uint8_t *valid,
                         size_t size, std::vector<ReceivedFile> &complete);

    public:
        std::vector<ReceivedFile> feed(const uint8_t *cadu, const uint8_t *validity);
        std::vector<const ReceivedFile *> active() const;
    };
}
