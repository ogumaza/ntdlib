// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/krawall/soundfont.h"

#include <cmath>
#include <cstdint>
#include <vector>

#include "seqlib/sf2/samples.h"
#include "seqlib/sf2/soundfont.h"
#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"

namespace ntdlib::sequence_export::krawall
{

using ntdlib::krawall::AmigaPeriod;
using ntdlib::krawall::kAmigaClock;
using ntdlib::krawall::kLibraryMixRate;
using ntdlib::krawall::kSampleFineTune;
using ntdlib::krawall::kSampleLoop;
using ntdlib::krawall::kSampleLoopLength;
using ntdlib::krawall::kSamplePoints;
using ntdlib::krawall::PlayerInfo;
using ntdlib::krawall::SampleEnd;
using xsflib::MappedBytes;
namespace sf2 = seqlib::sf2;

int InstrumentSet::Program(uint32_t sample, int index, uint32_t offset)
{
    return instruments_.Program({sample, offset}, index);
}

std::vector<int> InstrumentSet::Samples() const
{
    return instruments_.Numbers();
}

sf2::SoundFont InstrumentSet::Build(MappedBytes image, const PlayerInfo& info) const
{
    // The game's sample: 8-bit points, unsigned, from its header's end. A loop back and forth plays its points
    // backwards after them. The SoundFont's sample therefore loops over both.
    const auto make_sample = [&](const Played& played, const char* name)
    {
        const uint32_t header = played.sample;
        sf2::Sample s;
        s.name = name;
        s.sample_rate = SampleRate(image, info, header);
        s.original_key = uint8_t(kRootKey);

        const uint32_t data = header + kSamplePoints;
        const uint32_t end = SampleEnd(image, info.build, header);
        const uint32_t length = end > data && image.Contains(data, end - data) ? end - data : 0;
        for (uint32_t i = 0; i < length; i++)
        {
            s.data.push_back(int16_t((image.U8(data + i) - 128) * 256));
        }

        const uint32_t loop_length = image.U32(header + kSampleLoopLength);
        const uint8_t loop = image.U8(header + kSampleLoop);
        if (loop && loop_length > 0 && loop_length <= length)
        {
            s.loop_start = length - loop_length;
            if (loop == 2)
            {
                for (uint32_t i = 0; i < loop_length; i++)
                {
                    s.data.push_back(s.data[length - 1 - i]);
                }
            }

            s.loop_end = uint32_t(s.data.size());
            sf2::UnrollLoop(s, 0, 0, sf2::kMinLoop, sf2::kLoopPadding);
        }

        if (s.data.empty())
        {
            s.data.push_back(0);
        }

        return s;
    };

    return instruments_.Build(make_sample);
}

uint32_t SampleRate(MappedBytes image, const PlayerInfo& info, uint32_t sample)
{
    // C-4's period, scaled by the sample's fine tune, divides the clock of the Amiga's periods. That gives the rate at
    // the library's mix rate. The hardware plays the mix, and with it each sample, at the mix rate of `info`.
    const uint32_t period = AmigaPeriod(image, info, kRootNote, image.S8(sample + kSampleFineTune));
    const uint32_t library_rate = period ? uint32_t(kAmigaClock) / period : 8363;

    return uint32_t(std::lround(library_rate * info.mix_rate / kLibraryMixRate));
}

} // namespace ntdlib::sequence_export::krawall
