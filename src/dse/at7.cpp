// SPDX-License-Identifier: MIT

#include "at7.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "xsflib/bytes.h"

#include "common/magic.h"

namespace ntdlib::dse
{

using ntdlib::detail::HasMagic;

namespace
{

// An AT7 pack (the Pokémon Fushigi no Dungeon games on WiiWare: content/data2_<game code>.bin in content 2) is a run of
// chunks. Each chunk starts with a label and a 16-bit little-endian size. An AT7P chunk contains compressed data, and
// its size counts the 6 bytes of its header. An AT7X chunk contains its bytes as they are, and its size counts only
// them. An AT7E chunk ends the pack. Padding follows it. Each chunk unpacks to at most 0xC000 bytes, and the chunks'
// bytes follow each other.
constexpr std::size_t kChunkHeader = 6;
constexpr std::size_t kMostChunk = 0xC000;

// The unpacked bytes start with a table of the pack's files. Each entry contains the file's offset and size, both
// 32-bit and big-endian, and its name, ended by a zero. The first entry's offset ends the table. An entry with an
// offset of 0 or an empty name ends it too.
constexpr std::size_t kEntrySize = 28;
constexpr std::size_t kNameSize = 20;

// Unpacks an AT7P chunk's data onto `out`. A flag byte comes before every 8 items, its top bit for the first. A set
// bit marks a literal byte. A clear bit marks a copy of the chunk's earlier output in 2 bytes, big-endian: the length
// less 3 in the top 4 bits, and 0x1000 less the distance in the other 12. The data ends with the chunk. Returns false
// for a copy cut short, a copy from before the chunk's output, or more than kMostChunk bytes.
bool UnpackChunk(std::span<const uint8_t> data, std::vector<uint8_t>& out)
{
    const std::size_t start = out.size();
    std::size_t at = 0;
    while (at < data.size())
    {
        const uint8_t flags = data[at++];
        for (int item = 0; item < 8 && at < data.size(); item++)
        {
            if ((flags & (0x80 >> item)) != 0)
            {
                out.push_back(data[at++]);
                continue;
            }

            if (data.size() - at < 2)
            {
                return false;
            }

            const uint16_t copy = xsflib::LoadBe16(&data[at]);
            at += 2;
            const std::size_t length = (copy >> 12) + 3u;
            const std::size_t distance = 0x1000u - (copy & 0xFFFu);
            if (distance > out.size() - start)
            {
                return false;
            }

            for (std::size_t i = 0; i < length; i++)
            {
                out.push_back(out[out.size() - distance]);
            }
        }
        if (out.size() - start > kMostChunk)
        {
            return false;
        }
    }

    return true;
}

} // namespace

std::optional<std::vector<uint8_t>> UnpackAt7(std::span<const uint8_t> pack, std::size_t max_size)
{
    if (!HasMagic(pack, "AT7P") && !HasMagic(pack, "AT7X"))
    {
        return std::nullopt;
    }

    std::vector<uint8_t> out;
    std::size_t at = 0;
    while (true)
    {
        if (pack.size() - at < kChunkHeader)
        {
            return std::nullopt;
        }

        const std::span<const uint8_t> chunk = pack.subspan(at);
        if (HasMagic(chunk, "AT7E"))
        {
            return out;
        }

        const std::size_t size = xsflib::LoadLe16(&chunk[4]);
        if (HasMagic(chunk, "AT7P"))
        {
            if (size < kChunkHeader || size > chunk.size() || !UnpackChunk(chunk.subspan(6, size - 6), out))
            {
                return std::nullopt;
            }
            at += size;
        }
        else if (HasMagic(chunk, "AT7X") && size <= kMostChunk && size <= chunk.size() - kChunkHeader)
        {
            out.insert(out.end(), chunk.begin() + kChunkHeader, chunk.begin() + kChunkHeader + size);
            at += kChunkHeader + size;
        }
        else
        {
            return std::nullopt;
        }

        if (out.size() > max_size)
        {
            return std::nullopt;
        }
    }
}

std::optional<std::vector<At7File>> At7Files(std::span<const uint8_t> unpacked)
{
    if (unpacked.size() < kEntrySize)
    {
        return std::nullopt;
    }
    const std::size_t table_end = xsflib::LoadBe32(unpacked.data());
    if (table_end < kEntrySize || table_end > unpacked.size())
    {
        return std::nullopt;
    }

    std::vector<At7File> files;
    for (std::size_t entry = 0; entry + kEntrySize <= table_end; entry += kEntrySize)
    {
        const std::size_t offset = xsflib::LoadBe32(&unpacked[entry]);
        const std::size_t size = xsflib::LoadBe32(&unpacked[entry + 4]);
        std::string name;
        for (std::size_t i = 0; i < kNameSize && unpacked[entry + 8 + i] != 0; i++)
        {
            name.push_back(static_cast<char>(unpacked[entry + 8 + i]));
        }
        if (offset == 0 || name.empty())
        {
            break;
        }

        if (offset < table_end || offset > unpacked.size() || size > unpacked.size() - offset)
        {
            return std::nullopt;
        }
        files.push_back({name, unpacked.subspan(offset, size)});
    }

    return files;
}

} // namespace ntdlib::dse
