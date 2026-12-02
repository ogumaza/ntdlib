// SPDX-License-Identifier: MIT

// Tests of the length analysis of DSE's songs and sound effects (ntdlib/dse/length_model.h), on songs that play the
// bank and the main bank of dse_song_files.h. Each song plays at 120 quarter notes a minute, 48 ticks to the
// quarter note: 48 ticks last 500 ms.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

#include "xsflib/rip/length.h"
#include "xsflib/testing/check.h"
#include "xsflib/testing/near.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/game_starts.h"
#include "ntdlib/dse/length_model.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/dse/sets.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/testing/dse_song_files.h"

namespace
{

namespace dse_song_files = ntdlib::testing::dse_song_files;
namespace dse = ntdlib::dse;
using dse_song_files::Bytes;
using dse_song_files::Join;
using dse_song_files::Note;
using xsflib::testing::Near;

// A track's preamble and its selection of the song's bank, program 0 at full volume and octave 4.
Bytes Start(uint8_t track)
{
    return {track, track, 0, 0, 0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xA0, 0x04};
}

// Track 0 sets the tempo, then loops a wait of `ticks` ticks, or ends after it.
Bytes Conductor(uint8_t ticks, bool loops)
{
    return loops ? Bytes{0, 0, 0, 0, 0xA4, 0x78, 0x99, 0x92, ticks, 0x98}
                 : Bytes{0, 0, 0, 0, 0xA4, 0x78, 0x92, ticks, 0x98};
}

struct Files
{
    explicit Files(const std::vector<Bytes>& tracks)
        : song(dse::Song::Parse(dse_song_files::SongFile(tracks))),
          bank(dse::WaveBank::Parse(dse_song_files::BankFile())),
          main_bank(dse::WaveBank::Parse(dse_song_files::MainBankFile()))
    {
    }

    dse::SequenceFiles Get() const
    {
        return {.song = &song, .banks = {&bank}, .main_bank = &main_bank};
    }

