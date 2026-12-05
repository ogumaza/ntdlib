// SPDX-License-Identifier: MIT

// Tests of the effects that known Wii U games put on the aux buses (ntdlib/cafe/snd/game_effects.h): the lookup by the
// sound archive's SHA-1, and the shape of each entry. Each game's code gives the values, at the addresses that
// src/cafe/snd/game_effects.cpp cites.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/cafe/snd/effect_setup.h"
#include "ntdlib/cafe/snd/game_effects.h"
#include "ntdlib/cafe/snd/known_archives.h"

namespace
{

namespace snd = ntdlib::cafe::snd;
using xsflib::testing::Check;

// Each archive of a game finds the game's entry. An unknown archive and another known game's archive without effects
// find none.
void CheckLookup()
{
    struct Archive
    {
        std::string_view sha1;
        const char* game;
    };
    constexpr Archive kArchives[] = {
        {snd::kAmiiboFestivalSha1, "Animal Crossing: amiibo Festival"},
        {snd::kAmiiboFestivalArc1Sha1, "Animal Crossing: amiibo Festival"},
        {snd::kAmiiboFestivalDoubutsugoSha1, "Animal Crossing: amiibo Festival"},
        {snd::kMarioParty10Sha1, "Mario Party 10"},
        {snd::kMarioParty10Arc1Sha1, "Mario Party 10"},
        {snd::kMarioParty10LocSha1, "Mario Party 10"},
        {snd::kWiiPartyUSha1, "Wii Party U"},
        {snd::kNintendoLandSha1, "Nintendo Land"},
    };
    for (const Archive& archive : kArchives)
    {
        const snd::GameEffects* effects = snd::FindGameEffects(archive.sha1);
        Check(effects != nullptr && std::string_view(effects->game) == archive.game,
              std::string(archive.sha1) + " finds " + archive.game);
    }

    Check(snd::FindGameEffects(snd::kSuperMario3dWorldSha1) == nullptr, "a game without effects finds none");
    Check(snd::FindGameEffects("0000000000000000000000000000000000000000") == nullptr, "an unknown archive finds none");
}

// Every game starts AX's 32 kHz renderer. Every effect has the parameters of its class, on the TV's aux A. amiibo
// Festival, Mario Party 10 and Wii Party U set one effect up for every sound, Nintendo Land a chain or a reverb for the
// sounds of each attraction. The games' nw::snd calls snduser2.rpl, except Wii Party U's, which calls snd_user.rpl.
// Nintendo Land appends only its classes.
void CheckEntries()
{
    const snd::GameEffects* amiibo = snd::FindGameEffects(snd::kAmiiboFestivalSha1);
    const snd::GameEffects* mario_party = snd::FindGameEffects(snd::kMarioParty10Sha1);
    const snd::GameEffects* wii_party = snd::FindGameEffects(snd::kWiiPartyUSha1);
    const snd::GameEffects* nintendo_land = snd::FindGameEffects(snd::kNintendoLandSha1);
    if (!Check(amiibo && mario_party && wii_party && nintendo_land, "every game has an entry"))
    {
        return;
    }

    for (const snd::GameEffects* game : {amiibo, mario_party, wii_party, nintendo_land})
    {
        Check(game->renderer_rate == 32000, std::string(game->game) + ": the 32 kHz renderer");
        for (const snd::EffectSetup& setup : game->setups)
        {
            Check(setup.device == snd::kEffectDeviceTv && setup.bus == 0 &&
                      setup.params.size() == snd::EffectParamWords(setup.type),
                  std::string(game->game) + ": an effect on the TV's aux A with the words of its class");
        }
    }

    const auto one_for_every_sound = [](const snd::GameEffects* game, snd::EffectType type)
    {
        return game->setups.size() == 1 && game->setups[0].type == type && game->setups[0].sounds.empty();
    };
    Check(one_for_every_sound(amiibo, snd::EffectType::kDelay), "amiibo Festival's delay");
    Check(one_for_every_sound(mario_party, snd::EffectType::kReverbStd), "Mario Party 10's reverb");
    Check(one_for_every_sound(wii_party, snd::EffectType::kReverbHi), "Wii Party U's reverb");
    Check(amiibo->library == snd::EffectLibrary::kSndUser2 && mario_party->library == snd::EffectLibrary::kSndUser2 &&
              wii_party->library == snd::EffectLibrary::kSndUser && nintendo_land->library == snd::EffectLibrary::kNone,
          "each game's library");

    // The plaza's sequence 816 gets the delay and then the reverb. Each attraction's sounds get one reverb.
    const std::vector<snd::EffectSetup> plaza = snd::EffectsFor(nintendo_land->setups, 816);
    const std::vector<snd::EffectSetup> octopus_dance = snd::EffectsFor(nintendo_land->setups, 1159);
    const std::vector<snd::EffectSetup> other = snd::EffectsFor(nintendo_land->setups, 0);
    Check(plaza.size() == 2 && plaza[0].type == snd::EffectType::kNintendoLandDelay &&
              plaza[1].type == snd::EffectType::kNintendoLandReverb,
          "the plaza's chain");
    Check(octopus_dance.size() == 1 && octopus_dance[0].type == snd::EffectType::kNintendoLandReverb,
          "Octopus Dance's reverb");
    Check(other.empty(), "a sound that no attraction lists gets no effect");
}

} // namespace

int main()
{
    const auto tests = []
    {
        CheckLookup();
        CheckEntries();
    };

    return xsflib::testing::RunTest("cafe_game_effects", tests);
}
