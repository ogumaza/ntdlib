// SPDX-License-Identifier: MIT

// Checks of a conversion's output for tests: a sequence's SFZ instruments, a sequence's conversion, every sequence of
// an archive, the order of a track's reverb sends, and a SoundFont zone's attenuation and volume LFO. It also holds
// the measures of a volume LFO in a render: the mean power of the changes of level, and a square's two levels. The MIDI
// files and SoundFonts are checked with seqlib's readers, and the WAV files with xsflib's.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/midi/performance.h"
#include "seqlib/midi/reader.h"
#include "seqlib/sf2/reader.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/wav.h"
#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/files.h"
#include "xsflib/wav.h"

#include "ntdlib/rsar/formats.h"
#include "ntdlib/sar/formats.h"
#include "ntdlib/sequence_export/convert.h"
#include "ntdlib/sequence_export/settings.h"

namespace ntdlib::testing
{

// Checks that SFZ files match the MIDI tracks named `track_names`, reference the sequence's WAV samples and keep loops
// within sample bounds. Returns an error, or an empty string on success. `Instruments` is sequence_export's
// SfzInstruments, or another type with the same `files` and `samples`.
template <typename Instruments>
std::string SfzProblem(const Instruments& sfz, const std::vector<std::string>& track_names)
{
    std::map<std::string, uint32_t> frames;
    for (const auto& s : sfz.samples)
    {
        // sequence_export writes each sample as a mono 16-bit file with seqlib's WavFile. A file passes only when
        // WavFile gives the same bytes for its samples and rate. Any other layout of the header and the chunks fails.
        xsflib::WavContents wav;
        try
        {
            wav = xsflib::ReadWav(s.wav);
        }
        catch (const xsflib::FormatError&)
        {
            return "broken WAV file " + s.name;
        }
        if (wav.channels.size() != 1 || seqlib::WavFile(wav.channels[0], wav.rate) != s.wav)
        {
            return "broken WAV file " + s.name;
        }

        frames[s.name] = static_cast<uint32_t>(wav.channels[0].size());
    }

    std::set<std::string> names, tracks;
    for (const auto& f : sfz.files)
    {
        names.insert(f.name);
    }
    for (std::size_t t = 1; t < track_names.size(); t++) // skip the conductor track
    {
        const std::string& track = track_names[t];
        tracks.insert(track.substr(0, track.find(" (layer")) + ".sfz");
    }
    if (names != tracks)
    {
        return std::to_string(names.size()) + " files for " + std::to_string(tracks.size()) + " tracks";
    }

    for (const auto& f : sfz.files)
    {
        std::istringstream lines(f.text);
        for (std::string line; std::getline(lines, line);)
        {
            if (!line.starts_with("<region> "))
            {
                continue;
            }

            std::map<std::string, std::string> opcodes;
            std::istringstream words(line.substr(9));
            for (std::string word; words >> word;)
            {
                opcodes[word.substr(0, word.find('='))] = word.substr(word.find('=') + 1);
            }

            const auto it = frames.find(opcodes["sample"]);
            if (it == frames.end())
            {
                return f.name + " plays a sample the sequence doesn't have: " + opcodes["sample"];
            }
            if (opcodes.count("loop_end"))
            {
                // SFZ's loop_start is 0 where a region leaves it out.
                const auto loop_start = opcodes.find("loop_start");
                const uint64_t start = loop_start == opcodes.end() ? 0 : std::stoull(loop_start->second);
                const uint64_t end = std::stoull(opcodes["loop_end"]);
                if (start >= end || end >= it->second)
                {
                    return f.name + " loops outside " + it->first;
                }
            }
        }
    }

    return "";
}

// The first problem of each file of a conversion, or an empty string where the file has none.
struct FileProblems
{
    std::string midi;
    std::string sf2;
    std::string sfz;
};

// Checks the files of a conversion: its MIDI file (seqlib::midi::Problems), its SoundFont (seqlib::sf2::Check) and its
// SFZ files (SfzProblem). The SFZ files are checked only when the MIDI file has no problem: their check reads its
// tracks' names. `Instruments` is as for SfzProblem.
template <typename Instruments>
FileProblems ProblemsOfFiles(const std::vector<uint8_t>& midi, const std::vector<uint8_t>& sf2, const Instruments& sfz)
{
    FileProblems problems;
    const std::vector<std::string> midi_problems = seqlib::midi::Problems(midi);
    const std::vector<std::string> sf2_problems = seqlib::sf2::Check(sf2);
    if (!midi_problems.empty())
    {
        problems.midi = midi_problems[0];
    }
    if (!sf2_problems.empty())
    {
        problems.sf2 = sf2_problems[0];
    }
    if (midi_problems.empty())
    {
        problems.sfz = SfzProblem(sfz, seqlib::midi::TrackNames(seqlib::midi::Read(midi)));
    }

    return problems;
}

// Checks sequence `name`'s conversion: its files (ProblemsOfFiles) and its frames. A tick's events go no later than the
// tick, and no earlier than the frame of the tick before. Reports each problem on stderr. Returns the number of failed
// checks. `Conversion` is sequence_export's Conversion, or another type with the same fields.
template <typename Conversion>
int CheckConversion(const Conversion& c, const std::string& name)
{
    int failures = 0;
    const FileProblems problems = ProblemsOfFiles(c.midi, c.sf2, c.sfz);
    if (!problems.midi.empty() || !problems.sf2.empty() || !problems.sfz.empty())
    {
        std::fprintf(
            stderr, "%s: midi %s, sf2 %s, sfz %s\n", name.c_str(), problems.midi.empty() ? "ok" : problems.midi.c_str(),
            problems.sf2.empty() ? "ok" : problems.sf2.c_str(), problems.sfz.empty() ? "ok" : problems.sfz.c_str());
        failures++;
    }

    const std::vector<double>& frames = c.performance.frame_ticks;
    for (std::size_t k = 0; k < frames.size(); k++)
    {
        if (frames[k] > static_cast<double>(k) || (k > 0 && frames[k] < frames[k - 1]))
        {
            std::fprintf(stderr, "%s: tick %zu's sound frame starts at tick %g\n", name.c_str(), k, frames[k]);
            failures++;
            break;
        }
    }

    return failures;
}

// Whether every part of `events` has a reverb send before its first note-on, in the order of the events.
inline bool ReverbBeforeNotes(const std::vector<seqlib::midi::TrackEvent>& events)
{
    std::set<uint8_t> sent;
    for (const seqlib::midi::TrackEvent& e : events)
    {
        if (e.kind == seqlib::midi::EventKind::kReverb)
        {
            sent.insert(e.part);
        }
        else if (e.kind == seqlib::midi::EventKind::kNoteOn && !sent.contains(e.part))
        {
            return false;
        }
    }

    return true;
}

namespace sequence_export_check_detail
{

// CheckArchive for either reader's archive.
template <typename Archive>
int CheckEverySequence(const Archive& archive, const sequence_export::Settings& settings, const std::string& program)
{
    int failures = 0;
    int sequences = 0;
    int looping = 0;
    for (uint32_t i = 0; i < archive.Sounds().size(); i++)
    {
        const auto& s = archive.Sounds()[i];
        if (s.type != decltype(s.type)::kSequence || archive.FileMissing(s.file_id))
        {
            continue;
        }

        sequences++;
        sequence_export::Conversion c;
        try
        {
            c = sequence_export::ConvertSequence(archive, i, {}, settings, program);
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "%s: %s\n", s.name.c_str(), e.what());
            failures++;
            continue;
        }

        failures += CheckConversion(c, s.name);
        if (c.performance.loop)
        {
            looping++;
        }
    }

