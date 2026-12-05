// SPDX-License-Identifier: MIT

// The helpers of sequence_export's tests: the consoles that the tests run on, sequence_export's functions with the
// current console's settings, the builders of synthetic archives in its byte order, a performance of bytecode on a
// bank, the events of a performance that the tests compare, and a view of the MIDI files.
//
// A test reads the current console through `console`. RunOn sets it while it runs a console's tests.
// sequence_export_test.cpp and the tests named sequence_export_<topic>_test.cpp list each test once, with the consoles
// that it applies to. On the Wii, the builders of archives build RSAR files (sequence_export_rsar_files.h), and a
// TestArchive holds what rsar reads. The tests that only the Wii has are in sequence_export_revolution*_test.cpp.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "seqlib/file_name.h"
#include "seqlib/midi/performance_writer.h"
#include "seqlib/midi/reader.h"
#include "seqlib/read_error.h"
#include "seqlib/sf2/reader.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/units.h"
#include "seqlib/wav.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/rsar/formats.h"
#include "ntdlib/sar/decode.h"
#include "ntdlib/sar/formats.h"
#include "ntdlib/sequence_export/arrangements.h"
#include "ntdlib/sequence_export/consoles.h"
#include "ntdlib/sequence_export/convert.h"
#include "ntdlib/sequence_export/envelope.h"
#include "ntdlib/sequence_export/filter.h"
#include "ntdlib/sequence_export/instruments.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/performer.h"
#include "ntdlib/sequence_export/rsar_instruments.h"
#include "ntdlib/sequence_export/settings.h"
#include "ntdlib/sequence_export/sfz.h"
#include "ntdlib/sound_build.h"
#include "ntdlib/sound_pieces.h"
#include "ntdlib/testing/sar_files.h"
#include "sequence_export_rsar_files.h"

