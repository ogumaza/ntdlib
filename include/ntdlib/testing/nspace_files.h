// SPDX-License-Identifier: MIT

// Inputs for the tests of n-Space's music system (ntdlib/nspace) and of the programs that use it: a music bank in the
// layout that song.h gives, a stream record of a sound archive's INFO block, and code that contains the words of a
// game's row (game.h). No game data.

#pragma once

#include <cstdint>
#include <vector>

#include "xsflib/bytes.h"

#include "ntdlib/nspace/game.h"
#include "ntdlib/nspace/song.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/testing/game_words.h"
#include "ntdlib/testing/sdat_files.h"

namespace ntdlib::testing::nspace_files
{

using Bytes = std::vector<uint8_t>;

// A bank of `songs` and `refs`, in the layout that song.h gives.
inline Bytes Bank(const std::vector<ntdlib::nspace::Song>& songs, const std::vector<ntdlib::nspace::SongRef>& refs,
                  uint32_t version = 2)
{
    Bytes bank;
    xsflib::AppendLe32(bank, version);
    xsflib::AppendLe32(bank, static_cast<uint32_t>(songs.size()));
    xsflib::AppendLe32(bank, static_cast<uint32_t>(refs.size()));
    for (const ntdlib::nspace::Song& song : songs)
    {
        for (const uint32_t word : {song.hash, song.first_ref, song.ref_count, song.loop_ref, song.volume})
        {
            xsflib::AppendLe32(bank, word);
        }
    }
    for (const ntdlib::nspace::SongRef& ref : refs)
    {
        xsflib::AppendLe32(bank, ref.stream);
        xsflib::AppendLe32(bank, ref.plays);
    }

    return bank;
}

using sdat_files::StreamItem;

using ntdlib::testing::CodeOf;

} // namespace ntdlib::testing::nspace_files
