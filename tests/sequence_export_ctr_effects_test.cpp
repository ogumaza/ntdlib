// SPDX-License-Identifier: MIT

// Tests of the effect behind CC91 in a conversion of a 3DS game's archive (sequence_export/ctr/cc91_effects.h): which
// effect a sound gets from the games' effects, and the reverb time of a chain from a run of its models.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "seqlib/midi/reverb.h"
#include "xsflib/testing/check.h"

#include "cc91_effect_value.h"
#include "ntdlib/ctr/snd/game_effects.h"
#include "ntdlib/ctr/snd/starting_tracks.h"
#include "ntdlib/sequence_export/ctr/cc91_effects.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace
{

namespace cc91 = ntdlib::sequence_export::ctr;
namespace snd = ntdlib::ctr::snd;
using cc91_effect_tests::ValueOf;
using ntdlib::sequence_export::Cc91Effect;
using ntdlib::sequence_export::steps::ReverbKind;
using xsflib::testing::Check;

constexpr uint8_t kArchiveEffects = snd::SequenceStart::kArchiveEffects;

// The SHA-1s of the sound archives that the tests name.
constexpr std::string_view kPokemonX = "1dd919adf21565f9d9399907f49d610068685cda";
constexpr std::string_view kWarioWareGold = "6b471abb246fcaa2cf13ffbf16345e5d0c02e7e1";
constexpr std::string_view kOcarinaOfTime3D = "c3fdb98e65e6143d76e6d971cfaaac058455300d";
constexpr std::string_view kMajorasMask3D = "35b72405134e662e160c950c62509cb8a84b3e47";
constexpr std::string_view kIslandTour = "e9d5d40aa7b034360905ecb171a5825b37688c6c";
constexpr std::string_view kMiiPlaza = "33b514ee80f6a6df3034bc8774235e40dfa52d1c";
constexpr std::string_view kMiiPlazaTitle = "c2550ce04d4c8c44e92c2d72682038616fbec658";
constexpr std::string_view kUltimateAngler = "a98dd3c22da8e4bed8327e4fc98196e102ce53ea";
constexpr std::string_view kFlowerTown = "331b572b09819830436fe8a09673b22fc6f7bdae";
constexpr std::string_view kMonsterManor = "132e22e118ed9cb162fa2117d636d433920328a4";
constexpr std::string_view kFeedMii = "c6a2a213c9780f9cbcd886d507ba72beb858b4a1";
constexpr std::string_view kNinjaLauncher = "ddb93158672258c7d8ea2b5edb8662bda34234e6";
constexpr std::string_view kWarriorsWay = "7967baa712b4badc354a88e550847e1713195c74";
constexpr std::string_view kLuigisMansion = "03cdddad0cb59b6f90dd7cc6727873701f4300b9";
constexpr std::string_view kSystemSettings = "ff5231c919ad81331321e6e29e24d84bbf2127cc";
constexpr std::string_view kEshop = "32528650ee18385fdab7701dce1aae01bbd71e79";
constexpr std::string_view kSwapnote = "cad032a7a698c87af8e73aa78e6865afe77a67fb";
constexpr std::string_view kSuperMario3DLand = "bfb2742fc5e8f2869c9ce781710ba393f675fbc1";
constexpr std::string_view kNewLeaf = "54f0fbc801c85ea2035219923aa4cd955e6f4cc7";
constexpr std::string_view kHappyHomeDesigner = "8c07814daf28befb015cc97dd2c66699254035be";
constexpr std::string_view kUnknown = "0000000000000000000000000000000000000000";

// The time of each game's effect on bus A, as General MIDI 2's Reverb Time. A run of each game's effect on the games'
// code, from an impulse of 1 << 20, gives the samples that the models give. The decay of that run, on the left alone
// and on the right alone, gives the same value:
// - Pokémon X's field reverb: 4.161 s, 97.
// - WarioWare Gold's reverb on bus A: 0.825 s, 32.
// - nn::snd's FxReverb of 2011 with its defaults, in Ocarina of Time 3D and four system titles: 3.862 s, 94.
// - Island Tour's delay: 1.349 s, 52. Super Mario 3D Land's: 1.464 s, 55.
// - The Plaza's reverb: 3.955 s, 95. Feed Mii's and Ninja Launcher's: 2.502 s, 77.
// - Nintendo eShop's reverb: 2.441 s, 76. Swapnote's: 3.854 s, 94.
// - New Leaf's club reverb: 1.184 s, 47.
// - Ultimate Angler's reverb, nw::snd's of 2011 with its defaults: 3.862 s, 94. Monster Manor's, with a fused time of
//   2000 ms: 2.022 s, 68.
void CheckGamesTimes()
{
    struct Row
    {
        const char* row;
        std::string_view archive_sha1;
        uint8_t game_effect;
        ReverbKind kind;
        int value;
    };
    const Row kRows[] = {
        {"Pokémon X", kPokemonX, kArchiveEffects, ReverbKind::kReverb, 97},
        {"WarioWare Gold", kWarioWareGold, kArchiveEffects, ReverbKind::kReverb, 32},
        {"Ocarina of Time 3D", kOcarinaOfTime3D, kArchiveEffects, ReverbKind::kReverb, 94},
        {"Island Tour", kIslandTour, kArchiveEffects, ReverbKind::kEcho, 52},
        {"the Plaza's update", kMiiPlaza, kArchiveEffects, ReverbKind::kReverb, 95},
        {"the Plaza's system title", kMiiPlazaTitle, kArchiveEffects, ReverbKind::kReverb, 95},
        {"Ultimate Angler", kUltimateAngler, kArchiveEffects, ReverbKind::kReverb, 94},
        {"Monster Manor", kMonsterManor, kArchiveEffects, ReverbKind::kReverb, 68},
        {"Feed Mii", kFeedMii, kArchiveEffects, ReverbKind::kReverb, 77},
        {"Ninja Launcher", kNinjaLauncher, kArchiveEffects, ReverbKind::kReverb, 77},
        {"System Settings", kSystemSettings, kArchiveEffects, ReverbKind::kReverb, 94},
        {"Nintendo eShop", kEshop, kArchiveEffects, ReverbKind::kReverb, 76},
        {"Swapnote", kSwapnote, kArchiveEffects, ReverbKind::kReverb, 94},
        {"Super Mario 3D Land", kSuperMario3DLand, kArchiveEffects, ReverbKind::kEcho, 55},
        {"New Leaf's club", kNewLeaf, 0, ReverbKind::kReverb, 47},
    };
    for (const Row& row : kRows)
    {
        const std::optional<Cc91Effect> effect = cc91::Cc91EffectOf(row.archive_sha1, "", row.game_effect);
        Check(effect && ValueOf(*effect) == row.value && effect->kind == row.kind && effect->start_preset == -1,
              std::string(row.row) + ": the time of the effect on bus A");
    }
}

// The DSP's firmware runs its reverb and its delay, and no model follows them: Flower Town, Luigi's Mansion and Happy
// Home Designer's rooms get the effect without a time. The delay keeps its sends.
void CheckFirmwareEffectsHaveNoTime()
{
    struct Row
    {
        const char* row;
        std::string_view archive_sha1;
        std::string_view label;
        uint8_t game_effect;
        ReverbKind kind;
        const char* name;
    };
    const Row kRows[] = {
        {"Flower Town", kFlowerTown, "BGM_FLOWER_TOWN", kArchiveEffects, ReverbKind::kReverb, "the reverb on bus A"},
        {"Luigi's Mansion", kLuigisMansion, "", kArchiveEffects, ReverbKind::kEcho, "the delay on bus A"},
        {"a room's ringing", kHappyHomeDesigner, "", 0, ReverbKind::kReverb, "the reverb on bus A"},
        {"a room's echoes", kHappyHomeDesigner, "", 1, ReverbKind::kEcho, "the delay on bus A"},
    };
    for (const Row& row : kRows)
    {
        const std::optional<Cc91Effect> effect = cc91::Cc91EffectOf(row.archive_sha1, row.label, row.game_effect);
        Check(effect && effect->times.empty() && effect->kind == row.kind && effect->name == row.name &&
                  effect->start_preset == -1,
              std::string(row.row) + ": the effect on bus A without a time");
    }
}

// A sound during which the game puts nothing on bus A gets a bus without the effect: Majora's Mask 3D, Warrior's Way,
// Flower Town's SOUNDLIST_ pieces, and the sounds of New Leaf and Happy Home Designer that play with the archive's
// effects. An archive that no table lists gets none.
void CheckBusWithoutEffect()
{
    struct Row
    {
        const char* row;
        std::string_view archive_sha1;
        std::string_view label;
    };
    const Row kRows[] = {
        {"Majora's Mask 3D", kMajorasMask3D, ""},
        {"Warrior's Way", kWarriorsWay, ""},
        {"Flower Town's sound test", kFlowerTown, "SOUNDLIST_TITLE"},
        {"New Leaf", kNewLeaf, ""},
        {"Happy Home Designer", kHappyHomeDesigner, ""},
    };
    for (const Row& row : kRows)
    {
        const std::optional<Cc91Effect> effect = cc91::Cc91EffectOf(row.archive_sha1, row.label, kArchiveEffects);
        Check(effect && effect->start_preset == 0 && effect->times.empty(),
              std::string(row.row) + ": a bus without the effect");
    }

    Check(!cc91::Cc91EffectOf(kUnknown, "", kArchiveEffects), "an archive that no table lists gets no effect");
}

// EffectTime measures a chain once and gives the same time again. A chain with an effect of the firmware, and an empty
// chain, have none. A delay without feedback gets value 0.
void CheckEffectTime()
{
    snd::AuxEffect reverb;
    reverb.kind = snd::AuxEffect::Kind::kNwSndReverb;
    snd::AuxEffect firmware;
    firmware.kind = snd::AuxEffect::Kind::kFirmwareReverb;
    snd::AuxEffect echo;
    echo.kind = snd::AuxEffect::Kind::kDelay;
    echo.delay.feedback = 0;

    const std::vector<snd::AuxEffect> one = {reverb};
    const std::optional<double> first = cc91::EffectTime(one);
    const std::optional<double> again = cc91::EffectTime(one);
    const std::vector<snd::AuxEffect> with_firmware = {reverb, firmware};
    const std::vector<snd::AuxEffect> single_echo = {echo};
    const std::optional<double> echo_time = cc91::EffectTime(single_echo);

    Check(first && again && *first == *again, "a chain's time, measured once");
    Check(!cc91::EffectTime(with_firmware), "a chain with the firmware's reverb has no time");
    Check(!cc91::EffectTime({}), "an empty chain has no time");
    Check(echo_time && seqlib::midi::ReverbTimeValue(*echo_time) == 0, "a delay without feedback gets value 0");
}

} // namespace

int main()
{
    const auto tests = []
    {
        CheckGamesTimes();
        CheckFirmwareEffectsHaveNoTime();
        CheckBusWithoutEffect();
        CheckEffectTime();
    };

    return xsflib::testing::RunTest("sequence_export_ctr_effects", tests);
}
