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
//
// In Grand Theft Auto: Chinatown Wars (USA), each file of ROM.WAD starts on a multiple of 512 bytes, right after the
// sectors of the file before. No two records share bytes. The game opens every file by its name through the index
// (0x02002D38).

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/rom_writer.h"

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

    // The place in Records() of the record of the file named `name`, found as Find finds it, or nothing.
    std::optional<std::size_t> RecordOf(std::string_view name) const;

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

// The bytes of an index of `records`, in their order, and `sizes`: WadIndex::Parse reads them back. Throws
// std::invalid_argument for an offset that isn't a multiple of 256, a hash past 24 bits, or a size index past `sizes`.
std::vector<uint8_t> IndexBytes(std::span<const WadRecord> records, std::span<const uint32_t> sizes);

// The step of ROM.WAD's offsets that WithWadFiles keeps when it moves files.
inline constexpr uint32_t kWadSectorBytes = 512;

// Writes the cartridge image `image` again with new bytes for files of its container, by name. A file keeps its
// offset. When its new bytes fit in its space, from its offset to the next file's (or to ROM.WAD's end), zeros fill the
// rest of the space and no other file moves. A file that outgrows its space moves every later file of ROM.WAD by a
// multiple of kWadSectorBytes, and their records move with them. The index's records keep their order, and a file's
// size entry takes its new size. ntr::WithFiles then writes ROM.TOC and ROM.WAD, moves the files after them in the
// image and grows the chip's capacity when the data no longer fits. `keys` go to ntr::WithFiles. Throws
// std::invalid_argument for a name that the index doesn't have, for a file whose bytes another record shares, and for
// a file of a new size whose size entry another record shares. Throws xsflib::FormatError for an image without a
// container, or whose index doesn't read.
ntr::RomWrite WithWadFiles(std::span<const uint8_t> image,
                           const std::map<std::string, std::vector<uint8_t>, std::less<>>& files,
                           const std::optional<ntr::DsiKeys>& keys = std::nullopt);

// Whether `rom` has ROM.TOC and ROM.WAD in the root of its file system.
bool HasWad(const ntr::Rom& rom);

// The place in `rom`'s image of the container's file `name`, or nothing when the image has no container or the index
// has no such file. Throws xsflib::FormatError when the index doesn't read (WadIndex::Parse) or the file passes the end
// of ROM.WAD.
std::optional<WadPlace> FindWadFile(const ntr::Rom& rom, std::string_view name);

// The bytes in `rom`'s image of the container's file `name` (FindWadFile), or nothing where FindWadFile finds nothing.
// Throws as FindWadFile does, and xsflib::FormatError when the file passes the end of a partial image.
std::optional<std::span<const uint8_t>> WadFileBytes(const ntr::Rom& rom, std::string_view name);

// The bytes in `rom`'s image of every file of the container, by the hash of its record. Empty when the image has no
// container. Throws xsflib::FormatError when the index doesn't read (WadIndex::Parse), or when a file passes the end of
// ROM.WAD or of a partial image.
std::map<uint32_t, std::span<const uint8_t>> WadFilesByHash(const ntr::Rom& rom);

} // namespace ntdlib::rockstar
