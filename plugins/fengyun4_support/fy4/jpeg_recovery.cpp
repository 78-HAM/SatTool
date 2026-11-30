#include "jpeg_recovery.h"
#include "jpeg_resync.h"
#include "jpeg_annex_k.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numeric>

namespace fy4::lrit
{
    namespace
    {
        using Bytes = std::vector<uint8_t>;
        using DC = std::array<int, 4>;

        struct Huffman
        {
            struct Code { unsigned value = 0; unsigned size = 0; };
            std::array<Code, 256> codes{};
            std::array<uint8_t, 16> lengths{};
            Bytes values;

            bool parse(uint8_t *start, size_t count, bool ac, int id)
            {
                std::copy_n(start, 16, lengths.begin());
                values.assign(start + 16, start + 16 + count);
                const bool bad = std::any_of(values.begin(), values.end(), [ac](unsigned v) {
                    return ac ? (v % 16 > 10 || (v % 16 == 0 && v != 0 && v != 0xf0)) : v > 11;
                });
                if (bad)
                {
                    if (id > 1 || count != (ac ? 162u : 12u))
                        return false;
                    const uint8_t *standard_lengths = ac ? (id ? STD_AC_CHR_BITS : STD_AC_LUM_BITS)
                                                        : (id ? STD_DC_CHR_BITS : STD_DC_LUM_BITS);
                    const uint8_t *standard_values = ac ? (id ? STD_AC_CHR_VALS : STD_AC_LUM_VALS) : STD_DC_VALS;
                    std::copy_n(standard_lengths, 16, lengths.begin());
                    std::copy_n(standard_values, count, values.begin());
                    std::copy(lengths.begin(), lengths.end(), start);
                    std::copy(values.begin(), values.end(), start + 16);
                }
                size_t position = 0;
                unsigned code = 0;
                for (unsigned size = 1; size <= 16; ++size)
                {
                    for (unsigned i = 0; i < lengths[size - 1]; ++i)
                    {
                        if (position >= values.size() || code >= (1u << size))
                            return false;
                        codes[values[position++]] = {code++, size};
                    }
                    code <<= 1;
                }
                return position == count;
            }
        };

        struct Layout
        {
            struct Component { int id; int h; int v; int quant; };
            std::vector<Component> components;
            std::array<Huffman, 4> ac, dc;
            DC quant{16, 16, 16, 16};
            std::vector<int> block_comp, block_ac, block_dc;
            int width = 0, height = 0, columns = 0, total = 0;
            size_t entropy = 0;
            bool repaired_header = false;

            static unsigned u16(const uint8_t *bytes)
            {
                return unsigned(bytes[0]) * 256 + bytes[1];
            }

