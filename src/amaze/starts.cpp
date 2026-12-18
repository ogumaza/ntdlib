// SPDX-License-Identifier: MIT

#include "ntdlib/amaze/starts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/amaze/game.h"
#include "ntdlib/amaze/sound_data.h"
#include "ntdlib/ntr/code.h"

namespace ntdlib::amaze
{

namespace
{

// The rule of the states.
//
// - A scene is a row of the level table, or a direct call of play. A row counts once for each number in it, however
//   many of its slots name the number. A direct call counts once. A scene counts at the level of its first start of
//   the number.
// - When a level loads, the game sets the manager's row (0x0208E770, 0x020B255C) and calls the manager's start
//   (0x020B21B8). That start plays the number of slot 0 (state 0) with play, at the full level at which play starts a
//   song, and with no fade. A row's slot 0 therefore counts at full level.
// - A change of the manager's state (0x020B1FCC, then 0x020B2210) fades the music out, starts the number of the new
//   state's slot (0x020B2438), and fades it in to the music option's level (0x020B2080, 0x020B20CC). With the options'
//   defaults, that level is the defaults' byte kMusicOptionByte, 95 of 128. The other slots therefore count at that
//   level. The manager doesn't restart the number that plays: a row whose slots name the same number plays it on at the
//   level of its start. A run of the manager's code from a hand-set state shows each of these.
// - A fade at the start is the scene's action, not a state: the state is the level after it.
// - The first state is the level of most scenes. A tie goes to full level, the level of a start without a fade: a
//   level's load and every direct call start a song at it.
// - Another level gets a state when at least two scenes and at least a quarter of the number's scenes use it, and it
//   differs from the first state by 1 dB or more.
// - The manager keeps a counter of starts for each of its states, and passes it to play as the section (0, 1, 2, then
//   0 again). play starts the song after the section's 0xFE marker in the orders (0x020B27A8), or at order 0 for a
//   section past the song's markers. The counters start at 0 once, at the boot (the constructor 0x020B1F90, from the
//   table at 0x020E43F8), and go on from level to level. A level's load uses and advances the counter of state 0, so
//   the slot 0 of a row starts from section 0, 1 or 2 in turn, at full level. A change of state starts its slot from
//   the next section of that state's counter, at the manager's level. The manager doesn't restart the number that
//   plays, and doesn't advance the counter then (0x020B2468).
// - A scene's first start sets its state, from whichever section the counter gives. A restart later in the scene, such
//   as the return to state 0 at the manager's level, is a change in the scene, from any section. It is no state.
// - A number that a row starts therefore gets a state for each section from 1 up to 2 that the song's markers reach.
//   The section plays at each state level of the number at which a row first starts it: full level for slot 0, the
//   manager's level for a row that names the number only in another slot. Where no state level is one of those, the
//   sections play at the level of most of the number's rows, full level in a tie. A run of the game's code that loads
//   levels one after another from silence shows the section starts at full level.
// - A number that no scene starts, such as one that the game starts through a table of routines (0x02054694), gets one
//   state at full level.
// - The level table's rows contain numbers for the manager's states 0, 3, 4 and 5. Its states 1, 2 and 6 take numbers
//   that the game's code sets at run time (manager bytes 0x3A, 0x3B and 0x40). Those starts aren't counted.
// - Only the rows and slots that a level can reach count. A level's load sets the manager's row from the level's
//   descriptor (0x0208E770, the only call of the only writer of the row, 0x020B255C), and the descriptors name rows 0
//   to kReachedRows - 1. Slot 2 is state 4's, and nothing requests state 4: the only writer of manager byte 0x39, the
//   state that the frame routine requests from it, is 0x020B25D8, and it writes 1 or 2.
// - The starts in the levels' data, the zone objects and the script's play and state 6, change no state. The code
//   doesn't read them.

// The direct calls of play in USA's second release, with the number in r0 and kTableSection in r1: 0x020687F8 (the
// title), 0x02068C7C, 0x020724C8, 0x0207AD80, 0x020828C0, then 0x02084F5C, 0x02084F6C, 0x02084F7C and 0x02084F8C. The
// other releases have the same calls with the same numbers.
constexpr std::array<uint8_t, 9> kDirectStarts = {10, 0, 0, 18, 0, 21, 27, 26, 28};

// The rows of the level table that a level's descriptor names, and the slot of state 4, which never plays.
constexpr uint32_t kReachedRows = 26;
constexpr uint32_t kUnreachedSlot = 2;

// The level difference below which two levels are one state, in dB.
constexpr double kStateDecibels = 1.0;

uint8_t ByteOf(const ntr::LoadedCode& arm9, uint32_t address)
{
    if (address < arm9.address || address - arm9.address >= arm9.bytes.size())
    {
        throw xsflib::FormatError("a table of the music is outside the ARM9 binary");
    }

    return arm9.bytes[address - arm9.address];
}

std::string LevelSuffix(uint32_t level)
{
    return "_LEVEL" + std::to_string(level);
}

} // namespace

std::span<const uint8_t> DirectStarts()
{
    return kDirectStarts;
}

uint16_t SongOf(const Game& game, const ntr::LoadedCode& arm9, uint32_t number)
{
    const uint32_t entry = game.music_table + number * kMusicEntryBytes;

    return static_cast<uint16_t>(ByteOf(arm9, entry) | ByteOf(arm9, entry + 1) << 8);
}

std::vector<PieceStart> StartsOf(const Game& game, const ntr::LoadedCode& arm9, const SoundData& sound_data)
{
    const uint32_t manager_level = ByteOf(arm9, game.option_defaults + kMusicOptionByte);
    std::array<std::map<uint32_t, int>, kMusicNumbers> scenes; // the scenes of each number, by level
    std::array<std::map<uint32_t, int>, kMusicNumbers> rows; // the rows of each number, by the level of its first start
    static_assert(kReachedRows <= kLevels);
    for (uint32_t row = 0; row < kReachedRows; row++)
    {
        // The level of each number's first start in the row: slot 0's at the level's load, the others' after a change
        // of state.
        std::array<std::optional<uint32_t>, kMusicNumbers> in_row;
        for (uint32_t slot = 0; slot < kLevelSlots; slot++)
        {
            if (slot == kUnreachedSlot)
            {
                continue;
            }

            const uint8_t number = ByteOf(arm9, game.level_table + (row * kLevelSlots + slot) * kLevelSlotBytes);
            if (number < kMusicNumbers && !in_row[number])
            {
                in_row[number] = slot == 0 ? kFullVolume : manager_level;
            }
        }

        for (uint32_t number = 0; number < kMusicNumbers; number++)
        {
            if (in_row[number])
            {
                scenes[number][*in_row[number]]++;
                rows[number][*in_row[number]]++;
            }
        }
    }

    for (const uint8_t number : kDirectStarts)
    {
        scenes[number][kFullVolume]++;
    }

    std::vector<PieceStart> starts;
    for (uint32_t number = 0; number < kMusicNumbers; number++)
    {
        const std::size_t song = SongOf(game, arm9, number);
        const uint8_t flags = ByteOf(arm9, game.music_table + number * kMusicEntryBytes + 2);
        if (song >= sound_data.Count(kSongSection))
        {
            throw xsflib::FormatError("the music table names a song that the sound data doesn't have");
        }

        // The first state: the level of most scenes, full level in a tie.
        int total = 0;
        uint32_t first = kFullVolume;
        int most = 0;
        for (const auto& [level, count] : scenes[number])
        {
            total += count;
            if (count > most || (count == most && level == kFullVolume))
            {
                first = level;
                most = count;
            }
        }

        std::vector<uint32_t> levels = {first};
        for (const auto& [level, count] : scenes[number])
        {
            const double decibels = std::abs(20 * std::log10(static_cast<double>(level) / first));
            if (level != first && count >= 2 && count * 4 >= total && decibels >= kStateDecibels)
            {
                levels.push_back(level);
            }
        }

        for (const uint32_t level : levels)
        {
            starts.push_back(
                {.number = number, .level = level, .suffix = level == first ? "" : LevelSuffix(level), .flags = flags});
        }

        if (rows[number].empty())
        {
            continue;
        }

        // The sections play at each state level at which a row first starts the number, or else at the level of most
        // of its rows, full level in a tie.
        std::vector<uint32_t> section_levels;
        std::ranges::copy_if(levels, std::back_inserter(section_levels),
                             [&](uint32_t level) { return rows[number].contains(level); });
        if (section_levels.empty())
        {
            const auto most_rows = std::ranges::max_element(
                rows[number], [](const auto& a, const auto& b)
                { return a.second < b.second || (a.second == b.second && b.first == kFullVolume); });
            section_levels.push_back(most_rows->first);
        }

        const int markers = sound_data.ReadSong(song).Markers();
        for (uint32_t section = 1; section <= kManagerSections - 1 && static_cast<int>(section) <= markers; section++)
        {
            for (const uint32_t level : section_levels)
            {
                std::string suffix = "_SECTION" + std::to_string(section);
                if (level != first)
                {
                    suffix += LevelSuffix(level);
                }
                starts.push_back(
                    {.number = number, .section = section, .level = level, .suffix = suffix, .flags = flags});
            }
        }
    }

    return starts;
}

} // namespace ntdlib::amaze
