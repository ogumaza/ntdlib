// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/amaze/convert.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/sf2/samples.h"
#include "seqlib/sf2/soundfont.h"
#include "xsflib/binary.h"

#include "ntdlib/amaze/game.h"
#include "ntdlib/amaze/run.h"
#include "ntdlib/amaze/sound_data.h"
#include "ntdlib/amaze/starts.h"
#include "ntdlib/amaze/walk.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sdat/decode.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/frame.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/performance_base.h"
#include "ntdlib/sequence_export/steps/channel_writer.h"
#include "ntdlib/sequence_export/steps/module_instruments.h"
#include "ntdlib/sequence_export/steps/module_loop.h"
#include "ntdlib/sequence_export/steps/module_notes.h"
#include "ntdlib/sequence_export/steps/module_ticks.h"

namespace ntdlib::sequence_export::amaze
{

namespace
{

namespace az = ntdlib::amaze;
namespace ntr = ntdlib::ntr;
namespace snd = ntdlib::ntr::snd;
namespace steps = ntdlib::sequence_export::steps;
namespace sf2 = seqlib::sf2;

// The key at which a SoundFont sample plays at its rate.
constexpr int kRootKey = 60;

// The digits of a sample's number in a preset's name.
constexpr int kSampleDigits = 3;

// The approximation of a note that starts on a tick between two video frames.
constexpr char kTickBetweenFrames[] =
    "note on the player's average tick (the console plays the tick on the next frame)";

// A sample as a note plays it: the sample's number in the sound data, and the set-up's format and loop
// (snd::PcmChannelSetup). A note always starts at the sample's first point.
struct Played
{
    friend auto operator<=>(const Played&, const Played&) = default;

    uint32_t sample = 0;
    int format = 0;
    int loop = 0;
    int loop_start = 0;
    int loop_length = 0;
    uint32_t offset = 0;
};

// A hardware channel after a tick: whether it plays, the rate at which it plays its sample's points, the levels of its
// sides (full scale 128), the count of its starts, and the sample that it plays.
struct Voice
{
    bool playing = false;
    double rate = 0;
    double left = 0;
    double right = 0;
    uint32_t starts = 0;
    Played played;
};

// What the conversion keeps of a tick. The times count video frames.
struct TickData
{
    double time = 0;      // from the piece's first tick
    double length = 0;    // to the next tick: the player's average tick
    bool on_frame = true; // the tick's time is a whole number of frames from the first tick
    bool row = false;     // the player reads a row in the tick
    int order = 0;        // the row's order
    int pattern_row = 0;  // the row's number in its pattern
    int speed = 1;        // the ticks of the row, at least 1
    std::array<Voice, ntr::kChannels> voices;
};

using TickRun = steps::TickRun<TickData>;
using Note = steps::ModuleNote;

// The wave that a set-up of `played` plays from `data`, the sample's record.
sdat::Wave WaveOf(const Played& played, std::span<const uint8_t> data)
{
    sdat::Wave wave;
    wave.encoding = static_cast<sdat::WaveEncoding>(played.format);
    wave.loop = played.loop == 1 ? 1 : 0;
    wave.loop_start = static_cast<uint16_t>(played.loop_start);
    wave.loop_length = static_cast<uint32_t>(played.loop_length);
    wave.data = data;

    return wave;
}

// The console's 16 hardware channels, as the commands that the game sends to the sound driver set them.
class Channels
{
public:
    explicit Channels(const az::SoundData& sound_data) : samples_(sound_data)
    {
    }

    // Plays the time since the last tick, then runs the tick's commands. `memory` is main memory, where the set-ups'
    // samples are. Each kind of command that the conversion leaves out gives a line in `warnings` once.
    void Apply(const az::Tick& tick, std::span<const uint8_t> memory, std::vector<std::string>& warnings)
    {
        // A sample that plays once ends once the channel has played its points.
        if (last_clock_)
        {
            const double cycles = static_cast<double>(tick.clock - *last_clock_);
            for (Channel& c : channels_)
            {
                if (c.playing && c.once && c.timer > 0 && c.sample.Play(cycles, c.timer))
                {
                    c.playing = false;
                }
            }
        }

        last_clock_ = tick.clock;
        for (const std::vector<snd::Command>* list : {&tick.before, &tick.commands})
        {
            for (const snd::Command& command : *list)
            {
                Run(command, memory, warnings);
            }
        }
    }

