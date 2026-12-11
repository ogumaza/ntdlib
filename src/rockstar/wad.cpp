// SPDX-License-Identifier: MIT

#include "ntdlib/rockstar/wad.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/text.h"

#include "ntdlib/ntr/rom_writer.h"
#include "ntdlib/rounding.h"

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

// The ROM.WAD bytes of the record at `order[i]` of `records`, sorted by offset: from its offset to the next record's
// offset, or to the end of `wad`.
uint32_t SpaceOf(const std::vector<WadRecord>& records, const std::vector<std::size_t>& order, std::size_t i,
                 std::size_t wad_size)
{
    const uint32_t end = i + 1 < order.size() ? records[order[i + 1]].offset : static_cast<uint32_t>(wad_size);

    return end - records[order[i]].offset;
}

// The place in the image of `file`, a file of ROM.WAD (`data`). Throws xsflib::FormatError, naming the file `name`,
// when the file passes ROM.WAD's end.
WadPlace PlaceIn(const ntr::RomFile& data, const WadFile& file, std::string_view name)
{
    if (file.offset > data.end - data.start || file.size > data.end - data.start - file.offset)
    {
        throw xsflib::FormatError("ROM.WAD: " + std::string(name) + " passes the file's end");
    }

    return WadPlace{.image_offset = data.start + file.offset, .size = file.size};
}

// The bytes of `place` in `rom`'s image. Throws xsflib::FormatError, naming the file `name`, when they pass the image's
// end, as a file of a partial image can (ntr::Rom::ParsePartial).
std::span<const uint8_t> BytesOf(const ntr::Rom& rom, const WadPlace& place, std::string_view name)
{
    const std::span<const uint8_t> image = rom.Image();
    if (place.image_offset > image.size() || place.size > image.size() - place.image_offset)
    {
        throw xsflib::FormatError("ROM.WAD: " + std::string(name) + " passes the end of the image");
    }

    return image.subspan(place.image_offset, place.size);
}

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
    const std::optional<std::size_t> place = RecordOf(name);
    if (!place)
    {
        return std::nullopt;
    }

    const WadRecord& record = records_[*place];

    return WadFile{.offset = record.offset, .size = sizes_[record.size_index]};
}

std::optional<std::size_t> WadIndex::RecordOf(std::string_view name) const
{
    const uint32_t hash = NameHash(name);
    const auto record = std::ranges::lower_bound(records_, hash, {}, &WadRecord::hash);
    if (record == records_.end() || record->hash != hash)
    {
        return std::nullopt;
    }

    return static_cast<std::size_t>(record - records_.begin());
}

const std::vector<WadRecord>& WadIndex::Records() const
{
    return records_;
}

const std::vector<uint32_t>& WadIndex::Sizes() const
{
    return sizes_;
}

// ntdlib/testing/rockstar_toc.h writes the same layout a second time, by hand, on purpose: the tests of the readers
// then read files that this writer didn't make.
std::vector<uint8_t> IndexBytes(std::span<const WadRecord> records, std::span<const uint32_t> sizes)
{
    std::vector<uint8_t> toc;
    xsflib::AppendLe32(toc, static_cast<uint32_t>(records.size() * kRecordBytes));
    for (const WadRecord& record : records)
    {
        if (record.hash > kHashMask || record.offset % kOffsetUnit != 0 || record.size_index >= sizes.size())
        {
            throw std::invalid_argument("ROM.TOC: a record of hash " + std::to_string(record.hash) + ", offset " +
                                        std::to_string(record.offset) + " and size " +
                                        std::to_string(record.size_index) + " doesn't fit the index");
        }

        const uint32_t units = record.offset / kOffsetUnit;
        for (const uint32_t byte : {record.hash, record.hash >> 8, record.hash >> 16, units, units >> 8, units >> 16})
        {
            toc.push_back(static_cast<uint8_t>(byte));
        }
        xsflib::AppendLe16(toc, record.size_index);
    }

    xsflib::AppendLe32(toc, static_cast<uint32_t>(sizes.size()));
    for (const uint32_t size : sizes)
    {
        xsflib::AppendLe32(toc, size);
    }

    return toc;
}

