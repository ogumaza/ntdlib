// SPDX-License-Identifier: MIT

// Code for the tests of a table of games' routines (ntdlib/ntr/code.h's GameWord, GameRoutine and GameRowOf): an ARM9
// binary that contains the words that a table expects and nothing else, and a check of a table's rows. No game data.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "xsflib/bytes.h"

#include "ntdlib/ntr/code.h"

namespace ntdlib::testing
{

// The ARM9 binary at 0x02000000, `size` bytes of `fill`, with the bits of the mask of each of `words` at its address.
inline ntdlib::ntr::LoadedCode CodeWithWords(std::span<const ntdlib::ntr::GameWord> words, std::size_t size = 0x200000,
                                             uint8_t fill = 0x99)
{
    ntdlib::ntr::LoadedCode code{.address = 0x02000000, .bytes = std::vector<uint8_t>(size, fill)};
    for (const ntdlib::ntr::GameWord& word : words)
    {
        uint8_t* at = &code.bytes[word.address - code.address];
        xsflib::StoreLe32(at, (xsflib::LoadLe32(at) & ~word.mask) | (word.value & word.mask));
    }

    return code;
}

// The ARM9 binary of CodeWithWords with the words of `row`, a row of a table of games. `WordsOf(row)` gives the words.
template <typename Row>
ntdlib::ntr::LoadedCode CodeOf(const Row& row)
{
    return CodeWithWords(WordsOf(row));
}

// Whether `game_of` gives each row of `rows` for its game code and CodeOf(row). A row that an earlier row of the same
// code and words hides isn't found.
template <typename Row>
bool FindsEachRow(std::span<const Row> rows, const Row* (*game_of)(std::string_view, const ntdlib::ntr::LoadedCode&))
{
    const auto found = [&](const Row& row)
    {
        return game_of(row.code, CodeOf(row)) == &row;
    };

    return std::ranges::all_of(rows, found);
}

} // namespace ntdlib::testing