    // The channels after the last tick.
    std::array<Voice, ntr::kChannels> Voices() const
    {
        std::array<Voice, ntr::kChannels> voices;
        const double master = ntr::VolumeFactor(master_volume_) / 128.0;
        for (size_t i = 0; i < voices.size(); i++)
        {
            const Channel& c = channels_[i];
            Voice& v = voices[i];
            v.playing = c.playing && c.number.has_value();
            v.starts = c.starts;
            if (!v.playing)
            {
                continue;
            }

            const double level = snd::LevelOf(static_cast<uint8_t>(c.volume), static_cast<uint8_t>(c.divider)) * master;
            const int right = LinearRightLevel(c.pan);
            v.rate = c.timer > 0 ? ntr::PointsPlayed(static_cast<double>(ntr::kSystemClockHz), c.timer) : 0;
            v.left = level * (128 - right);
            v.right = level * right;
            v.played = {*c.number, c.setup.format, c.setup.loop, c.setup.loop_start, c.setup.loop_length, 0};
        }

        return voices;
    }

private:
    struct Channel
    {
        snd::PcmChannelSetup setup;
        std::optional<uint32_t> number; // the sample that the set-up plays
        bool playing = false;
        bool once = false; // the sample plays once
        ntr::OnceSample sample;
        uint32_t starts = 0;
        int volume = 0;
        int divider = 0;
        int pan = 64;
        int timer = 0;
    };

    // Calls `apply` with each channel of the mask of `command`.
    template <typename Apply>
    void EachChannel(const snd::Command& command, const Apply& apply)
    {
        for (size_t i = 0; i < channels_.size(); i++)
        {
            if ((command.args[0] >> i) & 1)
            {
                apply(channels_[i]);
            }
        }
    }

    void Run(const snd::Command& command, std::span<const uint8_t> memory, std::vector<std::string>& warnings)
    {
        using enum snd::CommandId;
        const std::array<uint32_t, 4>& a = command.args;
        switch (command.id)
        {
        case kSetUpPcmChannel:
            {
                // A set-up writes the channel's control without the start bit: the channel stops.
                const snd::PcmChannelSetup setup = snd::ReadPcmChannelSetup(command);
                Channel& c = channels_.at(static_cast<size_t>(setup.channel));
                c.setup = setup;
                c.number = samples_.Number(memory, setup.data);
                c.playing = false;
                c.volume = setup.volume;
                c.divider = setup.divider;
                c.pan = setup.pan;
                c.timer = setup.timer;
                if (!c.number)
                {
                    Warn(warnings, "a channel plays an address at which the sound data has no sample");
                }
                break;
            }

        case kStartTimer:
            {
                const auto start = [&](Channel& c)
                {
                    c.playing = true;
                    c.starts++;
                    c.once = c.setup.loop != 1;
                    c.sample = {};
                    if (c.number)
                    {
                        c.sample.length = WaveOf(Played{.format = c.setup.format,
                                                        .loop = c.setup.loop,
                                                        .loop_start = c.setup.loop_start,
                                                        .loop_length = c.setup.loop_length},
                                                 {})
                                              .Samples();
                    }
                };
                EachChannel(command, start);
                if (a[1] != 0)
                {
                    Warn(warnings, "the conversion leaves out the capture");
                }
                break;
            }

        case kStopTimer:
            EachChannel(command, [](Channel& c) { c.playing = false; });
            break;

        case kChannelTimer:
            EachChannel(command, [&](Channel& c) { c.timer = static_cast<int>(a[1]); });
            break;

        case kChannelVolume:
            {
                const auto set = [&](Channel& c)
                {
                    c.volume = static_cast<int>(a[1]);
                    c.divider = static_cast<int>(a[2]);
                };
                EachChannel(command, set);
                break;
            }

        case kChannelPan:
            EachChannel(command, [&](Channel& c) { c.pan = static_cast<int>(a[1]); });
            break;

        case kMasterVolume:
            master_volume_ = a[0];
            break;

        case kSetUpPsgChannel:
        case kSetUpNoiseChannel:
        case kSetUpCapture:
        case kSurroundDecay:
        case kMasterPan:
            {
                char text[80];
                std::snprintf(text, sizeof text, "the conversion leaves out the sound driver's command 0x%02X",
                              static_cast<unsigned>(command.id));
                Warn(warnings, text);
                break;
            }

        default:
            break;
        }
    }