namespace ntdlib::sequence_export::tests
{

using sar::SoundArchive;
using seqlib::SafeFileName;
using seqlib::WavFile;
using seqlib::midi::MidiReport;
using seqlib::midi::WriteMidi;
using seqlib::sf2::ToTimecents;

// A console that the tests run on: its name in the failure reports, its settings, the program name for the
// conversions to record, and the options of its MIDI files.
struct Console
{
    std::string name;
    Settings settings;
    std::string program;
    seqlib::midi::MidiOptions midi;
};

// The Wii U, with its settings (consoles.h).
inline Console WiiU()
{
    return {"Wii U", CafeSettings(), "xyz2midi", {}};
}

// The Switch, with its settings.
inline Console Switch()
{
    return {"Switch", SwitchSettings(), "xyz2midi", {}};
}

// The 3DS, with its settings.
inline Console Ctr()
{
    return {"3DS", CtrSettings(), "xyz2midi", {}};
}

// The Wii, with its settings for the build of NW4R SND in `build`, by default one of 2007. Its MIDI files take the
// Wii's timing: NW4R SND runs a tick at its frame's start.
inline Console Wii(const SndBuild& build = {})
{
    return {"Wii", RevolutionSettings(build), "xyz2midi", {seqlib::midi::FrameTiming::kFrameStart}};
}

// The console that the tests run on now. RunOn sets it.
inline const Console* console = nullptr;

// Whether the tests run on the Wii now. The Wii's archives are RSAR files. ntdlib's rsar reads them.
inline bool OnWii()
{
    return console->settings.engine == Engine::kRevolution;
}

// A figure that differs by console: the figure of the Wii U, the Switch or the 3DS, whichever the tests run on now.
template <typename T>
T ByConsole(T wii_u, T nx, T ctr)
{
    switch (console->settings.engine)
    {
    case Engine::kSwitch:
        return nx;
    case Engine::kCtr:
        return ctr;
    default:
        return wii_u;
    }
}

// The report of the low-passes for the consoles' resampling filters (resampling.h): a note above a rate of 1 on a
// preset with kFilterController.
inline const std::string kResamplingWithController =
    "resampling filter on a preset whose filter changes during notes (omitted from SoundFont)";

// A test: a function that checks with XSFLIB_CHECK.
using Test = void (*)();

// Runs `tests` on `on`, in order. Reports on stderr how many of their checks failed there.
inline void RunOn(const Console& on, std::span<const Test> tests)
{
    console = &on;
    const int before = xsflib::testing::failures;
    for (const Test test : tests)
    {
        test();
    }
    console = nullptr;

    if (xsflib::testing::failures > before)
    {
        std::fprintf(stderr, "%d check(s) failed on the %s\n", xsflib::testing::failures - before, on.name.c_str());
    }
}

// The tests of `lists`, in order.
inline std::vector<Test> Join(std::initializer_list<std::span<const Test>> lists)
{
    std::vector<Test> tests;
    for (const std::span<const Test> list : lists)
    {
        tests.insert(tests.end(), list.begin(), list.end());
    }

    return tests;
}

// PCM as sar decodes it.
using Pcm = sar::Pcm;

inline Pcm DecodeWave(std::span<const uint8_t> fwav)
{
    return sar::DecodeWave(fwav, console->settings.archive);
}

inline Conversion ConvertSequence(const SoundArchive& archive, uint32_t sound_index, const PerformOptions& options = {})
{
    return sequence_export::ConvertSequence(archive, sound_index, options, console->settings, console->program);
}

inline Performance Perform(const SoundArchive& archive, uint32_t sound_index, BankSet& banks,
                           const PerformOptions& options)
{
    return sequence_export::Perform(archive, sound_index, banks, options, console->settings);
}

inline SfzInstruments BuildSfz(const Performance& perf, const MidiReport& midi, BankSet& banks,
                               const std::string& title, const std::vector<std::string>& preset_names)
{
    return sequence_export::BuildSfz(perf, midi, banks, title, preset_names, console->settings, console->program);
}

inline float DecayRate(int value)
{
    return sequence_export::DecayRate(value, console->settings.engine);
}

inline float HeldLevel(const EnvelopeValues& v, int64_t frames)
{
    return sequence_export::HeldLevel(v, frames, console->settings);
}

inline float ReleasedLevel(float level, float rate, int64_t frames)
{
    return sequence_export::ReleasedLevel(level, rate, frames, console->settings);
}

inline int64_t ReleaseFrames(float level, float rate)
{
    return sequence_export::ReleaseFrames(level, rate, console->settings);
}

inline int64_t FramesToLevel(const EnvelopeValues& v, float level)
{
    return sequence_export::FramesToLevel(v, level, console->settings);
}

inline Sf2Envelope ConvertEnvelope(const EnvelopeValues& v)
{
    return sequence_export::ConvertEnvelope(v, console->settings);
}

inline double Sf2AttackMs(const EnvelopeValues& v)
{
    return sequence_export::Sf2AttackMs(v, console->settings);
}

inline SfzEnvelope ConvertEnvelopeForSfz(const EnvelopeValues& v)
{
    return sequence_export::ConvertEnvelopeForSfz(v, console->settings);
}

inline GameFilters TrackFilters(int low_pass, int biquad_type, int biquad_value)
{
    return sequence_export::TrackFilters(low_pass, biquad_type, biquad_value, console->settings);
}

inline int BiquadShape(int biquad_type)
{
    return sequence_export::BiquadShape(biquad_type, console->settings);
}

inline SoundFontFilter ToSoundFont(const GameFilters& filters)
{
    return sequence_export::ToSoundFont(filters, console->settings);
}

inline uint8_t SfzBiquadValue(int biquad_type, int biquad_value)
{
    return sequence_export::SfzBiquadValue(biquad_type, biquad_value, console->settings);
}

inline int SfzLowPassCutoff(int index)
{
    return sequence_export::SfzLowPassCutoff(index, console->settings);
}

inline SfzBiquad SfzBiquadStep(int type, int step)
{
    return sequence_export::SfzBiquadStep(type, step, console->settings);
}

// A tick at the default tempo and timebase, 120 beats a minute of 48 ticks, in milliseconds.
constexpr double kTickMs = 60000.0 / (120.0 * 48.0);

// Returns the first problem that seqlib's SoundFont check finds, or an empty string.
inline std::string Sf2Problem(const std::vector<uint8_t>& d)
{
    const std::vector<std::string> problems = seqlib::sf2::Check(d);
    return problems.empty() ? "" : problems.front();
}

// Checks the SoundFont of `bank`, a conversion of the bank of the bank tests. It holds programs 0 and 2, with the zones
// and samples of `sequence`, a conversion of a sound that plays both programs.
inline void CheckBankSoundFontHoldsEachInstrument(const BankConversion& bank, const Conversion& sequence)
{
    XSFLIB_CHECK(bank.sound_fonts.size() == 1);
    if (bank.sound_fonts.size() != 1)
    {
        return;
    }

    const BankSoundFont& sound_font = bank.sound_fonts[0];
    const seqlib::sf2::Records v = seqlib::sf2::Read(sound_font.sf2);
    const seqlib::sf2::Records w = seqlib::sf2::Read(sequence.sf2);
    XSFLIB_CHECK(Sf2Problem(sound_font.sf2).empty() && bank.warnings.empty() && sound_font.samples == 3);
    XSFLIB_CHECK(sound_font.first == 0 && sound_font.last == 2 && v.Count("phdr", 38) == 3);
    XSFLIB_CHECK(std::string(reinterpret_cast<const char*>(v.Record("phdr", 38, 0))) == "Program 0");
    XSFLIB_CHECK(xsflib::LoadLe16(v.Record("phdr", 38, 0) + 20) == 0 &&
                 xsflib::LoadLe16(v.Record("phdr", 38, 0) + 22) == 0);
    XSFLIB_CHECK(std::string(reinterpret_cast<const char*>(v.Record("phdr", 38, 1))) == "Program 2");
    XSFLIB_CHECK(xsflib::LoadLe16(v.Record("phdr", 38, 1) + 20) == 2 &&
                 xsflib::LoadLe16(v.Record("phdr", 38, 1) + 22) == 0);
    for (const char* chunk : {"ibag", "igen", "imod", "shdr", "smpl"})
    {
        XSFLIB_CHECK(v.chunks.at(chunk) == w.chunks.at(chunk));
    }
}

// An instrument zone of a SoundFont that plays a sample: its keys, its initialFilterFc generator, and the source and
// amount of its modulator to initialFilterFc. -1 where the zone has no such generator or modulator.
struct ZoneCutoff
{
    bool operator==(const ZoneCutoff&) const = default;