    std::printf("archive: %d sequences, %d loop\n", sequences, looping);
    if (sequences == 0)
    {
        std::fprintf(stderr, "the archive has no sequences\n");
        failures++;
    }

    return failures;
}

} // namespace sequence_export_check_detail

// Converts every sequence of `archive` as `program` with `settings`, and checks each conversion (see CheckConversion).
// A sequence missing from a truncated archive can't be converted. The converter reports the missing sequence.
// CheckArchive leaves it out. Prints the number of sequences and of those that loop. Returns the number of failed
// checks. An archive with no sequences counts as one failed check.
inline int CheckArchive(const sar::SoundArchive& archive, const sequence_export::Settings& settings,
                        const std::string& program)
{
    return sequence_export_check_detail::CheckEverySequence(archive, settings, program);
}

// The same check for the Wii's `archive`. Its `settings` are those of the build of NW4R SND that plays it.
inline int CheckArchive(const rsar::SoundArchive& archive, const sequence_export::Settings& settings,
                        const std::string& program)
{
    return sequence_export_check_detail::CheckEverySequence(archive, settings, program);
}

// Reads the CSAR or FSAR archive at `path` with settings.archive, and checks it (see CheckArchive). An archive that
// can't be read is one failure.
inline int CheckArchiveFile(const std::string& path, const sequence_export::Settings& settings,
                            const std::string& program)
{
    std::vector<uint8_t> bytes;
    if (!xsflib::ReadFile(path, bytes) || bytes.empty())
    {
        std::fprintf(stderr, "can't read %s\n", path.c_str());
        return 1;
    }

    try
    {
        return CheckArchive(sar::SoundArchive::Load(std::move(bytes), settings.archive), settings, program);
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), e.what());
        return 1;
    }
}

