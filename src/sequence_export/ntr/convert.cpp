// SPDX-License-Identifier: MIT

// The DS's conversion (see convert.h). This file builds the SoundFonts, and sfz.cpp the SFZ files. seqlib writes the
// MIDI and SoundFont files.
//
// Each zone takes its region's keys, sample, root key, pan and envelope. A region's keys split into runs that each take
// the tuning at which the driver's timer plays them (TunedZones). The DS pans linearly, and its level falls off the
// sides. The driver adds a region's pan to the track's pan. CC10 and CC11 contain the position and the level of the
// track's pan (the performer). A zone contains the rest of the sum: its position against the position of CC10, and its
// level against the level of CC11 (ZoneBalanceOf). A zone whose sum is further off the centre than its track then plays
// above full level. Every zone of every SoundFont takes the cut of a zone panned fully to one side (PanCut), and the
// SFZ files keep the level. Presets that MIDI channel 10 plays also get a copy in bank 128. Synthesizers look for drums
// there.

#include "ntdlib/sequence_export/ntr/convert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/loop.h"
#include "seqlib/midi/performance_writer.h"
#include "seqlib/sf2/presets.h"
#include "seqlib/sf2/samples.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/units.h"
#include "xsflib/binary.h"

#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/convert.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/ntr/instruments.h"
#include "ntdlib/sequence_export/ntr/performance.h"
#include "sequence_export/ntr/bank_programs.h"
#include "sequence_export/ntr/region_zone.h"
#include "sequence_export/sf2_build.h"

namespace ntdlib::sequence_export::ntr
{

namespace sf2 = seqlib::sf2;

namespace
{

namespace snd = ntdlib::ntr::snd;

// A frame of the driver in milliseconds.
constexpr double kFrameMs = 1000.0 * snd::kFrameClocks / ntdlib::ntr::kSystemClockHz;

// The LFO's targets (snd::LfoParameters).
constexpr uint8_t kPitchTarget = 0;
constexpr uint8_t kVolumeTarget = 1;

// The preset's global zone. It starts with seqlib's kGlobalZoneModulators. CC1 gives the LFO its depth. A modulator
// from CC1 to the vibrato's pitch replaces SoundFont's default one, whose amount is 50 cents.
sf2::Zone GlobalZone(const PresetKey& key)
{
    sf2::Zone global;
    global.modulators.assign(sf2::kGlobalZoneModulators.begin(), sf2::kGlobalZoneModulators.end());

    const double hz = LfoHz(key.lfo_speed);
    const bool pitch = hz > 0.0 && key.lfo_target == kPitchTarget;
    const bool volume = hz > 0.0 && key.lfo_target == kVolumeTarget;
    global.modulators.push_back({sf2::kSrcModWheel, sf2::kVibLfoToPitch,
                                 sf2::ToAmount(pitch ? kPitchLfoCents * 128.0 / 127.0 * key.lfo_range : 0.0), 0});
    const int delay = sf2::ToTimecents(key.lfo_delay * kFrameMs, sf2::kShortestTimecents, sf2::kLongestHoldTimecents);
    if (pitch)
    {
        global.generators.push_back(sf2::Generator::Value(sf2::kFreqVibLfo, sf2::LfoFrequency(hz)));
        global.generators.push_back(sf2::Generator::Value(sf2::kDelayVibLfo, delay));
    }
    if (volume)
    {
        global.modulators.push_back({sf2::kSrcModWheel, sf2::kModLfoToVolume,
                                     sf2::ToAmount(kVolumeLfoDb * 10.0 * 128.0 / 127.0 * key.lfo_range), 0});
        global.generators.push_back(sf2::Generator::Value(sf2::kFreqModLfo, sf2::LfoFrequency(hz)));
        global.generators.push_back(sf2::Generator::Value(sf2::kDelayModLfo, delay));
    }

    return global;
}

// The zone of `z` with sample `sample`, `quieter` centibels quieter.
sf2::Zone RegionZone(const PresetZone& z, uint16_t sample, bool loop, double quieter, const snd::Build& build)
{
    const Sf2Envelope e = ConvertEnvelope(z.envelope, build);
    sf2::ZoneValues values;
    values.keys = {z.low_key, z.high_key};
    const ntdlib::sequence_export::ZoneBalance balance = ZoneBalanceOf(z);
    values.attenuation = quieter - 200.0 * std::log10(balance.gain);
    values.pan = static_cast<int>(std::lround(500.0 * balance.position));
    values.attack = e.attack;
    values.hold = e.hold;
    values.decay = e.decay;
    values.sustain = e.sustain;
    values.release = e.release;
    values.root_key = std::min<int>(z.region.root_key, 127);
    values.coarse_tune = z.tuning / 100;
    values.fine_tune = z.tuning % 100;
    values.loop = loop;
    values.sample = sample;

    return sf2::RegionZone(values);
}

// The samples of a sequence's SoundFont: each wave's sample, added once, on first use.
class SoundFontSamples
{
public:
    explicit SoundFontSamples(sf2::SoundFont& sf) : sf_(sf)
    {
    }

