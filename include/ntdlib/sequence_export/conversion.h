// SPDX-License-Identifier: MIT

// The steps of a sequence's conversion around a program's performer and its SoundFont and SFZ builders. Each step takes
// the program's Conversion: a struct with the fields that the frame reads (frame.h). Its `performance` is a
// PerformanceBase. `midi` and `sf2` hold the files, `samples` the SoundFont's number of samples, `channels` the number
// of MIDI channels used, and `warnings` the conversion's warnings.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include "seqlib/midi/performance.h"
#include "seqlib/midi/performance_writer.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/writer.h"
#include "seqlib/sfz/track_file.h"
#include "xsflib/binary.h"

#include "ntdlib/sequence_export/linear_pan.h"

namespace ntdlib::sequence_export
{

// The start of the warning of a conversion that attenuates the SoundFont's regions louder than volume 127. A caller
// finds the warning by these words, never by a copy of them.
inline constexpr std::string_view kLoudRegionWarning = "region volume exceeds 127";

// A program's Conversion with a performance of type `P`, a PerformanceBase with the program's presets. A conversion
// that writes its levels by the linear law of a LevelLaw gives `track_levels`: the highest level of each track of the
// MIDI file, by the track's place in the file (TrackLevels). A level above 1 is louder than one channel of the mixer
// plays. The other conversions leave it empty.
template <typename P>
struct ConversionOf
{
    P performance;
    std::vector<uint8_t> midi;
    std::vector<uint8_t> sf2;
    seqlib::sfz::Instruments sfz;
    std::size_t samples = 0; // SoundFont samples
    int channels = 0;        // MIDI channels used
    std::vector<std::string> warnings;
    std::vector<double> track_levels;
};

// Writes the MIDI file of `c.performance`, titled `title`, with `options`, and notes how many channels it uses. Counts
// the notes that the writer cut short among the performance's approximations. Returns the writer's report.
template <typename Conversion>
seqlib::midi::MidiReport WriteMidiFile(Conversion& c, const std::string& title,
                                       const seqlib::midi::MidiOptions& options = {})
{
    seqlib::midi::MidiReport midi;
    c.midi = seqlib::midi::WriteMidi(c.performance, title, midi, options);
    c.channels = midi.channels;
    if (midi.cut_notes)
    {
        c.performance.approximations["overlapping same-key notes cut short (all MIDI channels in use)"] +=
            midi.cut_notes;
    }

    return midi;
}

// Gives `sf` its INFO fields and writes it, and notes how many samples it holds. INAM is `title`, at most 255 bytes,
// ICMT is `comment`, at most 65,534 bytes, and ISFT is `program`. With their terminating zeros, the format allows 256
// and 65,536 bytes.
template <typename Conversion>
void WriteSoundFont(Conversion& c, seqlib::sf2::SoundFont& sf, const std::string& title, const std::string& comment,
                    const std::string& program)
{
    sf.info.push_back({"INAM", title.substr(0, 255)});
    sf.info.push_back({"ICMT", comment.substr(0, 65534)});
    sf.info.push_back({"ISFT", program});
    c.samples = sf.samples.size();
    c.sf2 = seqlib::sf2::Write(sf);
}

// The attenuation that every zone of a SoundFont takes when its loudest zone plays at `loudest` (see
// CutAboveFullLevel), and the message that reports it. The message is empty for a cut under 0.5 cB.
struct LevelCut
{
    double centibels = 0.0;
    std::string message;
};

inline LevelCut LevelCutOf(double loudest)
{
    constexpr double kLeastReportedCut = 0.5;
    LevelCut cut;
    if (loudest > 1.0)
    {
        cut.centibels = 200.0 * std::log10(loudest);
    }
    if (cut.centibels >= kLeastReportedCut)
    {
        char what[160];
        std::snprintf(what, sizeof(what),
                      "instrument volume above full level (SoundFont attenuated by %.1f dB; SFZ keeps the level)",
                      cut.centibels / 10.0);
        cut.message = what;
    }

    return cut;
}

// The attenuation in centibels that every zone of the SoundFont of a sequence takes when the loudest zone plays at
// `loudest`, an amplitude where 1 is full level. SoundFont zones can't amplify their samples. The same attenuation in
// every zone keeps their balance. Where the zones take 0.5 cB or more, `c.performance` records the approximation. The
// report gives the attenuation in tenths of a decibel. A smaller one would read 0.0 dB. The SFZ files keep the levels.
// A zone at full level or below takes none.
template <typename Conversion>
double CutAboveFullLevel(Conversion& c, double loudest)
{
    const LevelCut cut = LevelCutOf(loudest);
    if (!cut.message.empty())
    {
        c.performance.approximations[cut.message] = seqlib::midi::NoteCount(c.performance);
    }

    return cut.centibels;
}

// Collects the conversion's warnings in the order that PrintConversion prints them: those of the MIDI writer, the
// SoundFont builder, the banks, then the performer.
template <typename Conversion>
void CollectWarnings(Conversion& c, const seqlib::midi::MidiReport& midi, const std::vector<std::string>& builder,
                     const std::vector<std::string>& banks)
{
    c.warnings = midi.warnings;
    c.warnings.insert(c.warnings.end(), builder.begin(), builder.end());
    c.warnings.insert(c.warnings.end(), banks.begin(), banks.end());
    c.warnings.insert(c.warnings.end(), c.performance.warnings.begin(), c.performance.warnings.end());
}

// The step of the pans in the presets' keys (KeyTrackPan) at which a sequence's SoundFont `sf` fits the format's
// limits. A preset for each pan that a strike's tick leaves can pass them. `attempt(step)` performs the sequence with
// the step and builds `sf`, the conversion's other files and its warnings in `warnings`. It returns whether a preset's
// key takes a pan off the centre. The step starts at `step` and doubles while `sf` passes the limits and a key takes a
// pan off the centre, up to kWidestPanStep, where every key takes the centre. A wider step than `step` then adds a
// warning to `warnings`. Returns the step of the last attempt.
template <typename Attempt>
int SettlePanStep(int step, const seqlib::sf2::SoundFont& sf, const Attempt& attempt,
                  std::vector<std::string>& warnings)
{
    int settled = step;
    while (attempt(settled) && !seqlib::sf2::FitsWriteLimits(sf) && settled < kWidestPanStep)
    {
        settled = std::min(std::max(settled, 1) * 2, kWidestPanStep);
    }
    if (settled > std::max(step, 1))
    {
        const std::string kWhat =
            "a preset for each pan doesn't fit in a SoundFont. The presets use the pans rounded to "
            "steps of ";
        warnings.push_back(kWhat + std::to_string(settled));
    }

    return settled;
}

// Runs `convert` and returns its Conversion. `errors` lists the errors that the input's reader has collected, and the
// ones from `reported` on are new since the last conversion. A conversion that succeeds adds the new errors to its
// warnings. A conversion that fails throws FormatError with the new errors added to its message, each after "; ". It
// rethrows a failure unchanged when there are no new errors. Either way, `reported` moves to the end of `errors`. The
// next conversion then doesn't report them again.
template <typename Convert>
auto ConvertReportingErrors(const std::vector<std::string>& errors, std::size_t& reported, Convert&& convert)
    -> decltype(convert())
{
    decltype(convert()) c;
    try
    {
        c = convert();
    }
    catch (const std::exception& e)
    {
        if (reported == errors.size())
        {
            throw;
        }

        std::string message = e.what();
        for (; reported < errors.size(); reported++)
        {
            message += "; " + errors[reported];
        }
        throw xsflib::FormatError(message);
    }

    for (; reported < errors.size(); reported++)
    {
        c.warnings.push_back(errors[reported]);
    }

    return c;
}

} // namespace ntdlib::sequence_export
