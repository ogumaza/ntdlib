// SPDX-License-Identifier: MIT

// The effects that a game puts on AX's aux buses through NW4R SND: each one's bus, its class and the parameters that
// the game's code gives the class's SetParam. A player of a sound archive gives them in place of the game's code.

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

#include "ntdlib/rvl/ax/pb.h"
#include "ntdlib/rvl/snd/arrangement.h"

namespace ntdlib::rvl::snd
{

// NW4R SND's effect classes. The parameters are words of the class's parameter structure, in order: floats as their
// bits, and the 2008 reverb's two modes as integers.
enum class EffectType : uint8_t
{
    // FxReverbHi of 2006 and 2007: preDelayTime, fusedTime, coloration, damping, crossTalk, outGain.
    kReverbHi = 1,

    // FxReverbHi of 2008: those six, then earlyMode, preDelayTimeMax, fusedMode, earlyGain, fusedGain.
    kReverbHi2008 = 2,

    // FxChorus: delayTime (ms), depth, rate (Hz).
    kChorus = 3,

    // FxDelay: delay (ms), feedback, outGain.
    kDelay = 4,

    // WarioWare: Smooth Moves' standard reverb: preDelay, time, coloration, damping, mix.
    kReverbStd = 5,

    // FxReverbStd of 2008 (Mario Kart Wii and Wii Music): preDelayTime, fusedTime, coloration, damping, outGain,
    // earlyMode, preDelayTimeMax, fusedMode, earlyGain, fusedGain.
    kReverbStd2008 = 6,

    // The Photo Channel 1.1's mood effect (axfx::PhotoMood), turned on: the mode that SetMode takes.
    kPhotoMood = 7,

    // FxChorus of 2009 (Pokémon Rumble): delayTime (ms), depth, rate (Hz), feedback, outGain.
    kChorus2009 = 8,