    dse::Song song;
    dse::WaveBank bank;
    dse::WaveBank main_bank;
};

// A track that loops a note of 24 ticks and a wait of 48 ticks: the second loop ends at 1 s. The fade starts there,
// a tick or two later, and lasts 7 s. A pass lasts 500 ms, and the two passes end where the fade starts.
void TestLoop()
{
    const Files files({Conductor(0x30, true), Join({Start(1), {0x99}, Note(0x60, 0, 0, 24, 1), {0x92, 0x30, 0x98}})});
    const std::optional<xsflib::rip::Timing> timing = dse::MeasureSequence(files.Get());
    XSFLIB_CHECK(timing && !timing->silent && timing->fade_ms == 7000);
    XSFLIB_CHECK(timing && Near(timing->length_ms, 1000.0, 2 * dse::kTickMs + 1));
    XSFLIB_CHECK(timing && timing->loop && Near(timing->loop->length_ms, 500.0, dse::kTickMs) &&
                 timing->loop->start_ms + 2 * timing->loop->length_ms == timing->length_ms);
}

// The track that plays loops every 96 ticks, and track 0 every 48. The fade waits for the second loop of the track
// that plays, at 2 s.
void TestOthersLoop()
{
    const Files files({Conductor(0x30, true), Join({Start(1), {0x99}, Note(0x60, 0, 0, 24, 1), {0x92, 0x60, 0x98}})});
    const std::optional<xsflib::rip::Timing> timing = dse::MeasureSequence(files.Get());
    XSFLIB_CHECK(timing && timing->fade_ms == 7000);
    XSFLIB_CHECK(timing && Near(timing->length_ms, 2000.0, 2 * dse::kTickMs + 1));
}

// The song of TestEnd and TestLevel: a note of 24 ticks, then a wait, and every track ends.
Files EndingSong()
{
    return Files({Conductor(0x30, false), Join({Start(1), Note(0x60, 0, 0, 24, 1), {0x92, 0x30, 0x98}})});
}

// What a player that plays a song directly with a tick of `tick_microseconds` gives: the time of the first sample that
// isn't 0, and the last tick with sound. The output runs at ntr::kOutputRate.
struct DirectRun
{
    std::optional<double> first_ms;
    int last = -1;
};

DirectRun PlayDirectly(const Files& files, const dse::StartParameters& song_start,
                       int tick_microseconds = dse::Driver::kTickMicroseconds)
{
    DirectRun run;
    dse::Player player({.tick_microseconds = tick_microseconds});
    player.LoadBanks(files.Get());
    XSFLIB_CHECK(player.Start(files.Get(), song_start));
    std::vector<ntdlib::ntr::SoundOutput> samples;
    for (int tick = 0; tick < 2000; tick++)
    {
        samples.clear();
        player.RunTick(samples);
        std::vector<int16_t> out;
        ntdlib::ntr::AppendPcm16(samples, out);
        for (std::size_t i = 0; i < out.size() && !run.first_ms; i++)
        {
            if (out[i] != 0)
            {
                run.first_ms = tick * dse::TickMs(tick_microseconds) +
                               static_cast<double>(i / 2) * 1000.0 / ntdlib::ntr::kOutputRate;
            }
        }

        if (xsflib::rip::Audible(out))
        {
            run.last = tick;
        }
    }

    return run;
}

// A song whose tracks end: it ends at its last sound, with no fade. Its first sample that isn't 0 is the first one in
// the output of a player that plays the song directly, rounded to the millisecond.
void TestEnd()
{
    const Files files = EndingSong();

    const std::optional<xsflib::rip::Timing> timing = dse::MeasureSequence(files.Get());
    const DirectRun direct = PlayDirectly(files, {});

    XSFLIB_CHECK(direct.last > 25 && direct.last < 1500);
    XSFLIB_CHECK(timing && timing->fade_ms == 0 && !timing->loop);
    XSFLIB_CHECK(timing && Near(timing->length_ms, (direct.last + 1) * dse::kTickMs, 1.0));
    XSFLIB_CHECK(direct.first_ms && timing &&
                 timing->first_sample_ms == static_cast<long long>(*direct.first_ms + 0.5));
}

// A song that a game starts at a level (game_starts.h) is measured at that level. At a lower level, the sound falls
// below the analysis's threshold of silence sooner. At 128 and at 40 of 256, the song ends before it does at full
// level, at the last sound of a player that starts it at the same level directly.
void TestLevel()
{
    const Files files = EndingSong();
    const std::optional<xsflib::rip::Timing> full = dse::MeasureSequence(files.Get());

    for (const int level : {128, 40})
    {
        const dse::StartParameters start = dse::StartOf({.suffix = "", .level = level});

        const std::optional<xsflib::rip::Timing> timing =
            dse::MeasureSequence(files.Get(), dse::Build::kLater, xsflib::rip::Limit::kDefault, start);
        const DirectRun direct = PlayDirectly(files, start);

        XSFLIB_CHECK(timing && full && !timing->silent && timing->length_ms < full->length_ms);
        XSFLIB_CHECK(timing && Near(timing->length_ms, (direct.last + 1) * dse::kTickMs, 1.0));
    }
}

// The slow tick of 16.715 ms, a video frame (Driver::kSlowTickMicroseconds), is a frame of the analysis. The looping
// song of TestLoop keeps its tempo: its loop lasts 500 ms and its second loop ends at 1 s, each to within a frame of
// the slow tick. The ending song of TestEnd ends at the last sound of a player with the slow tick that plays it
// directly. The rules count the limit of 600 s, the silence of 180 s that ends a busy sequence and the 100 ms without
// a busy tick that end a sequence in slow ticks: each is the most whole ticks that fit in its time. The 100 ms are 10
// ticks of 10 ms.
void TestSlowTick()
{
    constexpr int kSlow = dse::Driver::kSlowTickMicroseconds;
    const double slow_ms = dse::TickMs(kSlow);
    const xsflib::rip::LengthRules rules = dse::LengthRules(kSlow);
    const auto fits = [slow_ms](uint64_t frames, double ms)
    {
        return static_cast<double>(frames) * slow_ms <= ms && static_cast<double>(frames + 1) * slow_ms > ms;
    };
    const Files looping({Conductor(0x30, true), Join({Start(1), {0x99}, Note(0x60, 0, 0, 24, 1), {0x92, 0x30, 0x98}})});
    const Files ending = EndingSong();

    const std::optional<xsflib::rip::Timing> loop =
        dse::MeasureSequence(looping.Get(), dse::Build::kLater, xsflib::rip::Limit::kDefault, {}, kSlow);
    const std::optional<xsflib::rip::Timing> end =
        dse::MeasureSequence(ending.Get(), dse::Build::kLater, xsflib::rip::Limit::kDefault, {}, kSlow);
    const DirectRun direct = PlayDirectly(ending, {}, kSlow);

    XSFLIB_CHECK(std::abs(slow_ms - 16.715) < 0.01 && rules.frame_ms == slow_ms);
    XSFLIB_CHECK(fits(rules.max_frames, 600000.0) && fits(rules.silent_frames, 180000.0) &&
                 fits(rules.idle_frames, 100.0) && dse::LengthRules().idle_frames == 10);
    XSFLIB_CHECK(loop && loop->fade_ms == 7000 && Near(loop->length_ms, 1000.0, 2 * slow_ms + 1));
    XSFLIB_CHECK(loop && loop->loop && Near(loop->loop->length_ms, 500.0, slow_ms));
    XSFLIB_CHECK(direct.last > 15 && direct.last < 900);
    XSFLIB_CHECK(end && end->fade_ms == 0 && Near(end->length_ms, (direct.last + 1) * slow_ms, 1.0));
    XSFLIB_CHECK(
        xsflib::testing::ErrorOf<std::invalid_argument>(
            [&] { dse::MeasureSequence(ending.Get(), dse::Build::kLater, xsflib::rip::Limit::kDefault, {}, 12'345); })
            .starts_with("DSE's driver has no tick of 12345 us"));
}

// A note that outlasts its track, on a wave that loops. The track's end at 500 ms stops it. The sound ends a tick or
// two later, with no fade. On the earlier build, a note of length 0 lasts until its track ends the same way. The later
// build releases it at the next tick.
void TestNoteOutlastsSong()
{
    const Files files({Conductor(0x30, false), Join({Start(1), Note(0x60, 0, 0, 0xFFFFFF, 3), {0x92, 0x30, 0x98}})});
    const std::optional<xsflib::rip::Timing> timing = dse::MeasureSequence(files.Get());
    XSFLIB_CHECK(timing && timing->fade_ms == 0 &&
                 Near(timing->length_ms, 500.0 + 1.5 * dse::kTickMs, 2 * dse::kTickMs));

    const Files zero({Conductor(0x30, false), Join({Start(1), Note(0x60, 0, 0, 0, 1), {0x92, 0x30, 0x98}})});
    const std::optional<xsflib::rip::Timing> earlier = dse::MeasureSequence(zero.Get(), dse::Build::kEarlier);
    XSFLIB_CHECK(earlier && timing && earlier->fade_ms == 0 && earlier->length_ms == timing->length_ms);
    const std::optional<xsflib::rip::Timing> later = dse::MeasureSequence(zero.Get());
    XSFLIB_CHECK(later && later->fade_ms == 0 && later->length_ms > 0 && later->length_ms < 500);
}

// A song that makes no sound is silent.
void TestSilent()
{
    const Files files({Conductor(0x30, false)});
    const std::optional<xsflib::rip::Timing> timing = dse::MeasureSequence(files.Get());
    XSFLIB_CHECK(timing && timing->silent && timing->fade_ms == 0);
}

// With every voice held (dse::HeldVoicesOf), the song of TestEnd starts no voice and is silent.
void TestHeldVoices()
{
    const Files files = EndingSong();
    const std::optional<xsflib::rip::Timing> free = dse::MeasureSequence(files.Get());
    const std::optional<xsflib::rip::Timing> held = dse::MeasureSequence(
        files.Get(), dse::Build::kLater, xsflib::rip::Limit::kDefault, {}, dse::Driver::kTickMicroseconds, 0xFFFF);
    XSFLIB_CHECK(free && !free->silent);
    XSFLIB_CHECK(held && held->silent);
}

// The revolution build of the Wii, on its driver alone. A tick lasts one AX frame of 3 ms, and so does a frame of the
// analysis. At this tempo, a tick of the song lasts about 3.5 ticks of the driver: 10.4 ms. The looping song of
// TestLoop loops every 500 ms, to within a frame. Its second loop ends at 1 s, after the first tick of the song and to
// within two frames. The ending song of TestEnd ends, and sounds from a frame within the first tick of the song and a
// frame. A song without notes is silent. The model runs only on the tick of 3,003 us.
void TestRevolution()
{
    constexpr int kTick = dse::Driver::kRevolutionTickMicroseconds;
    constexpr double kSongTickMs = 500.0 / 48;
    const Files looping({Conductor(0x30, true), Join({Start(1), {0x99}, Note(0x60, 0, 0, 24, 1), {0x92, 0x30, 0x98}})});
    const Files ending = EndingSong();
    const Files silent({Conductor(0x30, false)});

    const auto measure = [](const Files& files, int tick)
    {
        return dse::MeasureSequence(files.Get(), dse::Build::kRevolution, xsflib::rip::Limit::kDefault, {}, tick);
    };
    const std::optional<xsflib::rip::Timing> loop = measure(looping, kTick);
    const std::optional<xsflib::rip::Timing> end = measure(ending, kTick);
    const std::optional<xsflib::rip::Timing> none = measure(silent, kTick);

    XSFLIB_CHECK(dse::TickMs(kTick) == 3.0 && dse::LengthRules(kTick).frame_ms == 3.0);
    XSFLIB_CHECK(loop && loop->fade_ms == 7000 && Near(loop->length_ms, 1000.0 + kSongTickMs, 2 * 3.0 + 1));
    XSFLIB_CHECK(loop && loop->loop && Near(loop->loop->length_ms, 500.0, 3.0));
    XSFLIB_CHECK(end && !end->silent && end->fade_ms == 0 && !end->loop && end->length_ms > 0);
    XSFLIB_CHECK(end && end->first_sample_ms && *end->first_sample_ms % 3 == 0 &&
                 *end->first_sample_ms <= kSongTickMs + 3.0);
    XSFLIB_CHECK(none && none->silent);
    XSFLIB_CHECK(
        xsflib::testing::ErrorOf<std::invalid_argument>([&] { measure(ending, dse::Driver::kTickMicroseconds); })
            .starts_with("the revolution build's length model runs only on a tick of 3,003 us"));
}

// The ticks of a run of the revolution build's driver alone on `files`, set up as MeasureSequence sets it up: every
// bank, then the sequence. `start` is the first tick after which a voice runs its envelope, `silent` the first tick
// after it where no envelope is above 0, and `stop` the first tick after which AX no longer plays a voice that it
// played. The test banks contain no samples, and their waves play until the driver stops them. -1 for none.
struct RevolutionTicks
{
    int start = -1;
    int silent = -1;
    int stop = -1;
};

RevolutionTicks RunRevolution(const dse::SequenceFiles& files)
{
    RevolutionTicks ticks;
    dse::Driver driver(dse::Build::kRevolution, dse::Driver::kRevolutionTickMicroseconds);
    for (const dse::WaveBank* bank : files.banks)
    {
        driver.AddBank(*bank, 0);
    }
    XSFLIB_CHECK(dse::StartSequence(driver, files));

    uint64_t playing = 0;
    for (int tick = 0; tick < 3000; tick++)
    {
        driver.Tick(0);
        uint64_t now = 0;
        for (int v = 0; v < driver.VoiceCount(); v++)
        {
            now |= driver.GetVoice(v).playing ? uint64_t{1} << v : 0;
        }
        ticks.stop = ticks.stop < 0 && (playing & ~now) != 0 ? tick : ticks.stop;
        playing = now;

        bool started = false;
        bool above = false;
        for (int v = 0; v < driver.VoiceCount(); v++)
        {
            const dse::VoiceView voice = driver.GetVoice(v);
            started = started || voice.started;
            above = above || (voice.started && voice.level > 0);
        }
        if (ticks.start < 0 && started)
        {
            ticks.start = tick;
        }
        else if (ticks.start >= 0 && ticks.silent < 0 && !above)
        {
            ticks.silent = tick;
        }
    }

    return ticks;
}

// The rules of the revolution build's length model, each against a run of the driver alone (RunRevolution). A frame is
// a tick of 3 ms. A voice sounds from the frame after the tick that starts it: the first sample is at the start of that
// frame. It sounds while its envelope is above 0: the note of TestEnd releases to 0 a tick before the driver stops its
// voice, while the song plays on, and the song ends with the frame after that tick. It sounds until the driver stops
// it: a note on a looping wave that outlasts its track sounds until the track's end stops it. No voice and no track
// plays after that tick, and the song ends at its frame.
void TestRevolutionRules()
{
    constexpr int kTick = dse::Driver::kRevolutionTickMicroseconds;
    const Files ending = EndingSong();
    const Files outlasting(
        {Conductor(0x30, false), Join({Start(1), Note(0x60, 0, 0, 0xFFFFFF, 3), {0x92, 0x30, 0x98}})});
    const auto measure = [](const Files& files)
    {
        return dse::MeasureSequence(files.Get(), dse::Build::kRevolution, xsflib::rip::Limit::kDefault, {}, kTick);
    };

    const RevolutionTicks release = RunRevolution(ending.Get());
    const RevolutionTicks stop = RunRevolution(outlasting.Get());
    const std::optional<xsflib::rip::Timing> release_timing = measure(ending);
    const std::optional<xsflib::rip::Timing> stop_timing = measure(outlasting);

    XSFLIB_CHECK(release.start >= 0 && release_timing && release_timing->first_sample_ms == 3 * (release.start + 1) &&
                 release_timing->first_sound_ms == 3 * (release.start + 1));
    XSFLIB_CHECK(release.silent > release.start && release.stop == release.silent + 1);
    XSFLIB_CHECK(release_timing && release_timing->fade_ms == 0 &&
                 release_timing->length_ms == 3 * (release.silent + 1));
    XSFLIB_CHECK(stop.stop > stop.start && stop.silent == stop.stop);
    XSFLIB_CHECK(stop_timing && stop_timing->fade_ms == 0 && stop_timing->length_ms == 3 * stop.stop);
}

// The revolution build plays a song with every bank of its files loaded, as SSD does: the song of TestEnd selects its
// bank among two others, in the middle of the three, and gives the timing that it gives with its bank alone.
void TestRevolutionBanks()
{
    const auto with_id = [](uint16_t id)
    {
        dse_song_files::Bytes bytes = dse_song_files::BankFile();
        bytes[0x0E] = static_cast<uint8_t>(id);
        bytes[0x0F] = static_cast<uint8_t>(id >> 8);
        return dse::WaveBank::Parse(bytes);
    };
    const Files ending = EndingSong();
    const dse::WaveBank before = with_id(0x7E00);
    const dse::WaveBank after = with_id(0x7D00);
    dse::SequenceFiles three = ending.Get();
    three.banks = {&before, &ending.bank, &after};
    const auto measure = [](const dse::SequenceFiles& files)
    {
        return dse::MeasureSequence(files, dse::Build::kRevolution, xsflib::rip::Limit::kDefault, {},
                                    dse::Driver::kRevolutionTickMicroseconds);
    };

    const std::optional<xsflib::rip::Timing> alone = measure(ending.Get());
    const std::optional<xsflib::rip::Timing> among = measure(three);

    XSFLIB_CHECK(alone && !alone->silent);
    XSFLIB_CHECK(among && alone && among->length_ms == alone->length_ms &&
                 among->first_sample_ms == alone->first_sample_ms);
}

// The revolution build's model follows each of the driver's 64 voices (Driver::kRevolutionVoices). Track 1 starts 16
// notes of one tick on voices 0 to 15, and track 2 starts 4 notes of 96 ticks on voices 16 to 19 in the same tick.
// Track 1 ends 16 ticks later and frees voices 0 to 15, while the long notes still sound. In each frame, the model
// counts every voice of the song that the driver holds (ActiveChannels). The envelopes move in each frame in which a
// voice's level changes (ChannelsChanging).
void TestRevolutionVoices()
{
    Bytes low = Start(1);
    Bytes high = Start(2);
    for (int i = 0; i < 20; i++)
    {
        const int octave = i == 12 ? 1 : 0;
        const Bytes note = Note(0x60, i % 12, octave, i < 16 ? 1 : 0x60, 1);
        Bytes& track = i < 16 ? low : high;
        track.insert(track.end(), note.begin(), note.end());
    }
    low.insert(low.end(), {0x92, 0x10, 0x98});
    high.insert(high.end(), {0x92, 0xC0, 0x98});
    const Files files({Conductor(0xC0, false), low, high});
    dse::Driver driver(dse::Build::kRevolution, dse::Driver::kRevolutionTickMicroseconds);
    dse::LoadBanks(driver, files.Get());
    XSFLIB_CHECK(dse::StartSequence(driver, files.Get()));
    dse::LengthModel model(driver);

    bool counted = true;
    bool moved = true;
    int high_only = 0;
    std::vector<dse::VoiceView> last(static_cast<std::size_t>(driver.VoiceCount()));
    for (int frame = 0; frame < 1000; frame++)
    {
        model.RunFrame();
        int active = 0;
        int held_low = 0;
        bool changed = false;
        for (int v = 0; v < driver.VoiceCount(); v++)
        {
            const dse::VoiceView view = driver.GetVoice(v);
            const bool held = view.allocated && view.followed;
            active += held ? 1 : 0;
            held_low += held && v < dse::Driver::kVoices ? 1 : 0;
            changed = changed || view.level != last[static_cast<std::size_t>(v)].level;
            last[static_cast<std::size_t>(v)] = view;
        }
        counted = counted && model.ActiveChannels() == active;
        moved = moved && (!changed || model.ChannelsChanging());
        high_only += active > 0 && held_low == 0 ? 1 : 0;
    }

    XSFLIB_CHECK(driver.VoiceCount() == dse::Driver::kRevolutionVoices && high_only > 10);
    XSFLIB_CHECK(counted);
    XSFLIB_CHECK(moved);
}

// MeasureRevolutionSong reads a set from a title's files and measures it as MeasureSequence does on the revolution
// build, with the song's start.
void TestRevolutionSong()
{
    const Bytes song = dse_song_files::SongFile(
        {Conductor(0x30, false), Join({Start(1), Note(0x60, 0, 0, 24, 1), {0x92, 0x30, 0x98}})});
    const Bytes bank = dse_song_files::BankFile();
    const std::vector<dse::NamedFile> files = {{"title/song.smd", song}, {"title/bank.swd", bank}};
    const dse::SequenceSet set{.file = 0, .banks = {1}};
    const dse::StartParameters start{.volume = 0x40};
    const dse::Song parsed_song = dse::Song::Parse(song);
    const dse::WaveBank parsed_bank = dse::WaveBank::Parse(bank);

    const std::optional<xsflib::rip::Timing> measured =
        dse::MeasureRevolutionSong(files, set, xsflib::rip::Limit::kDefault, start);
    const std::optional<xsflib::rip::Timing> direct =
        dse::MeasureSequence({.song = &parsed_song, .banks = {&parsed_bank}}, dse::Build::kRevolution,
                             xsflib::rip::Limit::kDefault, start, dse::Driver::kRevolutionTickMicroseconds);

    XSFLIB_CHECK(measured && direct && !measured->silent && !measured->loop);
    XSFLIB_CHECK(measured && direct && measured->length_ms == direct->length_ms &&
                 measured->first_sample_ms == direct->first_sample_ms && measured->fade_ms == direct->fade_ms);
}

// MeasureRevolutionSong measures on a driver of the voices that it's given (Driver::SetVoiceCount). Track 1 plays a
// note of 2 ticks and track 2 a note of 0x60 ticks, both in the first tick. With one voice, the two notes can't both
// sound, and the song is measured shorter than with 64 voices. Each count agrees with MeasureSequence.
void TestRevolutionSongVoices()
{
    const Bytes song = dse_song_files::SongFile({Conductor(0x70, false),
                                                 Join({Start(1), Note(0x60, 0, 0, 2, 1), {0x92, 0x70, 0x98}}),
                                                 Join({Start(2), Note(0x60, 4, 0, 0x60, 1), {0x92, 0x70, 0x98}})});
    const Bytes bank = dse_song_files::BankFile();
    const std::vector<dse::NamedFile> files = {{"title/song.smd", song}, {"title/bank.swd", bank}};
    const dse::SequenceSet set{.file = 0, .banks = {1}};
    const dse::Song parsed_song = dse::Song::Parse(song);
    const dse::WaveBank parsed_bank = dse::WaveBank::Parse(bank);
    const auto direct = [&](int voices)
    {
        return dse::MeasureSequence({.song = &parsed_song, .banks = {&parsed_bank}}, dse::Build::kRevolution,
                                    xsflib::rip::Limit::kDefault, {}, dse::Driver::kRevolutionTickMicroseconds, 0,
                                    voices);
    };

    const std::optional<xsflib::rip::Timing> one =
        dse::MeasureRevolutionSong(files, set, xsflib::rip::Limit::kDefault, {}, 1);
    const std::optional<xsflib::rip::Timing> all = dse::MeasureRevolutionSong(files, set);
    const std::optional<xsflib::rip::Timing> direct_one = direct(1);

    XSFLIB_CHECK(one && all && direct_one && !one->silent && !all->silent);
    XSFLIB_CHECK(one && direct_one && one->length_ms == direct_one->length_ms);
    XSFLIB_CHECK(one && all && one->length_ms < all->length_ms);
}

} // namespace

// A track that loops without waiting hangs the driver, and the measure stops with the driver's Hang. A track with a
// wait in the same loop plays on.
void TestHang()
{
    const Files hangs({Conductor(0x30, true), {1, 1, 0, 0, 0x99, 0x98}});
    XSFLIB_CHECK(xsflib::testing::ErrorOf<dse::Hang>([&] { dse::MeasureSequence(hangs.Get()); })
                     .starts_with("track 1 runs 100000 commands in a tick without waiting, up to offset "));
    const Files waits({Conductor(0x30, true), {1, 1, 0, 0, 0x99, 0x92, 0x30, 0x98}});
    XSFLIB_CHECK(dse::MeasureSequence(waits.Get()).has_value());
}

int main()
{
    TestLoop();
    TestOthersLoop();
    TestEnd();
    TestLevel();
    TestSlowTick();
    TestNoteOutlastsSong();
    TestSilent();
    TestHeldVoices();
    TestRevolution();
    TestRevolutionRules();
    TestRevolutionBanks();
    TestRevolutionVoices();
    TestRevolutionSong();
    TestRevolutionSongVoices();
    TestHang();
    return xsflib::testing::Summary("DSE's lengths");
}
