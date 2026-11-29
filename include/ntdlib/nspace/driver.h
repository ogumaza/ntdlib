// SPDX-License-Identifier: MIT

// The detection of n-Space's music system in a DS cartridge image: its files, the music bank and the sound archive
// (song.h), and the sound definitions of the sound effects beside them. The detection reads file names, never a game
// code. Most games keep the files in the image's file system, as `Sounds/DigitalMusic.smb`, `Sounds/Sound_All.sdat`
// and `Sounds/Sound_All.sd`. Others keep every file in a file pack. game.h gives the addresses of the music system's
// routines in the games read.
//
// A file pack is three files of the file system. `FileNames.bin` is a table of 32-bit offsets of zero-ended names, one
// for each entry, and the first offset gives the size of the table. `FileInfo.bin` starts with "NRF0", a 16-bit version
// (2) and the 16-bit count of directories. Then come 12 bytes for each entry: the directories first, then the files. A
// directory's entry is its name's hash, then 16-bit words: its first subdirectory, its count of subdirectories, its
// first file (counted from the first file's entry) and its count of files. A file's entry is its name's hash, its
// offset in `FileData.bin` and its size, as 32-bit words. The hash is NameHash of the name, and the pack keeps the
// names in lower case. Call of Duty: Modern Warfare 3: Defiance keeps its files so.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ntdlib/nspace/song.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::nspace
{

// A file of a file pack.
struct PackFile
{
    friend bool operator==(const PackFile&, const PackFile&) = default;

    std::string name;
    uint32_t hash = 0;
    uint32_t offset = 0; // in FileData.bin
    uint32_t size = 0;
};

struct FilePack
{
    // Reads the pack's tables and checks each file's bytes against `data`. Throws xsflib::FormatError for another magic
    // word or version, tables past the end of their files, or a file past the end of `data`.
    static FilePack Parse(std::span<const uint8_t> info, std::span<const uint8_t> names, std::span<const uint8_t> data);

    // The file whose hash is NameHash of the name, or null. The game finds a file so, and the case of the name doesn't
    // count.
    const PackFile* Find(std::string_view name) const;

    std::span<const uint8_t> FileData(const PackFile& file) const;

    std::vector<PackFile> files;
    std::span<const uint8_t> data;
};

struct DriverInfo
{
    std::span<const uint8_t> bank_file;     // DigitalMusic.smb
    std::span<const uint8_t> sound_archive; // Sound_All.sdat
    std::span<const uint8_t> definitions;   // Sound_All.sd: the sound effects' definitions. Empty when missing
    MusicBank bank;                         // the songs, by a stable index: their place in the bank
};

// The music system in `rom`: its files in the file system or in the file pack, and the bank. Empty when the image has
// no music bank or no sound archive. Throws xsflib::FormatError for a file pack or a bank that doesn't read.
std::optional<DriverInfo> FindDriver(const ntr::Rom& rom);

// A song's name: its hash in hex, such as "0x681B407A". The bank keeps no other name.
std::string SongName(const Song& song);

// The names in `bytes` of the bank's songs in upper case, by the songs' index, or an empty name. The bank keeps
// NameHash of each name. A name is a word of 3 to 48 ASCII letters, digits and underscores, with at least one letter,
// whose NameHash is a song's. A word inside a longer one doesn't count. Each song takes the first word that matches.
// A match shows only the name that the bank hashes, in upper case. The word that matched is often screen text, a label
// or a file name, and its case says nothing about the song.
//
// A word of 7 or more characters wraps the 32-bit hash, and matches a song's hash by chance about once in 2^32. In a
// shorter word the hash doesn't wrap. Any word with the name's letters then matches, in any case. So does a word that
// has the next character and a digit in place of a character and one of O to X: "LO" and "M0" both give 2435. Such a
// chance word gives a wrong short name.
std::vector<std::string> FindSongNames(std::span<const uint8_t> bytes, const MusicBank& bank);

// The names in `rom` of the bank's songs, in the same way: from the ARM9 binary and its overlays, decompressed
// (ntr::Arm9CodeAndOverlays), then from the whole image. A game's code and level files contain some of the names.
// Compressed files hide the others. Throws xsflib::FormatError when the ARM9 binary doesn't decompress (ntr::Arm9Code).
std::vector<std::string> FindSongNames(const ntr::Rom& rom, const MusicBank& bank);

} // namespace ntdlib::nspace
