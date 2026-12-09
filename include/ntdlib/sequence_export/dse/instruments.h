// SPDX-License-Identifier: MIT

// The programs of DSE's wave banks as the zones of SoundFont and SFZ presets, the waves that their splits play, and
// DSE's envelopes and LFOs in SoundFont's and SFZ's terms.
//
// A split of a program plays a wave of its bank for the keys and velocities in its ranges. A note takes a voice for
// each split that holds its key and velocity, and so does a SoundFont or SFZ note for each zone or region. A voice
// plays its wave at the rate of its pitch: the driver's table gives each pitch a rate, and the split's tuning moves the
// key's pitch. A bank's waves can be in the main bank's samples. The sound unit plays the waves without interpolation.
//
// A voice's volume is the square of the product of the channel's volumes, the note's level and the envelope's level.
// The note's level is the product of the velocity, the program's volume and the split's volume. The envelope's level
// moves linearly from 0 to 127 in each stage: an attack from its start level, a hold, a decay to the sustain level, a
// fade of the sustain to 0 or a sustain that holds, and a release. Its square rises and falls slowly near full level,
// and quickly near silence. SoundFont's and SFZ's attacks rise linearly in amplitude, and their decays and releases
// fall linearly in dB. The times of each come from fits to the driver's levels.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/pcm.h"
#include "seqlib/sf2/units.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/sequence_export/dse/performance.h"

namespace ntdlib::sequence_export::dse
{

// A decoded wave, and its rate in the bank.
struct Pcm : seqlib::Pcm
{
    uint32_t sample_rate = 0;
};

// A zone of a preset: a split of the program, with the channel's envelope over the split's.
struct PresetZone
{
    uint8_t low_key = 0;
    uint8_t high_key = 127;
    uint8_t low_velocity = 0;
    uint8_t high_velocity = 127;
    uint16_t wave = 0;  // the wave's slot in the bank
    uint8_t format = 0; // the wave's byte 0x13: 0 PCM8, 1 PCM16 and 2 IMA-ADPCM
    int16_t tuning = 0; // the split's change of the key's pitch, in 256ths of a semitone
    uint8_t volume = 0; // the product of the program's and the split's volumes, over 127
    uint8_t pan = 0x40; // the split's pan
    ntdlib::dse::EnvelopeValues envelope;

    // The split's key group where the group allows a channel one voice, or 0. A note of such a group takes the voice
    // of the group's last note on the channel. A SoundFont note of the exclusive class cuts the other notes of the
    // class on its MIDI channel, and so does an SFZ note of the group (group and off_by). The performer therefore puts
    // a note on a part with the notes of its class that it cuts, and on another part where the driver keeps one.
    uint8_t exclusive_class = 0;

    // The build of the driver (PresetKey::build). The revolution build plays the zone's pitch and pan on AX: SSD's
    // frequencies tune it (TuningOf), and SSD's table of mix levels pans it (PanPositionOf).
    ntdlib::dse::Build build = ntdlib::dse::Build::kLater;

