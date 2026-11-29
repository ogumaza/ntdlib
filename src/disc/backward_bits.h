// SPDX-License-Identifier: MIT

// The reader of the bits of a CRILAYLA stream, for the CPK reader. The header is private and isn't installed.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "ntdlib/disc/error.h"

namespace ntdlib::disc::detail
{

// The bits of a CRILAYLA stream, read from the stream's end towards its start, and from each byte's most significant
// bit. xsflib::MsbBitReader reads the same top-bit-first order, but from the start of its span: this reader stays
// apart because it reads from the end.
class BackwardBits
{
public:
    // The stream is `data`'s bytes from `start` up to `end`.
    BackwardBits(std::span<const uint8_t> data, std::size_t start, std::size_t end)
        : data_(data), start_(start), next_(end)
    {
    }

    // Reads `count` bits, at most 32. The first bit read is the most significant. Throws Error if the stream ends.
    uint32_t Read(int count)
    {
        uint32_t value = 0;
        for (int i = 0; i < count; ++i)
        {
            if (bits_left_ == 0)
            {
                if (next_ == start_)
                {
                    throw Error("CRILAYLA data is truncated");
                }

                byte_ = data_[--next_];
                bits_left_ = 8;
            }

            --bits_left_;
            value = (value << 1) | ((byte_ >> bits_left_) & 1u);
        }

        return value;
    }

private:
    std::span<const uint8_t> data_;
    std::size_t start_;
    std::size_t next_; // the index after the next byte to read
    uint8_t byte_ = 0;
    int bits_left_ = 0; // the bits of byte_ not read yet
};

} // namespace ntdlib::disc::detail
