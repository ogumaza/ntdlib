// SPDX-License-Identifier: MIT

// Tests of the effects on bus A whose sends CC91 takes (sequence_export/steps/bus_a_effects.h): the chain that a sound
// gets, and the effect of a sound without one, on a console's effects of a test.

#include <cstdint>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/steps/bus_a_effects.h"

namespace console
{

// An effect of a console of the test: its bus, a name, and the sounds that it is set up for (all where empty).
struct Setup
{
    int bus = 0;
    int name = 0;
    std::vector<uint32_t> sounds;
};

// The effects of `setups` that the sound with index `sound` gets, in order: those that list it, or those for every
// sound where none lists it. EffectsOnBusA finds it by the type of its argument.
std::vector<Setup> EffectsFor(const std::vector<Setup>& setups, uint32_t sound)
{
    std::vector<Setup> listed;
    std::vector<Setup> everyone;
    for (const Setup& setup : setups)
    {
        if (setup.sounds.empty())
        {
            everyone.push_back(setup);
        }

        for (uint32_t listed_sound : setup.sounds)
        {
            if (listed_sound == sound)
            {
                listed.push_back(setup);
            }
        }
    }

    return listed.empty() ? everyone : listed;
}

} // namespace console

namespace
{

using ntdlib::sequence_export::steps::BusAEffects;
using ntdlib::sequence_export::steps::EffectsOnBusA;
using xsflib::testing::Check;

bool OnBusA(const console::Setup& setup)
{
    return setup.bus == 0;
}

// Each kind of sound: a game without effects, a sound with a chain on bus A, a sound that plays through other sounds'
// effects, and a bus without effects.
void CheckEachKindOfSound()
{
    const std::vector<console::Setup> none;
    const std::vector<console::Setup> chain = {{.bus = 0, .name = 1}, {.bus = 1, .name = 2}, {.bus = 0, .name = 3}};
    const std::vector<console::Setup> some_sounds = {{.bus = 0, .name = 1, .sounds = {5}}};
    const std::vector<console::Setup> bus_b = {{.bus = 1, .name = 1}};

    const BusAEffects<console::Setup> unknown = EffectsOnBusA(none, 0, OnBusA);
    const BusAEffects<console::Setup> both = EffectsOnBusA(chain, 0, OnBusA);
    const BusAEffects<console::Setup> listed = EffectsOnBusA(some_sounds, 5, OnBusA);
    const BusAEffects<console::Setup> elsewhere = EffectsOnBusA(some_sounds, 0, OnBusA);
    const BusAEffects<console::Setup> without = EffectsOnBusA(bus_b, 0, OnBusA);

    Check(unknown.chain.empty() && unknown.effect.times.empty() && unknown.effect.start_preset == -1 &&
              unknown.effect.name == "the effect on bus A",
          "a game without effects gives an effect without a time");
    Check(both.chain.size() == 2 && both.chain[0].name == 1 && both.chain[1].name == 3 &&
              both.effect.name == "the effect on bus A",
          "the chain on bus A, in the game's order, without the other bus's effect");
    Check(listed.chain.size() == 1 && listed.chain[0].name == 1, "a sound that an effect lists gets it");
    Check(elsewhere.chain.empty() && elsewhere.effect.start_preset == -1,
          "a sound that plays through other sounds' effects gives an effect without a time");
    Check(without.chain.empty() && without.effect.start_preset == 0, "a bus without any effect sends nothing");
}

} // namespace

int main()
{
    const auto tests = []
    {
        CheckEachKindOfSound();
    };

    return xsflib::testing::RunTest("sequence_export_bus_a_effects", tests);
}
