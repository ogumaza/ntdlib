// SPDX-License-Identifier: MIT

// Krawall's mixer: the player (Player) with the mixer's channels, its calls (kramPlayExt() and the rest), its timer and
// the worker that mixes the samples into the mixer's sums. A console's class derives from MixerPlayer: it sets the
// count of mixer channels, turns the sums into the console's output (Convert()), and lays out the records as the game's
// build keeps them (MixRecordOf()).

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"

namespace ntdlib::krawall
{

// The most mixer channels that a build has.
constexpr int kMixChannels = 32;

// A mixer channel. The handle's low byte identifies the channel; the upper bytes identify the playback instance. This
// prevents a stale handle from changing a note after the mixer channel has been reassigned.
struct MixChannel
{
    uint8_t volume = 0; // 0-64 from the player, though a byte contains what it's given
    int8_t pan = 0;     // -64 to 64
    uint8_t status = 0; // 0 free, 1 playing
    uint8_t loop = 0;   // 0 none, 1 forwards, 2 back and forth
    uint32_t start = 0; // the address of the sample's first point
    uint32_t pos = 0;   // the address of the point it plays
    uint32_t end = 0;
    uint32_t loop_length = 0;
    int32_t inc = 0; // the step a sample of the mix, in 65536ths of a point; negative while a loop plays backwards
    uint32_t handle = 0;
    uint16_t frac = 0; // the position's fraction, in 65536ths of a point
    uint8_t left = 0;  // the volume of each side
    uint8_t right = 0;
    uint8_t hq = 0;         // 8 if the channel interpolates
    uint8_t mix = 0;        // the mixing routine: 0 or 2 both sides, 1 left, 3 right, 4 centre, 7 the ramp at a stop
    uint8_t hq_sample = 0;  // the sample's choice of interpolation
    uint8_t sfx = 0;        // 1 for a sound effect, or while ramping, the samples left of the ramp
    uint32_t loop_from = 0; // the loop's first point; while ramping, the ramp's level and step

    // Not part of the record: the plays and moves of the position that SetPos() has made, the sample's header, and its
    // number in the game's table of samples.
    uint32_t moves = 0;
    uint32_t sample = 0;
    int sample_index = -1;
};

// Where a build keeps the fields of a mixer channel's record that follow the sides, and the record's size. Every build
// keeps the fields from the volume to the sides (0x00 to 0x1F) in the same places. `sample` is the offset of the
// sample's header, or -1 where the record has none.
struct MixRecordLayout
{
    uint32_t size = 0x2C;
    uint32_t hq = 0x20;
    uint32_t mix = 0x21;
    uint32_t hq_sample = 0x22;
    uint32_t sfx = 0x24;
    uint32_t loop_from = 0x28;
    int sample = -1;
};

// Returns mixer channel `m`'s record, laid out as `layout` says.
std::vector<uint8_t> MixRecordOf(const MixChannel& m, const MixRecordLayout& layout);

// A model of Krawall's player with the mixer. It plays a module a call of the mixer's worker at a time, as the game's
// call of the worker does.
class MixerPlayer : public Player
{
public:
    // Runs one call of the mixer's worker: mixes the frame's samples, running the player's ticks as they fall due.
    void Frame() override;

    const std::array<MixChannel, kMixChannels>& Mixer() const
    {
        return mixer_;
    }

    // Returns the mixer channels that the build has.
    int MixChannels() const
    {
        return mix_channels_;
    }

    // Returns the mixer channel that a channel's handle names.
    const MixChannel& MixerOf(const Channel& c) const
    {
        return mixer_[c.handle & 0x1F];
    }

    // Returns true if the channel's mixer channel still plays the channel's note. A handle of 0 names no play. A mixer
    // channel that ramps a stopped note down has that handle too.
    bool Sounding(const Channel& c) const override
    {
        const MixChannel& m = MixerOf(c);
        return c.handle != 0 && Plays(m, c.handle) && m.status == 1;
    }

    // Returns what the channel's mixer channel plays, at the output's levels.
    MixVoice VoiceOf(const Channel& c) const override;

    // Returns the samples from one tick to the next, and the samples mixed so far.
    uint32_t TickSamples() const override
    {
        return timer_speed_;
    }

    uint64_t Elapsed() const override
    {
        return elapsed_;
    }

    // Returns the level of the output for a channel volume of 1, where 128 is full scale.
    virtual double OutputScale() const = 0;

    // The mixer's other variables: the master volumes, the timer's step and count, the music volume and the count of
    // plays.
    std::vector<uint8_t> Globals() const;

    // Leaves the mixer channels that play the notes of the module's channels in `mask` out of the output: their
    // points and their part of the middle that the mixer takes off. They go on as before.
    void MuteChannels(uint32_t mask)
    {
        muted_ = mask;
    }

    // Returns true while a mixer channel plays.
    bool MixerPlays() const;

protected:
    // Keeps `image`, the bytes that the player reads, and a reference to `info`. Both have to outlive the player. The
    // build has `mix_channels` mixer channels, up to kMixChannels. The derived class calls Start() after it.
    MixerPlayer(xsflib::MappedBytes image, const PlayerInfo& info, int mix_channels);

    // A console's player is copied whole.
    MixerPlayer(const MixerPlayer&) = default;
    MixerPlayer(MixerPlayer&&) = default;
    MixerPlayer& operator=(const MixerPlayer&) = delete;
    MixerPlayer& operator=(MixerPlayer&&) = delete;

    // Returns the quotient and remainder of the mixer's division of the points left by the step. The default is the
    // GBA's BIOS (Div()).
    virtual std::pair<int32_t, int32_t> Divide(int32_t n, int32_t d) const;