    std::pair<int, int> keys;
    int cutoff = -1;
    int source = -1;
    int amount = -1;
};

// The ZoneCutoff of each instrument zone of the SoundFont `d` that plays a sample, in order.
inline std::vector<ZoneCutoff> ZoneCutoffs(const std::vector<uint8_t>& d)
{
    const seqlib::sf2::Records v = seqlib::sf2::Read(d);
    std::vector<ZoneCutoff> zones;
    for (std::size_t z = 0; z + 1 < v.Count("ibag", 4); z++)
    {
        const std::map<uint16_t, uint16_t> gens = v.ZoneGens(z);
        if (!gens.contains(seqlib::sf2::kSampleId))
        {
            continue;
        }

        ZoneCutoff zone;
        const uint16_t keys = gens.contains(seqlib::sf2::kKeyRange) ? gens.at(seqlib::sf2::kKeyRange) : 0x7f00;
        zone.keys = {keys & 0xff, keys >> 8};
        const auto cutoff = gens.find(seqlib::sf2::kInitialFilterFc);
        if (cutoff != gens.end())
        {
            zone.cutoff = static_cast<int16_t>(cutoff->second);
        }

        for (const seqlib::sf2::Modulator& mod : v.ZoneModulators(z))
        {
            if (mod.dest == seqlib::sf2::kInitialFilterFc)
            {
                zone.source = mod.source;
                zone.amount = mod.amount;
            }
        }
        zones.push_back(zone);
    }

    return zones;
}

// The resampling low-pass of the first SFZ region in `text` for keys `keys`: the region line from its fil_type or
// fil2_type opcode on. Empty for a region without a low-pass, and "no region" when no region has those keys.
inline std::string RegionLowPass(const std::string& text, std::pair<int, int> keys)
{
    const std::string at = " lokey=" + std::to_string(keys.first) + " hikey=" + std::to_string(keys.second) + " ";
    const std::size_t found = text.find(at);
    if (found == std::string::npos)
    {
        return "no region";
    }

    const std::string line = text.substr(found, text.find('\n', found) - found);
    const std::size_t low_pass = std::min(line.find(" fil_type="), line.find(" fil2_type="));

    return low_pass == std::string::npos ? "" : line.substr(low_pass);
}

// A MIDI note: track, channel, key, velocity and start/end ticks.
using MidiNote = seqlib::midi::Note;

// MIDI track names, end ticks, notes, bends and markers from seqlib's reader. `ok` is false for what a file that seqlib
// writes never has: malformed data, deltas over four bytes, running status or overlapping same-key notes on one
// channel, among others.
struct MidiView
{
    bool ok = false;
    uint16_t division = 0;
    std::vector<std::string> track_names;
    std::vector<uint64_t> track_ends;
    std::vector<MidiNote> notes;
    std::vector<std::pair<uint32_t, int>> bends; // tick and 14-bit value
    std::vector<std::pair<uint32_t, std::string>> markers;
};

// Reads generated MIDI with seqlib's reader.
inline MidiView ParseMidi(const std::vector<uint8_t>& d)
{
    MidiView v;
    seqlib::midi::File file;
    try
    {
        file = seqlib::midi::Read(d);
    }
    catch (const seqlib::ReadError&)
    {
        return v;
    }

    v.ok = seqlib::midi::Problems(d).empty();
    v.division = file.division;
    v.track_names = seqlib::midi::TrackNames(file);
    for (const seqlib::midi::Track& t : file.tracks)
    {
        v.track_ends.push_back(t.end_tick);
    }
    v.notes = seqlib::midi::Notes(file);
    for (const seqlib::midi::Bend& bend : seqlib::midi::Bends(file))
    {
        v.bends.emplace_back(static_cast<uint32_t>(bend.tick), bend.value);
    }
    for (const seqlib::midi::Text& marker : seqlib::midi::Markers(file))
    {
        v.markers.emplace_back(static_cast<uint32_t>(marker.tick), marker.text);
    }

    return v;
}

// A piece of a sequence's bytecode: a byte, or a command's 16- or 24-bit argument from U16 or U24.
struct CodePiece
{
    // Implicit: a list of bytecode can then mix bytes and arguments. A byte out of range is a mistake in the test.
    CodePiece(int byte) : bytes{static_cast<uint8_t>(byte)}
    {
        if (byte < 0 || byte > 0xff)
        {
            throw std::logic_error("a byte of bytecode out of range: " + std::to_string(byte));
        }
    }

