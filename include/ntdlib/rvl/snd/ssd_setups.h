// SPDX-License-Identifier: MIT

// What the Wii titles that play their sound through SSD give SSD: the values of SSD's start-up, the calls that set it
// up before the music, and the parameters of a song's start. SSD is the form of Procyon Studio's sound driver for the
// Wii, the revolution build of DSE (ntdlib/dse/driver.h). A program finds a title's setup by the SHA-1 of its main
// program (SsdSetupOf). The addresses are in each title's main program, decompressed (content 1 of the title).
//
// Each title starts one aux effect on bus A: effect 0x608 in Line Attack Heroes and effect 0x605 in the Pokémon titles.
// The conversion writes a voice's sends to bus A as CC91. What each effect does isn't read yet.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "ntdlib/dse/driver.h"

namespace ntdlib::rvl::snd
{

// The SHA-1 of each title's main program, after LZ77 decompression.
inline constexpr char kLineAttackHeroesSha1[] = "aed71d1f728685b9410653217f88c097817e9063"; // WC8J
inline constexpr char kArashiSha1[] = "742de3af32792a5419243f60bd06b69432330575";           // WPAJ
inline constexpr char kHikariSha1[] = "d5b94aa4effbf167ff8453af1cff24c14043d79a";           // WPHJ
inline constexpr char kHonoSha1[] = "ccddec9d6aa5ca8dce6593ff60ad0dd91595a840";             // WPFJ

// A call of SSD that a title makes after SSD's start-up and before its music, with its arguments.
enum class SsdCallKind : uint8_t
{
    kClearMessages, // clears the bits `args[0]` of SSD's debug messages
    kEffectPool,    // gives the sound effects `args[0]` sequences of `args[1]` voices each
    kGroupVolume,   // sets output group `args[0]` to volume `args[1]`, from 0 to 127
    kSoundEffect,   // starts aux effect `args[1]` on bus `args[0]` (0 for bus A) at level `args[2]`, from 0 to 127
    kOutputMode,    // the output mode: 1 mono, 2 stereo, 7 surround. The titles pass 2 for a console set to stereo
    kPauseMask,     // the sequences that a pause stops, a bit for each
};

struct SsdCall
{
    SsdCallKind kind = SsdCallKind::kClearMessages;
    std::array<uint32_t, 3> args = {};
};

// A title's setup. SSD's settings default to its main thread in mode 0 at priority 8 and voices 0 to 63 (0x8014516C in
// Line Attack Heroes' main program, 0x80316C98 in Ikuzo! Arashi no Bōkendan's).
struct SsdSetup
{
    std::string_view name;
    std::string_view game_id;  // "WPAJ"
    std::string_view dol_sha1; // the main program that the values come from
    uint32_t ax_init_mode = 0; // the mode that main passes AXInitEx, or 0 where it calls AXInit
    uint32_t heap_size = 0;    // SSD's heap, in bytes
    uint8_t thread_mode = 0;   // SSD's main thread
    uint8_t thread_priority = 8;
    uint8_t voice_first = 0; // the voices that SSD may take (SsdVoiceCount)
    uint8_t voice_last = 63;
    std::span<const SsdCall> calls; // the calls after SSD's start-up, in the title's order
    // SSD's parameters at the start of a song that the title plays at its full level: the flags, two words and the
    // volume. Flag 0x100 starts the song at once, and flag 4 sets its volume.
    std::array<uint32_t, 4> start = {};
    // The mode that the title passes SSD's start of a song with the parameters. What the mode selects isn't read.
    uint32_t start_mode = 0;
};

// Line Attack Heroes (WiiWare, Japan): the sound start-up (0x801383F0) gives SSD a heap of 0x4B000 bytes, its main
// thread in mode 0 at priority 8 and voices 0 to 63, then the calls of the set-up (0x80138584): the messages' bits 0x33
// (0x8013854C), 32 sequences of 8 voices for the sound effects (0x80138720), output groups 13 and 14 at 127
// (0x80138788, 0x80138794), effect 0x608 on bus A at level 127 (0x801387B8) and the output mode (0x801387BC to
// 0x801387F8). The game starts a song (0x801394D4) with the parameters of the set-up's slot (0x80138734 to 0x80138784):
// flags 0x104 and a volume of 127 × 127 >> 7 = 126, without a fade, in mode 1 (0x80139504). The sound manager's
// start-up calls AXInit (0x80108050).
inline constexpr SsdCall kLineAttackHeroesCalls[] = {
    {SsdCallKind::kClearMessages, {0x33, 0, 0}},  {SsdCallKind::kEffectPool, {32, 8, 0}},
    {SsdCallKind::kGroupVolume, {13, 127, 0}},    {SsdCallKind::kGroupVolume, {14, 127, 0}},
    {SsdCallKind::kSoundEffect, {0, 0x608, 127}}, {SsdCallKind::kOutputMode, {2, 0, 0}},
};

// The three Pokémon Fushigi no Dungeon games on WiiWare (Japan): Ikuzo! Arashi no Bōkendan (WPAJ), Mezase! Hikari no
// Bōkendan (WPHJ) and Susume! Honō no Bōkendan (WPFJ). main calls AXInitEx(1) (0x80007C4C in Arashi's main program;
// Hikari's has the call at the same address, Honō's 4 bytes lower). The sound start-up (0x80052218 in Arashi's and
// Hikari's, 0x80052214 in Honō's) gives SSD a heap of 0x40000 bytes (0x80052254) and voices 0 to 60 (0x80052264 in
// Arashi's and Hikari's, 0x80052260 in Honō's), and leaves SSD's main thread at its default. After SSD's start-up,
// Arashi's sets the output mode (0x80052270 to 0x8005228C), then loads the banks, starts effect 0x605 on bus A at
// level 127 (0x8005241C), sets the pause mask 0xFFF (0x80052458) and clears the messages' bits 0x33 (0x8005246C). The
// game's start of a song (0x80052BE4) passes flags 0x104 and a volume of 127 times the level that the script gives
// (0x80052B70 loads the factor 127.0), 127 at full level, in mode 1 (0x80052E6C). Hikari's and Honō's make the same
// calls with the same values.
inline constexpr SsdCall kPokemonDungeonCalls[] = {
    {SsdCallKind::kOutputMode, {2, 0, 0}},
    {SsdCallKind::kSoundEffect, {0, 0x605, 127}},
    {SsdCallKind::kPauseMask, {0xFFF, 0, 0}},
    {SsdCallKind::kClearMessages, {0x33, 0, 0}},
};

// The setup of one of the three Pokémon titles. They differ only in their names and their main programs.
constexpr SsdSetup PokemonDungeonSetup(std::string_view name, std::string_view game_id, std::string_view dol_sha1)
{
    return {.name = name,
            .game_id = game_id,
            .dol_sha1 = dol_sha1,
            .ax_init_mode = 1,
            .heap_size = 0x40000,
            .voice_last = 60,
            .calls = kPokemonDungeonCalls,
            .start = {0x104, 0, 0, 127},
            .start_mode = 1};
}

inline constexpr SsdSetup kSsdSetups[] = {
    {.name = "Line Attack Heroes",
     .game_id = "WC8J",
     .dol_sha1 = kLineAttackHeroesSha1,
     .heap_size = 0x4B000,
     .calls = kLineAttackHeroesCalls,
     .start = {0x104, 0, 0, 126},
     .start_mode = 1},
    PokemonDungeonSetup("Pokémon Fushigi no Dungeon: Ikuzo! Arashi no Bōkendan", "WPAJ", kArashiSha1),
    PokemonDungeonSetup("Pokémon Fushigi no Dungeon: Mezase! Hikari no Bōkendan", "WPHJ", kHikariSha1),
    PokemonDungeonSetup("Pokémon Fushigi no Dungeon: Susume! Honō no Bōkendan", "WPFJ", kHonoSha1),
};

// The setup of the title whose main program has the SHA-1 `dol_sha1`, in lowercase hex, or nothing.
constexpr const SsdSetup* SsdSetupOf(std::string_view dol_sha1)
{
    for (const SsdSetup& setup : kSsdSetups)
    {
        if (setup.dol_sha1 == dol_sha1)
        {
            return &setup;
        }
    }

    return nullptr;
}

// The count of the voices that `setup` gives SSD (dse::Driver::SetVoiceCount). SSD's start-up passes the last voice + 1
// (0x803172BC in Ikuzo! Arashi no Bōkendan's main program), and the set-up of the voices keeps at most 64 (0x803213BC).
constexpr int SsdVoiceCount(const SsdSetup& setup)
{
    return setup.voice_last + 1 < 64 ? setup.voice_last + 1 : 64;
}

// The model's start of a song that `setup` starts (dse::Driver::PlaySong). SSD reads the parameters at these offsets
// (0x801470F8 and 0x801474B8 in Line Attack Heroes' main program): the delay in ms at 0, the flags in the byte at 3,
// then the time in ms and the target of the tempo at 4 and 6, of the bend at 8 and 0xA and of the volume at 0xC and
// 0xE. SSD's start of the volume (0x80147658 to 0x80147708) follows the same rules as the model's start: it keeps the
// target, sets 0 at once for a muted sequence, and sets the volume at once or fades to it over the time in ticks.
inline dse::StartParameters SsdSongStart(const SsdSetup& setup)
{
    const auto high = [](uint32_t word)
    {
        return static_cast<uint16_t>(word >> 16);
    };
    const auto low = [](uint32_t word)
    {
        return static_cast<int16_t>(word & 0xFFFF);
    };

    return {.flags = static_cast<uint8_t>(setup.start[0] & 0xFF),
            .delay_ms = static_cast<int16_t>(high(setup.start[0])),
            .tempo = low(setup.start[1]),
            .tempo_ms = high(setup.start[1]),
            .bend = low(setup.start[2]),
            .bend_ms = high(setup.start[2]),
            .volume = low(setup.start[3]),
            .volume_ms = high(setup.start[3])};
}

// The first call of `kind` in `setup`, or nothing.
constexpr const SsdCall* FindSsdCall(const SsdSetup& setup, SsdCallKind kind)
{
    for (const SsdCall& call : setup.calls)
    {
        if (call.kind == kind)
        {
            return &call;
        }
    }

    return nullptr;
}

} // namespace ntdlib::rvl::snd