    // The sample of `region`'s wave, and whether it loops, or nothing for a wave that can't be read.
    std::optional<std::pair<uint16_t, bool>> Get(BankSet& banks, const sdat::Region& region)
    {
        const std::string name = banks.WaveName(region);
        if (const auto it = samples_.find(name); it != samples_.end())
        {
            return it->second;
        }

        std::optional<std::pair<uint16_t, bool>> sample;
        if (const Pcm* pcm = banks.Wave(region))
        {
            const std::vector<uint16_t> ids =
                sf2::AddSamples(sf_, seqlib::PrepareForSoundFont(*pcm), name, pcm->sample_rate, 60);
            sample = std::pair{ids.at(0), pcm->loop};
        }

        return samples_.emplace(name, sample).first->second;
    }

private:
    sf2::SoundFont& sf_;
    std::map<std::string, std::optional<std::pair<uint16_t, bool>>> samples_;
};

// The instrument of preset `key`: its global zone, and the tuned zones of each of its regions whose wave reads
// (TunedZones), `quieter` centibels quieter. Where `keys` is given, only those keys take their tuning.
sf2::Instrument PresetInstrument(BankSet& banks, SoundFontSamples& samples, const PresetKey& key,
                                 const std::string& name, double quieter, const snd::Build& build,
                                 const std::set<uint8_t>* keys)
{
    sf2::Instrument instrument;
    instrument.name = name;
    instrument.zones.push_back(GlobalZone(key));
    if (banks.Bank() != nullptr)
    {
        for (const PresetZone& z : PresetZones(*banks.Bank(), key))
        {
            if (const auto sample = samples.Get(banks, z.region))
            {
                for (const PresetZone& tuned : TunedZones(z, *banks.Wave(z.region), keys))
                {
                    instrument.zones.push_back(RegionZone(tuned, sample->first, sample->second, quieter, build));
                }
            }
        }
    }

    return instrument;
}

// The volume that `archive` gives `sequence`, or nothing when the archive doesn't hold the sequence.
std::optional<uint8_t> ArchiveVolume(const sdat::Archive& archive, const ntdlib::ntr::SequenceRef& sequence)
{
    if (!sequence.archived)
    {
        if (sequence.index < archive.sequences.size() && archive.sequences[sequence.index])
        {
            return archive.sequences[sequence.index]->volume;
        }

        return std::nullopt;
    }

    if (sequence.index >= archive.sequence_archives.size() || !archive.sequence_archives[sequence.index])
    {
        return std::nullopt;
    }
    const sdat::SequenceArchive parsed =
        sdat::SequenceArchive::Parse(archive.File(archive.sequence_archives[sequence.index]->file_id));
    if (*sequence.archived >= parsed.sequences.size())
    {
        return std::nullopt;
    }

    return parsed.sequences[*sequence.archived].volume;
}

// The SoundFont of a sequence's performance: a preset for each preset of the performance, named `names`, and the copies
// that MIDI channel 10 plays. SoundFont zones can't amplify their samples. Every zone takes the cut of a zone panned
// fully to one side. Only the keys that the sequence plays take their timer's tuning, and the other keys join their
// runs (TunedZones). A zone for each run of keys of one tuning over every key comes near SoundFont's limit of 65,535
// generators in a large sequence. Adds the builder's warnings to `warnings`.
sf2::SoundFont SequenceSoundFont(const Performance& perf, const seqlib::midi::MidiReport& midi, BankSet& banks,
                                 const std::vector<std::string>& names, const snd::Build& build,
                                 std::vector<std::string>& warnings)
{
    const double quieter = ntdlib::sequence_export::PanCut();

    sf2::SoundFont sf;
    SoundFontSamples samples(sf);
    for (std::size_t i = 0; i < perf.presets.size(); i++)
    {
        const PresetKey& key = perf.presets[i];
        if (banks.Bank() != nullptr && PresetZones(*banks.Bank(), key).empty())
        {
            warnings.push_back(names[i] + ": bank " + std::to_string(perf.bank) +
                               " has no instrument that plays for program " + std::to_string(key.program));
        }
        const std::set<uint8_t> none;
        const std::set<uint8_t>& keys = i < perf.preset_keys.size() ? perf.preset_keys[i] : none;
        sf2::AddInstrumentPreset(sf, static_cast<uint32_t>(i), names[i],
                                 PresetInstrument(banks, samples, key, names[i], quieter, build, &keys));
    }
    for (const uint32_t index : midi.channel_10_presets)
    {
        sf2::AddChannel10Copy(sf, index, warnings);
    }

    return sf;
}

} // namespace

ntdlib::sequence_export::ZoneBalance ZoneBalanceOf(const PresetZone& zone)
{
    // The driver reads a region's pan as a signed byte from the centre (Driver::ReadInstrument).
    return RegionZoneBalance(static_cast<int8_t>(zone.region.pan - 0x40), zone.track_pan);
}

ntdlib::sequence_export::ZoneBalance RegionZoneBalance(int region_offset, int track_pan)
{
    const int sum = snd::ChannelPan(region_offset, 127, track_pan - 64);

    return ntdlib::sequence_export::SummedPanZone(PanPosition(sum), PanGain(sum), PanController(track_pan),
                                                  PanGain(track_pan));
}

double ZoneGain(const PresetZone& zone)
{
    return ZoneBalanceOf(zone).gain;
}

double LfoHz(uint8_t speed)
{
    return speed * 1000.0 / (512.0 * kFrameMs);
}

std::vector<std::string> PresetNames(const std::vector<PresetKey>& keys)
{
    std::vector<std::pair<uint32_t, uint32_t>> programs;
    for (const PresetKey& key : keys)
    {
        programs.emplace_back(0, key.program);
    }

    return sf2::PresetNames(programs, false);
}

Conversion ConvertSequence(const sdat::Archive& archive, const ntdlib::ntr::SequenceRef& sequence,
                           const std::string& name, const PerformOptions& options, const std::string& program)
{
    // A preset for each pan of a track at a strike can pass the SoundFont's limits. The performance then takes the
    // tracks' pans in wider steps until the SoundFont fits (SettlePanStep).
    Conversion c;
    seqlib::midi::MidiReport midi;
    std::optional<BankSet> banks;
    sf2::SoundFont sf;
    std::vector<std::string> warnings;
    std::vector<std::string> names;
    const auto attempt = [&](int step)
    {
        PerformOptions perform = options;
        perform.pan_step = step;
        c = Conversion{};
        c.performance = Perform(archive, sequence, perform);

        // The driver runs a tick at the start of a later frame than MIDI's tempo puts it.
        midi = ntdlib::sequence_export::WriteMidiFile(c, name, {seqlib::midi::FrameTiming::kFrameStart});

        banks.emplace(archive, c.performance.bank);
        warnings.clear();
        names = PresetNames(c.performance.presets);
        sf = SequenceSoundFont(c.performance, midi, *banks, names, options.build, warnings);

        return std::ranges::any_of(c.performance.presets, [](const PresetKey& key) { return key.track_pan != 64; });
    };
    ntdlib::sequence_export::SettlePanStep(options.pan_step, sf, attempt, warnings);

    ntdlib::sequence_export::WriteSoundFont(c, sf, name, "Converted by " + program + " from sequence " + name + ".",
                                            program);
    c.sfz = BuildSfz(c.performance, midi, *banks, options.build, name, names, program);
    ntdlib::sequence_export::CollectWarnings(c, midi, warnings, banks->Warnings());

    // The SDK plays a sequence of volume 0 silent (StartCommands in ntr/archive_player.h), and the files do too.
    if (ArchiveVolume(archive, sequence) == 0)
    {
        c.warnings.push_back("volume 0 in the sound archive. The game plays it silent, and so does the conversion.");
    }

    return c;
}

ntdlib::sequence_export::BankConversion ConvertBank(const sdat::Archive& archive, uint16_t bank,
                                                    std::span<const uint32_t> programs, const snd::Build& build,
                                                    const std::string& program)
{
    if (bank >= archive.banks.size() || !archive.banks[bank])
    {
        throw xsflib::FormatError("the archive has no bank " + std::to_string(bank));
    }

    // The programs that play something. A track starts with the regions' envelopes, at the centre, and with its LFO at
    // a depth of 0.
    ntdlib::sequence_export::BankConversion c;
    BankSet banks(archive, bank);
    const auto plays = [&banks](uint32_t p)
    {
        return banks.Bank() != nullptr && p <= 0xFFFF &&
               !PresetZones(*banks.Bank(), PresetKey{.program = static_cast<uint16_t>(p)}).empty();
    };
    const std::vector<uint32_t> playing = detail::PlayingPrograms(programs, bank, plays, c.warnings);

    // SoundFont zones can't amplify their samples. Every zone takes the cut of a zone panned fully to one side.
    const double quieter = ntdlib::sequence_export::PanCut();

    const auto part = [&](std::span<const uint32_t> run)
    {
        sf2::SoundFont sf;
        SoundFontSamples samples(sf);
        for (const uint32_t p : run)
        {
            const std::string name = "Program " + std::to_string(p);
            sf2::AddInstrumentPreset(sf, p, name,
                                     PresetInstrument(banks, samples, PresetKey{.program = static_cast<uint16_t>(p)},
                                                      name, quieter, build, nullptr));
        }

        return sf;
    };
    sf2::SoundFont whole = part(playing);
    const std::string name =
        archive.banks[bank]->name.empty() ? "BANK_" + std::to_string(bank) : archive.banks[bank]->name;
    c.sound_fonts = ntdlib::sequence_export::BankSoundFonts(whole, playing, part, name, program);
    c.sfz = BuildBankSfz(playing, banks, build, name, program);
    c.warnings.insert(c.warnings.end(), banks.Warnings().begin(), banks.Warnings().end());

    return c;
}

} // namespace ntdlib::sequence_export::ntr