    // The pan of the part in the preset key (PresetKey::channel_pan). The zone contains the summed pan against it
    // (ZoneBalanceOf).
    uint8_t channel_pan = 64;
};

// A pan from 0 to 127 in the terms of SoundFont's and SFZ's players, which pan by the sin/cos law, for a voice of
// `build`. PanPositionOf gives the position from -1 for full left to 1 for full right at which that law gives the two
// sides the console's balance. PanGainOf gives the console's level of both sides together against that law's. The
// DS's builds play their pans on the sound unit, a mixer that pans linearly (linear_pan.h: PanPosition and PanGain).
// The revolution build mixes a voice's level to each side by SSD's table (dse::RevolutionMix): each side moves
// linearly from full level at its side to 23,239/32,768 at pan 64 and to 0 at the other side. The gain is 1 at the
// sides, 1.003 at pan 64, and 0.925 at pans 32 and 96. PanControllerOf gives CC10's value for the pan's position.
double PanPositionOf(ntdlib::dse::Build build, int pan);
double PanGainOf(ntdlib::dse::Build build, int pan);
uint8_t PanControllerOf(ntdlib::dse::Build build, int pan);

// The attenuation in centibels that every zone of a SoundFont of `build` takes: the gain of the loudest pan against
// the centre's. A zone at full volume at that pan then plays at full level. On the DS that is a side (PanCut). In the
// revolution build it is the centre itself, and the cut is 0.
double PanCutOf(ntdlib::dse::Build build);

// The zones of `key`'s program in `bank`, one for each split in the order of the driver's search. A split whose wave is
// missing from the bank has no zone.
std::vector<PresetZone> PresetZones(const ntdlib::dse::WaveBank& bank, const PresetKey& key);

// The volume envelope in SoundFont's terms: times in timecents, and the sustain in centibels of attenuation. The decay
// and the release times give a fall of 100 dB.
struct Sf2Envelope
{
    int attack = seqlib::sf2::kShortestTimecents, hold = seqlib::sf2::kShortestTimecents,
        decay = seqlib::sf2::kShortestTimecents, sustain = 0, release = seqlib::sf2::kShortestTimecents;
};

// The envelope of `e` as the driver steps it with a tick of `tick_microseconds` (dse::PlayerOptions).
Sf2Envelope ConvertEnvelope(const ntdlib::dse::EnvelopeValues& e, int tick_microseconds);

// The amplitude envelope in SFZ's terms: times in seconds, and the sustain in percent of full amplitude. The decay and
// the release fall by a factor of e^-8 (69.49 dB) over their time. sfzformat.com's ampeg_attack page gives that fall.
struct SfzEnvelope
{
    double attack = 0.0, hold = 0.0, decay = 0.0, sustain = 100.0, release = 0.0;
};

// The same in SFZ's terms.
SfzEnvelope ConvertEnvelopeForSfz(const ntdlib::dse::EnvelopeValues& e, int tick_microseconds);

// The envelope's level below which a voice is silent at every volume. The driver squares the level: 12 of 127 plays 41
// dB down, and 11 gives every voice a hardware volume of 0 (dse::VoiceView::volume).
inline constexpr uint8_t kInaudibleLevel = 12;

// The same in the revolution build. AX plays every level above 0: a level of 1 at full volume plays at 2 of 32,768
// (dse::RevolutionLevel). SSD's release runs down to level 0 before SSD stops the voice.
inline constexpr uint8_t kRevolutionInaudibleLevel = 1;

// The envelope's level below which a voice of `build` is silent at every volume.
constexpr uint8_t InaudibleLevel(ntdlib::dse::Build build)
{
    return build == ntdlib::dse::Build::kRevolution ? kRevolutionInaudibleLevel : kInaudibleLevel;
}

// The amplitude of a level of the driver's envelope against full level: the square of the level over 127.
double LevelAmplitude(int level);

// The fit of an envelope in milliseconds, before SoundFont's and SFZ's limits: an attack's linear ramp, a hold, a
// decay's time of a fall of 100 dB, its sustain in centibels of attenuation, and a release's time of a fall of 100 dB.
// ConvertEnvelope and ConvertEnvelopeForSfz write it within their formats' limits.
struct EnvelopeFit
{
    double ramp_ms = 0.0;
    double hold_ms = 0.0;
    double decay_ms = 0.0;
    double sustain_cb = 0.0;
    double release_ms = 0.0;

    // The amplitude against full level `ms` after a held note's start: a linear ramp, the hold, then a fall linear in
    // dB to the sustain.
    double Held(double ms) const;

