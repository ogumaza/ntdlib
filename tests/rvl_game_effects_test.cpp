// SPDX-License-Identifier: MIT

// Tests of the effects that some Wii games put on the aux buses (rvl/snd/game_effects.h): the lookup of a game by the
// SHA-1 of its main.dol, the values that the pieces of WarioWare: Smooth Moves start variable 0 with, and the rule by
// which the music's variables pick a preset of bus A's reverb (PickedPreset in rvl/snd/effect_setup.h).

#include <cstdint>
#include <optional>

#include "xsflib/testing/check.h"

#include "ntdlib/rvl/snd/effect_setup.h"
#include "ntdlib/rvl/snd/game_effects.h"
#include "ntdlib/rvl/snd/game_setups.h"

namespace
{

using namespace ntdlib::rvl::snd;
using xsflib::testing::Check;

void CheckGameEffectsOf()
{
    Check(GameEffectsOf(kWiiSportsSha1) == WiiSportsEffects, "Wii Sports has its effects");
    Check(GameEffectsOf(kWiiPlayEuropeSha1) == WiiPlayEffects, "Wii Play's European release has the USA effects");
    Check(GameEffectsOf(kSmoothMovesSha1) == SmoothMovesEffects, "Smooth Moves has its effects");
    Check(GameEffectsOf(kWiiSportsEuropeSha1) == WiiSportsEffects, "Wii Sports' European release has the USA effects");
    Check(GameEffectsOf(kSmoothMovesEuropeSha1) == SmoothMovesEffects &&
              GameEffectsOf(kSmoothMovesJapanSha1) == SmoothMovesEffects,
          "Smooth Moves' European and Japanese releases have the USA effects");
    Check(GameEffectsOf(kCityFolkEuropeSha1) == CityFolkEffects, "City Folk's European release has the USA effects");
    Check(GameEffectsOf(kPokemonRumbleSha1) == PokemonRumbleEffects, "Pokémon Rumble has its effects");
    Check(GameEffectsOf("0000000000000000000000000000000000000000") == nullptr, "another game has none");
}

void CheckKnownReleases()
{
    Check(KnownReleaseOf(kWiiSportsSha1) == KnownRelease::kWiiSports, "Wii Sports' USA release");
    Check(KnownReleaseOf(kCityFolkEuropeSha1) == KnownRelease::kCityFolkEurope, "City Folk's European release");
    Check(KnownReleaseOf(kSmoothMovesJapanSha1) == KnownRelease::kSmoothMovesJapan, "Smooth Moves' Japanese release");
    Check(KnownReleaseOf(kPokemonRumbleSha1) == KnownRelease::kPokemonRumble, "Pokémon Rumble");
    Check(!KnownReleaseOf("0000000000000000000000000000000000000000"), "another main.dol is no known release");
    Check(GameEffectsOf(KnownRelease::kMarioKartEurope) == MarioKartEffects, "a release's effects");
}

void CheckSmoothMovesStartValues()
{
    Check(SmoothMovesStartValue("SEQ_M_PETIT_BARBER1") == int16_t{1}, "Wario's stage picks the first row");
    Check(SmoothMovesStartValue("SEQ_M_PETIT_DICE1") == int16_t{4}, "Ashley's stage picks the fourth row");
    Check(SmoothMovesStartValue("SEQ_M_PETIT_DRIBBLE_SONG_01") == int16_t{1},
          "Dribble and Spitz's songs play in their stage's row");
    Check(SmoothMovesStartValue("SEQ_M_BOSS_BLOCK1") == int16_t{0}, "a piece of a stage that clears the bus gets 0");
    Check(SmoothMovesStartValue("SEQ_M_PETIT_CRYGOR_GAME1") == int16_t{0}, "Dr. Crygor's pieces get 0");
    Check(SmoothMovesStartValue("SEQ_M_TSUNAGI_MONA_NEXT1") == std::nullopt, "the music between microgames gets none");
}

void CheckPickedPreset()
{
    Check(PickedPreset(-1, 10, 0) == 0 && PickedPreset(-1, 10, 4) == 4, "-1 leaves the bus as it is");
    Check(PickedPreset(1, 10, 0) == 1 && PickedPreset(10, 10, 4) == 10, "1 to 10 pick a row");
    Check(PickedPreset(0, 10, 4) == 0, "0 clears the bus");
    Check(PickedPreset(11, 10, 4) == 4, "a value past the rows changes nothing");
}

} // namespace

int main()
{
    const auto tests = []
    {
        CheckGameEffectsOf();
        CheckKnownReleases();
        CheckSmoothMovesStartValues();
        CheckPickedPreset();
    };

    return xsflib::testing::RunTest("rvl_game_effects", tests);
}
