// SPDX-License-Identifier: MIT

// The music bank of n-Space's music system for the DS. The games keep their music as streams (STRM) in a sound archive
// (SDAT), and a small music bank lists each song as a run of those streams. The bank's file is `DigitalMusic.smb`,
// beside the sound archive `Sound_All.sdat`. The archive contains no music sequence. player.h gives the order in which
// the game plays a song's streams.
//
// The bank is little-endian 32-bit words. A header of 3 words: the version (2), the count of songs and the count of
// refs. Then 5 words for each song: its name's hash (NameHash), its first ref, its count of refs, its loop ref (an
// index within its refs) and its volume. Then 2 words for each ref: the stream's index in the sound archive, and the
// times it plays. In 007: Blood Stone the loader is at 0x0203BED8.

#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ntdlib::nspace
{

// The version of the bank that the games' loader takes.
constexpr uint32_t kMusicBankVersion = 2;

// Java's string hash of the name in upper case: h = h * 31 + c over the bytes, with each ASCII letter in upper case.
// The bank names its songs by it, and the file pack (driver.h) its files.
uint32_t NameHash(std::string_view name);

// A stream of a song and the times it plays in a row.
struct SongRef
{
    friend bool operator==(const SongRef&, const SongRef&) = default;

    uint32_t stream = 0; // the stream's index in the sound archive
    uint32_t plays = 0;  // 0 plays once, as 1 does
};

struct Song
{
    friend bool operator==(const Song&, const Song&) = default;

    uint32_t hash = 0;
    uint32_t first_ref = 0;
    uint32_t ref_count = 0;
    uint32_t loop_ref = 0; // an index within the song's refs
    uint32_t volume = 0;   // 127 in every song of the games read. The code that starts a song doesn't read it
};

struct MusicBank
{
    // Reads a bank. Throws xsflib::FormatError for another version, a table past the end of `smb`, a song whose refs
    // run past the table of refs, or a ref of more than 1,000 plays.
    static MusicBank Parse(std::span<const uint8_t> smb);

    std::span<const SongRef> RefsOf(const Song& song) const;

    // The song with the hash, or null.
    const Song* Find(uint32_t hash) const;

    uint32_t version = kMusicBankVersion;
    std::vector<Song> songs;
    std::vector<SongRef> refs;
};

} // namespace ntdlib::nspace
