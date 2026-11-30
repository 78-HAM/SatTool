#include "ts_demux.h"

namespace mpeg_ts
{
    std::vector<std::vector<uint8_t>> TSDemux::demux(uint8_t *ts, int pid, std::vector<std::vector<uint8_t>> *validity)
    {
        std::vector<std::vector<uint8_t>> frames_out;

        ts_header.parse(ts);

        if (pid != -1 && ts_header.pid != pid)
            return frames_out;

        int offset = 0;

        if (ts_header.afc == 0b10) // Adapation field only, no payload
            return frames_out;
        else if (ts_header.afc == 0b11) // Adapation field followed
            offset = ts[4] + 1;

        if (validity)
        {
            if (ts_header.sync != 0x47 || offset >= 184 || ts_header.afc == 0)
                return frames_out;
            if (last_continuity == ts_header.cont)
                return frames_out;
            if (last_continuity >= 0 && ((last_continuity + 1) & 15) != ts_header.cont)
                in_progress = false;
            last_continuity = ts_header.cont;
        }
        const auto append = [&](int begin, int end)
        {
            current_payload.insert(current_payload.end(), ts + begin, ts + end);
            if (validity)
                current_validity.insert(current_validity.end(), end - begin, !ts_header.tei);
        };

        if (ts_header.pusi)
        {
            if (offset > 188 - 4)
                return frames_out;

            uint8_t ptr = ts[4 + offset];

            if (offset + ptr > 188 - 5)
                return frames_out;

            if (in_progress)
            {
                append(5 + offset, 5 + offset + ptr);
                frames_out.push_back(current_payload);
                if (validity)
                    validity->push_back(current_validity);
                in_progress = false;
            }

            current_payload.clear();
            current_validity.clear();
            append(5 + offset + ptr, 188);
            in_progress = true;
        }
        else if (in_progress)
        {
            if (offset > 188 - 4)
                return frames_out;

            if (validity && current_payload.size() > 2048)
                in_progress = false;
            else
                append(4 + offset, 188);
        }

        return frames_out;
    }
};