// SPDX-License-Identifier: MIT

#include "ntdlib/rockstar/wad.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/binary.h"
#include "xsflib/bytes.h"

namespace ntdlib::rockstar
{

namespace
{

constexpr std::string_view kIndexName = "ROM.TOC";
constexpr std::string_view kDataName = "ROM.WAD";

// A record: the hash in bytes 0 to 2, the offset in units of 256 bytes in bytes 3 to 5, and the size's index in bytes
// 6 and 7.
constexpr std::size_t kRecordBytes = 8;
constexpr std::size_t kOffsetField = 3;
constexpr std::size_t kSizeIndexField = 6;
constexpr uint32_t kOffsetUnit = 256;

} // namespace

uint32_t NameHash(std::string_view name)
{
    uint32_t hash = 0;
    for (const char c : name)
    {
        // The game raises a to z, then reads each byte as a signed char.
        const int32_t value = static_cast<int8_t>(xsflib::AsciiUpper(c));
        hash += static_cast<uint32_t>(value);
        hash += hash << 10;
        hash ^= hash >> 6;
    }
    hash += hash << 3;
    hash ^= hash >> 11;
    hash += hash << 15;

    return hash & kHashMask;
}

WadIndex WadIndex::Parse(std::span<const uint8_t> toc)
{
    const xsflib::Reader reader(toc);
    const uint32_t record_bytes = reader.U32(0);
    if (record_bytes % kRecordBytes != 0 || record_bytes > toc.size() - 4)
    {
        throw xsflib::FormatError("ROM.TOC: " + std::to_string(record_bytes) +
                                  " bytes of records, not a multiple of 8 within the file");
    }

    const std::size_t sizes_at = 4 + std::size_t{record_bytes};
    const uint32_t size_count = reader.U32(sizes_at);
    if (size_count > (toc.size() - sizes_at - 4) / 4)
    {
        throw xsflib::FormatError("ROM.TOC: the table of sizes passes the file's end");
    }

    WadIndex index;
    for (uint32_t i = 0; i < size_count; i++)
    {
        index.sizes_.push_back(reader.U32(sizes_at + 4 + 4 * std::size_t{i}));
    }

    for (std::size_t at = 4; at < sizes_at; at += kRecordBytes)
    {
        const std::span<const uint8_t> record = toc.subspan(at, kRecordBytes);
        WadRecord& entry = index.records_.emplace_back();
        entry.hash = xsflib::LoadLe32(record.data()) & kHashMask;
        entry.offset = (xsflib::LoadLe32(&record[kOffsetField]) & kHashMask) * kOffsetUnit;
        entry.size_index = xsflib::LoadLe16(&record[kSizeIndexField]);
        if (entry.size_index >= size_count)
        {
            throw xsflib::FormatError("ROM.TOC: a record names size " + std::to_string(entry.size_index) + " of " +
                                      std::to_string(size_count));
        }
    }

    if (!std::ranges::is_sorted(index.records_, {}, &WadRecord::hash))
    {
        throw xsflib::FormatError("ROM.TOC: the records aren't sorted by hash");
    }

    return index;
}

std::optional<WadFile> WadIndex::Find(std::string_view name) const
{
    const uint32_t hash = NameHash(name);
    const auto record = std::ranges::lower_bound(records_, hash, {}, &WadRecord::hash);
    if (record == records_.end() || record->hash != hash)
    {
        return std::nullopt;
    }

    return WadFile{.offset = record->offset, .size = sizes_[record->size_index]};
}

const std::vector<WadRecord>& WadIndex::Records() const
{
    return records_;
}

const std::vector<uint32_t>& WadIndex::Sizes() const
{
    return sizes_;
}

bool HasWad(const ntr::Rom& rom)
{
    return rom.Find(kIndexName) != nullptr && rom.Find(kDataName) != nullptr;
}

std::optional<WadPlace> FindWadFile(const ntr::Rom& rom, std::string_view name)
{
    const ntr::RomFile* index = rom.Find(kIndexName);
    const ntr::RomFile* data = rom.Find(kDataName);
    if (index == nullptr || data == nullptr)
    {
        return std::nullopt;
    }

    const std::optional<WadFile> file = WadIndex::Parse(rom.FileData(index->id)).Find(name);
    if (!file)
    {
        return std::nullopt;
    }

    if (file->offset > data->end - data->start || file->size > data->end - data->start - file->offset)
    {
        throw xsflib::FormatError("ROM.WAD: " + std::string(name) + " passes the file's end");
    }

    return WadPlace{.image_offset = data->start + file->offset, .size = file->size};
}

} // namespace ntdlib::rockstar