    // FxDelay of 2009 (Pokémon Rumble): delay (ms), feedback, outGain, maxDelay (ms), lpf.
    kDelay2009 = 9,
};

// The most words that a parameter structure has.
constexpr int kEffectParamWords = 11;

// The number of words in `type`'s parameter structure, or 0 for an unknown type.
constexpr int EffectParamWords(EffectType type)
{
    switch (type)
    {
    case EffectType::kReverbHi:
        return 6;
    case EffectType::kReverbHi2008:
        return 11;
    case EffectType::kChorus:
    case EffectType::kDelay:
        return 3;
    case EffectType::kReverbStd:
        return 5;
    case EffectType::kReverbStd2008:
        return 10;
    case EffectType::kPhotoMood:
        return 1;
    case EffectType::kChorus2009:
    case EffectType::kDelay2009:
        return 5;
    }

    return 0;
}

using EffectParams = std::array<uint32_t, kEffectParamWords>;

// The parameters of an effect whose parameter structure contains only floats, `values` in order, as their bits.
inline EffectParams FloatParams(std::initializer_list<float> values)
{
    EffectParams params{};
    std::size_t i = 0;
    for (const float value : values)
    {
        params.at(i++) = std::bit_cast<uint32_t>(value);
    }

    return params;
}

// The word of each parameter of a 2008 reverb whose place differs between FxReverbHi and FxReverbStd. Both classes
// start with preDelayTime, fusedTime, coloration and damping.
struct Reverb2008Words
{
    int out_gain;
    int early_mode;
    int pre_delay_time_max;
    int fused_mode;
    int early_gain;
    int fused_gain;
};

// The words of those parameters in kReverbHi2008 and kReverbStd2008. FxReverbHi's crossTalk is word 4.
constexpr Reverb2008Words kReverbHi2008Words = {
    .out_gain = 5, .early_mode = 6, .pre_delay_time_max = 7, .fused_mode = 8, .early_gain = 9, .fused_gain = 10};
constexpr Reverb2008Words kReverbStd2008Words = {
    .out_gain = 4, .early_mode = 5, .pre_delay_time_max = 6, .fused_mode = 7, .early_gain = 8, .fused_gain = 9};

// One effect on a bus. With no presets, the effect is set up as the sound starts, with `params`, for the sounds in
// `sounds`. An effect that lists no sounds is set up for every sound that no other effect without presets on its bus
// lists. A game that changes a bus's effect from scene to scene (Mario Kart Wii, Wii Music) has an effect for each
// setting, with the sounds of the scenes that use it.
//
// With presets, the bus starts without the effect. The sequences of `sounds` then pick a preset (WarioWare: Smooth
// Moves reads the variables of its music for this): in each AX frame, a value from 1 to the number of presets in the
// sequence's local variable 0, then 1, sets the preset with that number and appends the effect again, and 0 takes the
// bus's effects away. Other values change nothing. Other sounds leave the bus without the effect.
struct EffectSetup
{
    int bus = 0; // 0 A, 1 B, 2 C
    EffectType type = EffectType::kReverbHi;
    EffectParams params{};
    std::vector<EffectParams> presets;
    std::vector<uint32_t> sounds; // indices in the archive's sound table
};

// WarioWare: Smooth Moves, 0x80100e40: the preset that an effect with `count` presets has after `value`, from a local
// variable of the music, while it has `current`, 0 for none. A value from 1 to `count` picks that preset, and 0 takes
// the effects of the bus away. Other values change nothing.
inline int16_t PickedPreset(int16_t value, std::size_t count, int16_t current)
{
    return value >= 0 && static_cast<std::size_t>(value) <= count ? value : current;
}

// A sound index that no effect lists. A sound that no effect lists gets the effects that EffectsFor gives for it.
constexpr uint32_t kUnlistedSound = 0xffffffff;

// Whether `setup` lists `sound`.
inline bool ListsSound(const EffectSetup& setup, uint32_t sound)
{
    return std::find(setup.sounds.begin(), setup.sounds.end(), sound) != setup.sounds.end();
}

// Whether the variables of `sound` pick the presets of an effect in `setups`.
inline bool FollowsVariables(const std::vector<EffectSetup>& setups, uint32_t sound)
{
    const auto picks_presets = [sound](const EffectSetup& setup)
    {
        return !setup.presets.empty() && ListsSound(setup, sound);
    };
    return std::any_of(setups.begin(), setups.end(), picks_presets);
}

// Whether the game sets up `setups[index]` for `sound`. An effect with presets is always set up. The sounds that it
// lists are the ones whose variables pick a preset. An effect without presets is set up for the sounds that it lists.
// One that lists none is set up for every sound that no other effect without presets on its bus lists.
inline bool SetUpFor(const std::vector<EffectSetup>& setups, std::size_t index, uint32_t sound)
{
    const EffectSetup& setup = setups[index];
    if (!setup.presets.empty())
    {
        return true;
    }

    if (!setup.sounds.empty())
    {
        return ListsSound(setup, sound);
    }

    const auto takes_sound = [&setup, sound](const EffectSetup& other)
    {
        return other.presets.empty() && other.bus == setup.bus && ListsSound(other, sound);
    };
    return std::none_of(setups.begin(), setups.end(), takes_sound);
}

// The effects of `setups` that the game sets up for `sound` (see SetUpFor), in order.
inline std::vector<EffectSetup> EffectsFor(const std::vector<EffectSetup>& setups, uint32_t sound)
{
    std::vector<EffectSetup> found;
    for (std::size_t i = 0; i < setups.size(); i++)
    {
        if (SetUpFor(setups, i, sound))
        {
            found.push_back(setups[i]);
        }
    }

    return found;
}

// A send to an aux bus that the game sets on a sound (BasicSound::SetFxSend, Animal Crossing: City Folk). A send to
// kMainSendBus is the sound's send to the main mix instead (BasicSound::SetMainSend, the Photo Channel 1.1).
struct SoundSend
{
    uint32_t sound = 0; // the index in the archive's sound table
    int bus = 0;
    float send = 0.0f;
};

// The bus of a SoundSend to the main mix. The sound's main send adds to its tracks' main sends. Each track's main send
// is relative: 0 for a track at the full send. A main send of -1 therefore takes the sound out of the main mix.
constexpr int kMainSendBus = 3;

// The sends that the game sets on `sound`, by bus: 0 for a bus without one. Of two sends to one bus, the later counts.
inline std::array<float, ax::kAuxBusCount> SendsOf(const std::vector<SoundSend>& sends, uint32_t sound)
{
    std::array<float, ax::kAuxBusCount> found{};
    for (const SoundSend& send : sends)
    {
        if (send.sound == sound && send.bus >= 0 && send.bus < ax::kAuxBusCount)
        {
            found[static_cast<std::size_t>(send.bus)] = send.send;
        }
    }

    return found;
}

// The main send that the game sets on `sound`: 0 without one. Of two, the later counts.
inline float MainSendOf(const std::vector<SoundSend>& sends, uint32_t sound)
{
    float found = 0.0f;
    for (const SoundSend& send : sends)
    {
        if (send.sound == sound && send.bus == kMainSendBus)
        {
            found = send.send;
        }
    }

    return found;
}

// The settings of NW4R SND's SoundPlayer that a game moves for every sound on the player: the low-pass at +0x54 and the
// sends to aux buses A, B and C at +0x7c, +0x80 and +0x84. BasicSound::UpdateParam adds each to the sound's value
// (Skyward Sword HD's main, version 0, 0x100ef28). The low-pass then adds to the low-pass of each of the sound's tracks
// or channels, and each send to their send to its bus. The defaults are those of a player that the game leaves alone.
// A low-pass of -1 takes the filter's cutoff to its lowest.
struct SoundPlayerSettings
{
    float lpf = 0.0f;
    std::array<float, ax::kAuxBusCount> fx_sends{};
};

// Another state of a game in which some of its sounds play, such as the Photo Channel 1.1's moods and the Mii Channel's
// scenes. A player of the game's states plays each of the sounds once more in each variant, with the variant's effects
// and sends after the archive's (WithVariant). `name` names the state.
struct EffectVariant
{
    std::string name;
    std::vector<uint32_t> sounds = {};
    std::vector<EffectSetup> setups = {};
    std::vector<SoundSend> sends = {};

