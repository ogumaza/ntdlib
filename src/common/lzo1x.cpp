// SPDX-License-Identifier: MIT

// The LZO1X stream, from "LZO stream format as understood by Linux's LZO decompressor" (Documentation/staging/lzo.rst
// in the Linux kernel's source). The stream is a run of instructions. An instruction copies bytes of the stream to the
// output (literals) or repeats earlier output from a distance back. A repeat may overlap the bytes that it writes. The
// decoder keeps a state: the number of literals that the last instruction copied, with 4 for four or more.
//
// A first byte of 18 or more copies (byte - 17) literals. Any other first byte starts an ordinary instruction in state
// 0. The top bits of an ordinary instruction give its kind:
// - 0000LLLL in state 0: 3 + L literals. The state becomes 4.
// - 0000DDSS in states 1 to 3: a repeat of 2 bytes from (H << 2) + D + 1 back. H is the next byte.
// - 0000DDSS in state 4: a repeat of 3 bytes from (H << 2) + D + 2049 back.
// - 0001HLLL: a repeat of 2 + L bytes from 16384 + (H << 14) + D back. The next two bytes are a little-endian word, and
//   D is its top 14 bits. A distance of exactly 16384 is the end marker.
// - 001LLLLL: a repeat of 2 + L bytes from D + 1 back, with D in a word as above.
// - 01LDDDSS: a repeat of 3 + L bytes from (H << 3) + D + 1 back. H is the next byte.
// - 1LLDDDSS: a repeat of 5 + L bytes from (H << 3) + D + 1 back.
// S literals follow a repeat. S is the low 2 bits of the word where the repeat has one, and of the instruction where it
// doesn't. S becomes the state. A field L of 0 continues in the bytes after the instruction, before H or the word. Each
// byte of 0 adds 255, and the first other byte adds its value, to the largest value of the field (15, 7 or 31).
//
// The document gives the first byte's count of literals as byte - 17, but numbers its ranges one lower: 18 to 21 for 0
// to 3 literals, and 22 to 255 for 4 to 238. The decoder follows the formula. lzop's output agrees
// (tests/lzo1x_test.cpp). The document's version 1 (LZO-RLE), with runs of zeros and a version byte after a first byte
// of 17, is an extension of the Linux kernel. The decoder reads version 0 only. A first byte of 17 starts an ordinary
// instruction there.

#include "ntdlib/lzo1x.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "xsflib/binary.h"

namespace ntdlib
{
namespace
{

constexpr xsflib::ReaderOptions kCutShort = {.bounds_message = xsflib::BoundsMessage::kFixed,
                                             .fixed_message = "the LZO1X stream is cut short"};
constexpr uint8_t kFirstLiterals = 18;
constexpr uint8_t kFirstLiteralsBias = 17;
constexpr std::size_t kManyLiterals = 4;
constexpr std::size_t kEndDistance = 16384;

// Decodes one stream into `size` bytes.
class StreamDecoder
{
public:
    StreamDecoder(std::span<const uint8_t> data, std::size_t size) : reader_(data, false, kCutShort), size_(size)
    {
        // A byte of the stream seldom decodes to more than 256 bytes. The bound keeps a damaged size from reserving far
        // more memory than the stream can fill.
        out_.reserve(data.size() > size / 256 ? size : data.size() * 256);
    }

    std::vector<uint8_t> Decode()
    {
        std::size_t state = 0;
        if (reader_.Size() > 0 && reader_.U8(0) >= kFirstLiterals)
        {
            const std::size_t count = Byte() - std::size_t{kFirstLiteralsBias};
            Literals(count);
            state = std::min(count, kManyLiterals);
        }

        for (;;)
        {
            if (at_ == reader_.Size())
            {
                throw xsflib::FormatError("the LZO1X stream has no end marker");
            }

            const uint8_t op = Byte();
            std::size_t length = 0;
            std::size_t distance = 0;
            std::size_t literals = op & 3u;
            if (op < 0x10 && state == 0)
            {
                Literals(Length(op, 15) + 3);
                state = kManyLiterals;
                continue;
            }

            if (op < 0x10)
            {
                const bool far_back = state == kManyLiterals;
                length = far_back ? 3 : 2;
                distance = (std::size_t{Byte()} << 2) + (op >> 2) + (far_back ? std::size_t{2049} : std::size_t{1});
            }
            else if (op < 0x20)
            {
                length = Length(op, 7) + 2;
                const uint16_t word = Word();
                distance = kEndDistance + (std::size_t{op & 8u} << 11) + (word >> 2);
                literals = word & 3u;
                if (distance == kEndDistance)
                {
                    break;
                }
            }
            else if (op < 0x40)
            {
                length = Length(op, 31) + 2;
                const uint16_t word = Word();
                distance = (word >> 2) + std::size_t{1};
                literals = word & 3u;
            }
            else
            {
                length = op < 0x80 ? 3 + (op >> 5 & 1u) : 5 + (op >> 5 & 3u);
                distance = (std::size_t{Byte()} << 3) + (op >> 2 & 7u) + std::size_t{1};
            }

            Repeat(distance, length);
            Literals(literals);
            state = literals;
        }

        if (at_ != reader_.Size())
        {
            throw xsflib::FormatError("the LZO1X stream has bytes after its end marker");
        }

        if (out_.size() != size_)
        {
            throw xsflib::FormatError("the LZO1X stream holds fewer bytes than its size");
        }

        return std::move(out_);
    }

private:
    uint8_t Byte()
    {
        return reader_.U8(at_++);
    }

    uint16_t Word()
    {
        const uint16_t word = reader_.U16(at_);
        at_ += 2;

        return word;
    }

    // The length field in the bits `mask` of `op`, with the bytes that continue a field of 0.
    std::size_t Length(uint8_t op, std::size_t mask)
    {
        const std::size_t field = op & mask;
        if (field != 0)
        {
            return field;
        }

        std::size_t length = mask;
        std::size_t more = Byte();
        while (more == 0)
        {
            length += 255;
            if (length > size_)
            {
                throw Overrun();
            }

            more = Byte();
        }

        return length + more;
    }

    void Literals(std::size_t count)
    {
        const std::span<const uint8_t> literals = reader_.Sub(at_, count);
        at_ += count;
        if (count > size_ - out_.size())
        {
            throw Overrun();
        }

        out_.insert(out_.end(), literals.begin(), literals.end());
    }

    void Repeat(std::size_t distance, std::size_t length)
    {
        if (distance > out_.size())
        {
            throw xsflib::FormatError("the LZO1X stream repeats bytes before its start");
        }

        if (length > size_ - out_.size())
        {
            throw Overrun();
        }

        // Byte by byte: the repeat may overlap the bytes that it writes.
        for (std::size_t i = 0; i < length; i++)
        {
            const uint8_t repeated = out_[out_.size() - distance];
            out_.push_back(repeated);
        }
    }

    static xsflib::FormatError Overrun()
    {
        return xsflib::FormatError("the LZO1X stream holds more bytes than its size");
    }

    xsflib::Reader reader_;
    std::size_t size_;
    std::size_t at_ = 0;
    std::vector<uint8_t> out_;
};

} // namespace

std::vector<uint8_t> DecompressLzo1x(std::span<const uint8_t> data, std::size_t size)
{
    return StreamDecoder(data, size).Decode();
}

} // namespace ntdlib
