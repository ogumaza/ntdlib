// SPDX-License-Identifier: MIT

// DSE's conversion (see convert.h). This file builds the SoundFont, and sfz.cpp the SFZ files. seqlib writes the MIDI
// and SoundFont files.
//
// Each zone takes its split's keys, velocities, sample, pan and envelope. A split's keys split into runs that each take
// the tuning at which the voice's timer plays them (TunedZones). A sequence's SoundFont tunes only the keys that the
// sequence plays. A zone for each run of keys of one tuning over every key could pass SoundFont's limit of 65,535
// generators in a large sequence. A bank's SoundFonts and every SFZ file tune every key. The driver adds a split's pan
// to the channel's pan. CC10 and CC11 contain the position and the level of the part's pan (the performer). A zone
// contains the rest of the sum: its position against the position of CC10, and its level against the level of CC11
// (ZoneBalanceOf, linear_pan.h). A zone's attenuation gives its volume and that level. A zone whose sum is further off
// the centre than its part then plays above full level. Every zone of every SoundFont takes the cut of a zone at full
// volume panned fully to one side (PanCut), and the SFZ files keep the level. For a mixer that pans linearly
// (PerformOptions::linear_pans), a zone keeps the pan of its split and plays at its volume, with no cut. A zone's
// velocity modulators give the volume LFO's shift and swing at velocities below 127 (AddVelocityModulators). For a
// target that plays no volume LFO (PerformOptions::volume_lfos_as_mean_power), a split becomes a zone for each range of
// velocities whose mean power stays within 1 dB (MeanPowerRanges). The SoundFont then holds no volume LFO. A zone can't
// play above full level, and the mean power stops at the zone's headroom (ZoneHeadroomDb). Presets that MIDI channel 10
// plays also get a copy in bank 128. Synthesizers look for drums there.

#include "ntdlib/sequence_export/dse/convert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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
#include "xsflib/bytes.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/convert.h"
#include "ntdlib/sequence_export/dse/instruments.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/psg_samples.h"
#include "sequence_export/ntr/bank_programs.h"
#include "sequence_export/sf2_build.h"

