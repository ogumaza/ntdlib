// SPDX-License-Identifier: MIT

// The Switch's part of the length analysis of a sequence sound (ntdlib/nwsnd/length_model.h): the model is an
// ArchiveModel, and its frames last 5 ms. The output is what the renderer rendered in the frame. The effects ring as
// the engine says (Engine::EffectsRinging). The renderer's delay and reverb can keep the output at -1 for ever. With an
// effect that the renderer runs, the effects therefore ring until the output has had no sound for a second and the
// longest delay of a bus. Without one, they ring until the output is silence.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "xsflib/rip/length.h"

#include "ntdlib/nwsnd/length_model.h"
#include "ntdlib/nx/atk/engine.h"
#include "ntdlib/nx/atk/low_level_voice.h"

namespace ntdlib::nx::atk
{

struct LengthConsole
{
    using Model = ArchiveModel;

    static constexpr double kFrameMs = 1000.0 * Model::kFrameSamples / Model::kSampleRate;

    static std::span<const int16_t> Output(const Model& model)
    {
        return model.renderer.DeviceOutput();
    }

    static bool Ringing(const Model& model)
    {
        return model.engine->EffectsRinging();
    }

    static std::size_t VoiceCount(const Model& model)
    {
        return model.engine->LowLevelVoices().All().size();
    }

    static xsflib::rip::VoicePlace Voice(const Model& model, std::size_t index)
    {
        const LowLevelVoice& voice = model.engine->LowLevelVoices().All()[index];
        return {voice.IsPlaying(), voice.Loops(), voice.PlayPosition()};
    }
};

} // namespace ntdlib::nx::atk