    // The amplitude `ms` after the release's start, against the amplitude where the release starts.
    double Released(double ms) const;
};

// The fit of `e` with a tick of `tick_microseconds`.
EnvelopeFit EnvelopeFitOf(const ntdlib::dse::EnvelopeValues& e, int tick_microseconds);

// How far the fit of a voice's envelope may depart from the driver's levels, and for how long, before the note lists
// the stage (Performance::approximations). The performer compares the two in each of the driver's ticks while the
// voice's hardware volume is above 0: the fit's amplitude against the square of the level over full level. A stage
// counts where they differ by more than kEnvelopeDepartureDb for kEnvelopeDepartureMs in a row. A tail that rings on
// in the files where the console falls silent counts after the same time.
inline constexpr double kEnvelopeDepartureDb = 3.0;
inline constexpr double kEnvelopeDepartureMs = 200.0;

// The outputs of an LFO (LfoValues::output and LfoShape::output).
constexpr uint8_t kPitchOutput = 1;
constexpr uint8_t kVolumeOutput = 2;
constexpr uint8_t kPanOutput = 3;

// An LFO of a preset in the units that SoundFont and SFZ take: its rate in Hz, its delay and fade in seconds, and half
// its swing: in cents of pitch, in steps of the note's level from 0 to 127, or in steps of the pan from 0 to 127.
// `offset` is the middle of the swing in the same units. It is 0 for a waveform that swings around 0, and `depth` or
// -`depth` for one that swings from 0 to one side. `triangle` is set when the driver's waveform is the triangle that
// swings from 0 up to the top first and around 0, as SoundFont's LFOs do.
struct LfoShape
{
    uint8_t output = 0; // 1 the pitch, 2 the volume and 3 the pan
    uint8_t waveform = 0;
    double hz = 0.0;
    double delay = 0.0;
    double fade = 0.0;
    double depth = 0.0;
    bool triangle = false;
    double offset = 0.0;
};

// The preset's LFOs that change the sound, in the order of their slots, with a tick of `tick_microseconds` in the
// game's settings.
std::vector<LfoShape> PresetLfos(const PresetKey& key, int tick_microseconds);

// The middle of the swing of the LFOs of `output` in `shapes`: the sum of their offsets, in cents of pitch or in steps
// of the pan. With `from_start`, only the LFOs without a delay or a fade count. Those swing around the middle from the
// note's start.
double LfoCentre(const std::vector<LfoShape>& shapes, uint8_t output, bool from_start);

// `zone` with the middle of the swing of its pitch LFOs and its pan LFOs (LfoCentre). The voice update adds an LFO's
// output to the voice's pitch and pan (0x02074194). Most waveforms swing from 0 to one side, and SoundFont's LFO and
// a target without LFOs swing around the zone's tuning and pan. The tuning therefore adds the middle of the pitch LFOs,
// in 256ths of a semitone, and the pan adds the middle of the pan LFOs, held from 0 to 127. `from_start` is as for
// LfoCentre.
PresetZone CentredZone(const PresetZone& zone, const std::vector<LfoShape>& shapes, bool from_start);

// A volume LFO in dB, at the level of the zone's notes at a velocity of 127. The driver adds the LFO to the note's
// level and holds the sum from 0 to 127 before it squares it (0x02074194). `shift` is the change of the zone's level
// and `swing` half the LFO's swing in dB, with the sign of the LFO's depth: the straight line in dB that fits the
// driver's level best, by least squares weighted by the driver's power, with its peak at most at the held level of
// 127. A listener and a measure's windows follow the power. `power_mean` is the mean power of the driver's level
// against the zone's in dB: 10 log10 of the mean of (held / level)^4. It is the level of a target that plays no volume
// LFO (PerformOptions::volume_lfos_as_mean_power).
struct VolumeSwing
{
    double shift = 0.0;
    double swing = 0.0;
    double power_mean = 0.0;
};
VolumeSwing VolumeSwingOf(const LfoShape& lfo, const PresetZone& zone);

// The same for notes at `level` of 127 in place of the zone's level: the product of the note's velocity and the
// zone's volume, over 127. The line's peak stays at most 40 log10(127 / level) dB above the note's level.
VolumeSwing VolumeSwingAt(const LfoShape& lfo, double level);

// The swing of a volume LFO of `depth` steps of the note's level in dB, at the level of the zone's notes at a velocity
// of 127: half the difference between its two peaks around the zone's level, held from 1 to 127. It leaves out the
// LFO's offset and the shift of the zone's level. The converter takes VolumeSwingOf, and this stays for the API of
// 7.0.0.
double VolumeLfoDb(double depth, const PresetZone& zone);

// The sum of the shifts of the preset's volume LFOs in `shapes` for `zone`, in dB (VolumeSwing::shift).
double VolumeShiftDb(const std::vector<LfoShape>& shapes, const PresetZone& zone);

// The sum of the mean powers of the preset's volume LFOs in `shapes` for `zone`, in dB (VolumeSwing::power_mean).
double VolumeMeanDb(const std::vector<LfoShape>& shapes, const PresetZone& zone);

// The volume LFOs of `shapes` for notes of `zone` at `velocity`: the sums of their shifts and of their mean powers,
// and the swing of the first (VolumeSwingAt). The note's level is the velocity times the zone's volume, over 127. At
// a velocity of 127, the shift is VolumeShiftDb's and the mean power VolumeMeanDb's.
VolumeSwing VolumeLfosAt(const std::vector<LfoShape>& shapes, const PresetZone& zone, int velocity);

// The amounts in centibels of four modulators of the velocity onto one generator (section 8.2). Players read a velocity
// v of the negative linear source as l = 1 - v / 128, and of the negative concave source as c = -5/12 log10(v / 127)
// (section 8.2.1). The modulators give a l, b c, and with the concave source as the amount's source, d l c and e c^2.
// Each is about 0 at a velocity of 127.
struct VelocityAmounts
{
    double linear = 0.0;
    double concave = 0.0;
    double linear_concave = 0.0;
    double concave_squared = 0.0;
};

// The velocity modulators of a zone's volume LFOs (section 8.2). The zone's attenuation and modLfoToVolume take the
// shift and the swing at a velocity of 127. The modulators add their changes at the other velocities (VolumeLfosAt).
// `attenuation` is in centibels of attenuation. Players apply the modulators in full. `swing` is in centibels of
// modLfoToVolume. Each fits the driver's changes by least squares over the zone's velocities at which no volume LFO
// takes the note's level to 0. Where the level falls to 0, the voice is silent and the change in dB has no bound. A
// zone with fewer than four such velocities fits over all of them. SoundFont's default modulator of the velocity has
// the concave source onto the attenuation (seqlib::sf2::kVelocityToAttenuation). A zone's modulator with the same
// sources, destination and transform replaces it (section 9.5.1). That modulator has the default amount plus
// `attenuation.concave`.
struct VolumeLfoVelocity
{
    VelocityAmounts attenuation;
    VelocityAmounts swing;
};
VolumeLfoVelocity VolumeLfoVelocityOf(const std::vector<LfoShape>& shapes, const PresetZone& zone);

// The most in dB by which the SoundFont's level departs from the driver's for notes of `zone` at `velocity`, at either
// end of the swing of the first volume LFO, with the modulators of VolumeLfoVelocityOf. The performance lists a note
// whose level departs by more than kVolumeLfoDepartureDb.
inline constexpr double kVolumeLfoDepartureDb = 1.0;
double VolumeLfoDepartureDb(const std::vector<LfoShape>& shapes, const PresetZone& zone, int velocity);

// A zone's velocities for a target that plays no volume LFO (PerformOptions::volume_lfos_as_mean_power), in ranges
// that each play at one mean power of the volume LFOs. A zone can't play louder than `most_db` above its level: its
// attenuation then reaches 0. `power_mean` is in dB, from the mean powers that the range's velocities give, each at
// most `most_db` (VolumeLfosAt). The range of the zone's highest velocity plays that velocity's mean power, as the zone
// did before the ranges. Each other range plays the middle of its velocities' mean powers. Within a range, they stay
// within kMeanPowerRangeDb of it. A zone has up to `most_ranges` ranges, from its highest velocity down, and the last
// range takes the velocities that remain. The ranges cover the zone's velocities in ascending order. A zone without a
// volume LFO takes one range. A target whose regions have no velocity ranges takes one range for each zone
// (PerformOptions::one_velocity_range).
inline constexpr double kMeanPowerRangeDb = 1.0;
inline constexpr std::size_t kMostMeanPowerRanges = 8;
struct MeanPowerRange
{
    uint8_t low_velocity = 0;
    uint8_t high_velocity = 127;
    double power_mean = 0.0;
};
std::vector<MeanPowerRange> MeanPowerRanges(const std::vector<LfoShape>& shapes, const PresetZone& zone, double most_db,
                                            std::size_t most_ranges = kMostMeanPowerRanges);

// The most in dB by which the mean power of the range of MeanPowerRanges departs from the driver's for notes of `zone`
// at `velocity`.
double MeanPowerDepartureDb(const std::vector<LfoShape>& shapes, const PresetZone& zone, double most_db, int velocity,
                            std::size_t most_ranges = kMostMeanPowerRanges);

// The zone's root key and tuning in SoundFont's and SFZ's terms, for a sample of `sample_rate`: the voice's rate at
// the root key, without a bend, gives the tuning. The root key is the zone's key nearest to middle C. With `key`, the
// voice's rate at that key gives the tuning: the zone plays `key` at the timer's rate, within half a cent.
struct ZoneTuning
{
    bool operator==(const ZoneTuning&) const = default;