namespace ntdlib::sequence_export::dse
{

namespace sf2 = seqlib::sf2;

namespace
{

// The first of `shapes` with `output`, or null.
const LfoShape* FirstOf(const std::vector<LfoShape>& shapes, uint8_t output)
{
    const auto found = std::ranges::find(shapes, output, &LfoShape::output);
    return found != shapes.end() ? &*found : nullptr;
}

// The target of a SoundFont's zones (PerformOptions).
struct ZoneTarget
{
    bool linear_pans = false;
    bool volume_lfos_as_mean_power = false;
    bool one_velocity_range = false;
};

// The preset's global zone: seqlib's kGlobalZoneModulators, and the rates and delays of its first pitch LFO and its
// first volume LFO. The pitch LFO's depth goes here. The volume LFO's depth depends on the zone's level, and goes in
// each zone. A target that plays no volume LFO takes none.
sf2::Zone GlobalZone(const std::vector<LfoShape>& shapes, ZoneTarget target)
{
    sf2::Zone global;
    global.modulators.assign(sf2::kGlobalZoneModulators.begin(), sf2::kGlobalZoneModulators.end());
    if (const LfoShape* pitch = FirstOf(shapes, kPitchOutput))
    {
        global.generators.push_back(sf2::Generator::Value(sf2::kFreqVibLfo, sf2::LfoFrequency(pitch->hz)));
        global.generators.push_back(sf2::Generator::Value(
            sf2::kDelayVibLfo,
            sf2::ToTimecents(pitch->delay * 1000.0, sf2::kShortestTimecents, sf2::kLongestHoldTimecents)));
        global.generators.push_back(
            sf2::Generator::Value(sf2::kVibLfoToPitch, std::clamp<int>(sf2::ToAmount(pitch->depth), -12000, 12000)));
    }
    const LfoShape* volume = FirstOf(shapes, kVolumeOutput);
    if (volume != nullptr && !target.volume_lfos_as_mean_power)
    {
        global.generators.push_back(sf2::Generator::Value(sf2::kFreqModLfo, sf2::LfoFrequency(volume->hz)));
        global.generators.push_back(sf2::Generator::Value(
            sf2::kDelayModLfo,
            sf2::ToTimecents(volume->delay * 1000.0, sf2::kShortestTimecents, sf2::kLongestHoldTimecents)));
    }
    return global;
}

// The level of `zone` against full level from its volume alone, as an amplitude: the square of the volume.
double VolumeLevel(const PresetZone& zone)
{
    const double volume = zone.volume / 127.0;
    return volume * volume;
}

// The velocity modulators onto generator `destination` with `amounts` (VolumeLfoVelocityOf). `concave_base` is the
// amount of the default modulator that the concave one replaces (section 9.5.1). An amount that rounds to 0 adds
// nothing.
void AddVelocityModulators(sf2::Zone& zone, uint16_t destination, const VelocityAmounts& amounts, int concave_base)
{
    const auto add = [&](uint16_t source, uint16_t amount_source, double value, int base)
    {
        const long amount = std::lround(value);
        if (amount != 0)
        {
            zone.modulators.push_back({source, destination,
                                       static_cast<int16_t>(std::clamp<long>(base + amount, INT16_MIN, INT16_MAX)),
                                       amount_source, sf2::kLinear});
        }
    };
    add(sf2::kSrcVelocityLinearNegative, sf2::kNoController, amounts.linear, 0);
    add(sf2::kSrcVelocityConcaveNegative, sf2::kNoController, amounts.concave, concave_base);
    add(sf2::kSrcVelocityLinearNegative, sf2::kSrcVelocityConcaveNegative, amounts.linear_concave, 0);
    add(sf2::kSrcVelocityConcaveNegative, sf2::kSrcVelocityConcaveNegative, amounts.concave_squared, 0);
}

// The zone of `tuned` with sample `sample`, `lfo_db` louder, for a driver whose ticks take `tick_microseconds`. With
// `target.linear_pans`, the zone keeps the pan of the split for a mixer that pans linearly. Its level is then the
// square of its volume alone. Without `target.volume_lfos_as_mean_power`, the zone contains the first volume LFO, and
// velocity modulators of its shift and swing (VolumeLfoVelocityOf).
sf2::Zone RegionZone(const TunedZone& tuned, uint16_t sample, bool loop, double lfo_db,
                     const std::vector<LfoShape>& shapes, int tick_microseconds, ZoneTarget target)
{
    const PresetZone& z = tuned.zone;
    const ZoneTuning& tuning = tuned.tuning;
    const Sf2Envelope e = ConvertEnvelope(z.envelope, tick_microseconds);
    const double headroom = ZoneHeadroomDb(z, target.linear_pans);
    sf2::ZoneValues values;
    values.keys = {z.low_key, z.high_key};
    values.velocities = {z.low_velocity, z.high_velocity};
    values.attenuation = std::isfinite(headroom)
                             ? std::clamp<double>(10.0 * (headroom - lfo_db), 0.0, sf2::kMaxCentibels)
                             : double{sf2::kMaxCentibels};
    values.pan = target.linear_pans ? static_cast<int>(std::lround(500.0 * LinearPanPosition(z.pan)))
                                    : static_cast<int>(std::lround(500.0 * ZoneBalanceOf(z).position));
    values.attack = e.attack;
    values.hold = e.hold;
    values.decay = e.decay;
    values.sustain = e.sustain;
    values.release = e.release;
    values.root_key = tuning.root_key;
    values.coarse_tune = tuning.coarse;
    values.fine_tune = tuning.fine;
    values.loop = loop;
    values.exclusive_class = z.exclusive_class;
    values.sample = sample;

    sf2::Zone zone = sf2::RegionZone(values);
    const LfoShape* volume = FirstOf(shapes, kVolumeOutput);
    if (volume != nullptr && !target.volume_lfos_as_mean_power)
    {
        sf2::AddGenerator(zone, sf2::kModLfoToVolume,
                          std::clamp<int>(sf2::ToAmount(10.0 * VolumeSwingOf(*volume, z).swing), -960, 960));
        const VolumeLfoVelocity velocity = VolumeLfoVelocityOf(shapes, z);
        AddVelocityModulators(zone, sf2::kInitialAttenuation, velocity.attenuation, sf2::kDefaultVelocityAttenuation);
        AddVelocityModulators(zone, sf2::kModLfoToVolume, velocity.swing, 0);
    }
    return zone;
}

// Adds the zones of `tuned` to `instrument`, as RegionZone makes them. The zone's level includes the shift of its
// volume LFOs. With `target.volume_lfos_as_mean_power`, it takes a zone for each range of its velocities that plays at
// one mean power of its volume LFOs (MeanPowerRanges), or one zone with `target.one_velocity_range`.
void AddTunedZones(sf2::Instrument& instrument, const TunedZone& tuned, uint16_t sample, bool loop,
                   const std::vector<LfoShape>& shapes, int tick_microseconds, ZoneTarget target)
{
    if (!target.volume_lfos_as_mean_power)
    {
        instrument.zones.push_back(
            RegionZone(tuned, sample, loop, VolumeShiftDb(shapes, tuned.zone), shapes, tick_microseconds, target));
        return;
    }

    const double headroom = ZoneHeadroomDb(tuned.zone, target.linear_pans);
    for (const MeanPowerRange& range :
         MeanPowerRanges(shapes, tuned.zone, headroom, target.one_velocity_range ? 1 : kMostMeanPowerRanges))
    {
        TunedZone part = tuned;
        part.zone.low_velocity = range.low_velocity;
        part.zone.high_velocity = range.high_velocity;
        instrument.zones.push_back(RegionZone(part, sample, loop, range.power_mean, shapes, tick_microseconds, target));
    }
}

// The samples of a sequence's SoundFont: each wave's sample, added once, on first use.
class SoundFontSamples
{
public:
    // The sample of `bank`'s wave, its rate, and whether it loops, or nothing for a wave that can't be read.
    struct Sample
    {
        uint16_t id = 0;
        uint32_t rate = 0;
        bool loop = false;
    };

