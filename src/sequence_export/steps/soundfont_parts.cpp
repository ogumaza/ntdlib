// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/steps/soundfont_parts.h"

#include <string>
#include <utility>
#include <vector>

#include "seqlib/sf2/presets.h"
#include "seqlib/sf2/soundfont.h"

namespace ntdlib::sequence_export::steps
{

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