    // Returns the master volume that SetSides() reads for a ramping channel, whose `sfx` (2 or more) is the count of
    // samples left of its ramp. The default is 0.
    virtual uint32_t RampMaster(uint8_t sfx) const;

    // The output's hooks. BeginMix() runs before the mixer mixes `amount` samples. MixedPoints() runs for the samples
    // of a channel that isn't muted before they go into the sums. Meter() keeps the part of a mixer channel that has
    // `volume` on a side, for points from `low` to `high`, where `metered_` is set. Convert() turns the sums into the
    // output's samples where `mix_output_` is set. Each default does nothing.
    virtual void BeginMix(uint32_t amount);
    virtual void MixedPoints(const MixChannel& m, uint32_t at, uint32_t samples);
    virtual void Meter(const MixChannel& m, int side, uint32_t volume, int32_t low, int32_t high);
    virtual void Convert(uint32_t amount);

    // A game that fades its music in sets the music volume with krapSetMusicVol() before the worker in every frame.
    void FadeIn();

    // Returns the module channel whose note mixer channel `m` plays, or -1.
    int OwnerOf(const MixChannel& m) const
    {
        return owners_[size_t(&m - mixer_.data())];
    }

    // The mixer.
    std::array<MixChannel, kMixChannels> mixer_;
    std::array<uint8_t, 2> master_ = {128, 128};
    uint8_t hq_mode_ = 0;
    uint8_t hq_ramp_ = 0;
    uint32_t plays_ = 0;
    bool timer_on_ = false;
    uint16_t timer_speed_ = 0x8000;
    uint16_t timer_count_ = 0x8000;
    uint16_t timer_backup_ = 0;
    uint64_t elapsed_ = 0;

    // The output: whether the mixer mixes it and meters it, the mixer's sums for the amount it mixes, 4 words for every
    // 4 samples (the left side's first 2 samples, its last 2, then the right side's), the sums of the channels' volumes
    // on each side, the samples that Mix() mixes, and whether a channel that plays at a volume above 0 was among them.
    bool mix_output_ = false;
    bool metered_ = false;
    std::vector<uint32_t> sums_;
    std::array<uint32_t, 2> volume_sums_ = {};
    uint32_t amount_ = 0;
    bool audible_ = false;

private:
    // The mixer's calls of the player: kramPlayExt() and the rest (Player).
    uint32_t Play(uint32_t sample, int sample_index, int sfx, uint32_t handle, uint32_t freq, uint32_t volume,
                  int32_t pan) override;
    bool Stop(uint32_t handle) override;
    bool SetFreq(uint32_t handle, uint32_t freq) override;
    bool SetVol(uint32_t handle, uint32_t volume) override;
    bool SetPan(uint32_t handle, int32_t pan) override;
    bool SetPos(uint32_t handle, uint32_t pos) override;
    void SetMusicVolume(int32_t volume) override;
    void SetTimerBpm(int bpm) override;
    void SetTimer(bool on) override;

    // Keeps the module channel whose note the mixer channel plays. In the modified build, the note's instrument sets
    // the mixer channel's interpolation.
    void NoteStarted(Channel& c) override;

    // Sets up the mixer for a start: no mixer channel has an owner yet, and the ramp and the interpolation are as the
    // game's call to kramQualityMode() leaves them.
    void SetUpMixer();

    // Returns true if `m` still plays the play that `handle` names.
    bool Plays(const MixChannel& m, uint32_t handle) const;

    void SetSides(MixChannel& m) const;
    void SetPanning(MixChannel& m, int32_t pan) const;
    void ResetChannels();

    // Frame()'s work in the builds before 1.4: they keep counting the sound timer's ticks while it's stopped.
    void OldFrame();

    // Mixes `amount` samples, moving each channel's position on, and in the mixing routines, by `samples`.
    void Mix(uint32_t amount);
    static void Advance(MixChannel& m, uint32_t samples);

    // Mix()'s work on a channel at volume 0, and on a channel that plays.
    void SkipSilent(MixChannel& m, uint32_t amount) const;
    void MixPlaying(MixChannel& m, uint32_t todo);

    // The sums. The mixer adds each channel's points from sample `at` of the amount into its sums: MixPoints() as the
    // channel's mixing routine does, and FillSilence() as the mixer does for the rest of the amount after a channel
    // stops. MixRamp() is the ramp at a stop.
    void MixPoints(const MixChannel& m, uint32_t at, uint32_t samples);
    void MixRamp(const MixChannel& m, uint32_t at, uint32_t samples);
    void FillSilence(const MixChannel& m, uint32_t at, uint32_t samples);

    // The part of `samples` samples from sample `at` that is in the amount that Mix() mixes. The game's routines mix
    // the whole count. Where a note starts past its sample's end, the count wraps below 0, and the game's routine
    // writes over the memory after its sums for a long time. The model mixes the amount's samples alone.
    uint32_t InAmount(uint32_t at, uint32_t samples) const
    {
        return at < amount_ ? std::min(samples, amount_ - at) : 0;
    }

    // Returns the mixer's guess at the points that a channel moves in `samples`, to skip a silent channel or to test
    // whether its sample ends. With `margin`, the guess has the build's margin added: a point a sample from the build
    // of 2003/09/01 on, one point in the builds before it.
    uint32_t GuessPoints(const MixChannel& m, uint32_t samples, bool margin) const;

    // Returns true if the mixer channel `m` plays a note of a muted channel.
    bool Muted(const MixChannel& m) const;

    int mix_channels_ = kMixChannels;
    std::array<int8_t, kMixChannels> owners_; // the module channel whose note each mixer channel plays, or -1
    uint32_t muted_ = 0;
};

} // namespace ntdlib::krawall
