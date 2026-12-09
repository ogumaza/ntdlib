// SPDX-License-Identifier: MIT

// DSE's SFZ files (see convert.h).
//
// Each track's file has a <master> for each preset, selected by loprog and hiprog, and above 128 presets by bank select
// (CC0). The regions match the SoundFont's zones, each with the preset's LFOs. Every key takes the tuning at which the
// voice's timer plays it (TunedZones). The sound unit plays the waves without interpolation. The regions therefore
// take sample_quality=0.
//
// sfizz 1.2.3 scales a region by its amp_velcurve, and a region's curve gives the volume LFO's shift by velocity
// (VelocityCurve). The swing of a volume LFO by velocity goes through a <curve> of CC131, the note's velocity
// (SwingByVelocity). The curves take indices from kSfzFirstFreeCurve on, one for each set of values in a sequence's
// files. Each preset's text writes the header of each curve that its regions use. A region whose curve finds no index
// left plays its swing at velocity 127, and the approximations list it.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/sfz/opcodes.h"
#include "seqlib/sfz/text.h"
#include "seqlib/sfz/track_file.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/sequence_export/dse/convert.h"
#include "ntdlib/sequence_export/dse/instruments.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/sfz_bank_file.h"
#include "ntdlib/sequence_export/sfz_files.h"

namespace ntdlib::sequence_export::dse
{
namespace
{

using seqlib::sfz::Number;

// The approximation of a region whose swing curve found no index (SwingCurves::Dropped).
constexpr char kDroppedSwing[] = "volume LFO swing by velocity (the SFZ files have no curve index left)";

// The bend range of a bank's SFZ files, in semitones: SoundFont's and MIDI's default.
constexpr int kStartingBendRange = 2;

// The samples of a sequence's SFZ files, by the waves' names in the SFZ files (BankSet::SfzWaveName).
using SfzSamples = ntdlib::sequence_export::SfzSamples<Pcm>;

// The sample of wave `wave` of bank `bank`.
const SfzSamples::Wave& SampleOf(SfzSamples& samples, BankSet& banks, uint16_t bank, uint16_t wave)
{
    return samples.Get(banks.SfzWaveName(bank, wave), [&] { return banks.Wave(bank, wave); });
}

// SFZ's waveform for the driver's: a triangle for the triangles and the random waveforms, a square for the squares,
// and a saw up or down for the saws (sfzformat.com's lfoN_wave).
int SfzWave(uint8_t waveform)
{
    switch (waveform)
    {
    case 0:
    case 1:
        return 3;
    case 4:
        return 6;
    case 5:
        return 7;
    default:
        return 0;
    }
}

// The most that a velocity curve of the level departs from the driver's between its points, in dB. sfizz joins the
// points of amp_velcurve with straight lines in amplitude.
constexpr double kVelocityCurveDb = 0.05;

// The curves of the volume LFOs' swings by the velocity, each with an index of its own from kSfzFirstFreeCurve on. A
// curve whose values another curve has takes that curve's index. Dropped() counts the curves that found no index.
class SwingCurves
{
public:
    // The index of the curve of `values` at each velocity from 0 to 127, or nothing once every index is taken. The
    // curve's <curve> header goes in `headers` where `written` doesn't hold its index yet.
    std::optional<int> Index(const std::array<double, 128>& values, std::set<int>& written, std::string& headers)
    {
        auto found = indices_.find(values);
        if (found == indices_.end())
        {
            if (kSfzFirstFreeCurve + static_cast<int>(indices_.size()) > kSfzLastCurve)
            {
                dropped_++;
                return std::nullopt;
            }

            found = indices_.emplace(values, kSfzFirstFreeCurve + static_cast<int>(indices_.size())).first;
        }

        if (written.insert(found->second).second)
        {
            headers += seqlib::sfz::Curve(found->second, "Volume LFO's swing by the velocity",
                                          [&values](int v) { return values[static_cast<std::size_t>(v)]; });
        }
        return found->second;
    }