ntr::RomWrite WithWadFiles(std::span<const uint8_t> image,
                           const std::map<std::string, std::vector<uint8_t>, std::less<>>& files,
                           const std::optional<ntr::DsiKeys>& keys)
{
    const ntr::Rom rom = ntr::Rom::Parse(image);
    const ntr::RomFile* index_file = rom.Find(kIndexName);
    const ntr::RomFile* data_file = rom.Find(kDataName);
    if (index_file == nullptr || data_file == nullptr)
    {
        throw xsflib::FormatError("the image has no ROM.TOC and ROM.WAD");
    }

    const WadIndex index = WadIndex::Parse(rom.FileData(index_file->id));
    const std::span<const uint8_t> wad = rom.FileData(data_file->id);
    std::vector<WadRecord> records = index.Records();
    std::vector<uint32_t> sizes = index.Sizes();

    // The new bytes of each record, by its place in the index.
    std::map<std::size_t, const std::vector<uint8_t>*> changed;
    for (const auto& [name, bytes] : files)
    {
        const std::optional<std::size_t> place = index.RecordOf(name);
        if (!place)
        {
            throw std::invalid_argument("ROM.TOC has no file " + name);
        }

        const WadRecord& record = records[*place];
        const auto shares = [&](const WadRecord& other)
        {
            return &other != &record && (other.offset == record.offset || (other.size_index == record.size_index &&
                                                                           bytes.size() != sizes[record.size_index]));
        };
        if (std::ranges::any_of(records, shares))
        {
            throw std::invalid_argument(name + " shares its bytes or its size entry with another file of ROM.TOC");
        }

        changed[*place] = &bytes;
    }

    // ROM.WAD again, file by file in the order of their offsets. The bytes before the first file stay.
    std::vector<std::size_t> order(records.size());
    for (std::size_t i = 0; i < order.size(); i++)
    {
        order[i] = i;
    }
    std::ranges::stable_sort(order, {}, [&](std::size_t i) { return records[i].offset; });
    if (!order.empty() && records[order.back()].offset > wad.size())
    {
        throw xsflib::FormatError("ROM.WAD: a file at " + std::to_string(records[order.back()].offset) +
                                  " passes the file's end");
    }

    std::vector<uint8_t> new_wad;
    new_wad.reserve(wad.size());
    if (!order.empty())
    {
        new_wad.assign(wad.begin(), wad.begin() + std::min<std::size_t>(records[order[0]].offset, wad.size()));
    }
    uint32_t shift = 0;
    for (std::size_t i = 0; i < order.size(); i++)
    {
        WadRecord& record = records[order[i]];
        const uint32_t space = SpaceOf(index.Records(), order, i, wad.size());
        const uint32_t old_offset = record.offset;
        record.offset += shift;
        const auto found = changed.find(order[i]);
        if (found == changed.end())
        {
            new_wad.insert(new_wad.end(), wad.begin() + old_offset, wad.begin() + old_offset + space);
            continue;
        }

        const std::vector<uint8_t>& bytes = *found->second;
        const uint32_t size = static_cast<uint32_t>(bytes.size());
        const uint32_t grown = size > space ? AlignUp(size - space, kWadSectorBytes) : 0;
        new_wad.insert(new_wad.end(), bytes.begin(), bytes.end());
        new_wad.resize(new_wad.size() + (space + grown - size), 0);
        sizes[record.size_index] = size;
        shift += grown;
    }

    const std::map<uint32_t, std::vector<uint8_t>> rom_files = {{index_file->id, IndexBytes(records, sizes)},
                                                                {data_file->id, std::move(new_wad)}};

    return ntr::WithFiles(image, rom_files, keys);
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

    return PlaceIn(*data, *file, name);
}

std::optional<std::span<const uint8_t>> WadFileBytes(const ntr::Rom& rom, std::string_view name)
{
    const std::optional<WadPlace> place = FindWadFile(rom, name);
    if (!place)
    {
        return std::nullopt;
    }

    return BytesOf(rom, *place, name);
}

std::map<uint32_t, std::span<const uint8_t>> WadFilesByHash(const ntr::Rom& rom)
{
    const ntr::RomFile* index_file = rom.Find(kIndexName);
    const ntr::RomFile* data = rom.Find(kDataName);
    if (index_file == nullptr || data == nullptr)
    {
        return {};
    }

    const WadIndex index = WadIndex::Parse(rom.FileData(index_file->id));
    std::map<uint32_t, std::span<const uint8_t>> files;
    for (const WadRecord& record : index.Records())
    {
        const WadFile file = {.offset = record.offset, .size = index.Sizes()[record.size_index]};
        const std::string name = "the file of hash " + xsflib::Hex(record.hash, 6, true);
        files[record.hash] = BytesOf(rom, PlaceIn(*data, file, name), name);
    }

    return files;
}

} // namespace ntdlib::rockstar
