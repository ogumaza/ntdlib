// SPDX-License-Identifier: MIT

// The length analysis of a song or a sound effect of DSE on dse::Player: xsflib's analysis (xsflib/rip/length.h) with
// a model of the sequence that the player's driver follows. A frame is one of DSE's ticks: 10 ms, or a video frame of
// about 16.715 ms where the game's settings give the slow tick (Driver::kSlowTickMicroseconds). A tick's
// commands sound in the next tick's samples: the ARM7's driver runs them in its next frame, and a channel starts in the
// frame after that. The DS's sound unit has no effects, and nothing rings.
//
// A track of DSE loops when its end (0x98) goes back to its loop's start (0x99). The analysis counts the loops of the
// first track that loops and plays. The other tracks that loop hold the fade back until each of them has looped
// kLengthLoops times too (OthersLooped). No wait of the driver's tracks lasts for ever. A track's end without a loop
// stops the voices of its channel. A sequence is therefore settled, and stuck, only once none of its tracks plays, and
// nothing of it sounds a few ticks later. The sound changes when a note starts, when a channel's settings change, and
// while a voice's envelope moves.
//
// The revolution build of the Wii runs on its driver alone, without a renderer. A frame is a tick of 3 ms, one AX
// frame (Driver::kRevolutionTickMicroseconds). A voice that the driver starts in a tick sounds from the next frame on,
// when AX takes the voice's settings, until the driver stops it or AX passes the last sample of its one-shot wave
// (Driver::Tick). The model counts a voice as sounding while AX plays it and its envelope runs at a level above 0. The
// analysis finds no steady sequence: the model has no positions of AX's voices for it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "xsflib/rip/length.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/dse/sets.h"
#include "ntdlib/ntr/sound.h"

namespace ntdlib::dse
{

// One of DSE's ticks of 10 ms in milliseconds.
constexpr double kTickMs = TickMs(Driver::kTickMicroseconds);

// The analysis's rules are those of the later consoles: at most 600 s, and a sequence that stays busy without a sound
// for 180 s has ended. A sequence that isn't busy for more than 100 ms has ended: 10 ticks of 10 ms, or 5 slow ticks. A
// tick's commands, a loop's point and a steady sequence's point sound a tick on. A frame is a tick of
// `tick_microseconds`, and each time is the most whole ticks that fit in it.
xsflib::rip::LengthRules LengthRules(int tick_microseconds = Driver::kTickMicroseconds);

// The model that xsflib's length analysis (xsflib::rip::MeasureLength) reads: the sequence that `player`'s driver
// follows (Driver::Follow). The model sets the driver's hooks. It also counts each track's loops.
class LengthModel
{
public:
    explicit LengthModel(Player& player);

    // The model of `driver` alone, for the revolution build (the comment at the top of this file).
    explicit LengthModel(Driver& driver);

    bool RunFrame();

    // The frames run so far.
    uint64_t Frames() const;

    bool Sounded() const;

    // The milliseconds from the start of the tick just run to its first sample that isn't 0, on either side of the
    // output at ntr::kOutputRate, or nothing when every sample of the tick is 0.
    std::optional<double> FirstSampleMs() const;

    bool Ringing() const;
    std::size_t VoiceCount() const;
    xsflib::rip::VoicePlace Voice(std::size_t index) const;

    // The sequence plays, or a voice of its channels does.
    bool Active() const;

    // None of the sequence's tracks plays.
    bool Settled() const;
    bool Stuck() const;

    // The fades and slides change the channels' settings: ChangedAt counts them.
    bool Moving() const;

    uint64_t ChangedAt() const;
    bool Busy() const;
    bool ChannelsChanging() const;
    int ActiveChannels() const;

    // Sets the driver's hooks: `hook` for the loops of the first track that loops and plays, with a target of 0, and a
    // count of every track's loops and of the notes.
    template <typename Hook>
    void OnLoop(Hook hook)
    {
        SequenceHooks hooks;
        hooks.on_note = [this](const NoteEvent&)
        {
            ++changes_;
        };
        hooks.on_loop_start = [this](int track)
        {
            Follow(track).loops = true;
        };
        hooks.on_loop = [this, on_loop = std::move(hook)](int track) mutable
        {
            ++Follow(track).passes;
            if (track == MainTrack())
            {
                on_loop(track, 0u);
            }
        };
        driver_.SetHooks(std::move(hooks));
    }

