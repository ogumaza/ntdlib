// SPDX-License-Identifier: MIT

// The effects that some Wii games put on AX's aux buses for the sounds of their sound archives, with what they set on
// some of those sounds as they start (ArchiveEffects). A program finds a game's release by the SHA-1 of its main.dol
// (KnownReleaseOf, with the constants of game_setups.h), and the release's effects with GameEffectsOf. The addresses
// are in the main.dol of each game's USA release, or in the channel's main program.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "ntdlib/rsar/formats.h"
#include "ntdlib/rvl/snd/effect_setup.h"

namespace ntdlib::rvl::snd
{

// The effects of a game for the sounds of the archive whose file name, in lower case, is `name`. Empty for an archive
// that the game plays without effects.
using GameEffects = ArchiveEffects (*)(const std::string& name, const rsar::SoundArchive& archive);

// The effects of each game. Each function's comment gives the addresses that its values come from.
ArchiveEffects WiiSportsEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects WiiPlayEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects SmoothMovesEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects CityFolkEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects MarioKartEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects WiiMusicEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects WiiShopChannelEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects MiiChannelEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects PhotoChannelEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects ForecastChannelEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects NewsChannelEffects(const std::string& name, const rsar::SoundArchive& archive);
ArchiveEffects PokemonRumbleEffects(const std::string& name, const rsar::SoundArchive& archive);

// The releases whose effects are known, one for each main.dol SHA-1 of game_setups.h. A program that keeps more about a
// release switches on this ID, and the SHA-1s stay here. A release without a region in its name is the USA release, or
// the channel's only one.
enum class KnownRelease
{
    kWiiSports,
    kWiiSportsEurope,
    kWiiPlay,
    kWiiPlayEurope,
    kSmoothMoves,
    kSmoothMovesEurope,
    kSmoothMovesJapan,
    kCityFolk,
    kCityFolkEurope,
    kMarioKart,
    kMarioKartEurope,
    kWiiMusic,
    kWiiMusicEurope,
    kWiiShopChannel,
    kMiiChannel,
    kPhotoChannel,
    kForecastChannel,
    kNewsChannel,
    kPokemonRumble,
};

// The release whose main.dol has the SHA-1 `dol_sha1`, in lowercase hex. Nothing for any other main.dol.
std::optional<KnownRelease> KnownReleaseOf(std::string_view dol_sha1);

// The effects of `release`. The European releases of Wii Sports, Wii Play, Smooth Moves, City Folk, Mario Kart Wii and
// Wii Music, and the Japanese release of Smooth Moves, have the effects of their USA releases.
GameEffects GameEffectsOf(KnownRelease release);

// The effects of the release whose main.dol has the SHA-1 `dol_sha1` (KnownReleaseOf), or nullptr for any other
// main.dol.
GameEffects GameEffectsOf(std::string_view dol_sha1);

// The effects that `effects` gives the archive at `archive_path`: its file name, in lower case, picks them. Empty
// without `effects`.
ArchiveEffects EffectsOfArchive(GameEffects effects, const std::string& archive_path,
                                const rsar::SoundArchive& archive);

// Pieces of WarioWare: Smooth Moves' music and the value that variable 0 of each has as it starts. The opening of each
// stage and the music between its microgames give the variable a value: a row of bus A's reverb, or 0 to clear the bus
// (see SmoothMovesEffects). The microgames' music gives it none. The pieces of a stage play through the reverb that the
// stage set. A piece then starts as the stage that plays it first in the story plays it. Each piece is a name in
// `pieces`, or a name that starts with `prefix`.
struct SmoothMovesStart
{
    std::string_view stage;
    int16_t value = 0;
    std::span<const std::string_view> pieces;
    std::string_view prefix;
};

// The sets of pieces, by stage, in the order of the story. The pieces of the stages that clear the bus send to bus A
// and play without the reverb. The other stages' lists contain only pieces that send to bus A.
std::span<const SmoothMovesStart> SmoothMovesStarts();

// The value that variable 0 of the piece of Smooth Moves named `sound` starts with, or nothing if the piece isn't in
// a set of SmoothMovesStarts.
std::optional<int16_t> SmoothMovesStartValue(std::string_view sound);

} // namespace ntdlib::rvl::snd
