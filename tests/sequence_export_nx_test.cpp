// SPDX-License-Identifier: MIT

// Tests of the effects behind CC91 in a conversion of a Switch game's archive (sequence_export/nx/cc91_effects.h):
// which effects a sound's state gets from the game's rules, and the reverb time of each preset from a run of its model.
// The times are those that the games' sdks give on the same impulse (R-F4F leg 6).

#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "xsflib/testing/check.h"
#include "xsflib/testing/near.h"

#include "cc91_effect_value.h"
#include "ntdlib/sar/game_rules.h"
#include "ntdlib/sequence_export/nx/cc91_effects.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace
{

namespace cc91 = ntdlib::sequence_export::nx;
namespace sar = ntdlib::sar;
namespace steps = ntdlib::sequence_export::steps;
using cc91_effect_tests::ValueOf;
using ntdlib::sequence_export::Cc91Effect;
using steps::ReverbKind;
using xsflib::testing::Check;
using xsflib::testing::Near;

// The rules of WarioWare: Get It Together!'s, WarioWare: Move It!'s, Clubhouse Games' main and the bowling game's
// archives.
const sar::ArchiveRules& GetItTogether()
{
    return sar::RulesOf(169'540'000, "de37204c45671bbb532b238669b459ab57c70a95");
}

const sar::ArchiveRules& MoveIt()
{
    return sar::RulesOf(195'310'032, "971e60148f9ab6793a091803a2e649fea6b91fbb");
}

const sar::ArchiveRules& Clubhouse()
{
    return sar::RulesOf(56'574'072, "cd337a1d0041f9fed8eb6f2c9c74c419e87905bb");
}

const sar::ArchiveRules& Bowling()
{
    return sar::RulesOf(3'600'192, "2f6b6c44031995054eaf70aa903d68d4faf4317b");
}

// The time of the preset `name` of `rules`.
std::optional<double> TimeOf(const sar::ArchiveRules& rules, const char* name)
{
    const sar::ReverbPreset* preset = rules.FindBusBPreset(name);
    Check(preset != nullptr, std::string("the rules name ") + name);

    return cc91::EffectTime(*preset);
}

// Whether `effect` is the effect `name` of the kind `kind`, with one time that gives `value`.
bool IsEffect(const std::optional<Cc91Effect>& effect, const std::string& name, ReverbKind kind, int value)
{
    return effect && effect->name == name && effect->kind == kind && ValueOf(*effect) == value &&
           effect->presets.empty() && effect->start_preset == -1;
}

// The reverb time of each preset that the games put on a bus. Each time is the one that the game's sdk gives on the
// same impulse, at the same placement, to the microsecond.
void TestTimes()
{
    struct Case
    {
        const sar::ArchiveRules& rules;
        const char* name;
        double seconds;
        int value;
    };

    const std::array<Case, 5> cases = {{
        {GetItTogether(), "I3DL2_Default", 2.145811, 71},
        {GetItTogether(), "I3DL2_Hall", 3.099558, 85},
        {MoveIt(), "I3DL2_Waltz", 2.145811, 71},
        {Clubhouse(), "EFFECT_GAM022", 2.498507, 77},
        {Bowling(), "EFFECT_COMMON_ROOM_00", 2.017250, 68},
    }};

    for (const Case& c : cases)
    {
        const std::optional<double> seconds = TimeOf(c.rules, c.name);

        Check(seconds && Near(*seconds, c.seconds, 1e-6), std::string(c.name) + "'s time");
        Check(seconds && ValueOf({.times = {{.tick = 0, .seconds = *seconds}}}) == c.value,
              std::string(c.name) + "'s value");
    }
}

// Get It Together! puts I3DL2_Default on bus A as it starts, and a microgame's reverb on bus B.
void TestGetItTogether()
{
    const sar::ArchiveRules& rules = GetItTogether();
    const std::vector<sar::SoundState> maze = sar::StatesOf(rules, "BGM_P_Maze");
    const std::vector<sar::SoundState> speed_up = sar::StatesOf(rules, "BGM_T_Sport_SpeedUp");

    const auto in_maze = cc91::Cc91EffectsOf(rules, maze[0]);
    const auto before = cc91::Cc91EffectsOf(rules, speed_up[0]);
    const auto after = cc91::Cc91EffectsOf(rules, speed_up[2]);

    Check(IsEffect(in_maze[0], "the reverb on bus A", ReverbKind::kReverb, 71),
          "I3DL2_Default on bus A, with its time");
    Check(IsEffect(in_maze[1], "the reverb on bus B", ReverbKind::kReverb, 85) && !in_maze[2],
          "a Hall microgame's sound: I3DL2_Hall on bus B, and nothing on bus C");
    Check(IsEffect(before[0], "the reverb on bus A", ReverbKind::kReverb, 71) && !before[1],
          "a stage's sound before its first microgame: bus B is empty, and its sends stay out of CC91");
    Check(IsEffect(after[1], "the reverb on bus B", ReverbKind::kReverb, 85), "the same sound after a Hall microgame");
}

// Move It! puts Delay_Waltz on bus A, I3DL2_Waltz on bus B and Limiter_Waltz on bus C as it starts. The delay keeps its
// sends, with the time of its repeats.
void TestMoveIt()
{
    const sar::ArchiveRules& rules = MoveIt();

    const auto effects = cc91::Cc91EffectsOf(rules, sar::StatesOf(rules, "BGM_BossRobot")[0]);

    Check(IsEffect(effects[0], "the delay on bus A", ReverbKind::kEcho, 42), "Delay_Waltz on bus A, with its time");
    Check(Near(effects[0]->times[0].seconds, 1.064084, 1e-6), "the delay's time, as the sdk gives it");
    Check(IsEffect(effects[1], "the reverb on bus B", ReverbKind::kReverb, 71) && !effects[2],
          "I3DL2_Waltz on bus B, and the light limiter on bus C takes no sends");
}

// A game without a known preset for bus A gets an effect there whose time isn't known, and bus B only where its rules
// name a reverb.
void TestOtherGames()
{
    const sar::ArchiveRules& clubhouse = Clubhouse();
    const sar::ArchiveRules none;

    const auto piano = cc91::Cc91EffectsOf(clubhouse, sar::StatesOf(clubhouse, "SQ_SE_GAM022_PIANO_CN1")[0]);
    const auto other = cc91::Cc91EffectsOf(clubhouse, sar::StatesOf(clubhouse, "SQ_SE_GAM022_PIANO_CS5")[0]);
    const auto bowling = cc91::Cc91EffectsOf(Bowling(), sar::StatesOf(Bowling(), "SQ_SE_GAM005_ANY")[0]);
    const auto unknown = cc91::Cc91EffectsOf(none, {});

    const auto unknown_on_a = [](const std::optional<Cc91Effect>& effect)
    {
        return effect && effect->name == steps::kEffectOnBusA && effect->times.empty();
    };
    Check(unknown_on_a(piano[0]) && IsEffect(piano[1], "the reverb on bus B", ReverbKind::kReverb, 77),
          "Clubhouse Games' piano: an effect without a time on bus A, and EFFECT_GAM022 on bus B");
    Check(unknown_on_a(other[0]) && !other[1], "a sound that isn't one of the piano's notes: nothing on bus B");
    Check(IsEffect(bowling[1], "the reverb on bus B", ReverbKind::kReverb, 68),
          "the bowling game's sounds: EFFECT_COMMON_ROOM_00 on bus B");
    Check(unknown_on_a(unknown[0]) && !unknown[1] && !unknown[2], "an archive without rules");
}

// A preset on bus A that is neither a reverb nor the delay fails loudly. These rules name Move It!'s three presets,
// with the limiter under Delay_Waltz's name, so StartupPresets puts the limiter on bus A.
void TestLimiterOnBusA()
{
    sar::ArchiveRules rules;
    rules.bus_b_presets = {{.name = "I3DL2_Waltz"}};
    rules.bus_a_delay_preset = sar::AuxEffectPreset{.name = "Limiter_Waltz"};
    rules.bus_c_limiter = sar::AuxEffectPreset{.name = "Delay_Waltz"};

    const auto convert = [&]
    {
        cc91::Cc91EffectsOf(rules, {});
    };

    Check(xsflib::testing::ErrorOf<std::logic_error>(convert) ==
              "the preset Delay_Waltz on aux bus A is neither a reverb nor a delay",
          "a limiter on bus A throws std::logic_error, with the preset's name");
}

} // namespace

int main()
{
    const auto tests = []
    {
        TestTimes();
        TestGetItTogether();
        TestMoveIt();
        TestOtherGames();
        TestLimiterOnBusA();
    };

    return xsflib::testing::RunTest("sequence_export_nx", tests);
}
