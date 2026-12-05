// SPDX-License-Identifier: MIT

// The instruments of a module's conversion: each is a sample as a note plays it, from a given point.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

#include "seqlib/sf2/presets.h"
#include "seqlib/sf2/soundfont.h"

#include "ntdlib/sequence_export/steps/soundfont_parts.h"

namespace ntdlib::sequence_export::steps
{

// The instruments of a module's conversion. `Played` is a caller's record of a sample as a note plays it. It's
// ordered, and it has the point that the note starts from in its field `offset`. Instruments become SoundFont presets,
// numbered in order of first use.
template <typename Played>
class ModuleInstruments
{
public:
    // A set whose presets name each sample by its number with `digits` digits or more.
    explicit ModuleInstruments(int digits) : digits_(digits)
    {
    }

    // Returns the program of `sample`, number `number` in its module, adding it if it's new. Programs from 128 on go in
    // the banks after the first.
    int Program(const Played& sample, int number)
    {
        return programs_.try_emplace(sample, Instrument{number, int(programs_.size())}).first->second.program;
    }

    // Returns the number in its module of each program's sample, in the programs' order.
    std::vector<int> Numbers() const
    {
        std::vector<int> numbers(programs_.size());
        for (const auto& [played, inst] : programs_)
        {
            numbers[size_t(inst.program)] = inst.number;
        }

        return numbers;
    }

    // Returns the SoundFont of the instruments, a `File`: seqlib's SoundFont or a type derived from it.
    // `make_sample(sample, name)` returns the SoundFont sample of `sample` played from its first point. The instruments
    // of every start point of a sample share it. A preset's name is "Sample" and the sample's number, with "+" and the
    // point for a note that starts within the sample.
    template <typename File = seqlib::sf2::SoundFont, typename MakeSample>
    File Build(const MakeSample& make_sample) const
    {
        namespace sf2 = seqlib::sf2;
        File f;
        std::map<Played, int> samples;
        for (const auto& [played, inst] : programs_)
        {
            char name[32];
            std::snprintf(name, sizeof name, "Sample %0*d", digits_, inst.number);

            // The SoundFont's sample. The instruments of every start point share it.
            Played whole = played;
            whole.offset = 0;
            auto it = samples.find(whole);
            if (it == samples.end())
            {
                f.samples.push_back(make_sample(whole, name));
                it = samples.emplace(whole, int(f.samples.size()) - 1).first;
            }

            // A note that starts within the sample starts its zone there.
            sf2::Zone z;
            z.generators.push_back(sf2::Generator::Range(sf2::kKeyRange, 0, 127));
            if (played.offset)
            {
                z.generators.push_back(sf2::Generator::Value(sf2::kStartAddrsOffset, int(played.offset % 32768)));
                if (played.offset >= 32768)
                {
                    z.generators.push_back(
                        sf2::Generator::Value(sf2::kStartAddrsCoarseOffset, int(played.offset / 32768)));
                }

                std::snprintf(name, sizeof name, "Sample %0*d +%u", digits_, inst.number, unsigned(played.offset));
            }

            z.generators.push_back(
                sf2::Generator::Value(sf2::kSampleModes, Looped(f.samples[size_t(it->second)]) ? 1 : 0));
            z.generators.push_back(sf2::Generator::Value(sf2::kSampleId, it->second));
            f.instruments.push_back(MakeInstrument(name, {z}));
            f.presets.push_back(sf2::InstrumentPreset(name, uint16_t(inst.program / 128), uint16_t(inst.program % 128),
                                                      uint16_t(f.instruments.size() - 1)));
        }

        return f;
    }

private:
    struct Instrument
    {
        int number = 0;
        int program = 0;
    };

    int digits_;
    std::map<Played, Instrument> programs_;
};

} // namespace ntdlib::sequence_export::steps
