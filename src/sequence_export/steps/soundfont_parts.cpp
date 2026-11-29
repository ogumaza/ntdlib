// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/steps/soundfont_parts.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/sf2/presets.h"
#include "seqlib/sf2/soundfont.h"

namespace ntdlib::sequence_export::steps
{

void LengthenLoop(sf2::Sample& s)
{
    const uint32_t length = s.loop_end - s.loop_start;
    while (s.loop_end - s.loop_start < kMinLoop)
    {
        for (uint32_t i = 0; i < length; i++)
        {
            s.data.push_back(s.data[s.loop_start + i]);
        }

        s.loop_end += length;
    }
}

void AddLoopGuard(sf2::Sample& s)
{
    for (uint32_t i = 0; i < kLoopGuard; i++)
    {
        s.data.push_back(s.data[s.loop_start + i % (s.loop_end - s.loop_start)]);
    }
}

sf2::Preset MakePreset(const std::string& name, uint16_t bank, uint16_t program, int instrument)
{
    sf2::Preset preset;
    preset.name = name;
    preset.bank = bank;
    preset.program = program;
    preset.zones = {{{sf2::Generator::Value(sf2::kInstrument, instrument)}, {}}};

    return preset;
}

int PresetInstrument(const sf2::Preset& preset)
{
    return preset.zones.at(0).generators.at(0).amount;
}

sf2::Instrument MakeInstrument(const std::string& name, std::vector<sf2::Zone> zones)
{
    sf2::Zone global;
    global.modulators.assign(sf2::kGlobalZoneModulators.begin(), sf2::kGlobalZoneModulators.end());
    zones.insert(zones.begin(), std::move(global));

    return {name, std::move(zones)};
}

} // namespace ntdlib::sequence_export::steps
