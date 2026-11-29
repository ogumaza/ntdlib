// SPDX-License-Identifier: MIT

#include "ntdlib/nspace/song.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/binary.h"

namespace ntdlib::nspace
{

namespace
{

constexpr std::size_t kHeaderBytes = 12;
constexpr std::size_t kSongBytes = 20;
constexpr std::size_t kRefBytes = 8;

// More plays than this in a row read as a broken bank. The games' refs play up to 7 times.
constexpr uint32_t kMostPlays = 1000;

} // namespace

uint32_t NameHash(std::string_view name)
{
    uint32_t hash = 0;
    for (const char c : name)
    {
        hash = hash * 31 + static_cast<uint8_t>(xsflib::AsciiUpper(c));
    }

    return hash;
}

MusicBank MusicBank::Parse(std::span<const uint8_t> smb)
{
    const xsflib::Reader reader(smb);
    MusicBank bank;
    bank.version = reader.U32(0);
    if (bank.version != kMusicBankVersion)
    {
        throw xsflib::FormatError("music bank version " + std::to_string(bank.version) + ", not 2");
    }

    const uint32_t song_count = reader.U32(4);
    const uint32_t ref_count = reader.U32(8);
    const std::size_t refs_at = kHeaderBytes + std::size_t{song_count} * kSongBytes;
    reader.Sub(kHeaderBytes, std::size_t{song_count} * kSongBytes + std::size_t{ref_count} * kRefBytes);

    bank.songs.reserve(song_count);
    for (uint32_t i = 0; i < song_count; i++)
    {
        const std::size_t at = kHeaderBytes + i * kSongBytes;
        const Song song{reader.U32(at), reader.U32(at + 4), reader.U32(at + 8), reader.U32(at + 12),
                        reader.U32(at + 16)};
        if (song.first_ref > ref_count || song.ref_count > ref_count - song.first_ref)
        {
            throw xsflib::FormatError("song " + std::to_string(i) + " has refs past the table");
        }
        bank.songs.push_back(song);
    }

    bank.refs.reserve(ref_count);
    for (uint32_t i = 0; i < ref_count; i++)
    {
        const std::size_t at = refs_at + i * kRefBytes;
        const SongRef ref{reader.U32(at), reader.U32(at + 4)};
        if (ref.plays > kMostPlays)
        {
            throw xsflib::FormatError("ref " + std::to_string(i) + " plays " + std::to_string(ref.plays) + " times");
        }
        bank.refs.push_back(ref);
    }

    return bank;
}

std::span<const SongRef> MusicBank::RefsOf(const Song& song) const
{
    return std::span(refs).subspan(song.first_ref, song.ref_count);
}

const Song* MusicBank::Find(uint32_t hash) const
{
    const auto song = std::ranges::find(songs, hash, &Song::hash);

    return song == songs.end() ? nullptr : &*song;
}

} // namespace ntdlib::nspace