            bool parse(Bytes &buffer)
            {
                if (buffer.size() < 4 || buffer[0] != 0xff || buffer[1] != 0xd8)
                    return false;
                for (size_t off = 2; off + 4 <= buffer.size();)
                {
                    if (buffer[off++] != 0xff)
                        return false;
                    while (off + 3 <= buffer.size() && buffer[off] == 0xff)
                        ++off;
                    if (off + 3 > buffer.size())
                        return false;
                    const auto marker = buffer[off++];
                    const size_t length = u16(buffer.data() + off);
                    if (length < 2 || length > buffer.size() - off)
                        return false;
                    auto *p = buffer.data() + off + 2;
                    const size_t size = length - 2;
                    off += length;
                    if (marker == 0xc0)
                    {
                        if (size < 6 || p[0] != 8 || p[5] == 0 || p[5] > 4 || size != size_t(6 + p[5] * 3))
                            return false;
                        height = u16(p + 1);
                        width = u16(p + 3);
                        if (!width || !height || uint64_t(width) * height > 64'000'000)
                            return false;
                        for (size_t i = 6; i < size; i += 3)
                        {
                            const int h = p[i + 1] >> 4, v = p[i + 1] & 15;
                            if (h < 1 || h > 4 || v < 1 || v > 4 || p[i + 2] > 3)
                                return false;
                            components.push_back({p[i], h, v, p[i + 2]});
                        }
                    }
                    else if (marker == 0xc4)
                    {
                        for (size_t i = 0; i < size;)
                        {
                            if (size - i < 17 || (p[i] & 15) >= 4 || p[i] >> 4 > 1)
                                return false;
                            const size_t count = std::accumulate(p + i + 1, p + i + 17, size_t(0));
                            if (!count || count > 256 || count > size - i - 17)
                                return false;
                            const bool is_ac = (p[i] >> 4) != 0;
                            const int id = p[i] & 15;
                            std::vector<uint8_t> original(p + i + 1, p + i + 17 + count);
                            if (!(is_ac ? ac[id] : dc[id]).parse(p + i + 1, count, is_ac, id))
                                return false;
                            repaired_header |= !std::equal(original.begin(), original.end(), p + i + 1);
                            i += 17 + count;
                        }
                    }
                    else if (marker == 0xdb)
                    {
                        for (size_t i = 0; i < size;)
                        {
                            const bool wide = p[i] >> 4;
                            const size_t table_size = wide ? 129 : 65;
                            const unsigned id = p[i] & 15;
                            if (id >= 4 || p[i] >> 4 > 1 || table_size > size - i)
                                return false;
                            quant[id] = std::max(1u, wide ? u16(p + i + 1) : unsigned(p[i + 1]));
                            i += table_size;
                        }
                    }
                    else if (marker == 0xdd && (size != 2 || u16(p) != 0))
                        return false; // libjpeg handles JPEGs with their own restart markers.
                    else if (marker == 0xda)
                    {
                        if (size < 4 || !p[0] || p[0] != components.size() || size != size_t(4 + 2 * p[0]) ||
                            p[size - 3] != 0 || p[size - 2] != 63 || p[size - 1] != 0)
                            return false;
                        int h = 1, v = 1;
                        for (size_t i = 0; i < p[0]; ++i)
                        {
                            auto it = std::find_if(components.begin(), components.end(), [&](const Component &item) {
                                return item.id == p[1 + i * 2];
                            });
                            const int dc_id = p[2 + i * 2] >> 4, ac_id = p[2 + i * 2] & 15;
                            if (it == components.end() || dc_id >= 4 || ac_id >= 4 ||
                                !dc[dc_id].codes[0].size || !ac[ac_id].codes[0].size)
                                return false;
                            h = std::max(h, it->h);
                            v = std::max(v, it->v);
                            const int blocks = p[0] == 1 ? 1 : it->h * it->v;
                            block_comp.insert(block_comp.end(), blocks, int(it - components.begin()));
                            block_dc.insert(block_dc.end(), blocks, dc_id);
                            block_ac.insert(block_ac.end(), blocks, ac_id);
                        }
                        if (p[0] == 1)
                            h = v = 1;
                        columns = (width + h * 8 - 1) / (h * 8);
                        total = columns * ((height + v * 8 - 1) / (v * 8));
                        entropy = off;
                        return block_comp.size() <= 10;
                    }
                }
                return false;
            }
        };

        struct BitWriter
        {
            Bytes &out;
            unsigned byte = 0, count = 0;

            void put(unsigned data, unsigned bits)
            {
                while (bits--)
                {
                    byte = byte * 2 + ((data >> bits) & 1);
                    if (++count == 8)
                    {
                        out.push_back(uint8_t(byte));
                        if (byte == 0xff)
                            out.push_back(0);
                        count = byte = 0;
                    }
                }
            }

            void copy(const Bytes &data, int64_t begin, int64_t end)
            {
                for (auto bit = begin; bit < end; ++bit)
                    put((data[size_t(bit / 8)] >> (7 - bit % 8)) & 1, 1);
            }

            void finish()
            {
                if (count)
                    put(0xff, 8 - count);
                out.insert(out.end(), {0xff, 0xd9});
            }
        };