    // The arrangement that the sounds play in, if the variant has one. Its tracks replace the tracks that the archive's
    // effects give the sounds.
    std::optional<Arrangement> arrangement = {};
};

// The effects that a game puts on the aux buses for the sounds of one of its sound archives, and what it sets on some
// of those sounds as they start: sends to the buses, the volumes of the tracks that it silences and the values that it
// gives their variables. A player of the archive gives them in place of the game's code. `variants` holds the game's
// other states (EffectVariant).
struct ArchiveEffects
{
    std::vector<EffectSetup> setups = {};
    std::vector<SoundSend> sends = {};
    std::vector<SoundTracks> tracks = {};
    std::vector<SoundVariables> variables = {};
    std::vector<EffectVariant> variants = {};
};

// The effects of `effects` with those of `variant` added after them, and without variants. The result leaves out the
// tracks that `effects` gives the sounds of a variant with an arrangement.
inline ArchiveEffects WithVariant(const ArchiveEffects& effects, const EffectVariant& variant)
{
    ArchiveEffects found = effects;
    found.setups.insert(found.setups.end(), variant.setups.begin(), variant.setups.end());
    found.sends.insert(found.sends.end(), variant.sends.begin(), variant.sends.end());
    found.variants.clear();

    if (variant.arrangement)
    {
        const auto in_variant = [&variant](const SoundTracks& entry)
        {
            return std::find(variant.sounds.begin(), variant.sounds.end(), entry.sound) != variant.sounds.end();
        };
        std::erase_if(found.tracks, in_variant);
    }

    return found;
}

} // namespace ntdlib::rvl::snd
