// SPDX-License-Identifier: MIT

// A file container in the root of a cartridge's file system: `ROM.TOC`, the index, and `ROM.WAD`, the files' bytes. The
// facts come from the ARM9 code of Grand Theft Auto: Chinatown Wars (USA): the index's set-up 0x02002C98 and the search
// of a name 0x02002D38.
//
// The index starts with a 32-bit count of the bytes of its records. A record has 8 bytes: the low 24 bits of the name's
// hash (NameHash), then the file's offset in ROM.WAD in units of 256 bytes, in 24 bits, then a 16-bit index into the
// table of sizes. The records are sorted by hash, and the game finds a name by a binary search. The table of sizes
// follows the records: a 32-bit count, then a 32-bit size for each entry. Several records can share a size.
//
// The game's file names don't keep their case: the hash reads each letter in upper case.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "ntdlib/ntr/rom.h"

namespace ntdlib::rockstar
{

// The bits of a record's hash.
inline constexpr uint32_t kHashMask = 0xFFFFFF;

// The hash of a file's name: Bob Jenkins's one-at-a-time hash of the name's bytes, each letter a to z in upper case and
// each byte from 0x80 up sign-extended, cut to its low 24 bits.
uint32_t NameHash(std::string_view name);

// A file of the container: its offset in ROM.WAD and its size.
struct WadFile
{
    friend bool operator==(const WadFile&, const WadFile&) = default;

    uint32_t offset = 0;
    uint32_t size = 0;
};

// A record of the index, as stored.
struct WadRecord
{
    uint32_t hash = 0;
    uint32_t offset = 0; // in bytes
    uint16_t size_index = 0;
};

class WadIndex
{
public:
    // Reads `toc`, the bytes of ROM.TOC. Throws xsflib::FormatError when the records or the table of sizes pass the
    // file's end, the records' bytes aren't a multiple of 8, a record names no size, or the records aren't sorted by
    // hash.
    static WadIndex Parse(std::span<const uint8_t> toc);

    // The file named `name`, found by its hash as the game finds it, or nothing.
    std::optional<WadFile> Find(std::string_view name) const;

    const std::vector<WadRecord>& Records() const;
    const std::vector<uint32_t>& Sizes() const;

private:
    std::vector<WadRecord> records_;
    std::vector<uint32_t> sizes_;
};

// A file of the container in a cartridge image: where its bytes start in the image, and its size.
struct WadPlace
{
    friend bool operator==(const WadPlace&, const WadPlace&) = default;

    uint32_t image_offset = 0;
    uint32_t size = 0;
};

// Whether `rom` has ROM.TOC and ROM.WAD in the root of its file system.
bool HasWad(const ntr::Rom& rom);

// The place in `rom`'s image of the container's file `name`, or nothing when the image has no container or the index
// has no such file. Throws xsflib::FormatError when the index doesn't read (WadIndex::Parse) or the file passes the end
// of ROM.WAD.
std::optional<WadPlace> FindWadFile(const ntr::Rom& rom, std::string_view name);

} // namespace ntdlib::rockstar