    uint32_t Dropped() const
    {
        return dropped_;
    }

private:
    std::map<std::array<double, 128>, int> indices_;
    uint32_t dropped_ = 0;
};

// The curves and headers of one preset's text: SwingCurves's index of each curve, and the headers that the text
// contains.
struct PresetCurves
{
    SwingCurves& curves;
    std::set<int> written;
    std::string headers;
};

// The opcodes of the swing of volume LFO `lfo` of the zone by the velocity: lfoN_volume_oncc131 with a curve. sfizz's
// controller 131 is the note's velocity. The swing at velocity 127 is lfoN_volume's. Nothing where the swing stays
// within 0.01 dB of it, or where every curve's index is taken.
std::string SwingByVelocity(const PresetZone& z, const LfoShape& lfo, const std::string& name, PresetCurves& curves)
{
    const double full = VolumeSwingOf(lfo, z).swing;
    std::array<double, 128> changes{};
    double most = 0.0;
    for (int velocity = 1; velocity < 128; velocity++)
    {
        const double change = VolumeSwingAt(lfo, velocity * z.volume / 127.0).swing - full;
        changes[static_cast<std::size_t>(velocity)] = change;
        most = std::max(most, std::abs(change));
    }
    if (most < 0.01)
    {
        return "";
    }

    // A velocity of 0 is a note-off, and its value follows velocity 1's.
    changes[0] = changes[1];
    std::array<double, 128> values{};
    std::ranges::transform(changes, values.begin(), [most](double change) { return change / most; });
    const std::optional<int> index = curves.curves.Index(values, curves.written, curves.headers);
    if (!index)
    {
        return "";
    }

    return name + "_volume_oncc131=" + Number(most, 3) + name + "_volume_curvecc131=" + std::to_string(*index);
}

// The zone's LFOs as SFZ's LFOs 1 to 4. A pan LFO swings by its steps over the 64 of each side. A volume LFO's swing
// follows the velocity (SwingByVelocity). The region's tuning and pan add the middle of the pitch and pan LFOs that
// start with the note (CentredZone). The others set it in lfoN_offset: sfizz's LFO plays nothing in its delay, and
// its fade raises the offset and the swing together, as the driver's does.
std::string LfoOpcodes(const PresetZone& z, const std::vector<LfoShape>& shapes, PresetCurves& curves)
{
    std::string s;
    int index = 1;
    for (const LfoShape& shape : shapes)
    {
        const std::string lfo = " lfo" + std::to_string(index);
        std::string target;
        switch (shape.output)
        {
        case kPitchOutput:
            target = lfo + "_pitch=" + Number(shape.depth, 3);
            break;
        case kVolumeOutput:
            target =
                lfo + "_volume=" + Number(VolumeSwingOf(shape, z).swing, 3) + SwingByVelocity(z, shape, lfo, curves);
            break;
        default:
            target = lfo + "_pan=" + Number(std::clamp(shape.depth / 64.0 * 100.0, -100.0, 100.0), 3);
            break;
        }

        s += lfo + "_wave=" + std::to_string(SfzWave(shape.waveform)) + lfo + "_freq=" + Number(shape.hz, 6);
        if (shape.delay > 0.0)
        {
            s += lfo + "_delay=" + Number(shape.delay, 6);
        }
        if (shape.fade > 0.0)
        {
            s += lfo + "_fade=" + Number(shape.fade, 6);
        }
        if (shape.output != kVolumeOutput && (shape.delay > 0.0 || shape.fade > 0.0) && shape.offset != 0.0)
        {
            s += lfo + "_offset=" + Number(shape.offset / shape.depth, 6);
        }
        s += target;
        index++;
    }

    return s;
}

// The gain of the zone's notes at `velocity` against velocity 127, in amplitude: the square of the velocity's share,
// and the change of the shift of the volume LFOs (VolumeLfosAt).
double VelocityGain(const PresetZone& z, const std::vector<LfoShape>& shapes, double full_shift, int velocity)
{
    const double share = velocity / 127.0;
    return share * share * std::pow(10.0, (VolumeLfosAt(shapes, z, velocity).shift - full_shift) / 20.0);
}

// The region's amp_velcurve_N where its volume LFOs' shift changes with the velocity (seqlib::sfz::AmpVelcurveOpcodes).
// sfizz's curve runs from 0 at velocity 0 to 1 at 127, and joins its points with straight lines. The curve uses the
// fewest points that keep it within kVelocityCurveDb of the driver's gain over the zone's velocities. Each new point
// goes at the greatest departure.
std::string VelocityCurve(const PresetZone& z, const std::vector<LfoShape>& shapes)
{
    if (std::ranges::none_of(shapes, [](const LfoShape& s) { return s.output == kVolumeOutput; }))
    {
        return "";
    }

    const double full_shift = VolumeShiftDb(shapes, z);
    std::array<double, 128> gains{};
    for (int velocity = 1; velocity < 128; velocity++)
    {
        gains[static_cast<std::size_t>(velocity)] = VelocityGain(z, shapes, full_shift, velocity);
    }

    const int low = std::max<int>(z.low_velocity, 1);
    std::set<int> points = {0, 127};
    for (;;)
    {
        int worst = 0;
        double worst_db = kVelocityCurveDb;
        for (int velocity = low; velocity <= z.high_velocity; velocity++)
        {
            const auto above = points.upper_bound(velocity);
            const int left = *std::prev(above);
            if (left == velocity)
            {
                continue;
            }

            const int right = *above;
            const double share = static_cast<double>(velocity - left) / (right - left);
            const double line =
                gains[static_cast<std::size_t>(left)] * (1.0 - share) + gains[static_cast<std::size_t>(right)] * share;
            const double db = std::abs(20.0 * std::log10(line / gains[static_cast<std::size_t>(velocity)]));
            if (db > worst_db)
            {
                worst = velocity;
                worst_db = db;
            }
        }
        if (worst == 0)
        {
            break;
        }

        points.insert(worst);
    }

    std::vector<seqlib::sfz::VelocityPoint> written;
    for (const int velocity : points)
    {
        if (velocity != 0 && velocity != 127)
        {
            written.push_back({velocity, gains[static_cast<std::size_t>(velocity)]});
        }
    }

    return seqlib::sfz::AmpVelcurveOpcodes(written);
}

// A region's opcodes: its sample, keys, velocities, tuning, level, pan, envelope, loop and LFOs. `gain_db` adds to its
// volume. A range of velocities from 0 starts at lovel=1: a velocity of 0 is a note-off. The driver's ticks take
// `tick_microseconds`. The <curve> headers of its LFOs go in `curves`.
std::string RegionLine(const TunedZone& tuned, const SfzSamples::Wave& wave, double gain_db,
                       const std::vector<LfoShape>& shapes, int tick_microseconds, PresetCurves& curves)
{
    const PresetZone& z = tuned.zone;
    const ZoneTuning& tuning = tuned.tuning;
    std::string s =
        "<region> sample=" + wave.name + " lokey=" + std::to_string(z.low_key) + " hikey=" + std::to_string(z.high_key);
    if (z.low_velocity > 1 || z.high_velocity < 127)
    {
        s += " lovel=" + std::to_string(std::max<int>(z.low_velocity, 1)) + " hivel=" + std::to_string(z.high_velocity);
    }

    s += " pitch_keycenter=" + std::to_string(tuning.root_key);
    if (tuning.coarse != 0)
    {
        s += " transpose=" + std::to_string(tuning.coarse);
    }
    if (tuning.fine != 0)
    {
        s += " tune=" + std::to_string(tuning.fine);
    }

    s += " sample_quality=0";

    const double level = ZoneLevel(z);
    const double volume = level > 0.0 ? 20.0 * std::log10(level) + VolumeShiftDb(shapes, z) + gain_db : -144.0;
    s += seqlib::sfz::VolumeOpcode(volume) + VelocityCurve(z, shapes);

    // A pan beyond ±100 stays as it is: the player adds CC10's pan to it.
    const double pan = 100.0 * ZoneBalanceOf(z).position;
    if (std::abs(pan) >= 0.05)
    {
        s += " pan=" + Number(pan, 1);
    }

    const SfzEnvelope e = ConvertEnvelopeForSfz(z.envelope, tick_microseconds);
    s += seqlib::sfz::AmpEnvelopeOpcodes(
        {.attack = e.attack, .hold = e.hold, .decay = e.decay, .sustain = e.sustain, .release = e.release});
    s += seqlib::sfz::LoopOpcodes(wave.loop, wave.loop_start, wave.loop_end);
    s += LfoOpcodes(z, shapes, curves);

    // A note of the group cuts the group's other notes at once, as sfizz's default off_mode (fast) does.
    if (z.exclusive_class != 0)
    {
        s += " group=" + std::to_string(z.exclusive_class) + " off_by=" + std::to_string(z.exclusive_class);
    }

    return s + "\n";
}

// The <curve> headers that the LFOs of the zones of `key` in `bank` take, then a <group> of the zones' regions.
std::string PresetRegions(const ntdlib::dse::WaveBank& bank, const PresetKey& key, SfzSamples& samples, BankSet& banks,
                          double gain_db, int tick_microseconds, SwingCurves& swing_curves)
{
    const std::vector<LfoShape> shapes = PresetLfos(key, tick_microseconds);
    PresetCurves curves{.curves = swing_curves};
    std::string regions;
    for (const PresetZone& z : PresetZones(bank, key))
    {
        const SfzSamples::Wave& wave = SampleOf(samples, banks, key.bank, z.wave);
        if (!wave.name.empty())
        {
            for (const TunedZone& tuned : TunedZones(CentredZone(z, shapes, true), wave.rate))
            {
                regions += RegionLine(tuned, wave, gain_db, shapes, tick_microseconds, curves);
            }
        }
    }

    return curves.headers + "<group>\n" + regions;
}

} // namespace

seqlib::sfz::Instruments BuildSfz(const Performance& perf, const seqlib::midi::MidiReport& midi, BankSet& banks,
                                  const std::string& title, const std::vector<std::string>& preset_names,
                                  const std::string& program, std::map<std::string, uint32_t>& approximations)
{
    // Each preset adds a group of its zones. The curves of the volume LFOs' swings take one index each in every file.
    SfzSamples samples;
    SwingCurves swing_curves;
    const auto preset = [&](uint32_t p)
    {
        const PresetKey& key = perf.presets[p];
        const ntdlib::dse::WaveBank* bank = banks.Bank(key.bank);
        if (bank == nullptr)
        {
            return std::string("<group>\n");
        }

        return PresetRegions(*bank, key, samples, banks, perf.level_cut_db, perf.tick_microseconds, swing_curves);
    };
    seqlib::sfz::Instruments out;
    out.files = ntdlib::sequence_export::SfzPresetFiles(perf, midi, title, preset_names, program, preset);
    out.samples = samples.Take();
    if (swing_curves.Dropped() > 0)
    {
        approximations[kDroppedSwing] += swing_curves.Dropped();
    }

    return out;
}

seqlib::sfz::Instruments BuildBankSfz(std::span<const uint32_t> programs, BankSet& banks, uint16_t id,
                                      int tick_microseconds, const std::string& title, const std::string& program,
                                      ntdlib::dse::Build build, std::vector<std::string>& warnings)
{
    SfzSamples samples;
    seqlib::sfz::Instruments out;
    const ntdlib::dse::WaveBank* bank = banks.Bank(id);
    for (const uint32_t p : programs)
    {
        std::string s = SfzBankFileStart("Program " + std::to_string(p), title, program, kStartingBendRange);
        s += "\n";
        const auto number = static_cast<uint16_t>(p);
        const PresetKey key{
            .bank = id, .program = number, .lfos = ntdlib::dse::ProgramLfos(*bank, number, build), .build = build};
        SwingCurves swing_curves;
        s += PresetRegions(*bank, key, samples, banks, 0.0, tick_microseconds, swing_curves);
        if (swing_curves.Dropped() > 0)
        {
            warnings.push_back("Program " + std::to_string(p) + ": " + kDroppedSwing + ": " +
                               std::to_string(swing_curves.Dropped()));
        }

        out.files.push_back({SfzBankFileName(title, p, programs.back()), std::move(s)});
    }

    out.samples = samples.Take();

    return out;
}

} // namespace ntdlib::sequence_export::dse
