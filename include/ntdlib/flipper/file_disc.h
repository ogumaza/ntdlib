// SPDX-License-Identifier: MIT

// Files laid out behind a file system table generated from their paths. A disc or a Wii game partition made of files
// (FileDisc) has a 0x440-byte header (sys/boot.bin), the table and the files' data. Game mode builds one from a rip's
// FILE chunks. The game then finds the files it requires, such as its sound archive, by their paths. A U8 archive made
// of files (FileArchive) has a 0x20-byte header, the table and the files' data. Game mode builds one for a title for
// the Wii's NAND, whose contents the title reads as U8 archives. YAGCD and WiiBrew's "Wii disc" and "U8 archive" pages
// document the layouts.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ntdlib/flipper/disc.h"

namespace ntdlib::flipper
{

// The files of a disc or an archive: each file's path and data. Paths use '/' between names and have no leading '/'
// ("Sound/sound.brsar").
using PathFiles = std::vector<std::pair<std::string, std::span<const uint8_t>>>;

// A header, a file system table and the files' data, with zeros between them (the base of FileDisc and FileArchive).
// The table's entries follow a walk of the paths' tree: each directory's entry, its files' entries, then its
// subdirectories. Each entry is 12 bytes: the kind and the name's offset, then a file's data offset and size, or a
// directory's parent and the index after its last entry. The names follow the entries.
class FileLayout
{
public:
    // The data's end: the end of the last file's last 32-byte block, or the table's end without files.
    uint64_t Size() const;

    // Reads `size` bytes at byte `offset`: the header, the table and the files. Zeros fill the space between the files
    // and the rest of the last file's last 32-byte block. Returns false for a read past Size().
    bool Read(uint64_t offset, void* out, std::size_t size) const;

    // The byte at which the file at `path` starts, as the files were given, or nothing if no file has that path.
    std::optional<uint64_t> FileOffset(std::string_view path) const;

protected:
    // Lays out `files` in their order: the table at `table_offset`, the first file at the next multiple of
    // `first_alignment` after the table, and each other file at the next multiple of 32 bytes after the file before it.
    // A DTK stream file (*.adp) starts at the next multiple of `stream_alignment` instead. The table gives a file's
    // offset in units of `offset_unit` bytes. The data must outlive the layout.
    FileLayout(std::vector<uint8_t> header, uint64_t table_offset, uint64_t first_alignment, uint64_t stream_alignment,
               uint32_t offset_unit, const PathFiles& files);

    // Where the table starts, and its size in bytes.
    uint64_t TableOffset() const;
    uint64_t TableSize() const;

    std::vector<uint8_t> header_;

private:
    struct Placed
    {
        uint64_t offset;
        std::span<const uint8_t> data;
        std::string path;
    };

    uint64_t table_offset_;
    std::vector<uint8_t> table_;
    std::vector<Placed> files_; // in order of their offsets
};

class FileDisc final : public Disc, private FileLayout
{
public:
    // `header` is the disc's or the partition's header. The table's offset and size in it are filled in. The table
    // follows the place of the apploader (0x2440), and the first file starts at the next 32 KiB boundary after it. So
    // does each DTK stream file (*.adp): the SDK requires a stream to start on a 32 KiB boundary. The
    // data must outlive the disc. The table and the header give offsets and sizes in units of `offset_unit` bytes: 4 on
    // the Wii and 1 on the GameCube.
    FileDisc(std::vector<uint8_t> header, const PathFiles& files, uint32_t offset_unit);

    // Reads the header, the table and the files. Each file starts on a 32-byte boundary. The disc interface transfers
    // whole 32-byte blocks. A read of a file's last block therefore takes up to 31 bytes past the file's end. The data
    // ends with the last file's last block. A disc without files ends with the table. A read past the end returns
    // false.
    bool Read(uint64_t offset, void* out, std::size_t size) override;

    using FileLayout::FileOffset;
};

class FileArchive final : public FileLayout
{
public:
    // The archive's header: the magic 0x55AA382D, the table's offset (0x20), the table's size and the offset of the
    // first file's data. The table follows the header, and gives each file's offset in bytes. The first file starts at
    // the next 32-byte boundary after the table, as do the others after the file before. The data must outlive the
    // archive.
    explicit FileArchive(const PathFiles& files);

    using FileLayout::Read;
    using FileLayout::Size;
};

} // namespace ntdlib::flipper
