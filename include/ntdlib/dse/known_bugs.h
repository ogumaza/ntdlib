// SPDX-License-Identifier: MIT

// The known bugs of DSE's driver (xsflib/known_bugs.h). Every build of the driver shares them, the build for the Wii
// included.

#pragma once

#include <span>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/ntr/code.h"

namespace ntdlib::dse
{

// A key group at its limit frees the voice of the group with the lowest rank below the note's priority (0x02074618).
// Where no voice of the group ranks below it, as for the voices that notes of the same tick started, the routine frees
// the last voice of the group's range: the candidate starts there (0x02074688), and no test checks it. That voice may
// play a note of another channel or sequence, of any priority, and the note goes. The routine's general pick of a voice
// takes only a voice that ranks below the note, and returns none where no voice does (0x0207470C to 0x02074750). The
// fix plays the general pick where the key group finds no voice to free. The note's group may then hold more voices
// than its limit, as it does in the game. A program whose splits overlap in a key group of one voice reaches the fault
// with each note on the shared keys, as programs 69, 72, 73 and 76 of Pokémon Mystery Dungeon: Explorers of Sky do.
inline constexpr xsflib::KnownBug kKeyGroupOverflow{
    .id = "dse-key-group-overflow-cuts-last-voice",
    .console = "DS and Wii",
    .driver = "DSE",
    .description =
        "A note whose key group is full of notes of the same tick takes the last voice of the group's "
        "range, and cuts the note there whatever its priority. The fix plays it on a free voice, or on one "
        "that ranks below it.",
};

// A change of a game's code that plays the fix of `bug`: each word of `original` becomes the word of `fixed` at the
// same index, at the same address.
struct CodeFix
{
    const xsflib::KnownBug* bug = nullptr;
    std::span<const ntr::GameWord> original;
    std::span<const ntr::GameWord> fixed;
};

// The fixes of the known bugs that `arm9`, a game's ARM9 binary decompressed (ntr::Arm9Code), takes: each fix whose
// original words `arm9` contains (ntr::MissingWord), in the order of the bugs. The fix of kKeyGroupOverflow covers the
// North American releases of Pokémon Mystery Dungeon: Explorers of Sky, of Time and of Darkness. Five words start the
// group's candidate at none, and send it to the general pick where it stays none, or to the general pick's free and
// return of a voice where the group's loop found one (0x02074688 and 0x020746F0 to 0x020746FC in Explorers of Sky).
std::vector<CodeFix> CodeFixesOf(const ntr::LoadedCode& arm9);

} // namespace ntdlib::dse