        struct Segment
        {
            int64_t begin = 0, first_end = 0, end = 0;
            int destination = 0;
            std::vector<DC> dcs;
            DC adjustment{};
            DC low{}, high{};
            int count() const { return int(dcs.size()); }
        };

        bool flatMCU(const Layout &layout, BitWriter &writer, DC &current, const DC &next)
        {
            for (size_t index = 0; index < layout.block_comp.size(); ++index)
            {
                const int c = layout.block_comp[index];
                const int delta = next[c] - current[c];
                unsigned length = 0;
                for (unsigned magnitude = unsigned(std::abs(delta)); magnitude; magnitude >>= 1)
                    ++length;
                const auto code = layout.dc[layout.block_dc[index]].codes[length];
                if (!code.size)
                    return false;
                writer.put(code.value, code.size);
                if (length)
                    writer.put(unsigned(delta < 0 ? delta + (1 << length) - 1 : delta), length);
                const auto eob = layout.ac[layout.block_ac[index]].codes[0];
                writer.put(eob.value, eob.size);
                current[c] = next[c];
            }
            return true;
        }
    }

    std::vector<uint8_t> recoverJPEG(const Bytes &jpeg, const std::vector<ByteGap> &gaps, bool complete)
    {
        // Native port of the supplied FY-4B recovery: find Huffman-aligned
        // segments, budget missing MCUs against both ends, and bridge DC predictors.
        Bytes output = jpeg;
        Layout layout;
        if (!layout.parse(output))
            return {};

        const bool eoi = jpeg.size() >= layout.entropy + 2 &&
                         jpeg[jpeg.size() - 2] == 0xff && jpeg.back() == 0xd9;
        const size_t end = jpeg.size() - (eoi ? 2 : 0);
        const size_t entropy_size = end - layout.entropy;
        Bytes entropy;
        std::vector<int64_t> offsets(entropy_size + 1);
        std::vector<ByteGap> defects = gaps;
        for (size_t i = 0; i < entropy_size; ++i)
        {
            offsets[i] = int64_t(entropy.size()) * 8;
            const auto byte = jpeg[layout.entropy + i];
            entropy.push_back(byte);
            if (byte == 0xff && i + 1 < entropy_size)
            {
                if (jpeg[layout.entropy + i + 1] == 0)
                    offsets[++i] = int64_t(entropy.size()) * 8;
                else
                    defects.emplace_back(layout.entropy + i, layout.entropy + i + 2);
            }
        }
        offsets.back() = int64_t(entropy.size()) * 8;
        if (defects.empty() && eoi && !layout.repaired_header)
            return jpeg;

        std::sort(defects.begin(), defects.end());
        std::vector<std::pair<int64_t, int64_t>> gaps_in_bits;
        for (const auto &gap : defects)
        {
            if (gap.first < layout.entropy || gap.first >= end)
                return {};
            const size_t begin = gap.first - layout.entropy;
            const size_t finish = std::min(gap.second, end) - layout.entropy;
            const auto first_bit = offsets[begin > 16 ? begin - 16 : 0];
            const auto last_bit = offsets[std::min(finish + 16, entropy_size)];
            if (!gaps_in_bits.empty() && first_bit <= gaps_in_bits.back().second + 128)
                gaps_in_bits.back().second = std::max(gaps_in_bits.back().second, last_bit);
            else
                gaps_in_bits.emplace_back(first_bit, last_bit);
        }
        if (gaps_in_bits.empty() && eoi)
            return output;
        if (gaps_in_bits.size() > 512)
            return {};

        const auto components = int(layout.components.size());
        std::unique_ptr<void, decltype(&ctx_free)> context(
            ctx_create(components, int(layout.block_comp.size()), layout.block_comp.data(),
                       layout.block_dc.data(), layout.block_ac.data()), ctx_free);
        if (!context)
            return {};
        for (int table = 0; table < 4; ++table)
        {
            if (!layout.dc[table].values.empty())
                ctx_set_huff(context.get(), 0, table, layout.dc[table].lengths.data(), layout.dc[table].values.data());
            if (!layout.ac[table].values.empty())
                ctx_set_huff(context.get(), 1, table, layout.ac[table].lengths.data(), layout.ac[table].values.data());
        }

        std::vector<Segment> segments;
        int recovered = 0;
        int64_t start = 0;
        const auto total_bits = offsets.back();
        gaps_in_bits.emplace_back(total_bits, total_bits);
        for (const auto &gap : gaps_in_bits)
        {
            const auto stop = gap.first;
            auto position = start;
            start = gap.second;
            if (stop <= position || recovered == layout.total)
                continue;
            int limit = layout.total - recovered;
            int64_t last = position;
            if (position)
            {
                int estimate = 0;
                position = find_resync_bit(context.get(), entropy.data(), total_bits, position, 256, stop,
                                           4, &estimate, &last);
                if (position < 0 || estimate <= 0)
                    continue;
                limit = std::min(limit, estimate);
            }
            DC dc{};
            std::vector<int64_t> positions(size_t(limit) + 1);
            std::vector<int> dcs(size_t(limit) * components);
            int error = 0;
            const int count = scan_mcus(context.get(), entropy.data(), total_bits, position, stop, limit,
                                        dc.data(), positions.data(), dcs.data(), &error, &last);
            Segment segment;
            segment.begin = position;
            segment.dcs.reserve(count);
            DC lo{}, hi{};
            for (int i = 0; i < count; ++i)
            {
                DC next{};
                bool plausible = true;
                for (int c = 0; c < components; ++c)
                {
                    next[c] = dcs[size_t(i) * components + c];
                    lo[c] = std::min(lo[c], next[c]);
                    hi[c] = std::max(hi[c], next[c]);
                    const int bound = std::max(8, 1080 / layout.quant[layout.components[c].quant]);
                    plausible &= position ? hi[c] - lo[c] <= 2.25 * bound : std::abs(next[c]) <= 1.15 * bound;
                }
                if (!plausible)
                    break;
                segment.dcs.push_back(next);
            }
            if (!segment.count())
                continue;
            for (const auto &dc_value : segment.dcs)
                for (int c = 0; c < components; ++c)
                {
                    segment.low[c] = std::min(segment.low[c], dc_value[c]);
                    segment.high[c] = std::max(segment.high[c], dc_value[c]);
                }
            segment.first_end = positions[1];
            segment.end = positions[segment.count()];
            recovered += segment.count();
            segments.push_back(std::move(segment));
        }

        if (segments.empty() || segments.front().begin != 0)
            return {};
        const bool anchored = complete && eoi && segments.size() > 1 && total_bits - segments.back().end <= 7;
        const double bits_per_mcu = double(total_bits) / layout.total;
        int uncovered = layout.total - recovered;
        std::vector<double> estimates;
        for (size_t i = 1; i < segments.size(); ++i)
        {
            const auto &prev = segments[i - 1];
            const auto &next = segments[i];
            const double nearby = 0.4 * double(prev.end - prev.begin) / prev.count() +
                                  0.4 * double(next.end - next.begin) / next.count() + 0.2 * bits_per_mcu;
            estimates.push_back(std::max(1.0, double(next.begin - prev.end) / std::max(4.0, nearby)));
        }
        double remaining = std::accumulate(estimates.begin(), estimates.end(), 0.0);
        for (size_t i = 1; i < segments.size(); ++i)
        {
            const int gap = std::clamp(int(std::lround(anchored ? uncovered * estimates[i - 1] / remaining
                                                              : estimates[i - 1])), 0, uncovered);
            segments[i].destination = segments[i - 1].destination + segments[i - 1].count() + gap;
            uncovered -= gap;
            remaining -= estimates[i - 1];
        }
        if (anchored)
            segments.back().destination = layout.total - segments.back().count();

        // Anchor neighboring rows from both the head and the tail, then refine
        // each movable segment against the rows on either side.
        std::vector<DC> canvas(size_t(layout.total));
        std::vector<uint8_t> valid(size_t(layout.total), 0);
        const auto paint = [&](Segment &s, bool visible) {
            for (int i = 0; i < s.count(); ++i)
            {
                const int index = s.destination + i;
                valid[index] = visible;
                for (int c = 0; c < components; ++c)
                    canvas[index][c] = s.dcs[i][c] + s.adjustment[c];
            }
        };
        const auto fit = [&](const Segment &s, int position, DC &shift) {
            DC sum{};
            int samples = 0;
            const int stride = std::max(1, std::min(s.count(), 2 * layout.columns) / 96);
            const auto visit = [&](auto inspect) {
                for (int i = 0; i < s.count(); i += stride)
                {
                    if (i >= layout.columns && i < s.count() - layout.columns)
                    {
                        i = s.count() - layout.columns - stride;
                        continue;
                    }
                    for (int neighbor : {position + i - layout.columns, position + i + layout.columns})
                        if (neighbor >= 0 && neighbor < layout.total && valid[neighbor])
                            inspect(canvas[neighbor], s.dcs[i]);
                }
            };
            visit([&](const DC &a, const DC &b) {
                for (int c = 0; c < components; ++c)
                    sum[c] += a[c] - b[c];
                ++samples;
            });
            for (int c = 0; c < components; ++c)
            {
                const int low = s.low[c], high = s.high[c];
                const int bound = std::max(8, 1080 / layout.quant[layout.components[c].quant]);
                const int center = samples ? sum[c] / samples : -(low + high) / 2;
                const int margin = std::max(bound, (high - low + 1) / 2);
                shift[c] = std::clamp(center, -margin - low, margin - high);
            }
            double error = 0;
            visit([&](const DC &a, const DC &b) {
                for (int c = 0; c < components; ++c)
                    error += std::abs(a[c] - b[c] - shift[c]);
            });
            return samples ? error / samples : 1000.0;
        };

        paint(segments.front(), true);
        if (anchored)
        {
            auto &tail = segments.back();
            fit(tail, tail.destination, tail.adjustment);
            paint(tail, true);
        }
        const size_t movable_end = segments.size() - (anchored ? 1 : 0);
        for (size_t i = 1; i < movable_end; ++i)
        {
            auto &s = segments[i];
            fit(s, s.destination, s.adjustment);
            paint(s, true);
        }
        for (int sweep = 0; sweep < 2; ++sweep)
        {
            for (size_t k = 1; k < movable_end; ++k)
            {
                const size_t i = sweep ? movable_end - k : k;
                auto &s = segments[i];
                paint(s, false);
                const int original = s.destination;
                const int low = std::max(segments[i - 1].destination + segments[i - 1].count(), original - 48);
                const int high = std::min((i + 1 < segments.size() ? segments[i + 1].destination : layout.total) -
                                          s.count(), original + 48);
                double best = 1e9;
                for (int position = low; position <= high; ++position)
                {
                    DC shift{};
                    const double error = fit(s, position, shift) + 0.05 * std::abs(position - original);
                    if (error < best)
                    {
                        best = error;
                        s.destination = position;
                        s.adjustment = shift;
                    }
                }
                paint(s, true);
            }
        }

        output.resize(layout.entropy);
        BitWriter writer{output};
        DC prior{};
        int written = 0;
        for (const auto &s : segments)
        {
            while (written < s.destination)
            {
                if (!flatMCU(layout, writer, prior, {}))
                    return {};
                ++written;
            }
            if (s.begin == 0)
                writer.copy(entropy, 0, s.end);
            else
            {
                DC bridge = s.dcs.front();
                for (int c = 0; c < components; ++c)
                    bridge[c] += s.adjustment[c];
                if (!flatMCU(layout, writer, prior, bridge))
                    return {};
                writer.copy(entropy, s.first_end, s.end);
            }
            prior = s.dcs.back();
            for (int c = 0; c < components; ++c)
                prior[c] += s.adjustment[c];
            written += s.count();
        }
        while (written < layout.total)
        {
            if (!flatMCU(layout, writer, prior, {}))
                return {};
            ++written;
        }
        writer.finish();
        return output;
    }
}
