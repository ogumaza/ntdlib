// SPDX-License-Identifier: MIT

#include "ntdlib/krawall/instruments.h"

#include <cstdint>
#include <optional>

#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"

namespace ntdlib::krawall
{
namespace
{

// C-4, from C-0.
constexpr uint32_t kC4 = 48;

// The header of sample `number` of the game's table, or 0.
uint32_t SampleHeader(xsflib::MappedBytes image, const PlayerInfo& info, int number)
{
    if (!info.samples || number < 0 || !image.Contains(info.samples + 4 * uint32_t(number), 4))
    {
        return 0;
    }

    const uint32_t header = image.U32(info.samples + 4 * uint32_t(number));
    return image.Contains(header, kSamplePoints) ? header : 0;
}

// The address of XM instrument `instrument`, from 1, of `module`, or 0.
uint32_t InstrumentAddress(xsflib::MappedBytes image, const PlayerInfo& info, const ModuleInfo& module,
                           uint16_t instrument)
{
    const uint32_t index = uint16_t(instrument - 1);
    uint32_t address = 0;
    if (module.instruments_at)
    {
        address = module.instruments_at + kInstrumentSize * index;
    }
    else if (info.instruments && image.Contains(info.instruments + 4 * index, 4))
    {
        address = image.U32(info.instruments + 4 * index);
    }

    return image.Contains(address, 2 * uint32_t(kInstrumentNotes)) ? address : 0;
}

} // namespace

std::optional<Sample> ReadSample(xsflib::MappedBytes image, const PlayerInfo& info, int number)
{
    const uint32_t header = SampleHeader(image, info, number);
    if (!header)
    {
        return std::nullopt;
    }

    Sample s;
    s.header = header;
    s.data = header + kSamplePoints;
    s.end = SampleEnd(image, info.build, header);
    if (s.end < s.data || !image.Contains(s.data, s.end - s.data))
    {
        return std::nullopt;
    }

    s.loop = image.U8(header + kSampleLoop);
    s.loop_length = image.U32(header + kSampleLoopLength);
    s.fine_tune = image.S8(header + kSampleFineTune);
    s.relative_note = image.S8(header + kSampleRelativeNote);
    s.volume = image.U8(header + kSampleVolume);
    s.pan = image.S8(header + kSamplePan);
    s.interpolate = image.U8(header + kSampleInterpolate) == 1;
    const uint32_t period = AmigaPeriod(image, info, kC4, s.fine_tune);
    s.rate = period ? uint32_t(kAmigaClock) / period : 0;
    return s;
}

std::optional<Instrument> ReadInstrument(xsflib::MappedBytes image, const PlayerInfo& info, const ModuleInfo& module,
                                         uint16_t instrument)
{
    if (instrument == 0)
    {
        return std::nullopt;
    }

    Instrument out;
    if (!module.instruments)
    {
        if (!SampleHeader(image, info, instrument - 1))
        {
            return std::nullopt;
        }

        out.regions.push_back({1, kInstrumentNotes, instrument - 1});
        return out;
    }

    out.address = InstrumentAddress(image, info, module, instrument);
    if (!out.address)
    {
        return std::nullopt;
    }

    for (int note = 1; note <= kInstrumentNotes; note++)
    {
        const int sample = image.U16(out.address + 2 * uint32_t(note - 1));
        if (!out.regions.empty() && out.regions.back().sample == sample)
        {
            out.regions.back().last = note;
        }
        else
        {
            out.regions.push_back({note, note, sample});
        }
    }

    return out;
}

std::optional<Lookup> LookUpInstrument(xsflib::MappedBytes image, const PlayerInfo& info, const ModuleInfo& module,
                                       uint16_t instrument, uint8_t note)
{
    if (instrument == 0 || note == 0 || note > kInstrumentNotes)
    {
        return std::nullopt;
    }

    Lookup lookup;
    if (module.instruments)
    {
        lookup.instrument = InstrumentAddress(image, info, module, instrument);
        if (!lookup.instrument)
        {
            return std::nullopt;
        }

        lookup.sample = image.U16(lookup.instrument + 2 * uint32_t(note - 1));
    }
    else
    {
        lookup.sample = instrument - 1;
    }

    lookup.header = SampleHeader(image, info, lookup.sample);
    if (!lookup.header)
    {
        return std::nullopt;
    }

    // The player adds the sample's relative note to the note in a byte.
    lookup.key = uint8_t(note - 1 + image.U8(lookup.header + kSampleRelativeNote));
    return lookup;
}

} // namespace ntdlib::krawall