    int root_key = 60;
    int coarse = 0; // semitones
    int fine = 0;   // cents
};

ZoneTuning TuningOf(const PresetZone& zone, uint32_t sample_rate);
ZoneTuning TuningOf(const PresetZone& zone, uint32_t sample_rate, int key);

// A run of a zone's keys and the tuning that they share.
struct TunedZone
{
    PresetZone zone;
    ZoneTuning tuning;
};

// `zone`, in runs of its keys that take one tuning in whole cents (TuningOf at the key) for a sample of `sample_rate`,
// each run a zone of its own. The SoundFont's zones and the SFZ files' regions then play each key at the timer's rate,
// within half a cent. Where `keys` is given, only those keys take their tuning. Each other key joins the run of the
// nearest of those keys below it, or of the lowest above it. That adds no run. A zone without any of `keys` keeps the
// tuning at its root key.
std::vector<TunedZone> TunedZones(const PresetZone& zone, uint32_t sample_rate,
                                  const std::set<uint8_t>* keys = nullptr);

// The bend in semitones at which a SoundFont or SFZ player plays MIDI key `key` of `zone`, tuned as TunedZones tunes
// the key, at the rate of the voice's timer at `pitch`: the split's tuning, the key, the bend and the random pitch, in
// 256ths of a semitone (dse::VoiceTimer). The zone's tuning is in whole cents. Nothing where the timer gives no rate at
// `pitch` or at the key.
std::optional<double> TimerBend(const PresetZone& zone, uint32_t sample_rate, int key, uint16_t pitch);

// The sample rate of a wave of format `format` (byte 0x13) and rate `rate` (byte 0x20) in the SoundFont and the SFZ
// files: kPsgSampleRate for the PSG and the noise, and 32,728 Hz for a rate of 0. The zones' tunings give the pitch at
// any rate.
uint32_t SampleRateOf(uint8_t format, uint32_t rate);

// The banks of a song or a sound effect, with their decoded waves. A wave decodes once, on first use.
class BankSet
{
public:
    // The files must outlive the set.
    explicit BankSet(const SequenceFiles& files);

