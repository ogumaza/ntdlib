// SPDX-License-Identifier: MIT

// Tests of the effect behind CC91 in a conversion of a Wii U game's archive (sequence_export/cafe/cc91_effects.h):
// which effects a sound gets from the game's effects, and the reverb time of a chain from a run of its models.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "seqlib/midi/reverb.h"
#include "xsflib/testing/check.h"

#include "ntdlib/cafe/snd/effect_setup.h"
#include "ntdlib/cafe/snd/game_effects.h"
#include "ntdlib/cafe/snd/known_archives.h"
#include "ntdlib/sequence_export/cafe/cc91_effects.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace
{

namespace cc91 = ntdlib::sequence_export::cafe;
namespace snd = ntdlib::cafe::snd;
using ntdlib::sequence_export::Cc91Effect;
using ntdlib::sequence_export::steps::ReverbKind;
using xsflib::testing::Check;

// General MIDI 2's Reverb Time value of the one time of `effect`, or -1 for none.
int ValueOf(const Cc91Effect& effect)
{
    return effect.times.size() == 1 && effect.times[0].tick == 0
               ? static_cast<int>(seqlib::midi::ReverbTimeValue(effect.times[0].seconds))
               : -1;
}

// The time of each game's effects on the TV's aux A, as General MIDI 2's Reverb Time:
// - amiibo Festival's delay of 300 ms with a feedback of 0.4: 2.254 s, 73. The model gives the same samples as the
//   game's delay on the TV's aux A in Cemu.
// - Mario Party 10's FxReverbStd with a fused time of 2.2 s: 2.200 s, 72. The model gives the same samples as
//   snduser2.rpl's reverb on an impulse in Cemu, at the game's parameters. Its decay there is within two steps.
// - Nintendo Land's plaza, its delay and then its reverb of 3 s: 4.485 s, 100. Octopus Dance's, Luigi's Ghost
//   Mansion's, Takamaru's Ninja Castle's and Battle Quest's reverbs: 0.930 s, 37. Metroid Blast's: 1.025 s, 41.
//   Pikmin Adventure's: 1.005 s, 40. The class models match the class code run under Unicorn from a hand-set state,
//   over 80 frames. No run measured a tail.
void CheckGamesTimes()
{
    struct Row
    {
        const char* row;
        std::string_view archive_sha1;
        uint32_t sound;
        ReverbKind kind;
        int value;
    };
    const Row kRows[] = {
        {"amiibo Festival", snd::kAmiiboFestivalArc1Sha1, 0, ReverbKind::kEcho, 73},
        {"Mario Party 10", snd::kMarioParty10Sha1, 0, ReverbKind::kReverb, 72},
        {"Nintendo Land's plaza", snd::kNintendoLandSha1, 816, ReverbKind::kReverb, 100},
        {"Octopus Dance", snd::kNintendoLandSha1, 1159, ReverbKind::kReverb, 37},
        {"Luigi's Ghost Mansion", snd::kNintendoLandSha1, 1216, ReverbKind::kReverb, 37},
        {"Metroid Blast", snd::kNintendoLandSha1, 1311, ReverbKind::kReverb, 41},
        {"Takamaru's Ninja Castle", snd::kNintendoLandSha1, 1594, ReverbKind::kReverb, 37},
        {"Pikmin Adventure", snd::kNintendoLandSha1, 1767, ReverbKind::kReverb, 40},
        {"Battle Quest", snd::kNintendoLandSha1, 2078, ReverbKind::kReverb, 37},
    };
    for (const Row& row : kRows)
    {
        const Cc91Effect effect = cc91::Cc91EffectOf(snd::FindGameEffects(row.archive_sha1), row.sound);
        Check(ValueOf(effect) == row.value && effect.kind == row.kind,
              std::string(row.row) + ": the time of the effects on the TV's aux A");
    }
}

// Wii Party U's nw::snd calls snd_user.rpl, whose reverbs no model follows: its sounds get the reverb without a time.
void CheckWiiPartyUHasNoTime()
{
    const Cc91Effect effect = cc91::Cc91EffectOf(snd::FindGameEffects(snd::kWiiPartyUSha1), 0);
    Check(effect.times.empty() && effect.kind == ReverbKind::kReverb && effect.name == "the reverb on bus A",
          "Wii Party U's reverb has no time");
}

// The effects of each kind of sound that the Wii U's effects give: a bus without effects, a chain whose effect doesn't
// start, and the second run of a chain. steps::EffectsOnBusA's test covers the game without effects and the sound that
// plays through other sounds' effects.
void CheckEffectOfEachKindOfSound()
{
    const snd::GameEffects* nintendo_land = snd::FindGameEffects(snd::kNintendoLandSha1);
    snd::GameEffects bus_b = *nintendo_land;
    for (snd::EffectSetup& setup : bus_b.setups)
    {
        setup.bus = 1;
    }
    snd::GameEffects short_one = *nintendo_land;
    short_one.setups = {nintendo_land->setups[0]};
    short_one.setups[0].params.pop_back();

    const Cc91Effect without = cc91::Cc91EffectOf(&bus_b, 816);
    const Cc91Effect unread = cc91::Cc91EffectOf(&short_one, 816);
    const std::vector<snd::EffectSetup> plaza = snd::EffectsFor(nintendo_land->setups, 816);

    Check(without.times.empty() && without.start_preset == 0, "a bus without any effect sends nothing");
    Check(unread.times.empty() && unread.kind == ReverbKind::kEcho, "a chain with an effect that can't start");
    Check(
        cc91::EffectTime(plaza, 32000) == cc91::EffectTime(plaza, 32000) && cc91::EffectTime({}, 32000) == std::nullopt,
        "a second run gives the same time, and an empty chain none");
}

// The models run at the game's renderer rate. amiibo Festival's delay of 300 ms gives the same value at 48 kHz, and a
// rate that AX's renderers don't have gives no time.
void CheckRendererRate()
{
    snd::GameEffects at_48k = *snd::FindGameEffects(snd::kAmiiboFestivalSha1);
    at_48k.renderer_rate = 48000;
    snd::GameEffects at_44k = at_48k;
    at_44k.renderer_rate = 44100;

    Check(ValueOf(cc91::Cc91EffectOf(&at_48k, 0)) == 73, "amiibo Festival's delay at the 48 kHz renderer");
    Check(cc91::Cc91EffectOf(&at_44k, 0).times.empty(), "a rate without a renderer gives no time");
}

} // namespace

int main()
{
    const auto tests = []
    {
        CheckGamesTimes();
        CheckWiiPartyUHasNoTime();
        CheckEffectOfEachKindOfSound();
        CheckRendererRate();
    };

    return xsflib::testing::RunTest("sequence_export_cafe", tests);
}