// The main of a converter's archive check, <program>_test <archive><extension>. Checks the CSAR or FSAR archive that
// the one argument names, as `program` with `settings` (CheckArchiveFile). Returns main's exit code: 0 when every check
// passes, 1 when one fails, and 2 without the one argument.
inline int RunArchiveCheck(int argc, char** argv, const sequence_export::Settings& settings, const std::string& program,
                           const std::string& extension)
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: %s_test <archive%s>\n", program.c_str(), extension.c_str());
        return 2;
    }

    const int failures = CheckArchiveFile(argv[1], settings, program);
    if (failures)
    {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }

    std::puts("all checks passed");

    return 0;
}

// The index of the first instrument zone of `sf2` that plays a sample at `velocity`, or nothing without one.
inline std::optional<std::size_t> ZoneAtVelocity(const seqlib::sf2::Records& records, int velocity)
{
    for (std::size_t z = 0; z + 1 < records.Count("ibag", seqlib::sf2::kBagSize); z++)
    {
        const std::map<uint16_t, uint16_t> gens = records.ZoneGens(z);
        const auto range = gens.find(seqlib::sf2::kVelRange);
        if (gens.contains(seqlib::sf2::kSampleId) &&
            (range == gens.end() || (velocity >= (range->second & 0xFF) && velocity <= (range->second >> 8))))
        {
            return z;
        }
    }

    return std::nullopt;
}

// The initialAttenuation and the modLfoToVolume generators of the first instrument zone of `sf2` that plays a sample at
// `velocity`, each 0 where the zone leaves it out, or {0, 0} without such a zone.
inline std::pair<int, int> AttenuationAndVolumeLfo(const std::vector<uint8_t>& sf2, int velocity = 127)
{
    const seqlib::sf2::Records records = seqlib::sf2::Read(sf2);
    if (const std::optional<std::size_t> z = ZoneAtVelocity(records, velocity))
    {
        const std::map<uint16_t, uint16_t> gens = records.ZoneGens(*z);
        const auto gen = [&](uint16_t op)
        {
            const auto found = gens.find(op);
            return found != gens.end() ? static_cast<int16_t>(found->second) : 0;
        };
        return {gen(seqlib::sf2::kInitialAttenuation), gen(seqlib::sf2::kModLfoToVolume)};
    }

    return {0, 0};
}

// The mean power in dB of `changes`, each a level in dB against a reference: 10 log10 of the mean of 10^(change / 10).
inline double PowerMeanDb(std::span<const double> changes)
{
    double power = 0.0;
    for (const double change : changes)
    {
        power += std::pow(10.0, change / 10.0);
    }

    return 10.0 * std::log10(power / static_cast<double>(std::max<std::size_t>(changes.size(), 1)));
}

// The low and the high level of a square in `changes`, levels in dB in any order, of which a share of `pure` sits at
// one level or the other. The rest, such as a window in which the square jumps, holds some of each. Each level is the
// middle of its values among the changes in order: a quarter of `pure` from each end.
inline std::pair<double, double> SquareLevels(std::vector<double> changes, double pure)
{
    std::ranges::sort(changes);
    const auto at = [&](double share)
    {
        const auto index = static_cast<std::size_t>(share * static_cast<double>(changes.size()));
        return changes[std::min(index, changes.size() - 1)];
    };

    return {at(pure / 4.0), at(1.0 - pure / 4.0)};
}

} // namespace ntdlib::testing
