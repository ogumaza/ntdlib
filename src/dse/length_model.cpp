// SPDX-License-Identifier: MIT

#include "ntdlib/dse/length_model.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>

#include "xsflib/rip/length.h"

#include "ntdlib/dse/archive_source.h"
#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/dse/sets.h"
#include "ntdlib/first_sample.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"

namespace ntdlib::dse
{

xsflib::rip::LengthRules LengthRules(int tick_microseconds)
{
    constexpr double kSilentMs = 180000.0;
    constexpr double kIdleMs = 100.0;
    const double tick_ms = TickMs(tick_microseconds);
    xsflib::rip::LengthRules rules;
    rules.frame_ms = tick_ms;
    rules.max_frames = static_cast<uint64_t>(rules.max_ms / tick_ms);
    rules.silent_frames = static_cast<uint64_t>(kSilentMs / tick_ms);
    rules.idle_frames = static_cast<uint64_t>(kIdleMs / tick_ms);
    return rules;
}

LengthModel::LengthModel(Player& player)
    : player_(&player), driver_(player.Driver()), voices_(static_cast<std::size_t>(driver_.VoiceCount()))
{
}

LengthModel::LengthModel(Driver& driver) : driver_(driver), voices_(static_cast<std::size_t>(driver_.VoiceCount()))
{
}

bool LengthModel::RunFrame()
{
    if (player_ != nullptr)
    {
        samples_.clear();
        output_.clear();
        player_->RunTick(samples_);
        ntr::AppendPcm16(samples_, output_);
    }
    else
    {
        RunDriverTick();
    }
    ++frames_;

    // A change of a channel's settings changes the sound, and so does an envelope that moves.
    const auto count = static_cast<std::size_t>(driver_.ChannelCount());
    if (channels_.size() != count)
    {
        channels_.resize(count);
        ++changes_;
    }
    for (std::size_t c = 0; c < count; c++)
    {
        const ChannelView view = driver_.GetChannel(static_cast<int>(c));
        if (view != channels_[c])
        {
            channels_[c] = view;
            ++changes_;
        }
    }
    envelopes_moved_ = false;
    for (std::size_t v = 0; v < voices_.size(); v++)
    {
        const VoiceView view = driver_.GetVoice(static_cast<int>(v));
        const VoiceView& last = voices_[v];
        if (view.allocated != last.allocated || view.started != last.started || view.releasing != last.releasing ||
            view.level != last.level)
        {
            envelopes_moved_ = true;
        }
        voices_[v] = view;
    }
    return true;
}

uint64_t LengthModel::Frames() const
{
    return frames_;
}

bool LengthModel::Sounded() const
{
    return player_ != nullptr ? xsflib::rip::Audible(output_) : sounded_;
}

std::optional<double> LengthModel::FirstSampleMs() const
{
    if (player_ == nullptr)
    {
        return sounded_ ? std::optional(0.0) : std::nullopt;
    }

    return ntdlib::FirstSampleMs(output_, 1000.0 / ntr::kOutputRate);
}

bool LengthModel::Ringing() const
{
    return false;
}

std::size_t LengthModel::VoiceCount() const
{
    return player_ != nullptr ? voices_.size() : 0;
}

xsflib::rip::VoicePlace LengthModel::Voice(std::size_t index) const
{
    const ntr::SoundUnit::ChannelPlace place = player_->Unit().PlaceOf(static_cast<int>(index));
    return {place.playing, place.loops, static_cast<int64_t>(place.position)};
}

bool LengthModel::Active() const
{
    return driver_.SequencePlays() || ActiveChannels() > 0;
}

bool LengthModel::Settled() const
{
    for (int t = 0; t < driver_.TrackCount(); t++)
    {
        if (driver_.TrackPlays(t))
        {
            return false;
        }
    }
    return true;
}

bool LengthModel::Stuck() const
{
    return Settled();
}

bool LengthModel::Moving() const
{
    return false;
}

uint64_t LengthModel::ChangedAt() const
{
    return changes_;
}

bool LengthModel::Busy() const
{
    const bool busy = player_ != nullptr ? player_->BusyChannels() != 0 : busy_;
    return driver_.SequencePlays() || busy;
}

bool LengthModel::ChannelsChanging() const
{
    return envelopes_moved_;
}

int LengthModel::ActiveChannels() const
{
    int count = 0;
    for (const VoiceView& voice : voices_)
    {
        count += voice.allocated && voice.followed ? 1 : 0;
    }
    return count;
}

bool LengthModel::OthersLooped(int track) const
{
    for (std::size_t t = 0; t < tracks_.size(); t++)
    {
        if (static_cast<int>(t) != track && tracks_[t].loops && driver_.TrackPlays(static_cast<int>(t)) &&
            tracks_[t].passes < xsflib::rip::kLengthLoops)
        {
            return false;
        }
    }
    return true;
}

LengthModel::TrackFollow& LengthModel::Follow(int track)
{
    const auto index = static_cast<std::size_t>(track);
    if (index >= tracks_.size())
    {
        tracks_.resize(index + 1);
    }
    return tracks_[index];
}

int LengthModel::MainTrack() const
{
    for (std::size_t t = 0; t < tracks_.size(); t++)
    {
        if (tracks_[t].loops && driver_.TrackPlays(static_cast<int>(t)))
        {
            return static_cast<int>(t);
        }
    }
    return -1;
}

void LengthModel::RunDriverTick()
{
    // AX takes the settings that the last tick gave the voices at the start of this frame.
    sounded_ = sounding_;
    driver_.Tick(0);

    busy_ = false;
    sounding_ = false;
    for (int v = 0; v < driver_.VoiceCount(); v++)
    {
        const VoiceView voice = driver_.GetVoice(v);
        busy_ = busy_ || voice.playing;
        sounding_ = sounding_ || (voice.playing && voice.started && voice.level > 0);
    }
}

std::optional<xsflib::rip::Timing> MeasureSequence(const SequenceFiles& files, Build build, xsflib::rip::Limit limit,
                                                   const StartParameters& song_start, int tick_microseconds,
                                                   uint16_t held_voices, int voices)
{
    const xsflib::rip::LengthRules tick_rules = LengthRules(tick_microseconds);
    const xsflib::rip::LengthRules rules =
        limit == xsflib::rip::Limit::kLong ? xsflib::rip::WithLongLimit(tick_rules) : tick_rules;
    if (build == Build::kRevolution)
    {
        if (tick_microseconds != Driver::kRevolutionTickMicroseconds)
        {
            throw std::invalid_argument("the revolution build's length model runs only on a tick of 3,003 us");
        }

        // SSD loads every bank, and a channel selects one by its id.
        Driver driver(build, tick_microseconds);
        driver.SetVoiceCount(voices);
        driver.HoldVoices(held_voices);
        LoadBanks(driver, files);
        if (!StartSequence(driver, files, song_start))
        {
            return std::nullopt;
        }
        LengthModel model(driver);
        return xsflib::rip::MeasureLength(model, rules);
    }

    Player player({.build = build,
                   .tick_microseconds = tick_microseconds,
                   .held_voices = held_voices,
                   .voices = std::min(voices, Driver::kVoices)});
    player.LoadBanks(files);
    if (!player.Start(files, song_start))
    {
        return std::nullopt;
    }
    LengthModel model(player);
    return xsflib::rip::MeasureLength(model, rules);
}

std::optional<xsflib::rip::Timing> MeasureRevolutionSong(std::span<const NamedFile> files, const SequenceSet& set,
                                                         xsflib::rip::Limit limit, const StartParameters& song_start,
                                                         int voices)
{
    LoadedFiles loaded;
    LoadSet(files, set, std::nullopt, loaded);

    return MeasureSequence(loaded.Files(), Build::kRevolution, limit, song_start, Driver::kRevolutionTickMicroseconds,
                           0, voices);
}

} // namespace ntdlib::dse
