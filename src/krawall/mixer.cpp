// SPDX-License-Identifier: MIT

// Krawall's mixer: kramPlayExt() and the rest of its calls, the timer, the worker's frame and the records.

#include "ntdlib/krawall/mixer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/build.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"

namespace ntdlib::krawall
{

namespace
{

// The slowest tempo the sound timer takes: 16 times 24 ticks a minute.
constexpr int kMinTimerBpm = 16 * 24;

// The samples that the timer's step divides: 15 seconds of the mix.
constexpr int32_t kTimerSamples = 15 * kLibraryMixRate;

} // namespace

std::vector<uint8_t> MixRecordOf(const MixChannel& m, const MixRecordLayout& layout)
{
    std::vector<uint8_t> r(layout.size);
    r[0x00] = m.volume;
    r[0x01] = uint8_t(m.pan);
    r[0x02] = m.status;
    r[0x03] = m.loop;
    xsflib::StoreLe32(&r[0x04], m.start);
    xsflib::StoreLe32(&r[0x08], m.pos);
    xsflib::StoreLe32(&r[0x0C], m.end);
    xsflib::StoreLe32(&r[0x10], m.loop_length);
    xsflib::StoreLe32(&r[0x14], uint32_t(m.inc));
    xsflib::StoreLe32(&r[0x18], m.handle);
    xsflib::StoreLe16(&r[0x1C], m.frac);
    r[0x1E] = m.left;
    r[0x1F] = m.right;
    r[layout.hq] = m.hq;
    r[layout.mix] = m.mix;
    r[layout.hq_sample] = m.hq_sample;
    r[layout.sfx] = m.sfx;
    xsflib::StoreLe32(&r[layout.loop_from], m.loop_from);
    if (layout.sample >= 0)
    {
        xsflib::StoreLe32(&r[size_t(layout.sample)], m.sample);
    }

    return r;
}

MixerPlayer::MixerPlayer(xsflib::MappedBytes image, const PlayerInfo& info, int mix_channels)
    : Player(image, info), mix_channels_(std::clamp(mix_channels, 0, kMixChannels))
{
    SetUpMixer();
}

void MixerPlayer::SetUpMixer()
{
    owners_.fill(-1);

    // The mixer as the game's call to kramQualityMode() leaves it. Up to 2003/09/01, flag 16 turns the ramp at a stop
    // on. From 2004/09/17 on, the ramp is on, and flag 32 turns it off.
    if (Since2004())
    {
        hq_ramp_ = (info_.quality & 0x20) ? uint8_t(0) : uint8_t(1);
    }
    else
    {
        hq_ramp_ = (info_.quality & 0x10) ? uint8_t(1) : uint8_t(0);
    }

    hq_mode_ = (info_.quality & 0xF) > 2 ? uint8_t(0) : uint8_t(info_.quality & 0xF);
    if (info_.build < Build::kV1_4)
    {
        // The builds before 1.4 have no ramping, and take the whole argument as the mode.
        hq_ramp_ = 0;
        hq_mode_ = info_.quality > 2 ? uint8_t(0) : info_.quality;
    }
}

std::pair<int32_t, int32_t> MixerPlayer::Divide(int32_t n, int32_t d) const
{
    return Div(n, d);
}

uint32_t MixerPlayer::RampMaster(uint8_t /*sfx*/) const
{
    return 0;
}

void MixerPlayer::BeginMix(uint32_t /*amount*/)
{
}

void MixerPlayer::MixedPoints(const MixChannel& /*m*/, uint32_t /*at*/, uint32_t /*samples*/)
{
}

void MixerPlayer::Meter(const MixChannel& /*m*/, int /*side*/, uint32_t /*volume*/, int32_t /*low*/, int32_t /*high*/)
{
}

void MixerPlayer::Convert(uint32_t /*amount*/)
{
}

MixVoice MixerPlayer::VoiceOf(const Channel& c) const
{
    MixVoice v;
    v.playing = Sounding(c);
    if (!v.playing)
    {
        return v;
    }

    const MixChannel& m = MixerOf(c);
    const double scale = OutputScale();
    v.handle = c.handle;
    v.moves = m.moves;
    v.sample = m.sample;
    v.sample_index = m.sample_index;
    v.offset = m.pos - m.start;
    v.rate = std::fabs(double(m.inc)) * info_.mix_rate / 65536.0;
    v.left = m.left * scale;
    v.right = (info_.stereo ? m.right : m.left) * scale;
    v.interpolated = m.hq != 0;

    return v;
}

void MixerPlayer::NoteStarted(Channel& c)
{
    if (c.handle)
    {
        owners_[c.handle & 0x1F] = int8_t(&c - channels_.data());
    }

    if (info_.build == Build::kModified && c.handle)
    {
        MixChannel& m = mixer_[c.handle & 0xFF];
        m.hq_sample = image_.U8(c.instrument + kInstrumentInterpolate);
        m.hq = hq_mode_ == 2 ? uint8_t(8) : uint8_t((m.hq_sample & hq_mode_) << 3);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The mixer

uint32_t MixerPlayer::Play(uint32_t sample, int sample_index, int sfx, uint32_t handle, uint32_t freq, uint32_t volume,
                           int32_t pan)
{
    // With ramping, the channel's note ramps down first, if it's still the channel's.
    MixChannel* m = &mixer_[handle & 0x1F];
    if (hq_ramp_ && m->handle == handle)
    {
        Stop(handle);
    }

    // A channel whose play is another's is left alone, and the play takes the first free channel instead.
    uint32_t channel = handle & 0xFF;
    if (!Plays(*m, handle))
    {
        channel = 0;
        while (channel < uint32_t(MixChannels()) && mixer_[channel].status != 0)
        {
            channel++;
        }
        if (channel >= uint32_t(MixChannels()))
        {
            return 0;
        }

        m = &mixer_[channel];
    }

    // The modified build's kramPlayExt() turns interpolation off. Its note on then sets it from the instrument.
    const bool modified = info_.build == Build::kModified;
    plays_++;
    m->sfx = uint8_t(sfx & 1);
    if (modified)
    {
        m->hq = 0;
    }
    else
    {
        m->hq = hq_mode_ == 2 ? uint8_t(8) : uint8_t((m->hq_sample & hq_mode_) << 3);
    }

    m->handle = channel | (plays_ << 8);
    SetPanning(*m, pan);
    m->volume = uint8_t(volume);
    m->inc = int32_t(freq << 2);
    SetSides(*m);
    m->hq_sample = modified ? uint8_t(0) : image_.U8(sample + kSampleInterpolate);
    m->pos = m->start = sample + kSamplePoints;
    m->loop_length = image_.U32(sample + kSampleLoopLength);
    m->end = SampleEnd(image_, info_.build, sample);
    m->loop = image_.U8(sample + kSampleLoop);
    m->status = 1;
    m->loop_from = m->end - m->loop_length;
    m->frac = 0;
    m->moves++;
    m->sample = sample;
    m->sample_index = sample_index;

    return m->handle;
}

bool MixerPlayer::Plays(const MixChannel& m, uint32_t handle) const
{
    return (handle & 0xFF) < uint32_t(MixChannels()) && m.handle == handle;
}

bool MixerPlayer::Stop(uint32_t handle)
{
    MixChannel& m = mixer_[handle & 0x1F];
    if (!Plays(m, handle))
    {
        return false;
    }

    // Without ramping a stop is at once. With it, a channel that still plays loud enough ramps down from its point.
    if (!hq_ramp_ || m.status != 1 || m.volume <= 5)
    {
        m.status = 0;
        return true;
    }

    const uint8_t point = image_.U8(m.pos);
    m.sfx = 16;
    m.loop_from = uint32_t(uint16_t(point << 4)) | (uint32_t(uint16_t(0x80 - point)) << 16);
    m.mix = 7;
    m.inc = 0;
    m.hq = 0;
    m.handle = 0;
    m.pos = m.start;

    return true;
}

bool MixerPlayer::SetFreq(uint32_t handle, uint32_t freq)
{
    MixChannel& m = mixer_[handle & 0x1F];
    if (!Plays(m, handle))
    {
        return false;
    }

    m.inc = m.inc >= 0 ? int32_t(freq << 2) : int32_t(0u - (freq << 2));

    return true;
}

bool MixerPlayer::SetVol(uint32_t handle, uint32_t volume)
{
    MixChannel& m = mixer_[handle & 0x1F];
    if (!Plays(m, handle))
    {
        return false;
    }

    m.volume = uint8_t(volume);
    SetSides(m);

    return true;
}

bool MixerPlayer::SetPan(uint32_t handle, int32_t pan)
{
    MixChannel& m = mixer_[handle & 0x1F];
    if (!Plays(m, handle))
    {
        return false;
    }

    SetPanning(m, pan);
    SetSides(m);

    return true;
}

bool MixerPlayer::SetPos(uint32_t handle, uint32_t pos)
{
    MixChannel& m = mixer_[handle & 0x1F];
    if (!Plays(m, handle))
    {
        return false;
    }

    if (m.start + pos < m.end)
    {
        m.pos = m.start + pos;
        m.frac = 0;
        m.moves++;
    }

    return true;
}

void MixerPlayer::SetSides(MixChannel& m) const
{
    // A ramping channel keeps its count of samples to ramp (4 to 16) where the mixer keeps the choice of master volume.
    // The mixer reads the master volume of such a channel from the bytes after the two master volumes.
    const uint32_t master = m.sfx < master_.size() ? master_[m.sfx] : RampMaster(m.sfx);
    const uint32_t level = master * m.volume;
    m.left = uint8_t((level * uint32_t(64 - m.pan)) >> 13);
    m.right = uint8_t((level * uint32_t(64 + m.pan)) >> 13);
}

void MixerPlayer::SetPanning(MixChannel& m, int32_t pan) const
{
    // In mono, every channel mixes to the left buffer alone, at the level of a pan to the left. From 2005-04-21 on, and
    // in the unsigned and modified builds, it mixes at the level of the centre. A channel in the centre then has a
    // mixing routine of its own.
    const bool centre = info_.build >= Build::k2005_04_21;
    if (!info_.stereo)
    {
        m.mix = 1;
        m.pan = centre ? int8_t(0) : int8_t(-64);
        return;
    }

    if (pan == 0)
    {
        m.mix = centre ? uint8_t(4) : uint8_t(0);
    }
    else
    {
        m.mix = uint8_t(pan > 0 ? (pan >> 6) + 2 : (-pan) >> 6);
    }

    m.pan = int8_t(pan);
}

void MixerPlayer::ResetChannels()
{
    // Up to 2003/09/01, every channel that plays takes the new master volume. From 2004/09/17 on, only the music's
    // channels do, and from 2004/11/14 on, they set their mixing routines again too.
    for (MixChannel& m : mixer_)
    {
        if (m.status == 0 || (Since2004() && m.sfx != 0))
        {
            continue;
        }

        if (info_.build >= Build::k2004_11_14)
        {
            SetPanning(m, m.pan);
        }

        SetSides(m);
    }
}

void MixerPlayer::SetMusicVolume(int32_t volume)
{
    master_[0] = uint32_t(volume) > 255 ? uint8_t(255) : uint8_t(volume);
    ResetChannels();
}

void MixerPlayer::SetTimerBpm(int bpm)
{
    bpm = std::max(bpm, kMinTimerBpm);
    timer_speed_ = timer_count_ = timer_backup_ = uint16_t((kTimerSamples / bpm) << 2);
}

void MixerPlayer::SetTimer(bool on)
{
    timer_on_ = on;

    // The builds before 1.4 keep the timer's count as it is.
    if (info_.build < Build::kV1_4)
    {
        return;
    }

    if (on)
    {
        timer_count_ = timer_backup_;
    }
    else
    {
        timer_backup_ = timer_count_;
    }
}

void MixerPlayer::FadeIn()
{
    if (info_.music_fade_in && status_ != 0)
    {
        music_volume_ = std::min(music_volume_ + int32_t(info_.music_fade_in), int32_t(info_.music_volume));
        SetGlobalVolume();
    }
}

void MixerPlayer::Frame()
{
    FadeIn();
    if (info_.build < Build::kV1_4)
    {
        OldFrame();
        return;
    }

    // The worker mixes up to each tick that falls in the frame, runs it, and mixes the rest.
    uint32_t amount = uint32_t(info_.frame_samples);
    while (amount)
    {
        if (timer_count_ > amount || !timer_on_)
        {
            Mix(amount);
            timer_count_ = uint16_t(timer_count_ - amount);
            break;
        }

        const uint32_t count = timer_count_;
        Mix(count);
        amount -= count;
        Tick();
        timer_count_ = timer_speed_;
    }
}

void MixerPlayer::OldFrame()
{
    // The worker mixes up to each tick that falls in the frame and runs it if the sound timer runs. The count starts
    // again either way.
    uint32_t amount = uint32_t(info_.frame_samples);
    while (amount)
    {
        if (timer_count_ > amount)
        {
            Mix(amount);
            timer_count_ = uint16_t(timer_count_ - amount);
            break;
        }

        const uint32_t count = timer_count_;
        Mix(count);
        amount -= count;
        if (timer_on_)
        {
            Tick();
        }

        timer_count_ = timer_speed_;
    }
}

std::vector<uint8_t> MixerPlayer::Globals() const
{
    std::vector<uint8_t> r(16);
    r[0] = master_[0];
    r[1] = master_[1];
    r[2] = hq_mode_;
    r[3] = hq_ramp_;
    xsflib::StoreLe16(&r[4], timer_speed_);
    xsflib::StoreLe16(&r[6], timer_count_);
    xsflib::StoreLe32(&r[8], uint32_t(music_volume_));
    xsflib::StoreLe32(&r[12], plays_);

    return r;
}

} // namespace ntdlib::krawall
