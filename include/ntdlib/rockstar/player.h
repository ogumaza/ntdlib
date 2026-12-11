// SPDX-License-Identifier: MIT

// A player of a stream of streams.h as the game's code plays it (game.h). The SDK's driver sets up the game's channel
// on the game's buffer in main memory, starts it and sets its volume each frame of the game. The player fills the
// buffer with the samples that the channel plays (PlayedSamples) ahead of the channel, as the game's refills do. It
// plays the stream's first pass from its head (PassOf), and stops the channel after it.
//
// A run of the game's code on ntdlib's DS sets the channel up, starts it and sets its volume in one frame of the
// driver. Each later frame of the game reaches the channel in the driver's next frame. The game's frame then comes 6 or
// 7 of the driver's frames after the one before.

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/snd/unit_driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/rockstar/game.h"
#include "ntdlib/rockstar/streams.h"

namespace ntdlib::rockstar
{

// The clocks from a stream's start to the game's next frame in the run above: from 1,009,833 to 1,010,808 for every
// volume that the run set, by the driver's frames that the volumes reached.
inline constexpr uint64_t kNextFrameClocks = 1010320;

// The samples that the channel plays of a stream of PCM that plays once (PlaysOnce) and is larger than the buffer: a
// half of the buffer for each refill that reads the stream's bytes. The refill (0x02015AD4 in the USA release) that
// reads the stream's last bytes calls 0x020112F8, which sets the stream's volume to 0 at once (0x02015A94 and
// 0x02015E44). The channel then starts the half that the refill before filled. A run of the game's load, refills and
// update in Unicorn showed it for stream 7 at 196,608 and 200,000 bytes. The game's frame (0x02010B56) then restores
// the music that played before, ahead of the stream's update (0x02010C18). A stream of IMA-ADPCM, or one that fits the
// buffer, gives 0: no stream of the game plays once in IMA-ADPCM.
uint32_t OneShotSamples(const Game& game, uint32_t stream, const StreamRecord& record);

struct StreamPlayerOptions
{
    // Mixes in the sound unit's enhanced mode (ntr::SoundUnit::StartEnhanced), from clock 0. Run(clocks,
    // std::vector<float>&) then gives the samples.
    bool enhanced = false;

    // Whether the decoder plays its known bugs (known_bugs.h). By default the enhanced mode plays their fixes.
    xsflib::KnownBugSetting known_bugs = xsflib::KnownBugSetting::kFollowMode;

    // The channel's volume, 0 to 127, that each frame of the game sets. With a `fade_step`, the volume starts at 0 and
    // rises by the step in each frame of the game up to `level`, the frame of the start first: a station fades in by
    // Game::station_fade. With none, the channel plays at `level` from the start.
    uint8_t level = 0x7F;
    uint8_t fade_step = 0;

    // The clock of the stream's start, from 0 to 1023: its phase against the output's samples, which come every 1,024
    // clocks from clock 0.
    uint32_t start_clock = 0;

    // The clocks from the start to the game's next frame, from 1 to a frame of the game (Game::frame_blanks video
    // frames).
    uint64_t next_frame = kNextFrameClocks;
};

class StreamPlayer
{
public:
    // A player of stream `stream` of `game`'s table: `record` is its record as stored, and `bytes` its bytes from its
    // offset in strippedwav.bin. Throws std::invalid_argument for options out of their ranges, or for a stream whose
    // rate has no channel timer (ChannelTimer). Throws xsflib::FormatError for a stream that PlayedSamples refuses.
    StreamPlayer(const Game& game, uint32_t stream, const StreamRecord& record, std::span<const uint8_t> bytes,
                 const StreamPlayerOptions& options = {});
    StreamPlayer(const StreamPlayer&) = delete;
    StreamPlayer& operator=(const StreamPlayer&) = delete;

    // The samples that the channel plays, in order. A stream larger than the buffer plays its first pass, or its
    // OneShotSamples where it has some. A stream that fits plays its ChannelBytes rounded down to a word, from one fill
    // of the buffer. The fill of IMA-ADPCM is the stream's first two chunks: a run of the game's load of stream 17 of
    // the USA release decoded them into the buffer before it started the channel. Past the end of `bytes`, the player
    // plays silence. That stream plays once, also where the game loops it. The player stops the channel in the driver's
    // first frame after the samples, and a looping channel plays the stream's start again until then. After its
    // OneShotSamples, the player stops the channel in the driver's first frame after the game's next frame, which sets
    // the volume to 0.
    std::span<const int8_t> Samples() const;

    // Whether the stream plays on: its start hasn't come, or the channel plays.
    bool Playing() const;

    // The clocks played since the player's start.
    uint64_t Clock() const;

    // Plays `clocks` system clocks of samples from Clock() on, and appends them to `out`. The frames of the driver that
    // come in that time run in their order, those at its last clock included. Throws std::logic_error in the enhanced
    // mode.
    void Run(uint64_t clocks, std::vector<ntr::SoundOutput>& out);

    // The same in the enhanced mode, with its samples in floating point, the left and the right side in turn. Throws
    // std::logic_error outside the enhanced mode.
    void Run(uint64_t clocks, std::vector<float>& out);

    // The sound unit, for a host's mutes and meters.
    ntr::SoundUnit& Unit();

private:
    // Runs the clocks up to `end`, as Run does.
    void Play(uint64_t end, std::vector<ntr::SoundOutput>* out, std::vector<float>* enhanced_out);

    // Plays the samples up to `clock`.
    void Advance(uint64_t clock, std::vector<ntr::SoundOutput>* out, std::vector<float>* enhanced_out);

    // A frame of the driver at the present clock: the commands of the start or of the game's frame that came since the
    // last, the refill of the buffer and the stop after the pass.
    void Frame();

    // Writes the samples from the last written up to `end` to their places in the buffer, and silence past the samples.
    void Fill(uint64_t end);

    // The samples that the channel has played, counting each pass over the buffer.
    uint64_t Played();

    ntr::snd::UnitDriver system_; // main memory, the sound unit and the SDK's driver
    std::vector<int8_t> samples_;
    ntr::snd::PcmChannelSetup setup_;
    uint32_t buffer_bytes_ = 0;
    bool refills_ = false; // whether the channel loops on the whole buffer, which the player refills
    bool mutes_ = false;   // whether the game's frame after the samples sets the volume to 0 (OneShotSamples)
    uint8_t level_ = 0;
    uint8_t fade_step_ = 0;
    uint8_t volume_ = 0;
    uint64_t game_frame_clocks_ = 0;
    uint64_t clock_ = 0;
    uint64_t start_ = 0;
    uint64_t next_frame_ = 0;
    uint64_t next_game_frame_ = 0;
    bool started_ = false;
    bool stopped_ = false;
    uint64_t written_ = 0;
    uint64_t passes_ = 0; // the channel's passes over the buffer, or over the samples of a stream that fits
    uint32_t last_position_ = 0;
};

} // namespace ntdlib::rockstar