    void Warn(std::vector<std::string>& warnings, const std::string& text)
    {
        if (warned_.insert(text).second)
        {
            warnings.push_back(text);
        }
    }

    az::SampleMap samples_;
    std::array<Channel, ntr::kChannels> channels_;
    std::optional<uint64_t> last_clock_;
    uint32_t master_volume_ = 127;
    std::set<std::string> warned_;
};

// The rows of the pattern of order `order` of `song`, or 0 for an order that names no pattern.
int PatternRows(const az::SoundData& sound_data, const az::Song& song, int order)
{
    if (static_cast<size_t>(order) >= song.orders.size() ||
        song.orders[static_cast<size_t>(order)] >= song.patterns.size())
    {
        return 0;
    }

    return sound_data.PatternRows(song.patterns[song.orders[static_cast<size_t>(order)]]);
}

// Sets the row of `d` from the player's place at the tick's start, `place`, and at the next tick's, `next`: the player
// reads a row in a tick that reloads its count of the row's ticks or moves its place. A row's number counts the rows
// of the pattern before it. A pattern break in the row clears the rows left. A tick without a next tick reads no row.
void SetRow(TickData& d, const az::Place& place, const az::Place* next, const az::SoundData& sound_data,
            const az::Song& song)
{
    const az::Place& after = next ? *next : place;
    d.speed = std::max<int>(after.speed, 1);
    d.order = after.order;
    d.row = next && (next->tick > place.tick || next->order != place.order || next->rows_left != place.rows_left);
    if (!d.row)
    {
        return;
    }

    const bool broke = after.order == place.order && after.rows_left + 1 < place.rows_left;
    const int rows = PatternRows(sound_data, song, after.order);
    d.pattern_row = std::max(broke ? rows - place.rows_left : rows - 1 - after.rows_left, 0);
}

// What a conversion requires of a piece: the image that a run boots, the game's row, the sound data and the song.
struct PieceInput
{
    const ntr::Rom& image;
    const az::Game& game;
    const az::SoundData& sound_data;
    const az::Song& song;
    const az::PieceStart& start;
};

// Runs the game's code on `input` until a tick comes back to an earlier tick's place in the song, and the song has
// played the loop `loops` times in all (WalkPiece). From LoopStart::kSecondPass, the loop starts at the song's second
// pass through it. The song then plays the first pass before it.
TickRun Simulate(const PieceInput& input, int loops, steps::LoopStart start_pass)
{
    TickRun run;
    run.channels = static_cast<int>(ntr::kChannels);
    run.rate = ntr::kFrameRate;
    az::Run game(
        input.image, input.game,
        az::StubWords{.number = input.start.number, .section = input.start.section, .level = input.start.level});
    Channels channels(input.sound_data);
    std::vector<az::Place> places;
    const auto record = [&](const az::Tick& tick, double time, size_t /*number*/)
    {
        channels.Apply(tick, game.Machine().MainMemory(), run.warnings);
        TickData d;
        d.time = time;
        d.length = static_cast<double>(az::kTickUnits) / std::max<int>(tick.place.tempo, 1);
        d.on_frame = std::fabs(time - std::round(time)) < 1e-9;
        d.voices = channels.Voices();
        run.ticks.push_back(d);
        places.push_back(tick.place);
    };

    const az::WalkOptions options{
        .loops = loops,
        .second_pass = start_pass == steps::LoopStart::kSecondPass,
        .most_sound_works = static_cast<uint64_t>(static_cast<double>(steps::kModuleMaxSeconds) * ntr::kFrameRate),
    };
    const az::PieceWalk walk = az::WalkPiece(game, options, record);
    if (run.ticks.empty())
    {
        return run;
    }

    steps::FinishTickRun(run, walk);
    for (size_t i = 0; i < run.ticks.size(); i++)
    {
        const az::Place* next = i + 1 < places.size() ? &places[i + 1] : nullptr;
        SetRow(run.ticks[i], places[i], next, input.sound_data, input.song);
    }

    return run;
}

// The instruments of a piece, and the rate of each sample at the root key: the rate of its first sample descriptor,
// or else the rate at which its first note plays it.
class Instruments
{
public:
    explicit Instruments(const az::SoundData& sound_data) : sound_data_(sound_data), instruments_(kSampleDigits)
    {
        for (size_t i = 0; i < sound_data.Count(az::kSampleInfoSection); i++)
        {
            const az::SampleInfo info = sound_data.ReadSampleInfo(i);
            rates_.try_emplace(info.sample, info.rate);
        }
    }

