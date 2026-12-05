// SPDX-License-Identifier: MIT

// nw::snd's effect classes on AX's aux buses (FxReverbHi, FxReverbStd, FxChorus and FxDelay), run on the models of the
// system library's effects in cafe/axfx. Each function's comment gives the address of the routine it follows in Animal
// Crossing: amiibo Festival's executable.
//
// A game makes an effect, sets its parameters and appends it to a bus. The class's SetParam converts the parameters
// into the library's. SoundSystem::AppendEffect runs the class's Initialize. Initialize calls the library's Init.
// AppendEffect appends the effect only if Init succeeds. The first effect on a bus registers HardwareManager's aux
// callback (AuxCallbackFunc, 0x022980C8) with AX, and sets the bus's return volume to 0x8000 (AppendEffect,
// 0x022983CC). In each frame, the callback runs the bus's effects in the order that the game appended them. Each
// class's UpdateBuffer (for FxDelay, 0x022B0F2C) passes the library's callback the bus's first three channels.
// UpdateBuffer does nothing while the device mixes for Dolby Pro Logic II.
//
// Nintendo Land appends two classes that its code defines (nintendo_land::Reverb and nintendo_land::Delay) in the same
// way. Their UpdateBuffer has no test of the mode.

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>

#include "ntdlib/cafe/ax/system.h"
#include "ntdlib/cafe/axfx/axfx.h"
#include "ntdlib/cafe/axfx/chorus.h"
#include "ntdlib/cafe/axfx/delay.h"
#include "ntdlib/cafe/axfx/reverb_hi.h"
#include "ntdlib/cafe/axfx/reverb_std.h"
#include "ntdlib/cafe/snd/effect_setup.h"
#include "ntdlib/cafe/snd/nintendo_land_effects.h"
#include "ntdlib/cafe/snd/util.h"

namespace ntdlib::cafe::snd
{

// The conversions of the classes' SetParam: the parameter structure's words, at least EffectParamWords(type) of them,
// into the library's parameters. busIn and busOut are always null, and the send gain is 0.
axfx::ReverbHiExp::Params ReverbHiParams(std::span<const uint32_t> words);   // FxReverbHi, 0x022B1B3C
axfx::ReverbStdExp::Params ReverbStdParams(std::span<const uint32_t> words); // FxReverbStd, 0x022B151C
axfx::ChorusExp::Params ChorusParams(std::span<const uint32_t> words);       // FxChorus, 0x022B0FB0
axfx::DelayExp::Params DelayParams(std::span<const uint32_t> words);         // FxDelay, 0x022B09B0

// The effects on one aux bus, in the order that the game appended them, and the bus's callback (AuxCallbackFunc).
class BusEffects
{
public:
    // The class's Initialize: the library's Init at `rate` with the parameters that SetParam converts. AppendEffect
    // appends the effect only if Init succeeds. Returns whether the effect of `setup` was appended. An effect with
    // fewer than EffectParamWords(setup.type) parameters isn't.
    bool Append(const EffectSetup& setup, uint32_t rate);

    bool Empty() const
    {
        return models_.empty();
    }

    // Each effect's UpdateBuffer in turn, on the bus's first three channels. nw::snd's effects skip the frame where
    // `skip_dpl2` is set: their device mixes for Dolby Pro Logic II.
    void Process(const axfx::Buffers& frame, uint32_t samples, bool skip_dpl2);

private:
    using Model = std::variant<axfx::ReverbHiExp, axfx::ReverbStdExp, axfx::ChorusExp, axfx::DelayExp,
                               nintendo_land::Reverb, nintendo_land::Delay>;

    std::vector<Model> models_;
};

// The effects of one sound, on the aux buses of `system`. The effects are set up and appended when the object is made,
// and taken off the buses when it's destroyed.
class Effects
{
public:
    // Sets up `setups` in order, at the rate of the renderer that `system` started with. An effect whose Init fails
    // isn't appended. nw::snd's effects skip their frames on a device whose mode in `modes` (the TV's, then the
    // GamePad's) is Dolby Pro Logic II.
    Effects(ax::System& system, const std::vector<EffectSetup>& setups, const std::array<OutputMode, 2>& modes);

    Effects(const Effects&) = delete;
    Effects& operator=(const Effects&) = delete;

    ~Effects();

    // Whether any effect is on a bus.
    bool Any() const
    {
        return !buses_.empty();
    }

    // A copy of the effects' state between frames, their delay lines included. A snapshot can only go back into the
    // Effects that saved it.
    struct Snapshot;

    Snapshot Save() const;
    void Restore(const Snapshot& snapshot);

private:
    // A bus with effects: the device, the bus, whether nw::snd's effects skip their frames, and the effects.
    struct Bus
    {
        ax::System::Device device = ax::System::Device::kTv;
        int bus = 0;
        bool skip = false;
        BusEffects effects;
    };

    // The callback of `bus` (AuxCallbackFunc).
    static void Run(Bus& bus, std::span<int32_t* const> channels, uint32_t samples);

    ax::System* system_;
    std::vector<Bus> buses_;
};

struct Effects::Snapshot
{
    std::vector<BusEffects> buses; // in the order of the Effects' buses
};

} // namespace ntdlib::cafe::snd
