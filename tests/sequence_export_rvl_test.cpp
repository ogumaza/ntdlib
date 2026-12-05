// SPDX-License-Identifier: MIT

// Tests of the effect behind CC91 in a conversion of a Wii game's archive (sequence_export/rvl/cc91_effects.h): which
// effect a sound gets from the game's effects, and the reverb time of an effect from a run of its model.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "seqlib/midi/reverb.h"
#include "xsflib/testing/check.h"

#include "ntdlib/rsar/formats.h"
#include "ntdlib/rvl/axfx/axfx.h"
#include "ntdlib/rvl/snd/effect_setup.h"
#include "ntdlib/rvl/snd/game_effects.h"
#include "ntdlib/rvl/snd/game_setups.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/rvl/cc91_effects.h"
#include "ntdlib/testing/rsar_files.h"

namespace
{

namespace cc91 = ntdlib::sequence_export::rvl;
namespace snd = ntdlib::rvl::snd;
using ntdlib::rvl::axfx::Build;
using ntdlib::rvl::snd::EffectSetup;
using ntdlib::rvl::snd::EffectType;
using ntdlib::sequence_export::Cc91Effect;
using xsflib::testing::Check;

// FxReverbHi with a fusedTime of `time` seconds: Wii Sports' menus have 3 s.
EffectSetup ReverbHi(float time)
{
    return {.bus = 0, .type = EffectType::kReverbHi, .params = snd::FloatParams({0.02f, time, 0.6f, 0.4f, 0.1f, 1.0f})};
}

void CheckEffectTimeFollowsTheParameter()
{
    // The model's RT60 is within two steps of General MIDI 2's Reverb Time of the effect's fusedTime: a fusedTime of
    // 3 s and of 1.2 s. The second call gives the time that the first measured.
    const std::optional<double> three =
        cc91::EffectTime(EffectType::kReverbHi, ReverbHi(3.0f).params, Build::kDecember2006);
    const std::optional<double> short_one =
        cc91::EffectTime(EffectType::kReverbHi, ReverbHi(1.2f).params, Build::kDecember2006);
    const std::optional<double> again =
        cc91::EffectTime(EffectType::kReverbHi, ReverbHi(3.0f).params, Build::kDecember2006);

    const auto near = [](std::optional<double> time, double parameter)
    {
        return time && std::abs(seqlib::midi::ReverbTimeValue(*time) - seqlib::midi::ReverbTimeValue(parameter)) <= 2;
    };
    Check(near(three, 3.0) && near(short_one, 1.2), "the time follows fusedTime");
    Check(again == three, "a second call gives the same time");
}

// The effect of each kind of sound that the Wii's effects give: an effect on bus A with its time, a bus without
// effects, and the presets that a sound picks or doesn't. steps::EffectsOnBusA's test covers the game without effects
// and the sound that plays through other sounds' effects.
void CheckEffectOfEachKindOfSound()
{
    snd::ArchiveEffects on_a;
    on_a.setups = {ReverbHi(3.0f)};
    snd::ArchiveEffects on_c;
    on_c.setups = {ReverbHi(3.0f)};
    on_c.setups[0].bus = 2;
    snd::ArchiveEffects presets;
    EffectSetup picked{.bus = 0, .type = EffectType::kReverbHi};
    picked.presets = {ReverbHi(3.0f).params, ReverbHi(1.2f).params};
    picked.sounds = {1};
    presets.setups = {picked};

    const Cc91Effect timed = cc91::Cc91EffectOf(on_a, 0, Build::kDecember2006);
    const Cc91Effect without = cc91::Cc91EffectOf(on_c, 0, Build::kDecember2006);
    const Cc91Effect picker = cc91::Cc91EffectOf(presets, 1, Build::kDecember2006);
    const Cc91Effect other = cc91::Cc91EffectOf(presets, 0, Build::kDecember2006);

    Check(timed.times.size() == 1 && timed.times[0].tick == 0 && timed.name == "the reverb on bus A",
          "the effect on bus A gives its time");
    Check(without.times.empty() && without.start_preset == 0, "a bus without any effect sends nothing");
    Check(picker.presets.size() == 2 && picker.presets[0] && picker.presets[1] && picker.start_preset == -1 &&
              picker.preset_rule == ntdlib::sequence_export::PresetRule::kLocalVariables,
          "a sound that picks the presets gets each one's time");
    Check(other.presets.size() == 2 && other.times.empty() && other.start_preset == -1 &&
              other.preset_rule == ntdlib::sequence_export::PresetRule::kNone,
          "a sound that picks none plays through the music before");
}

// Each `value` is the time that a run of the game's AX, NW4R SND and AXFX code gives for its sound: a sending piece
// cut to one note, played with and without its send to bus A. The model's time for the same sound is within two steps
// of it.
struct MeasuredRow
{
    const char* row;
    snd::GameEffects effects;
    const char* archive;
    const char* sound;
    Build build;
    int preset; // 0: the effect's time; from 1, that preset's time
    int value;
};

void CheckMeasuredRows()
{
    constexpr MeasuredRow kRows[] = {
        {"Wii Sports' menus", snd::WiiSportsEffects, "rp_common_sports.brsar", "SEQ_TEST", Build::kDecember2006, 0, 84},
        {"Wii Sports' golf", snd::WiiSportsEffects, "rp_gol_sound.brsar", "SEQ_TEST", Build::kDecember2006, 0, 46},
        {"Wii Sports' boxing", snd::WiiSportsEffects, "rp_box_sound.brsar", "SEQ_TEST", Build::kDecember2006, 0, 71},
        {"Wii Play", snd::WiiPlayEffects, "rp_pnp_sound.brsar", "SEQ_TEST", Build::kDecember2006, 0, 56},
        {"Smooth Moves' row 1", snd::SmoothMovesEffects, "sound_data_jp.brsar", "SEQ_TEST", Build::kOctober2006, 1, 83},
        {"Smooth Moves' row 2", snd::SmoothMovesEffects, "sound_data_jp.brsar", "SEQ_TEST", Build::kOctober2006, 2, 56},
        {"Smooth Moves' row 4", snd::SmoothMovesEffects, "sound_data_jp.brsar", "SEQ_TEST", Build::kOctober2006, 4, 84},
        {"Smooth Moves' row 6", snd::SmoothMovesEffects, "sound_data_jp.brsar", "SEQ_TEST", Build::kOctober2006, 6, 67},
        {"City Folk", snd::CityFolkEffects, "rv_forest.brsar", "SEQ_TEST", Build::kSeptember2008, 0, 9},
        {"Mario Kart Wii", snd::MarioKartEffects, "revo_kart.brsar", "SEQ_TEST", Build::kSeptember2008, 0, 84},
        {"Mario Kart Wii's courses", snd::MarioKartEffects, "revo_kart.brsar", "SE_CR_64S_TEST", Build::kSeptember2008,
         0, 84},
        {"Mario Kart Wii's menus", snd::MarioKartEffects, "revo_kart.brsar", "SEQ_O_SELECT_CH", Build::kSeptember2008,
         0, 84},
        {"Mario Kart Wii's ranking", snd::MarioKartEffects, "revo_kart.brsar", "SEQ_O_RANKING_CH",
         Build::kSeptember2008, 0, 57},
        {"Wii Music", snd::WiiMusicEffects, "rp_music_sound.brsar", "SEQ_TEST", Build::kSeptember2008, 0, 50},
        {"Wii Music's Mii Maestro", snd::WiiMusicEffects, "rp_music_sound.brsar", "RP_OCS_TEST", Build::kSeptember2008,
         0, 48},
    };

    // The archive has a sound for each set of sounds that a table names. A set with no sound in the archive would apply
    // to every sound. The sounds play on a music player and are read as a converter reads archives: Smooth Moves'
    // reverb follows the music.
    namespace files = ntdlib::testing::rsar_files;
    const std::vector<files::TableSound> sounds = {{"SEQ_TEST", 1, 0},
                                                   {"SE_CR_64S_TEST", 1, 0},
                                                   {"SEQ_O_SELECT_CH", 1, 0},
                                                   {"SEQ_O_RANKING_CH", 1, 0},
                                                   {"RP_OCS_TEST", 1, 0}};
    const ntdlib::rsar::SoundArchive archive =
        ntdlib::rsar::SoundArchive::Load(files::MakeSoundTable(sounds, {"PLAYER_BGM"}));
    for (const MeasuredRow& row : kRows)
    {
        const std::optional<uint32_t> sound = archive.FindSound(row.sound);
        if (!sound)
        {
            Check(false, std::string(row.row) + ": the archive has the sound");
            continue;
        }

        const Cc91Effect effect = cc91::Cc91EffectOf(row.effects(row.archive, archive), *sound, row.build);
        std::optional<double> time;
        if (row.preset == 0 && effect.times.size() == 1)
        {
            time = effect.times[0].seconds;
        }
        else if (row.preset > 0 && static_cast<std::size_t>(row.preset) <= effect.presets.size())
        {
            time = effect.presets[static_cast<std::size_t>(row.preset) - 1];
        }

        Check(time && std::abs(seqlib::midi::ReverbTimeValue(*time) - row.value) <= 2,
              std::string(row.row) + ": the model's time is within two steps of the game's");
        if (row.preset > 0)
        {
            Check(effect.preset_rule == ntdlib::sequence_export::PresetRule::kLocalVariables,
                  std::string(row.row) + ": the conversion follows the variables of the music");
        }
    }
}

// Pokémon Rumble's music picks the effects of the preset in the first user parameter of its sound. The archive is read
// with the default rules. A piece with preset 1 gets the reverb with a fusedTime of 3.0 s, one with preset 3 the
// reverb of 2.5 s: each within two steps of General MIDI 2's value of that time. A sound effect plays through the
// reverb of the music that plays with it, and its time isn't known.
void CheckPokemonRumblePicksItsPreset()
{
    namespace files = ntdlib::testing::rsar_files;
    const ntdlib::rsar::SoundArchive archive = ntdlib::rsar::SoundArchive::Load(files::MakeSoundTable(
        {{"BGM_FIELD", 1, 0}, {"BGM_BATTLE", 1, 0}, {"SE_HIT", 1, 1}}, {"PLAYER_BGM", "PLAYER_SE"}, {1, 3}));
    const snd::ArchiveEffects effects =
        snd::EffectsOfArchive(snd::GameEffectsOf(snd::kPokemonRumbleSha1), "Sound/waza_p.brsar", archive);
    const auto has_time = [&effects](uint32_t sound, double fused_time)
    {
        const Cc91Effect effect = cc91::Cc91EffectOf(effects, sound, Build::kSeptember2008);
        return effect.times.size() == 1 && std::abs(seqlib::midi::ReverbTimeValue(effect.times[0].seconds) -
                                                    seqlib::midi::ReverbTimeValue(fused_time)) <= 2;
    };
    const Cc91Effect hit = cc91::Cc91EffectOf(effects, 2, Build::kSeptember2008);

    Check(has_time(0, 3.0), "Pokémon Rumble's preset 1");
    Check(has_time(1, 2.5), "Pokémon Rumble's preset 3");
    Check(hit.times.empty() && hit.start_preset == -1, "Pokémon Rumble's sound effect");
}

} // namespace

int main()
{
    const auto tests = []
    {
        CheckEffectTimeFollowsTheParameter();
        CheckEffectOfEachKindOfSound();
        CheckMeasuredRows();
        CheckPokemonRumblePicksItsPreset();
    };

    return xsflib::testing::RunTest("sequence_export_rvl", tests);
}
