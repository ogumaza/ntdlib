// SPDX-License-Identifier: MIT

#include "ntdlib/rockstar/player.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/rockstar/game.h"
#include "ntdlib/rockstar/streams.h"

namespace ntdlib::rockstar
{

namespace
{

namespace snd = ntr::snd;

// A channel's timer counts once each 2 system clocks, and the output takes a sample every kTicksPerSample counts.
constexpr uint64_t kClocksPerTick = 2;
constexpr uint64_t kClocksPerSample = kClocksPerTick * ntr::kTicksPerSample;

// The bit of channel `channel` in a mask of channels.
uint32_t ChannelBit(int channel)
{
    return 1u << channel;
}

} // namespace

uint32_t OneShotSamples(const Game& game, uint32_t stream, const StreamRecord& record)
{
    if (record.adpcm || record.size <= game.buffer_bytes || !PlaysOnce(game, stream))
    {
        return 0;
    }

    const uint32_t half = game.buffer_bytes / 2;
    const uint32_t refills = (record.size - game.buffer_bytes + half - 1) / half;

    return refills * half;
}

StreamPlayer::StreamPlayer(const Game& game, uint32_t stream, const StreamRecord& record,
                           std::span<const uint8_t> bytes, const StreamPlayerOptions& options)
    : buffer_bytes_(game.buffer_bytes),
      level_(options.level),
      fade_step_(options.fade_step),
      game_frame_clocks_(uint64_t{game.frame_blanks} * ntr::kFrameCycles),
      start_(options.start_clock),
      next_frame_(options.start_clock)
{
    if (options.level > 0x7F || options.start_clock >= kClocksPerSample || options.next_frame == 0 ||
        options.next_frame > game_frame_clocks_)
    {
        throw std::invalid_argument("the stream player's options are outside their ranges");
    }
    if (game.channel < 0 || game.channel >= snd::kChannelCount || game.buffer < ntr::kMainMemory ||
        game.buffer - ntr::kMainMemory + uint64_t{game.buffer_bytes} > ntr::kMainMemorySize || game.buffer_bytes == 0 ||
        game.buffer_bytes % 4 != 0)
    {
        throw std::invalid_argument("the game's channel or buffer is outside the sound unit's");
    }

    // A stream larger than the buffer loops on the whole buffer, which the game refills. One that fits plays its bytes
    // from one fill: of IMA-ADPCM, the first two chunks that the update decodes before it starts the channel.
    // A stream that plays once goes silent before its last refills (OneShotSamples).
    const uint64_t channel_bytes = ChannelBytes(record);
    refills_ = channel_bytes > game.buffer_bytes;
    const auto length = static_cast<uint32_t>(refills_ ? game.buffer_bytes : channel_bytes & ~uint64_t{3});
    const uint32_t one_shot = OneShotSamples(game, stream, record);
    mutes_ = one_shot > 0;
    const uint32_t played = refills_ ? PassOf(record).samples : length;
    samples_ = PlayedSamples(record, bytes, mutes_ ? std::min(played, one_shot) : played,
                             xsflib::KnownBugs(options.known_bugs, options.enhanced));
    if (!refills_)
    {
        samples_.resize(length, 0);
    }

    setup_ = {.channel = game.channel,
              .data = game.buffer,
              .loop = refills_ || !PlaysOnce(game, stream) ? 1 : 2,
              .loop_length = static_cast<int>(length / 4),
              .volume = game.volume,
              .timer = ChannelTimer(game, record.rate),
              .pan = game.pan};
    next_game_frame_ = start_ + options.next_frame;

    if (options.enhanced)
    {
        system_.Unit().StartEnhanced();
    }
    system_.Start();
}

std::span<const int8_t> StreamPlayer::Samples() const
{
    return samples_;
}

bool StreamPlayer::Playing() const
{
    return !started_ || system_.Unit().Busy(setup_.channel);
}

uint64_t StreamPlayer::Clock() const
{
    return clock_;
}

void StreamPlayer::Run(uint64_t clocks, std::vector<ntr::SoundOutput>& out)
{
    Play(clock_ + clocks, &out, nullptr);
}

void StreamPlayer::Run(uint64_t clocks, std::vector<float>& out)
{
    Play(clock_ + clocks, nullptr, &out);
}

ntr::SoundUnit& StreamPlayer::Unit()
{
    return system_.Unit();
}

void StreamPlayer::Play(uint64_t end, std::vector<ntr::SoundOutput>* out, std::vector<float>* enhanced_out)
{
    ntr::RequireOutputMode(system_.Unit(), out, enhanced_out);

    while (next_frame_ <= end)
    {
        Advance(next_frame_, out, enhanced_out);
        Frame();
        next_frame_ += snd::kFrameClocks;
    }
    Advance(end, out, enhanced_out);
}

void StreamPlayer::Advance(uint64_t clock, std::vector<ntr::SoundOutput>* out, std::vector<float>* enhanced_out)
{
    system_.Unit().Run(clock / kClocksPerTick - clock_ / kClocksPerTick, out, enhanced_out);
    clock_ = clock;
}

void StreamPlayer::Frame()
{
    const uint32_t channels = ChannelBit(setup_.channel);
    snd::CommandList list;
    if (!started_)
    {
        // The start: the buffer's first fill, the set-up, the start and the volume of the start's frame.
        Fill(buffer_bytes_);
        volume_ = fade_step_ == 0 ? level_ : std::min(level_, fade_step_);
        list = {snd::CommandOf(setup_),
                {snd::CommandId::kStartTimer, {channels, 0, 0, 0}},
                {snd::CommandId::kChannelVolume, {channels, volume_, 0, 0}}};
        started_ = true;
    }
    else
    {
        // A frame of the game that came since the driver's last frame sets the volume.
        const bool game_frame = next_game_frame_ <= clock_;
        if (game_frame)
        {
            volume_ = fade_step_ == 0 ? level_ : static_cast<uint8_t>(std::min(volume_ + fade_step_, int{level_}));
            list.push_back({snd::CommandId::kChannelVolume, {channels, volume_, 0, 0}});
            next_game_frame_ += game_frame_clocks_;
        }

        // The refill keeps the buffer half a buffer ahead of the channel. After the samples, the player stops the
        // channel, or a stream that plays once at the game's next frame, which sets its volume to 0.
        const uint64_t played = Played();
        if (refills_)
        {
            Fill(played + buffer_bytes_ / 2);
        }
        if (!stopped_ && played >= samples_.size() && (!mutes_ || game_frame))
        {
            list.push_back({snd::CommandId::kStopTimer, {channels, 0, 0, 0}});
            stopped_ = true;
        }
    }

    system_.SoundDriver().Frame(true, std::span(&list, list.empty() ? 0 : 1));
}

void StreamPlayer::Fill(uint64_t end)
{
    const uint32_t buffer = setup_.data - ntr::kMainMemory;
    for (; written_ < end; written_++)
    {
        const int8_t sample = written_ < samples_.size() ? samples_[written_] : 0;
        system_.Memory()[buffer + written_ % buffer_bytes_] = static_cast<uint8_t>(sample);
    }
}

uint64_t StreamPlayer::Played()
{
    const ntr::SoundUnit::ChannelPlace place = system_.Unit().PlaceOf(setup_.channel);
    if (place.position < last_position_)
    {
        passes_++;
    }
    last_position_ = place.position;

    return passes_ * static_cast<uint64_t>(setup_.loop_length) * 4 + place.position;
}

} // namespace ntdlib::rockstar