    // Whether every track other than `track` that loops and plays has looped kLengthLoops times.
    bool OthersLooped(int track) const;

private:
    // What the model follows of a track.
    struct TrackFollow
    {
        bool loops = false; // the track has passed its loop's start
        int passes = 0;     // the track's loops
    };

    TrackFollow& Follow(int track);

    // The first track that has passed its loop's start and plays, or -1.
    int MainTrack() const;

    // Runs a tick of the driver alone, and follows the voices that it starts and stops.
    void RunDriverTick();

    Player* player_ = nullptr; // nothing for the model of the driver alone
    Driver& driver_;
    bool busy_ = false;     // the driver alone: whether AX plays a voice
    bool sounding_ = false; // the driver alone: whether a voice sounds after the last tick
    bool sounded_ = false;  // the driver alone: whether a voice sounded in the last frame
    uint64_t frames_ = 0;
    uint64_t changes_ = 0; // the notes and the changes of the channels' settings so far
    bool envelopes_moved_ = false;
    std::vector<ntr::SoundOutput> samples_;
    std::vector<int16_t> output_;
    std::vector<ChannelView> channels_;
    std::vector<VoiceView> voices_; // each of the driver's voices (Driver::VoiceCount)
    std::vector<TrackFollow> tracks_;
};

// Measures the song or the sound effect of `files` on a player of `build` (Player::Start). A song starts with
// `song_start`, such as a game's level (game_starts.h): the level moves the times of the first and the last sample.
// Nothing when DSE refuses the sound effect. With the long limit, the one measure runs to xsflib::rip::kLongLimitMs
// (xsflib::rip::WithLongLimit): DSE's analysis has no second measure whose verdicts the first limit would change. The
// start's exceptions pass through: xsflib::rip::TryMeasure turns them into nothing. So does a Hang when a track hangs
// the driver. The player's driver runs a tick of `tick_microseconds`, the tick that the game's settings give (ticks.h):
// Driver::kTickMicroseconds or Driver::kSlowTickMicroseconds. Any other tick throws std::invalid_argument. The driver
// holds the voices of `held_voices` (HeldVoicesOf), and takes `voices` voices (Driver::SetVoiceCount): the count that
// the game's settings give it (VoiceCountOf), or Driver::kVoices where `voices` is more. The revolution build runs on
// its driver alone (LengthModel), with every bank of `files`, and only on the tick of
// Driver::kRevolutionTickMicroseconds, which every known title takes (ticks.h). Any other tick throws
// std::invalid_argument. Its driver takes `voices` voices, the count that the title gives SSD
// (rvl::snd::SsdVoiceCount).
std::optional<xsflib::rip::Timing> MeasureSequence(const SequenceFiles& files, Build build = Build::kLater,
                                                   xsflib::rip::Limit limit = xsflib::rip::Limit::kDefault,
                                                   const StartParameters& song_start = {},
                                                   int tick_microseconds = Driver::kTickMicroseconds,
                                                   uint16_t held_voices = 0, int voices = Driver::kRevolutionVoices);

// Measures the song of `set` among `files` with the set's wave banks and main bank (LoadSet). The measure is
// MeasureSequence on the revolution build, the build of SSD on the Wii, with a tick of
// Driver::kRevolutionTickMicroseconds, started with `song_start`, on a driver of `voices` voices. A title's setup gives
// both (rvl::snd::SsdSongStart, SsdVoiceCount). Throws xsflib::FormatError for a file that DSE can't read.
std::optional<xsflib::rip::Timing> MeasureRevolutionSong(std::span<const NamedFile> files, const SequenceSet& set,
                                                         xsflib::rip::Limit limit = xsflib::rip::Limit::kDefault,
                                                         const StartParameters& song_start = {},
                                                         int voices = Driver::kRevolutionVoices);

} // namespace ntdlib::dse