    explicit CodePiece(std::vector<uint8_t> argument) : bytes(std::move(argument))
    {
    }

    std::vector<uint8_t> bytes;
};

// Whether the console's files are big-endian. The Wii U's files are. The Switch's and the 3DS's files are
// little-endian.
inline bool BigEndian()
{
    return console->settings.archive.flavor == sar::Flavor::kCafe;
}

// A command's argument of `size` bytes, in the order in which the console's engine reads it. The Switch's engine
// follows the file's byte order, little-endian. The others read the arguments big-endian.
inline CodePiece Argument(uint32_t value, int size)
{
    if (value >> (8 * size) != 0)
    {
        throw std::logic_error("an argument too wide for " + std::to_string(size) + " bytes: " + std::to_string(value));
    }

    const bool little_endian = console->settings.arguments_follow_byte_order && !BigEndian();
    std::vector<uint8_t> bytes;
    for (int k = 0; k < size; k++)
    {
        const int byte = little_endian ? k : size - 1 - k;
        bytes.push_back(static_cast<uint8_t>(value >> (8 * byte)));
    }

    return CodePiece(std::move(bytes));
}

inline CodePiece U16(uint32_t value)
{
    return Argument(value, 2);
}

inline CodePiece U24(uint32_t value)
{
    return Argument(value, 3);
}

// Appends the bytecode of `pieces` to `code`.
inline void Append(std::vector<uint8_t>& code, std::initializer_list<CodePiece> pieces)
{
    for (const CodePiece& piece : pieces)
    {
        code.insert(code.end(), piece.bytes.begin(), piece.bytes.end());
    }
}

// The bytecode of `pieces`.
inline std::vector<uint8_t> Code(std::initializer_list<CodePiece> pieces)
{
    std::vector<uint8_t> code;
    Append(code, pieces);

    return code;
}

// The archive builders of these tests: thin helpers on ntdlib::testing::sar_files, in the console's formats. Their
// names follow the Wii U's files (FSAR, FWAV and so on). On the 3DS they build the C files (CSAR, CWAV and so on).
namespace files = ntdlib::testing::sar_files;

// Builds a PCM16 FWAV declaring `length` samples at `sample_rate`, in the format of `flavor`, or in the console's
// format without one. Each of `channels` channels uses `samples`. If `loops` is set, the entire wave loops. On the Wii
// it builds an RWAV, whatever `flavor`.
inline std::vector<uint8_t> Pcm16Fwav(uint32_t length, const std::vector<int16_t>& samples, uint32_t channels = 1,
                                      bool loops = false, uint32_t sample_rate = 32000,
                                      sar::Flavor flavor = console->settings.archive.flavor)
{
    const bool big_endian = flavor == sar::Flavor::kCafe;
    std::vector<uint8_t> data;
    for (const int16_t s : samples)
    {
        const auto v = static_cast<uint16_t>(s);
        data.push_back(static_cast<uint8_t>(big_endian ? v >> 8 : v));
        data.push_back(static_cast<uint8_t>(big_endian ? v : v >> 8));
    }

    if (OnWii())
    {
        return wii_tests::MakePcm16Rwav(length, samples, static_cast<int>(channels), loops, sample_rate);
    }

    files::WaveSpec spec;
    spec.encoding = 1; // PCM16
    spec.loop = loops;
    spec.sample_rate = sample_rate;
    spec.loop_end = length;
    spec.channels.assign(channels, data);

    return files::Wave(flavor, spec);
}

// Builds a one-instrument FBNK with one region covering all keys and velocities. It plays wave table entry 0 at
// `volume` and `pan`, ignores note-off if `ignore_note_off`, and selects `interpolation` on AX. `waves` supplies (wave
// archive item ID, wave index) pairs. On the Wii it builds an RBNK whose region plays the wave of entry 0's index in
// the bank's wave data. The Wii's regions select no interpolation.
inline std::vector<uint8_t> OneRegionFbnk(const std::vector<std::pair<uint32_t, uint32_t>>& waves, uint8_t volume = 127,
                                          uint8_t pan = 64, bool ignore_note_off = false, uint8_t interpolation = 0)
{
    if (OnWii())
    {
        if (interpolation != 0)
        {
            throw std::logic_error("the Wii's regions select no interpolation");
        }

        const wii_tests::TestRegion region{.wave_index = static_cast<int32_t>(waves.at(0).second),
                                           .note_off_type = static_cast<uint8_t>(ignore_note_off ? 1 : 0),
                                           .volume = volume,
                                           .pan = pan};
        return wii_tests::Rbnk({wii_tests::TestInstrument{{region}}});
    }

    files::Region region;
    region.volume = volume;
    region.pan = pan;
    const uint32_t flags = (ignore_note_off ? 1u : 0u) | uint32_t{interpolation} << 16;
    if (flags != 0)
    {
        region.flags = flags;
    }

    const files::VelocityTable velocities{files::VelocityTable::kDirect, 0, {{127, region}}};
    const files::KeyTable keys{files::KeyTable::kDirect, 0, {{127, velocities}}};

    return files::Bank(console->settings.archive.flavor, {waves, {keys}});
}

// Builds a one-instrument FBNK whose regions split the velocities. Region k takes those up to `upper_velocities[k]` at
// pan `pans[k]` and volume `volumes[k]`, or 127 without `volumes`. Every region plays wave table entry 0, of `waves`.
// On the Wii it builds an RBNK, as OneRegionFbnk does.
inline std::vector<uint8_t> VelocitySplitFbnk(const std::vector<std::pair<uint32_t, uint32_t>>& waves,
                                              const std::vector<uint8_t>& upper_velocities,
                                              const std::vector<uint8_t>& pans,
                                              const std::vector<uint8_t>& volumes = {})
{
    if (OnWii())
    {
        wii_tests::TestInstrument instrument{.regions = {}, .upper_velocities = upper_velocities};
        for (std::size_t k = 0; k < upper_velocities.size(); k++)
        {
            instrument.regions.push_back({.wave_index = static_cast<int32_t>(waves.at(0).second),
                                          .volume = volumes.empty() ? uint8_t{127} : volumes[k],
                                          .pan = pans[k]});
        }

        return wii_tests::Rbnk({instrument});
    }

    files::VelocityTable velocities{files::VelocityTable::kRange, 0, {}};
    for (std::size_t k = 0; k < upper_velocities.size(); k++)
    {
        files::Region region;
        region.volume = volumes.empty() ? 127 : volumes[k];
        region.pan = pans[k];
        velocities.entries.push_back({upper_velocities[k], region});
    }

    const files::KeyTable keys{files::KeyTable::kDirect, 0, {{127, velocities}}};

    return files::Bank(console->settings.archive.flavor, {waves, {keys}});
}

// Builds a FWAR containing FWAV files `waves`, or on the Wii an RWAR.
inline std::vector<uint8_t> Fwar(const std::vector<std::vector<uint8_t>>& waves)
{
    if (OnWii())
    {
        return wii_tests::Rwar(waves);
    }

    return files::WaveArchive(console->settings.archive.flavor, waves);
}

// A file that the test archive holds.
struct ArchiveFile
{
    std::vector<uint8_t> data;
};

// Test sequence metadata: FSEQ file, first-track offset and bank slot item IDs.
struct SequenceSound
{
    uint32_t file_id = 0;
    uint32_t start_offset = 0;
    std::vector<uint32_t> banks = {};
    uint8_t pan_mode = 0, pan_curve = 0;
    uint32_t track_flags = 1;                                // the tracks the sound allocates
    std::optional<uint32_t> channel_priority = std::nullopt; // the channels' priority | release priority fix << 8
};

// Test archive tables: sequences, and the files of the bank and wave archive items, and the sequences' labels. Defaults
// allow partial designated initializers without warnings.
struct ArchiveLists
{
    std::vector<SequenceSound> sequences = {};
    std::vector<uint32_t> banks = {}, wave_archives = {};
    std::vector<std::string> names = {}; // the sequences' labels, in order
};

// The tracks that the alloctrack command (0xfe and a mask of 16 bits) allocates at `start` in the commands of `rseq`,
// an RSEQ that Fseq built, or 0 where no alloctrack starts the sound.
inline uint32_t RseqAllocatedTracks(const std::vector<uint8_t>& rseq, uint32_t start)
{
    const std::size_t at = wii_tests::kRseqCommands + start;
    if (start >= rseq.size() || at + 3 > rseq.size() || rseq[at] != 0xfe)
    {
        return 0;
    }

    return xsflib::LoadBe16(&rseq[at + 1]);
}

// Builds the Wii's RSAR for Fsar. A bank's file takes the wave archive as its wave data: on the Wii, a bank's waves
// come with its file. The wave archive stays in the archive as a file of its own. Nothing plays it. A sound has one
// bank, an index into `lists.banks`. NW4R SND allocates only the tracks of the sound's flags. The Wii's tools write a
// sequence's alloctrack into the flags of its sounds, and so does WiiFsar.
inline std::vector<uint8_t> WiiFsar(const std::vector<ArchiveFile>& archive_files, const ArchiveLists& lists)
{
    if (lists.wave_archives.size() > 1)
    {
        throw std::logic_error("Fsar takes one wave archive on the Wii");
    }

    std::vector<wii_tests::ArchiveFile> rsar_files;
    for (const ArchiveFile& f : archive_files)
    {
        rsar_files.push_back({f.data});
    }

    for (const uint32_t bank : lists.banks)
    {
        if (!lists.wave_archives.empty())
        {
            rsar_files.at(bank).wave_data = archive_files.at(lists.wave_archives[0]).data;
        }
    }

    wii_tests::ArchiveLists rsar_lists{.banks = lists.banks, .names = lists.names};
    for (const SequenceSound& s : lists.sequences)
    {
        if (s.banks.size() > 1 || (!s.banks.empty() && s.banks[0] >> 24 != 0x03) || s.channel_priority)
        {
            throw std::logic_error("Fsar takes at most one bank and no channel priority in a sound on the Wii");
        }

        rsar_lists.sequences.push_back(
            {.file_id = s.file_id,
             .start_offset = s.start_offset,
             .bank = s.banks.empty() ? 0 : s.banks[0] & 0x00ffffff,
             .pan_mode = s.pan_mode,
             .pan_curve = s.pan_curve,
             .allocate_track_flags =
                 s.track_flags | RseqAllocatedTracks(archive_files.at(s.file_id).data, s.start_offset)});
    }

    return wii_tests::Rsar(rsar_files, rsar_lists);
}

// Builds a sound archive with `archive_files` in order and metadata from `lists`. Each sequence plays at volume 127,
// with its pan mode and curve, its start offset, its banks and the channel priority that it sets, if any. Without
// `lists.names`, the archive has no names. On the Wii it builds an RSAR (WiiFsar).
inline std::vector<uint8_t> Fsar(const std::vector<ArchiveFile>& archive_files, const ArchiveLists& lists = {})
{
    if (OnWii())
    {
        return WiiFsar(archive_files, lists);
    }

    files::ArchiveSpec spec;
    spec.names = !lists.names.empty();
    for (std::size_t i = 0; i < lists.sequences.size(); i++)
    {
        const SequenceSound& s = lists.sequences[i];
        files::SoundSpec sound;
        sound.name = i < lists.names.size() ? lists.names[i] : "";
        sound.file = s.file_id;
        sound.volume = 127;
        sound.pan = s.pan_mode | uint32_t{s.pan_curve} << 8;
        sound.allocate_track_flags = s.track_flags;
        sound.channel_priority = s.channel_priority;
        sound.start_offset = s.start_offset;
        for (const uint32_t id : s.banks)
        {
            // sar_files writes bank slots as indices into the banks. An empty slot stays 0xFFFFFFFF.
            if (id != 0xffffffff && id >> 24 != 0x03)
            {
                throw std::logic_error("Fsar takes bank item IDs or 0xFFFFFFFF in a sequence's bank slots");
            }

            sound.banks.push_back(id == 0xffffffff ? id : id & 0x00ffffff);
        }
        spec.sounds.push_back(sound);
    }
    for (const uint32_t file : lists.banks)
    {
        spec.banks.push_back({"", file});
    }
    for (const uint32_t file : lists.wave_archives)
    {
        spec.wave_archives.push_back({"", file});
    }
    for (const ArchiveFile& f : archive_files)
    {
        files::FileSpec file;
        file.bytes = f.data;
        spec.files.push_back(file);
    }

    return files::Archive(console->settings.archive.flavor, spec);
}

// Builds a FSEQ containing `commands` in DATA, or on the Wii an RSEQ.
inline std::vector<uint8_t> Fseq(const std::vector<uint8_t>& commands)
{
    if (OnWii())
    {
        return ntdlib::testing::rsar_files::MakeSequence(commands, {});
    }

    return files::Sequence(console->settings.archive.flavor, commands, {});
}

// A test archive in the console's format: one that sar reads, or on the Wii an RSAR that rsar reads. A test that runs
// on every console reaches the archive through LoadTestArchive, PerformSound and ConvertSound.
struct TestArchive
{
    std::optional<SoundArchive> sar_archive;
    std::optional<rsar::SoundArchive> rsar_archive;
};

// Reads the archive `bytes` that Fsar built.
inline TestArchive LoadTestArchive(const std::vector<uint8_t>& bytes)
{
    TestArchive archive;
    if (OnWii())
    {
        archive.rsar_archive = rsar::SoundArchive::Load(bytes);
    }
    else
    {
        archive.sar_archive = SoundArchive::Load(bytes, console->settings.archive);
    }

    return archive;
}

// The settings that the Wii's `archive` plays with: the Wii's, for `build` of NW4R SND, or else for the build that the
// archive's version gives (BuildOfRsarVersion). A converter plays an archive so when the game's main.dol isn't at hand.
inline Settings WiiSettingsFor(const rsar::SoundArchive& archive, std::optional<SndBuild> build = std::nullopt)
{
    return Wii(build.value_or(BuildOfRsarVersion(archive.Version()))).settings;
}

// The Wii's route through sequence_export in the tests. Each function plays the Wii's `archive` with
// WiiSettingsFor(archive, build), reads the banks with the settings of Wii() and writes the program of Wii(). The Wii's
// tests and the dispatchers of TestArchive both call them.

// Performs sound `index` of `archive` with `banks` and `options`.
inline Performance WiiPerform(const rsar::SoundArchive& archive, uint32_t index, RsarBankSet& banks,
                              const PerformOptions& options = {}, std::optional<SndBuild> build = std::nullopt)
{
    return sequence_export::Perform(archive, index, banks, options, WiiSettingsFor(archive, build));
}

// Performs sound `index` of `archive` with the banks of the sound and `options`.
inline Performance WiiPerformSound(const rsar::SoundArchive& archive, uint32_t index,
                                   const PerformOptions& options = {}, std::optional<SndBuild> build = std::nullopt)
{
    RsarBankSet banks(archive, archive.Sounds().at(index), Wii().settings);
    return WiiPerform(archive, index, banks, options, build);
}

// Converts sound `index` of `archive` with `options` (ConvertSequence).
inline Conversion WiiConvertSound(const rsar::SoundArchive& archive, uint32_t index, const PerformOptions& options = {},
                                  std::optional<SndBuild> build = std::nullopt)
{
    return sequence_export::ConvertSequence(archive, index, options, WiiSettingsFor(archive, build), Wii().program);
}

// Performs sounds `indices` of `archive` together, as one piece (PerformTogether), with the banks of the first.
inline Performance WiiPerformPiece(const rsar::SoundArchive& archive, const std::vector<uint32_t>& indices,
                                   const PerformOptions& options = {}, std::optional<SndBuild> build = std::nullopt)
{
    RsarBankSet banks(archive, archive.Sounds().at(indices.at(0)), Wii().settings);
    return sequence_export::PerformTogether(archive, indices, banks, options, WiiSettingsFor(archive, build));
}

// Converts sounds `indices` of `archive` together, as the piece `name` (ConvertTogether).
inline Conversion WiiConvertPiece(const rsar::SoundArchive& archive, const std::vector<uint32_t>& indices,
                                  const std::string& name, std::optional<SndBuild> build = std::nullopt)
{
    return sequence_export::ConvertTogether(archive, indices, name, {}, WiiSettingsFor(archive, build), Wii().program);
}

// Converts the sound or the piece that `at` picks in `archive`, with `pieces` (ConvertSoundOrPiece).
inline Conversion WiiConvertArranged(const rsar::SoundArchive& archive, const ArrangedSound& at,
                                     const std::vector<SoundPiece>& pieces)
{
    return ConvertSoundOrPiece(archive, at, pieces, {}, WiiSettingsFor(archive), Wii().program);
}

// Converts bank `bank` of `archive`, with its stereo waves as in a sound of pan mode `pan_mode` (ConvertBank).
inline BankConversion WiiConvertBank(const rsar::SoundArchive& archive, std::size_t bank, uint8_t pan_mode,
                                     std::optional<SndBuild> build = std::nullopt)
{
    return sequence_export::ConvertBank(archive, bank, pan_mode, WiiSettingsFor(archive, build), Wii().program);
}

// The archive of the bank tests on the Wii (BankTestRsar).
inline rsar::SoundArchive WiiBankTestArchive(uint8_t volume = 100)
{
    return rsar::SoundArchive::Load(wii_tests::BankTestRsar(volume));
}

// Performs sound `index` of `archive` with `options`, with the banks of the sound read with the console's settings.
inline Performance PerformSound(const TestArchive& archive, uint32_t index, const PerformOptions& options = {})
{
    if (archive.rsar_archive)
    {
        return WiiPerformSound(*archive.rsar_archive, index, options);
    }

    BankSet banks(*archive.sar_archive, archive.sar_archive->Sounds().at(index), console->settings);
    return Perform(*archive.sar_archive, index, banks, options);
}

// Converts sound `index` of `archive` with `options`.
inline Conversion ConvertSound(const TestArchive& archive, uint32_t index, const PerformOptions& options = {})
{
    if (archive.rsar_archive)
    {
        return WiiConvertSound(*archive.rsar_archive, index, options);
    }

    return ConvertSequence(*archive.sar_archive, index, options);
}

// Performs `commands` as the one sequence of an archive with `bank`, with `options`. The bank's wave table entry 0 is a
// looping wave. The sound allocates the tracks in `track_flags`.
inline Performance PerformOnBank(const std::vector<uint8_t>& commands, const std::vector<uint8_t>& bank,
                                 uint32_t track_flags = 1, const PerformOptions& options = {})
{
    std::vector<ArchiveFile> files(3);
    files[0].data = Fseq(commands);
    files[1].data = bank;
    files[2].data = Fwar({Pcm16Fwav(64, std::vector<int16_t>(64, 1000), 1, true)});
    const TestArchive archive = LoadTestArchive(
        Fsar(files,
             {.sequences = {{.banks = {0x03000000}, .track_flags = track_flags}}, .banks = {1}, .wave_archives = {2}}));

    return PerformSound(archive, 0, options);
}

// The keys of the notes `p` plays on track 0, in order.
inline std::vector<int> NoteKeys(const Performance& p)
{
    std::vector<int> keys;
    for (const TrackEvent& e : p.tracks[0])
    {
        if (e.kind == EventKind::kNoteOn)
        {
            keys.push_back(e.key);
        }
    }

    return keys;
}

// The note-ons of `p`'s track 0, and whether a legato was played as a new note.
inline std::pair<std::ptrdiff_t, bool> NoteOnsAndRestarts(const Performance& p)
{
    const auto note_ons =
        std::ranges::count_if(p.tracks[0], [](const TrackEvent& e) { return e.kind == EventKind::kNoteOn; });
    return {note_ons, p.approximations.contains("legato (tie or mono) played as a new note")};
}

// The ticks and values of track `t`'s events of `kind` on `part`.
inline std::vector<std::pair<uint32_t, int>> PartControls(const Performance& p, EventKind kind, uint8_t part, int t = 0)
{
    std::vector<std::pair<uint32_t, int>> values;
    for (const TrackEvent& e : p.tracks[t])
    {
        if (e.kind == kind && e.part == part)
        {
            values.emplace_back(e.tick, e.value);
        }
    }

    return values;
}

// The parts of track `t`'s note-ons.
inline std::vector<int> NoteParts(const Performance& p, int t = 0)
{
    std::vector<int> parts;
    for (const TrackEvent& e : p.tracks[t])
    {
        if (e.kind == EventKind::kNoteOn)
        {
            parts.push_back(e.part);
        }
    }

    return parts;
}

// Track 0's CC11 values, and its note-ons' ticks, keys and velocities.
struct LegatoOutput
{
    std::vector<std::pair<uint32_t, int>> expression;
    std::vector<std::tuple<uint32_t, int, int>> notes;
};

inline LegatoOutput ReadLegatoOutput(const Performance& p)
{
    LegatoOutput out;
    for (const TrackEvent& e : p.tracks[0])
    {
        if (e.kind == EventKind::kExpression)
        {
            out.expression.emplace_back(e.tick, e.value);
        }
        else if (e.kind == EventKind::kNoteOn)
        {
            out.notes.emplace_back(e.tick, e.key, e.value);
        }
    }

    return out;
}

// The places, in ticks, and the semitones of track `t`'s pitch events. An event at a tick has its place at the start of
// the tick's frame. Events between or after ticks have their places where their frames start.
inline std::vector<std::pair<double, float>> PitchPlaces(const Performance& p, int t = 0)
{
    std::vector<std::pair<double, float>> pitches;
    for (const TrackEvent& e : p.tracks[t])
    {
        if (e.kind == EventKind::kPitch)
        {
            pitches.emplace_back(e.after > 0 ? e.tick + e.after : p.frame_ticks.at(e.tick), e.semitones);
        }
    }

    return pitches;
}

// True if `pitches` glide up 12 semitones over 120 ms with a pitch for each sound frame. Each frame moves the sweep on
// by an envelope step: 40 frames on the Wii and the Wii U, and 24 on the Switch and the 3DS. Each pitch must be where
// its frame starts at tempo 120. That tempo is 0.096 ticks a millisecond.
inline bool GlidesEveryFrame(const std::vector<std::pair<double, float>>& pitches)
{
    const int step_ms = console->settings.env_step_ms;
    if (pitches.size() != static_cast<std::size_t>(120 / step_ms) + 1)
    {
        return false;
    }

    for (std::size_t f = 0; f < pitches.size(); f++)
    {
        const float semitones = static_cast<float>(120 - step_ms * static_cast<int>(f)) * -12.0f / 120.0f;
        const double place = pitches[0].first + static_cast<double>(f) * console->settings.frame_ms * 0.096;
        if (std::fabs(pitches[f].first - place) > 1e-4 || pitches[f].second != semitones)
        {
            return false;
        }
    }

    return true;
}

// The preset event in front of the first note-on of `p`'s track 0.
inline const PresetKey* FirstNotePreset(const Performance& p)
{
    const PresetKey* preset = nullptr;
    for (const TrackEvent& e : p.tracks[0])
    {
        if (e.kind == EventKind::kPreset)
        {
            preset = &p.presets[e.preset];
        }
        else if (e.kind == EventKind::kNoteOn)
        {
            return preset;
        }
    }

    return nullptr;
}

} // namespace ntdlib::sequence_export::tests
