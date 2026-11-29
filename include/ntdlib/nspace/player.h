// SPDX-License-Identifier: MIT

// The player of n-Space's music system for the DS: the order in which the game plays a song's streams (song.h), and the
// song's samples.
//
// The game starts a song with the stream of its first ref, through the SDK's stream player, with a callback that runs
// when a stream's data ends. The callback adds 1 to the current ref's play count. Once the count reaches the ref's
// plays, the next ref plays and the count starts again at 0. A ref whose plays are 0 therefore plays once. Past the
// song's last ref, its loop ref plays. The callback gives the stream player the next stream from its first sample, and
// the player goes on without a gap. A song never ends by itself. In 007: Blood Stone the callback is at 0x0203BE4C, and
// the function that starts a song by its hash at 0x0203C32C.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "ntdlib/nspace/song.h"
#include "ntdlib/sdat/formats.h"

namespace ntdlib::nspace
{

// The streams of a song in the order the game plays them, each play once, up to the end of the song's first pass.
// After the last, the streams from `loop` on play again, without end.
struct Playlist
{
    friend bool operator==(const Playlist&, const Playlist&) = default;

    std::vector<uint32_t> streams;
    std::size_t loop = 0; // an index in `streams`
};

// The playlist of `song`. With `from_loop`, the song starts at its loop ref, as the game's start allows. Throws
// xsflib::FormatError for a song without refs or with a loop ref past them.
Playlist PlaylistOf(const MusicBank& bank, const Song& song, bool from_loop = false);

// The samples of a song's first pass and the loop.
struct SongLength
{
    friend bool operator==(const SongLength&, const SongLength&) = default;

    uint16_t sample_rate = 0;
    uint64_t intro = 0; // the samples before the loop
    uint64_t loop = 0;  // the samples of a pass of the loop
};

// The length of a playlist, from the streams' headers in `archive`. Throws xsflib::FormatError for a stream that the
// archive lacks, a stream of more than 2 channels, streams of different rates, and a playlist without streams or with a
// loop past them.
SongLength LengthOf(const sdat::Archive& archive, const Playlist& playlist);

// A song's samples: its first pass, with the loop's start.
struct SongAudio
{
    uint16_t sample_rate = 0;
    std::vector<std::vector<int16_t>> channels; // one or two, of the same length
    uint64_t loop_start = 0;                    // the first sample of the loop
    bool silent_loop = false;                   // every sample of the loop is 0: the song ends for the listener
};

// Decodes the streams of a playlist from `archive` and joins them. The song takes the most channels of its streams. A
// mono stream in a song with stereo streams plays on both channels at half its level: the stream player plays a mono
// stream at the centre, and the DS's mixer gives each side half of a channel at the centre. Throws
// xsflib::FormatError for a stream that the archive lacks, a stream of more than 2 channels, streams of different
// rates, and a playlist without streams or with a loop past them. The samples are at full level. The games play the
// music at a volume byte: 110 in 007: Blood Stone.
SongAudio RenderSong(const sdat::Archive& archive, const Playlist& playlist);

} // namespace ntdlib::nspace
