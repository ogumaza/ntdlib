// SPDX-License-Identifier: MIT

#include "ntdlib/krawall/player.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "xsflib/mapped_bytes.h"
#include "xsflib/text.h"

#include "ntdlib/krawall/build.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/warnings.h"
#include "player_shared.h"

namespace ntdlib::krawall
{

int PlayMode(const ModuleSong& song)
{
    if (song.mode >= 0)
    {
        return song.mode;
    }
    if (song.jingle)
    {
        return kModeJingle;
    }

    return song.song >= 0 ? kModeLoop | kModeSong : kModeLoop;
}

uint32_t AmigaPeriod(xsflib::MappedBytes image, const PlayerInfo& info, uint32_t note, int fine_tune)
{
    const uint32_t factor = image.U16(info.fine_tunes + 2 * uint32_t(32 + (fine_tune >> 2)));
    return (image.U16(info.periods + 2 * note) * factor) >> 15;
}

int LinearPeriod(uint32_t note, int fine_tune)
{
    return (fine_tune >> 1) + int(note << 6) + 0x600;
}

Player::Player(xsflib::MappedBytes image, const PlayerInfo& info) : image_(image), info_(info)
{
}

void Player::Start(uint32_t module, int mode, int song)
{
    if (!ReadModule(image_, info_.build, module, module_))
    {
        Warn("the module at " + xsflib::Hex(module, 8, true) + " can't be read");
        return;
    }

    if (module_.channels > kPlayerChannels)
    {
        Warn("the module has " + std::to_string(module_.channels) + " channels, more than the player's " +
             std::to_string(kPlayerChannels));
        return;
    }

    // The music volume, from 0 in a game that fades the music in.
    music_volume_ = info_.music_fade_in ? 0 : int32_t(info_.music_volume);

    // krapPlay(), with the player stopped: a jingle then plays as a module of its own. The first tick plays the first
    // row, at the module's volume and tempo.
    if (mode & kModeJingle)
    {
        mode &= ~kModeJingle;
    }

    mode_ = uint32_t(mode);
    speed_ = tick_ = module_.speed;
    volume_ = 64;
    volume_slide_ = 0;
    SetGlobalVolume();
    tempo_ = module_.tempo;
    SetTimerBpm(tempo_ * 24);

    // The song's first order, and the order that the module goes back to after its last.
    if (song > 63)
    {
        song = 0;
    }

    order_ = module_.song_starts[size_t(song)];
    song_start_ = order_;
    if (!(mode_ & kModeSong))
    {
        song_start_ = module_.restart;
    }

    row_ = 0;
    FindRow();

    goto_row_ = goto_order_ = -1;
    loop_row_ = loop_count_ = loop_active_ = 0;
    instrument_based_ = module_.instruments ? uint8_t(1) : uint8_t(0);
    fast_slides_ = module_.fast_slides ? uint8_t(1) : uint8_t(0);
    vibrato_offset_ = instrument_based_ ? uint8_t(32) : uint8_t(0);

    for (int i = 0; i < module_.channels; i++)
    {
        Channel& c = channels_[size_t(i)];
        c.vibrato_pos = vibrato_offset_;
        c.vibrato_reset = 1;
        c.vibrato_wave = info_.sine;
        c.tremolo_reset = 1;
        c.tremolo_wave = info_.sine;
        c.panbrello_reset = 0;
        c.panbrello_wave = info_.sine;
        c.panning = module_.channel_pan[size_t(i)];
        c.envelope_volume = 64;
        c.envelope_pan = 0;
        c.channel_volume = 64;
    }

    status_ = 2;
    SetTimer(true);
    valid_ = true;
}

void Player::Start(const ModuleSong& song)
{
    Start(song.module, PlayMode(song), std::max(song.song, 0));
    if (valid_ && song.music_volume >= 0)
    {
        music_volume_ = song.music_volume;
        SetGlobalVolume();
    }
}

void Player::Warn(const std::string& text)
{
    WarnOnce(warnings_, text);
}

// ---------------------------------------------------------------------------------------------------------------------
// The player

void Player::Tick()
{
    Timer();
    if (on_tick_)
    {
        on_tick_(Elapsed());
    }
}

void Player::Timer()
{
    // An audition runs the instrument's effects alone.
    ticks_++;
    if (audition_)
    {
        if (instrument_based_)
        {
            RunEnvelopes();
        }

        return;
    }

    tick_++;
    if (tick_ >= speed_)
    {
        tick_ = 0;
        PlayRow();
    }
    else
    {
        PlayTickBetweenRows();
    }

    if (instrument_based_)
    {
        RunEnvelopes();
    }
}

void Player::FindRow()
{
    // The order's pattern, from the module's table of patterns.
    pattern_ = image_.U32(module_.address + ModulePatterns(info_.build) + 4 * uint32_t(module_.orders[order_]));
    data_ = PatternData(info_.build, pattern_);
    if (!image_.Contains(pattern_, data_ - pattern_))
    {
        Warn("order " + std::to_string(order_) + " names a pattern outside the game's memory; the module stops there");
        StopModule();
        return;
    }

    if (row_ == 0)
    {
        return;
    }

    // The index gives every 4th row's data, and the rows between are skipped.
    data_ += image_.U16(pattern_ + 2 * ((uint32_t(row_) >> 2) & 0xF));
    for (int left = row_ & 3; left > 0;)
    {
        const uint8_t flags = image_.U8(data_++);
        if (!flags)
        {
            left--;
            continue;
        }

        ReadEntry(image_, info_.build, flags, data_);
    }
}

void Player::NextRow()
{
    if (info_.build < Build::kV1_2_2_15)
    {
        OldNextRow();
        return;
    }

    if (info_.build < Build::k2003_09_01)
    {
        NextRowPlayer();
        return;
    }

    // A jump goes to its order's first row, through the order's end.
    const bool byte_rows = info_.build < Build::k2004_09_17;
    if (goto_order_ >= 0)
    {
        order_ = uint8_t(goto_order_ - 1);
        row_ = byte_rows ? 0xFE : 0x2000;
        goto_order_ = -1;
    }

    row_ = byte_rows ? uint8_t(row_ + 1) : uint16_t(row_ + 1);
    if (row_ < PatternRows(image_, info_.build, pattern_) && goto_row_ < 0)
    {
        return;
    }

    // The next order, past the markers between songs (+++).
    const bool marker = NextOrder(module_, order_);

    // Past the last order, or at a marker in song mode, the module goes back to its restart or its song's start.
    if (order_ >= module_.order_count || (marker && (mode_ & kModeSong)))
    {
        order_ = uint8_t(song_start_);
        if (!(mode_ & kModeLoop))
        {
            StopModule();
            return;
        }
    }

    row_ = 0;
    FindRow();

    // A break goes to its row of the next order, or the first row if the pattern is shorter.
    if (goto_row_ >= 0)
    {
        row_ = uint32_t(goto_row_) >= PatternRows(image_, info_.build, pattern_) ? uint16_t(0) : uint16_t(goto_row_);
        FindRow();
        goto_row_ = -1;
    }
}

} // namespace ntdlib::krawall