    // Sets the program of a note that starts with `v`, and returns the rate of its sample at the root key.
    double Start(const Voice& v, Note& n)
    {
        n.program = instruments_.Program(v.played, static_cast<int>(v.played.sample));
        return static_cast<double>(
            rates_.try_emplace(v.played.sample, static_cast<uint32_t>(std::lround(v.rate))).first->second);
    }

    std::vector<int> Numbers() const
    {
        return instruments_.Numbers();
    }

    // The SoundFont of the instruments. A sample whose data ends before its set-up's end gives a line in `warnings`.
    sf2::SoundFont Build(std::vector<std::string>& warnings) const
    {
        const auto make_sample = [&](const Played& played, const char* name)
        {
            sf2::Sample s;
            s.name = name;
            s.sample_rate = rates_.at(played.sample);
            s.original_key = static_cast<uint8_t>(kRootKey);
            const sdat::Wave wave = WaveOf(played, sound_data_.Sample(played.sample));
            try
            {
                const std::vector<int16_t> points = sdat::DecodeWave(wave);
                s.data.assign(points.begin(), points.end());
            }
            catch (const xsflib::FormatError& e)
            {
                warnings.push_back(std::string(name) + ": " + e.what());
            }

            if (wave.loop && wave.LoopStartSample() < s.data.size())
            {
                s.loop_start = wave.LoopStartSample();
                s.loop_end = static_cast<uint32_t>(s.data.size());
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

private:
    const az::SoundData& sound_data_;
    steps::ModuleInstruments<Played> instruments_;
    std::map<uint32_t, uint32_t> rates_;
};

// Returns the notes of channel `c` of `run`, with their instruments in `instruments`.
std::vector<Note> MakeNotes(const TickRun& run, size_t c, Instruments& instruments)
{
    // A note starts where the channel starts again.
    const auto voice_at = [&](size_t i) -> const Voice&
    {
        return run.ticks[i].voices[c];
    };
    const auto started = [](const Voice& v, const Voice& last)
    {
        return v.starts != last.starts;
    };
    const auto start_note = [&](const Voice& v, Note& n)
    {
        return instruments.Start(v, n);
    };

    return steps::MakeModuleNotes<Note>(run.plan.end + 1, kRootKey, voice_at, started, start_note);
}

// Returns true if the notes of the song's second pass through its loop start as those of its first do
// (TickPassesAlike).
bool FirstPassRepeats(const az::SoundData& sound_data, const TickRun& run)
{
    Instruments instruments(sound_data);
    std::vector<std::vector<Note>> notes;
    for (size_t c = 0; c < static_cast<size_t>(run.channels); c++)
    {
        notes.push_back(MakeNotes(run, c, instruments));
    }

    return steps::TickPassesAlike(run, notes);
}

} // namespace

std::string PieceName(const az::PieceStart& start)
{
    return std::to_string(start.number) + start.suffix;
}

std::optional<Pieces> FindPieces(const ntr::Rom& rom, std::vector<std::string>& warnings)
{
    try
    {
        const az::Game* game = az::GameOf(rom);
        if (game == nullptr)
        {
            return std::nullopt;
        }

        const ntr::RomFile* file = rom.Find(az::kSoundDataPath);
        if (file == nullptr)
        {
            throw xsflib::FormatError(std::string("the image has no ") + az::kSoundDataPath);
        }

        const ntr::LoadedCode arm9 = ntr::Arm9Code(rom);
        const az::SoundData sound_data(rom.FileData(file->id));
        Pieces pieces{.game = *game, .image = az::PlayImage(rom, *game)};
        for (const az::PieceStart& start : az::StartsOf(*game, arm9, sound_data))
        {
            pieces.pieces.push_back({start, az::SongOf(*game, arm9, start.number), PieceName(start)});
        }

        return pieces;
    }
    catch (const xsflib::FormatError& e)
    {
        warnings.push_back(std::string("the module player's music isn't converted: ") + e.what());
        return std::nullopt;
    }
}

Conversion ConvertPiece(const ntr::Rom& rom, const Pieces& pieces, size_t index, int loops, const std::string& program)
{
    // The sound data, the song, and the image that the runs boot.
    const Piece& piece = pieces.pieces.at(index);
    const ntr::RomFile* file = rom.Find(az::kSoundDataPath);
    if (file == nullptr)
    {
        throw xsflib::FormatError(std::string("the image has no ") + az::kSoundDataPath);
    }

    const az::SoundData sound_data(rom.FileData(file->id));
    const az::Song song = sound_data.ReadSong(piece.song);
    const ntr::Rom image = ntr::Rom::Parse(pieces.image);
    const PieceInput input{image, pieces.game, sound_data, song, piece.start};

    // The marked loop starts at the song's second pass if its first plays unlike it.
    const auto simulate = [&](int passes, steps::LoopStart start_pass)
    {
        return Simulate(input, passes, start_pass);
    };
    const auto first_pass_repeats = [&](const TickRun& two)
    {
        return FirstPassRepeats(sound_data, two);
    };
    const TickRun run = steps::SimulateModule(simulate, loops, first_pass_repeats);
    if (run.ticks.empty())
    {
        throw xsflib::FormatError("the game's code plays no tick of the piece");
    }

    // The notes of each channel, and their MIDI channels.
    Conversion c;
    std::vector<std::string> warnings = run.warnings;
    Instruments instruments(sound_data);
    std::vector<std::vector<Note>> notes;
    std::vector<int> midi;
    const auto make = [&](size_t channel)
    {
        return MakeNotes(run, channel, instruments);
    };
    const int tracks = steps::MakeTickNotes(run, ~uint32_t{0}, make, notes, midi, warnings);
    if (tracks == 0)
    {
        throw NotConverted("plays no note");
    }

    // The MIDI file.
    const steps::TickTiming timing = steps::MakeTickTiming(run);
    const ntr::RomHeader& header = rom.Header();
    TrackLevels levels;
    c.midi = steps::TickMidiBytes(
        piece.name, header.title + " (" + header.game_code + ") music " + piece.name + ", converted by " + program, run,
        timing, notes, midi, LevelLaw{}, levels);
    if (levels.full > 0)
    {
        warnings.push_back(FullLevelsWarning(levels.full));
    }

    // The performance's summary: the length, the loop and the approximations.
    Performance& p = c.performance;
    const steps::ModulePlan& plan = run.plan;
    p.timebase = static_cast<uint32_t>(timing.meter.quarter_ticks);
    p.end_tick = timing.ticks[plan.end];
    p.seconds = run.ticks[plan.end].time / run.rate;
    p.truncated = run.truncated;
    if (plan.loops)
    {
        p.loop = seqlib::midi::Performance::Loop{timing.ticks[plan.loop_start], timing.ticks[plan.loop_end]};
        p.loops = loops;
    }

    for (const std::vector<Note>& list : notes)
    {
        for (const Note& n : list)
        {
            p.approximations[kNoInterpolation]++;
            if (!run.ticks[n.on].on_frame)
            {
                p.approximations[kTickBetweenFrames]++;
            }
        }
    }

    // The SoundFont.
    p.presets = instruments.Numbers();
    c.channels = std::min(tracks, static_cast<int>(steps::kMelodicChannels));
    sf2::SoundFont sf = instruments.Build(warnings);
    WriteSoundFont(c, sf, piece.name, "Converted by " + program + " from " + az::kSoundDataPath + ".", program);
    c.warnings = std::move(warnings);

    return c;
}

} // namespace ntdlib::sequence_export::amaze
