// SPDX-License-Identifier: MIT

// Inputs for the tests of n-Space's music system (ntdlib/nspace) and of the programs that use it: a music bank in the
// layout that song.h gives, a stream record of a sound archive's INFO block, and code that contains the words of a
// game's row (game.h). No game data.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "xsflib/bytes.h"

#include "ntdlib/nspace/game.h"
#include "ntdlib/nspace/song.h"
#include "ntdlib/ntr/code.h"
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

// A stream record of the INFO block: its file, its volume, its priority, its player and its flags.
inline sdat_files::Item StreamItem(uint32_t file_id)
{
    sdat_files::Item item{{}, "STRM_" + std::to_string(file_id)};
    xsflib::AppendLe32(item.record, file_id);
    item.record.insert(item.record.end(), {127, 127, 0, 0, 0, 0, 0, 0});

    return item;
}

// Code at the ARM9 binary's address that holds the words of `game`'s row, between bytes of 0x99.
inline ntdlib::ntr::LoadedCode CodeOf(const ntdlib::nspace::Game& game)
{
    ntdlib::ntr::LoadedCode code{.address = 0x02000000, .bytes = Bytes(0x200000, 0x99)};
    const auto put = [&](uint32_t address, uint32_t word)
    {
        xsflib::StoreLe32(&code.bytes[address - code.address], word);
    };
    for (const ntdlib::nspace::Routine* routine : {&game.play_song, &game.command_runner, &game.callback})
    {
        put(routine->address & ~1u, routine->words[0]);
        put((routine->address & ~1u) + 4, routine->words[1]);
    }
    put(game.state_literal, game.state);

    return code;
}

} // namespace ntdlib::testing::nspace_files