    explicit SoundFontSamples(sf2::SoundFont& sf) : sf_(sf)
    {
    }

    std::optional<Sample> Get(BankSet& banks, uint16_t bank, uint16_t wave)
    {
        const auto key = std::pair{bank, wave};
        if (const auto it = samples_.find(key); it != samples_.end())
        {
            return it->second;
        }

        std::optional<Sample> sample;
        if (const Pcm* pcm = banks.Wave(bank, wave))
        {
            const std::vector<uint16_t> ids = sf2::AddSamples(sf_, seqlib::PrepareForSoundFont(*pcm),
                                                              BankSet::WaveName(bank, wave), pcm->sample_rate, 60);
            sample = Sample{ids.at(0), pcm->sample_rate, pcm->loop};
        }

        return samples_.emplace(key, sample).first->second;
    }

private:
    sf2::SoundFont& sf_;
    std::map<std::pair<uint16_t, uint16_t>, std::optional<Sample>> samples_;
};

// The SoundFont of a sequence's performance for `target`: a preset for each preset of the performance, named `names`,
// and the copies that MIDI channel 10 plays. Only the keys that the sequence plays take their timer's tuning, and the
// other keys join their runs (TunedZones). Adds the builder's warnings to `warnings`.
sf2::SoundFont SequenceSoundFont(const Performance& perf, const seqlib::midi::MidiReport& midi, BankSet& banks,
                                 const std::vector<std::string>& names, ZoneTarget target,
                                 std::vector<std::string>& warnings)
{
    sf2::SoundFont sf;
    SoundFontSamples samples(sf);
    for (std::size_t i = 0; i < perf.presets.size(); i++)
    {
        const PresetKey& key = perf.presets[i];
        const std::vector<LfoShape> shapes = PresetLfos(key, perf.tick_microseconds);
        sf2::Instrument instrument;
        instrument.name = names[i];
        instrument.zones.push_back(GlobalZone(shapes, target));
        const ntdlib::dse::WaveBank* bank = banks.Bank(key.bank);
        const std::vector<PresetZone> zones = bank != nullptr ? PresetZones(*bank, key) : std::vector<PresetZone>{};
        if (zones.empty())
        {
            warnings.push_back(names[i] + ": bank " + std::to_string(key.bank) +
                               " has no split that plays for program " + std::to_string(key.program));
        }
        const std::set<uint8_t> none;
        const std::set<uint8_t>& keys = i < perf.preset_keys.size() ? perf.preset_keys[i] : none;
        for (const PresetZone& z : zones)
        {
            if (const auto sample = samples.Get(banks, key.bank, z.wave))
            {
                for (const TunedZone& tuned : TunedZones(CentredZone(z, shapes, false), sample->rate, &keys))
                {
                    AddTunedZones(instrument, tuned, sample->id, sample->loop, shapes, perf.tick_microseconds, target);
                }
            }
        }

        sf2::AddInstrumentPreset(sf, static_cast<uint32_t>(i), names[i], std::move(instrument));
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
    const int sum = ntdlib::dse::VoicePan(zone.pan, zone.channel_pan, 0);

    return ntdlib::sequence_export::SummedPanZone(PanPositionOf(zone.build, sum), PanGainOf(zone.build, sum),
                                                  PanControllerOf(zone.build, zone.channel_pan),
                                                  PanGainOf(zone.build, zone.channel_pan));
}

double ZoneLevel(const PresetZone& zone)
{
    return VolumeLevel(zone) * ZoneBalanceOf(zone).gain;
}

double ZoneHeadroomDb(const PresetZone& zone, bool linear_pans)
{
    const double level = linear_pans ? VolumeLevel(zone) : ZoneLevel(zone);
    const double cut = linear_pans ? 0.0 : PanCutOf(zone.build);
    return level > 0.0 ? (cut - 200.0 * std::log10(level)) / 10.0 : std::numeric_limits<double>::infinity();
}

std::vector<std::string> PresetNames(const std::vector<PresetKey>& keys)
{
    std::vector<std::pair<uint32_t, uint32_t>> programs;
    for (const PresetKey& key : keys)
    {
        programs.emplace_back(key.bank, key.program);
    }

    return sf2::PresetNames(programs, true);
}

Conversion ConvertSequence(const SequenceFiles& files, const std::string& name, const PerformOptions& options,
                           const std::string& program)
{
    return ConvertSequence(files, name, options, program, {});
}

Conversion ConvertSequence(const SequenceFiles& files, const std::string& name, const PerformOptions& options,
                           const std::string& program, const std::map<uint16_t, std::string>& sfz_bank_names)
{
    // A preset for each pan of a part at a strike can pass the SoundFont's limits. The performance then takes the
    // parts' pans in wider steps until the SoundFont fits (SettlePanStep). SoundFont zones can't amplify their samples.
    // Every zone takes the cut of a zone at full volume panned fully to one side. A zone for a mixer that pans linearly
    // plays at its volume, and takes none (ZoneHeadroomDb).
    BankSet banks(files);
    const ZoneTarget target{.linear_pans = options.linear_pans,
                            .volume_lfos_as_mean_power = options.volume_lfos_as_mean_power,
                            .one_velocity_range = options.one_velocity_range};
    Conversion c;
    seqlib::midi::MidiReport midi;
    sf2::SoundFont sf;
    std::vector<std::string> warnings;
    std::vector<std::string> names;
    const auto attempt = [&](int step)
    {
        PerformOptions perform = options;
        perform.pan_step = step;
        c = Conversion{};
        c.performance = Perform(files, perform);

        // The driver runs a tick of the sequence in a later tick of its own than MIDI's tempo puts it.
        midi = ntdlib::sequence_export::WriteMidiFile(c, name, {seqlib::midi::FrameTiming::kFrameStart});

        warnings.clear();
        names = PresetNames(c.performance.presets);
        sf = SequenceSoundFont(c.performance, midi, banks, names, target, warnings);

        return std::ranges::any_of(c.performance.presets, [](const PresetKey& key) { return key.channel_pan != 64; });
    };
    ntdlib::sequence_export::SettlePanStep(options.pan_step, sf, attempt, warnings);

    ntdlib::sequence_export::WriteSoundFont(
        c, sf, name, "Converted by " + program + (files.effects ? " from sound effect " : " from song ") + name + ".",
        program);

    // SFZ players apply CC10 and CC11 of the MIDI file by the sin/cos law. They can't follow a mixer that pans
    // linearly.
    banks.SetSfzNames(sfz_bank_names);
    if (!options.linear_pans)
    {
        c.sfz = BuildSfz(c.performance, midi, banks, name, names, program, c.performance.approximations);
    }
    ntdlib::sequence_export::CollectWarnings(c, midi, warnings, banks.Warnings());

    return c;
}

ntdlib::sequence_export::BankConversion ConvertBank(const ntdlib::dse::WaveBank& bank,
                                                    const ntdlib::dse::WaveBank* main_bank,
                                                    std::span<const uint32_t> programs, int tick_microseconds,
                                                    const std::string& name, const std::string& program,
                                                    ntdlib::dse::Build build)
{
    const auto id = bank.Id();
    const auto key_of = [&bank, id, build](uint32_t p)
    {
        const auto number = static_cast<uint16_t>(p);
        return PresetKey{
            .bank = id, .program = number, .lfos = ntdlib::dse::ProgramLfos(bank, number, build), .build = build};
    };

    // The programs that play something.
    ntdlib::sequence_export::BankConversion c;
    BankSet banks({.banks = {&bank}, .main_bank = main_bank});
    const auto plays = [&bank, &key_of](uint32_t p)
    {
        return p <= 0x7FFF && !PresetZones(bank, key_of(p)).empty();
    };
    const std::vector<uint32_t> playing = detail::PlayingPrograms(programs, id, plays, c.warnings);

    // SoundFont zones can't amplify their samples. Every zone takes the cut of a zone at full volume panned fully to
    // one side (ZoneHeadroomDb).
    const auto part = [&](std::span<const uint32_t> run)
    {
        sf2::SoundFont sf;
        SoundFontSamples samples(sf);
        for (const uint32_t p : run)
        {
            const PresetKey key = key_of(p);
            const std::vector<LfoShape> shapes = PresetLfos(key, tick_microseconds);
            const std::string preset = "Program " + std::to_string(p);
            sf2::Instrument instrument;
            instrument.name = preset;
            instrument.zones.push_back(GlobalZone(shapes, {}));
            for (const PresetZone& z : PresetZones(bank, key))
            {
                if (const auto sample = samples.Get(banks, id, z.wave))
                {
                    for (const TunedZone& tuned : TunedZones(CentredZone(z, shapes, false), sample->rate))
                    {
                        AddTunedZones(instrument, tuned, sample->id, sample->loop, shapes, tick_microseconds, {});
                    }
                }
            }
            sf2::AddInstrumentPreset(sf, p, preset, std::move(instrument));
        }

        return sf;
    };
    sf2::SoundFont whole = part(playing);
    c.sound_fonts = ntdlib::sequence_export::BankSoundFonts(whole, playing, part, name, program);
    c.sfz = BuildBankSfz(playing, banks, id, tick_microseconds, name, program, build, c.warnings);
    c.warnings.insert(c.warnings.end(), banks.Warnings().begin(), banks.Warnings().end());

    return c;
}

} // namespace ntdlib::sequence_export::dse
