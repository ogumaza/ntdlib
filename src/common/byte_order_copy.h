// SPDX-License-Identifier: MIT

// A copy of a file's bytes with the fields that a walk of its structures reads in a byte order: the file's or the
// other. The sar module converts the sound files of the 3DS, the Wii U and the Switch with it, and the dse module lays
// out the Wii's big-endian DSE files as the DS's little-endian ones.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"

namespace ntdlib::detail
{

// A file's bytes, with each field that the walk reads in the copy's byte order. Every other byte stays as it is. The
// reads come from the file as it was given, so a field that the walk reads again is written once. The copy marks the
// bytes of each field. A read past the file's end throws xsflib::Reader's xsflib::FormatError, and a field that
// overlaps another field throws xsflib::FormatError("structures that overlap").
class ByteOrderCopy
{
public:
    ByteOrderCopy(std::span<const uint8_t> file, bool big_endian, bool out_big_endian)
        : in_(file, big_endian),
          file_(file),
          out_(file.begin(), file.end()),
          fields_(file.size(), Field::kNone),
          out_big_endian_(out_big_endian)
    {
    }

    std::size_t Size() const
    {
        return file_.size();
    }

    // The file as it was given.
    std::span<const uint8_t> Input() const
    {
        return file_;
    }

    uint8_t U8(std::size_t at)
    {
        const uint8_t value = in_.U8(at);
        Mark(at, 1);

        return value;
    }

    uint16_t U16(std::size_t at)
    {
        const uint16_t value = in_.U16(at);
        Mark(at, 2);
        out_big_endian_ ? xsflib::StoreBe16(&out_[at], value) : xsflib::StoreLe16(&out_[at], value);

        return value;
    }

    uint32_t U32(std::size_t at)
    {
        const uint32_t value = in_.U32(at);
        Mark(at, 4);
        out_big_endian_ ? xsflib::StoreBe32(&out_[at], value) : xsflib::StoreLe32(&out_[at], value);

        return value;
    }

    // Bytes that stay as they are, each a field of 1 byte. Returns them as the file has them.
    std::span<const uint8_t> Bytes(std::size_t at, std::size_t count)
    {
        const std::span<const uint8_t> bytes = in_.Sub(at, count);
        for (std::size_t k = 0; k < count; ++k)
        {
            Mark(at + k, 1);
        }

        return bytes;
    }

    // Whether the byte at `at` is part of a field that the walk has read.
    bool Marked(std::size_t at) const
    {
        return fields_[at] != Field::kNone;
    }

    // Moves the copy out.
    std::vector<uint8_t> Take()
    {
        return std::move(out_);
    }

private:
    // What a byte of the file contains: no field yet, the first byte of a field of 1, 2 or 4 bytes, or a later byte.
    enum class Field : uint8_t
    {
        kNone,
        kFirstOf1,
        kFirstOf2,
        kFirstOf4,
        kLater,
    };

    // Marks the `size` bytes of a field at `at`. The same field can come again, from a structure that two others share.
    // Throws xsflib::FormatError for a field that overlaps another.
    void Mark(std::size_t at, std::size_t size)
    {
        const Field first = size == 1 ? Field::kFirstOf1 : size == 2 ? Field::kFirstOf2 : Field::kFirstOf4;
        bool same = fields_[at] == first;
        bool free = fields_[at] == Field::kNone;
        for (std::size_t k = 1; k < size; ++k)
        {
            same = same && fields_[at + k] == Field::kLater;
            free = free && fields_[at + k] == Field::kNone;
        }
        if (same)
        {
            return;
        }
        if (!free)
        {
            throw xsflib::FormatError("structures that overlap");
        }

        fields_[at] = first;
        for (std::size_t k = 1; k < size; ++k)
        {
            fields_[at + k] = Field::kLater;
        }
    }

    xsflib::Reader in_;
    std::span<const uint8_t> file_;
    std::vector<uint8_t> out_;
    std::vector<Field> fields_;
    bool out_big_endian_ = false;
};

} // namespace ntdlib::detail
