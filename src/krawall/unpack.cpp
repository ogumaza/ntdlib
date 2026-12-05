// SPDX-License-Identifier: MIT

#include "ntdlib/krawall/unpack.h"

#include <cstdint>
#include <span>
#include <vector>

#include "xsflib/bits.h"

namespace ntdlib::krawall
{
namespace
{

// The stream's header, after the 3-byte size.
constexpr uint32_t kEscape = 3;     // the first escape code
constexpr uint32_t kEscapeBits = 4; // the bits of an escape code, and of a literal's top bits
constexpr uint32_t kMaxGamma = 5;   // the most bits of a gamma code's value
constexpr uint32_t kShortRun = 6;   // a run's gamma code below this is its length
constexpr uint32_t kOffsetBits = 7; // the bits that follow a long copy's first gamma code
constexpr uint32_t kRankCount = 8;  // the count of the frequent bytes after it
constexpr uint32_t kMaxRanks = 32;  // the decoder's stack has room for 32

// The stream's bits, the top bit of each byte first. A read past the end of the image gives 0 bits and sets PastEnd().
using StreamBits = xsflib::MsbBitReader<uint8_t>;

// Returns `value` with `count` more bits read below it. `count` is 8 at most.
uint32_t ReadBelow(StreamBits& bits, uint32_t value, uint32_t count)
{
    return value << count | bits.Bits(static_cast<int>(count));
}

// Reads a gamma code: up to `max` - 1 bits of 1, a 0 unless there are that many, then as many bits as there were 1s
// below a leading 1.
uint32_t ReadGamma(StreamBits& bits, uint32_t max)
{
    uint32_t ones = 0;
    while (ones + 1 < max && bits.Bit())
    {
        ones++;
    }

    return ReadBelow(bits, 1, ones);
}

} // namespace

bool Unpack(xsflib::MappedBytes image, uint32_t at, std::vector<uint8_t>& out)
{
    out.clear();
    const uint32_t size = image.U8(at) | (image.U8(at + 1) << 8) | (image.U8(at + 2) << 16);
    uint32_t escape = image.U8(at + kEscape);
    const uint32_t escape_bits = image.U8(at + kEscapeBits);
    const uint32_t max_gamma = image.U8(at + kMaxGamma);
    const uint32_t short_run = image.U8(at + kShortRun);
    const uint32_t offset_bits = image.U8(at + kOffsetBits);
    const uint32_t rank_count = image.U8(at + kRankCount);
    const uint32_t end_code = (2 * short_run - 1) & 0xFF;

    // The game's decoder loops on without end for the values outside these ranges.
    if (!image.Contains(at, kRankCount + 1 + rank_count) || escape_bits > 8 || max_gamma < 2 || max_gamma > 8 ||
        offset_bits > 8 || rank_count == 0 || rank_count > kMaxRanks)
    {
        return false;
    }

    std::vector<uint8_t> ranks(rank_count);
    for (uint32_t i = 0; i < rank_count; i++)
    {
        ranks[i] = image.U8(at + kRankCount + 1 + i);
    }

    const uint32_t start = at + kRankCount + 1 + rank_count;
    StreamBits bits(std::span<const uint8_t>(image.Ptr(start), image.Size() - (start - image.Base())));

    // Copies `count` bytes from `distance` bytes back. The copy may overlap what it makes.
    const auto copy = [&](uint32_t distance, uint32_t count)
    {
        if (distance > out.size())
        {
            return false;
        }

        for (uint32_t i = 0; i < count && out.size() <= size; i++)
        {
            out.push_back(out[out.size() - distance]);
        }

        return true;
    };

    while (!bits.PastEnd() && out.size() <= size)
    {
        const uint32_t code = bits.Bits(static_cast<int>(escape_bits));
        if (code != escape)
        {
            // A byte whose top bits aren't the escape code.
            out.push_back(uint8_t(ReadBelow(bits, code, 8 - escape_bits)));
            continue;
        }

        const uint32_t length = ReadGamma(bits, max_gamma);
        if (length >= 2)
        {
            // A copy of 3 or more bytes, or the end.
            const uint32_t high = ReadGamma(bits, max_gamma);
            if (high == end_code)
            {
                return !bits.PastEnd();
            }

            const uint32_t offset_high = ReadBelow(bits, high - 1, offset_bits) & 0xFF;
            const uint32_t offset_low = bits.Bits(8);
            if (!copy((offset_high << 8) + 256 - offset_low, (length & 0xFF) + 1))
            {
                return false;
            }
        }
        else if (!bits.Bit())
        {
            // A copy of 2 bytes from up to 256 back.
            if (!copy(256 - bits.Bits(8), 2))
            {
                return false;
            }
        }
        else if (!bits.Bit())
        {
            // A byte whose top bits are the escape code, and a new escape code.
            const uint32_t next = bits.Bits(static_cast<int>(escape_bits));
            out.push_back(uint8_t(ReadBelow(bits, escape, 8 - escape_bits)));
            escape = next;
        }
        else
        {
            // A run of one byte.
            uint32_t run = ReadGamma(bits, max_gamma);
            uint32_t run_high = 0;
            if (run >= short_run)
            {
                run = ReadBelow(bits, run, 9 - max_gamma);
                run_high = ReadGamma(bits, max_gamma) - 1;
            }

            const uint32_t rank = ReadGamma(bits, max_gamma);
            if (rank < 32 && rank > rank_count)
            {
                return false;
            }

            const uint8_t value = rank < 32 ? ranks[rank - 1] : uint8_t(ReadBelow(bits, rank, 3));
            const uint32_t count = (run & 0xFF) + 1 + (run_high << 8);
            for (uint32_t i = 0; i < count && out.size() <= size; i++)
            {
                out.push_back(value);
            }
        }
    }

    return false;
}

} // namespace ntdlib::krawall