    // The bank of id `id` that the driver plays, the one loaded first, or null.
    const ntdlib::dse::WaveBank* Bank(uint16_t id) const;

    // The name of wave `wave` of bank `bank` among the sequence's samples: "w<bank>_<wave>".
    static std::string WaveName(uint16_t bank, uint16_t wave);

    // Gives the waves of each bank of `names` the name "<name>_<wave>" in the SFZ files (SfzBankNames).
    void SetSfzNames(std::map<uint16_t, std::string> names);

    // The name of wave `wave` of bank `bank` in the SFZ files: the one that SetSfzNames gives, or else WaveName's.
    std::string SfzWaveName(uint16_t bank, uint16_t wave) const;

    // The wave, or null for one that can't be read. A wave that can't be read gives a warning.
    const Pcm* Wave(uint16_t bank, uint16_t wave);

    const std::vector<std::string>& Warnings() const
    {
        return warnings_;
    }

private:
    std::map<uint16_t, const ntdlib::dse::WaveBank*> banks_;
    const ntdlib::dse::WaveBank* main_bank_ = nullptr;
    std::map<std::pair<uint16_t, uint16_t>, std::optional<Pcm>> waves_;
    std::map<uint16_t, std::string> sfz_names_;
    std::vector<std::string> warnings_;
};

} // namespace ntdlib::sequence_export::dse
