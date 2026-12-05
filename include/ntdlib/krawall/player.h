// SPDX-License-Identifier: MIT

// A model of Krawall playing a module: the player of its rows and effects. The player runs a tick of the module each
// time the mixer's timer runs out, and passes its notes, volumes, pans and frequencies to the mixer's channels. The
// mixer is a console's: a class that derives from Player plays the samples and runs the ticks where they fall due.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"

namespace ntdlib::krawall
{

// The most channels a module can have. The player's record contains 20 channels. The records of the channels past the
// 20th are in the copy of the record that krapPlay() makes for a jingle. A row names a channel with 5 bits.
constexpr int kPlayerChannels = 32;
static_assert(kEntryChannel < kPlayerChannels, "a row can name only the player's channels");

// Returns the quotient and remainder from the BIOS's signed Div operation. The player and the mixer call it. For a zero
// divisor, they skip the call and use `n` and 0.
inline std::pair<int32_t, int32_t> Div(int32_t n, int32_t d)
{
    if (d == 0)
    {
        return {n, 0};
    }
    if (n == INT32_MIN && d == -1)
    {
        return {n, 0};
    }

    return {n / d, n % d};
}

// The frequency that the period of an Amiga module divides: 8363 Hz times 1712, the period of C-4.
constexpr int32_t kAmigaClock = 14317456;

// Return the period of `note`, from C-0, for a sample whose fine tune is `fine_tune`. AmigaPeriod() gives the note's
// entry in the table of periods, scaled by the fine tune. LinearPeriod() gives a linear period, of 64 steps a note.
uint32_t AmigaPeriod(xsflib::MappedBytes image, const PlayerInfo& info, uint32_t note, int fine_tune);
int LinearPeriod(uint32_t note, int fine_tune);

// Returns the mode in which krapPlay() plays `song`: the mode of the game's table, or else the jingle mode for a
// jingle, loop and song mode for a song of a module, and loop mode for a whole module.
int PlayMode(const ModuleSong& song);

// A channel of the module as the player keeps it.
struct Channel
{
    // The channel's note: its mixer channel's handle, volume and pan, and its sample's rate as a note and a period.
    uint32_t handle = 0;
    int8_t volume = 0;         // 0-64
    int8_t channel_volume = 0; // the channel's volume, from the channel volume effect
    int8_t panning = 0;        // -64 to 64
    uint8_t start_point = 0;   // where the next note starts, in 256 points
    int8_t played_volume = 0;  // from 2004/09/17 on: the volume with the tremolo or the tremor
    int8_t played_panning = 0; // from 2004/09/17 on: the pan with the panbrello
    uint8_t effect = 0;        // the row's effect
    int16_t note = 0;          // the note from C-0, with the sample's relative note
    int16_t period = 0;        // the note's period, with the slides
    int16_t played_period = 0; // the period that the mixer plays, with the vibrato or the arpeggio
    uint32_t sample = 0;       // the sample's header, or 0
    uint32_t instrument = 0;
    uint8_t last_effect = 0;
    uint8_t effect_op = 0;

    // The effects' settings and their places in their waves. An effect's operand sets them, and an operand of 0 leaves
    // them as they are.
    uint16_t porta_step = 0;
    int16_t porta_goal = 0; // the period that the slide to a note slides to
    int16_t gliss_note = 0; // the note that a slide with glissando plays
    uint8_t vibrato_pos = 0;
    uint8_t vibrato_speed = 0;
    uint8_t vibrato_depth = 0;
    uint8_t vibrato_reset = 0; // a new note starts the wave again
    uint32_t vibrato_wave = 0;
    uint8_t tremolo_pos = 0;
    uint8_t tremolo_speed = 0;
    uint8_t tremolo_depth = 0;
    uint8_t tremolo_reset = 0;
    uint32_t tremolo_wave = 0;
    uint8_t panbrello_pos = 0;
    uint8_t panbrello_speed = 0;
    uint8_t panbrello_depth = 0;
    uint8_t panbrello_reset = 0;
    uint32_t panbrello_wave = 0;
    uint8_t glissando = 0;
    uint8_t tremor_count = 0; // the ticks of the tremor so far: the note is muted from `tremor_on`
    uint8_t tremor_on = 0;
    uint8_t tremor_cycle = 0;
    uint8_t volume_slide = 0;
    uint8_t fine_volume_slide = 0;
    uint8_t channel_volume_slide = 0;
    uint8_t volume_slide_once = 0; // the volume slide is fine: it slides on the row alone
    uint8_t pan_slide = 0;
    uint8_t pan_slide_once = 0;
    uint8_t arpeggio = 0;
    uint8_t arpeggio_step = 0;
    uint8_t porta = 0;
    uint8_t fine_porta = 0;
    uint8_t extra_fine_porta = 0;
    uint8_t retrig = 0;

    // The row's state: the note's pitch, volume and pan go back to the note's when the effect that changed them ends.
    uint8_t restore_note = 0;
    uint8_t play_note = 0; // the row starts a note, after its effect
    uint8_t in_row = 0;    // the row has data for the channel

    // The instrument's envelopes: each one's state (0 off, 1 stopped, 2 held at its sustain point, 3 running, 4 running
    // past the sustain point after the release), level, point, tick and the tick of the next point, the fade after the
    // release, and the place in the instrument's vibrato.
    uint8_t envelopes_on = 0;
    uint8_t volume_env_state = 0;
    int8_t envelope_volume = 0; // 0-64
    uint16_t volume_env_level = 0;
    uint8_t volume_env_point = 0;
    uint8_t volume_env_tick = 0;
    uint8_t volume_env_target = 0;
    uint8_t fading = 0;
    int16_t fade = 0;
    uint8_t pan_env_state = 0;
    int8_t envelope_pan = 0; // -64 to 64, added to the channel's pan
    uint16_t pan_env_level = 0;
    uint8_t pan_env_point = 0;
    uint8_t pan_env_tick = 0;
    uint8_t pan_env_target = 0;
    uint8_t column_effect = 0; // the volume column's effect, less 0x60
    uint8_t instrument_vibrato_pos = 0;

    // Not part of the record: the sample's number in the game's table of samples, or -1, and the address of the byte
    // of flags of the channel's last entry in a row, or 0.
    int sample_index = -1;
    uint32_t entry = 0;
};

// What the mixer channel that plays a channel's note gives after a tick.
struct MixVoice
{
    bool playing = false; // the mixer channel still plays the channel's note
    uint32_t handle = 0;
    uint32_t moves = 0; // the plays and moves of the position that the mixer channel has made
    uint32_t sample = 0;
    int sample_index = -1;
    uint32_t offset = 0; // the point it plays, from the sample's start
    double rate = 0;     // Hz
    double left = 0;     // the level of each side, where 128 is full scale
    double right = 0;
    bool interpolated = false; // the mixer channel interpolates the sample's points
};

// The bytes of the game's player record that Player::PlayerRecord() leaves at 0: the pointers to the routines that work
// out periods and frequencies.
constexpr uint32_t kPlayerRecordPeriods = 0x24;
constexpr uint32_t kPlayerRecordPeriodsEnd = 0x2C;

// A model of Krawall's player. A console's mixer derives from it: it gives the mixer's calls, and runs the ticks with
// Tick() as the game's call to the mixer's worker does.
class Player
{
public:
    virtual ~Player() = default;

    // Returns false if the module can't be played.
    bool Valid() const
    {
        return valid_;
    }

    // Runs one call of the mixer's worker: mixes a frame's samples, running the player's ticks as they fall due.
    virtual void Frame() = 0;

    // Returns false once the player has stopped.
    bool Playing() const
    {
        return status_ != 0;
    }

    // Sets a function that runs after each tick, with the time of the tick in the mixer's samples from the start.
    void OnTick(std::function<void(uint64_t)> hook)
    {
        on_tick_ = std::move(hook);
    }

    const ModuleInfo& Module() const
    {
        return module_;
    }

    const std::array<Channel, kPlayerChannels>& Channels() const
    {
        return channels_;
    }

    // Returns true if the channel's mixer channel still plays the channel's note.
    virtual bool Sounding(const Channel& c) const = 0;

    // Returns what the mixer channel that plays the channel's note gives. A channel that isn't Sounding() gives a voice
    // that isn't playing.
    virtual MixVoice VoiceOf(const Channel& c) const = 0;

    // Returns the speed, the tick within the row, and the order and row that the last row came from, with the state of
    // the pattern loop then. Together they say where the module is.
    int Speed() const
    {
        return speed_;
    }

    int TickInRow() const
    {
        return tick_;
    }

    int RowOrder() const
    {
        return row_order_;
    }

    int RowNumber() const
    {
        return row_number_;
    }

    uint32_t LoopState() const
    {
        return row_loop_state_;
    }

    // Return the address of the last row's first byte, and the address after the 0 that ends it.
    uint32_t RowData() const
    {
        return row_data_;
    }

    uint32_t RowEnd() const
    {
        return row_end_;
    }

    int Tempo() const
    {
        return tempo_;
    }

    // Returns the mixer's samples from one tick to the next, and the samples mixed so far.
    virtual uint32_t TickSamples() const = 0;
    virtual uint64_t Elapsed() const = 0;

    // The player's record and a player channel's, laid out as the game's build keeps them. The player's record leaves
    // out its pointers to the routines that work out periods and frequencies.
    std::vector<uint8_t> PlayerRecord() const;
    std::vector<uint8_t> ChannelRecord(const Channel& c) const;

    // Starts an audition in place of the module's rows: channel 0 plays `note` (from 1 for C-0) with `instrument` (from
    // 1) as a row's entry with both starts a note. The rows don't move on. The ticks run the effects of the channel's
    // instrument: its envelopes, its fade and its vibrato. ReleaseAudition() then plays a note off on the channel.
    void Audition(uint16_t instrument, uint8_t note);
    void ReleaseAudition();

    // Returns true after Audition(): the rows don't play.
    bool Auditioning() const
    {
        return audition_;
    }

    // The player's ticks so far.
    uint64_t Ticks() const
    {
        return ticks_;
    }

    // Returns the problems found while playing.
    const std::vector<std::string>& Warnings() const
    {
        return warnings_;
    }

protected:
    // Keeps `image`, the bytes that the player reads, and a reference to `info`. Both have to outlive the player. The
    // derived class sets up its mixer and then calls Start().
    Player(xsflib::MappedBytes image, const PlayerInfo& info);

    // A console's player is copied whole. The base can't be assigned: it keeps a reference.
    Player(const Player&) = default;
    Player(Player&&) = default;
    Player& operator=(const Player&) = delete;
    Player& operator=(Player&&) = delete;

    // Starts module `module` as krapPlay() does in `mode`, from song `song`.
    void Start(uint32_t module, int mode, int song);

    // Starts a piece that the conversion numbers. A whole module plays in loop mode, or in the jingle mode if the game
    // plays it once. A song of a module plays in loop and song mode.
    void Start(const ModuleSong& song);

    // Runs a tick of the player, and then the hook of OnTick(). The mixer calls it each time its timer runs out.
    void Tick();

    void Warn(const std::string& text);

    // Returns true for the builds from 2004/09/17 on.
    bool Since2004() const;

    // Sets the music's level from the module's global volume, the global volume effect and the music volume.
    void SetGlobalVolume();

    // The mixer: kramPlayExt(), kramStop(), kramSetFreq(), kramSetVol(), kramSetPan(), kramSetPos(), the music volume
    // and the timer. kramPlayExt() starts a sample on the channel that `handle` names if it's still that play's, or
    // else on the first free channel. It returns the play's handle, or 0 if every channel is busy. The others return
    // false for a handle that's no longer its channel's. NoteStarted() runs after kramPlayExt() for a channel's note.
    virtual uint32_t Play(uint32_t sample, int sample_index, int sfx, uint32_t handle, uint32_t freq, uint32_t volume,
                          int32_t pan) = 0;
    virtual bool Stop(uint32_t handle) = 0;
    virtual bool SetFreq(uint32_t handle, uint32_t freq) = 0;
    virtual bool SetVol(uint32_t handle, uint32_t volume) = 0;
    virtual bool SetPan(uint32_t handle, int32_t pan) = 0;
    virtual bool SetPos(uint32_t handle, uint32_t pos) = 0;
    virtual void SetMusicVolume(int32_t volume) = 0;
    virtual void SetTimerBpm(int bpm) = 0;
    virtual void SetTimer(bool on) = 0;
    virtual void NoteStarted(Channel& c) = 0;

    // What the mixer reads of the player: the bytes, the tables and settings, the module, the channels, the player's
    // status (0 stopped, 2 playing) and the music volume.
    xsflib::MappedBytes image_;
    const PlayerInfo& info_;
    ModuleInfo module_;
    std::array<Channel, kPlayerChannels> channels_;
    uint32_t status_ = 0;
    int32_t music_volume_ = 128;

private:
    // Returns the channel record `r` of build 1.2.2.17 laid out as the builds before it lay it out: without the channel
    // volume and its slide.
    static std::vector<uint8_t> OldChannelRecord(const std::vector<uint8_t>& r);

    // The player. Timer() runs a tick: a row or the effects between rows, and then the envelopes. FindRow() finds the
    // row's data, NextRow() moves to the next row after a row, and PlayRow() plays a row's notes and effects.
    void Timer();
    void FindRow();
    void NextRow();
    void PlayRow();

    // NextRow() in builds 1.2.2.15 to 1.4: a jump goes straight to its order. EndOfModule() works out what the
    // module does past its last order or at a marker in song mode, and returns false if it has stopped and the row
    // goes no further. BreakRow() moves to the row of a break.
    void NextRowPlayer();
    bool EndOfModule();
    void BreakRow();

    // The jump, the break and NextRow() in the builds before 1.2.2.15. A jump also breaks to row 0, and a break also
    // jumps to the next order. NextRow() moves to their order and row before the next row, past no markers.
    void OldPatternJump(uint8_t op);
    void OldPatternBreak(uint8_t op);
    void OldNextRow();

    // The end of a row's data. The channels that the row leaves out lose their effects, and a note that an effect
    // changed goes back to its pitch, volume and pan when the effect changes.
    void EndRow();

    // A row's note off. A note whose volume envelope runs fades out. Any other stops.
    void NoteOff(Channel& c);

    // Starts the envelopes of the channel's instrument again, for a new note.
    void RestartEnvelopes(Channel& c);

    void PlayTickBetweenRows();

    // Plays a channel's entry of a row: its note and instrument, its volume column and its effect.
    void PlayEntry(const RowEntry& entry);

    // The parts of PlayEntry(). EntryInstrument() sets the sample, its volume and its pan, and sets `sample_set` if it
    // took the sample from the note. EntryInstrument() and EntryVolume() return true if they set the volume.
    // EntryNote() releases the note, sets the goal of a slide or makes the note ready to start.
    bool EntryInstrument(Channel& c, const RowEntry& entry, bool& sample_set);
    bool EntryVolume(Channel& c, const RowEntry& entry);
    void EntryNote(Channel& c, const RowEntry& entry, bool sample_set);

    // The instruments' envelopes and vibratos run at the end of each tick in a module with instruments.
    // RunVolumeEnvelope() runs the volume envelope and the fade after the release. RunPanEnvelope() runs the pan
    // envelope. Each returns false if it stops the note.
    //
    // The game's routine has the same steps twice, once for each envelope. The player keeps both copies. They differ in
    // three places:
    // - The pan envelope's target is the next point's tick. The volume envelope's target is a tick later.
    // - After a loop, the pan envelope's tick is one past the loop point's tick. The volume envelope's tick is on it.
    // - Only the volume envelope stops its note at an end of level 0.
    void RunEnvelopes();
    bool RunVolumeEnvelope(Channel& c);
    bool RunPanEnvelope(Channel& c);
    void RunInstrumentVibrato(Channel& c);

    // The envelopes in the builds before 1.2.2.14. A tick compares the count of ticks with the next point's before it
    // moves the count on, and takes the level before it adds the step. The volume's level goes to the mixer on every
    // tick of a running envelope.
    bool OldRunVolumeEnvelope(Channel& c);
    bool OldRunPanEnvelope(Channel& c);

    // The note on, krapStop(), and the settings that go to the mixer. SetChannelVolume() and SetChannelPan() pass on
    // the result of SetVol() and SetPan(): false for a handle that's no longer its channel's. They set the played
    // volume and pan to the channel's. From 2004/09/17 on, the channel volume, the envelopes and the effects that
    // change the volume or pan for a while pass on the played ones with SetPlayedVolume() and SetPlayedPan(). Up to
    // 2003/09/01, those two pass on the channel's.
    void PlayNote(Channel& c);
    void StopModule();
    bool SetChannelVolume(Channel& c);
    bool SetPlayedVolume(Channel& c);
    bool SetChannelPan(Channel& c);
    bool SetPlayedPan(Channel& c);
    void SetChannelFreq(Channel& c);
    void StopChannel(Channel& c);

    // Returns a note's period for a sample, the frequency of a period, a linear period's frequency in any module, and a
    // point of a wave.
    uint16_t PeriodOf(uint32_t note, uint32_t sample) const;
    uint32_t FrequencyOf(int32_t period) const;
    uint32_t LinearFreq(uint32_t period) const;
    int16_t Wave(uint32_t table, uint32_t index) const;

    // The effects of the effect column, by number, and those of the volume column. Each runs on the row's tick and on
    // the ticks between.
    void Effect(Channel& c, int effect, bool on_row);
    void VolumeColumnEffect(Channel& c, bool on_row);
    void VolumeSlideS3m(Channel& c, bool on_row);
    void VolumeSlideXm(Channel& c, bool on_row);

    // Slides the channel's volume between rows: down by the low nibble of its slide, or else up by the high one.
    void SlideVolume(Channel& c);

    void PortaS3m(Channel& c, bool on_row, bool up);

    // RaisePeriod() and LowerPeriod() move the channel's period by `by` and set its frequency. A period that falls to 0
    // or below stops the note instead.
    void RaisePeriod(Channel& c, int by);
    void LowerPeriod(Channel& c, int by);

    void PortaNote(Channel& c, bool on_row);
    void Vibrato(Channel& c, bool on_row);
    void VibratoTick(Channel& c);
    void Tremor(Channel& c, bool on_row);
    void Tremolo(Channel& c, bool on_row);
    void Panbrello(Channel& c, bool on_row);
    void PanSlide(Channel& c, bool on_row);
    void Retrig(Channel& c, bool on_row);
    void Arpeggio(Channel& c, bool on_row);
    void PatternLoop(Channel& c);
    void VolumeDown(Channel& c, int by);
    void VolumeUp(Channel& c, int by);
    void PanLeft(Channel& c, int by);
    void PanRight(Channel& c, int by);

    bool valid_ = false;
    std::function<void(uint64_t)> on_tick_;
    std::vector<std::string> warnings_;

    // The player's record.
    uint32_t mode_ = 0;
    uint16_t tempo_ = 0;
    uint8_t speed_ = 0;
    uint8_t tick_ = 0;
    uint16_t row_ = 0; // a byte up to 2003/09/01
    uint8_t order_ = 0;
    uint32_t data_ = 0;     // the next byte of the pattern's data
    int8_t goto_order_ = 0; // the order that a jump goes to after the row, or -1
    int16_t goto_row_ = 0;  // the row of the next order that a break goes to, or -1; a signed byte up to 2003/09/01
    int8_t loop_row_ = 0;   // the pattern loop's row, the times it has left to go back there, and whether it runs
    int8_t loop_count_ = 0;
    int8_t loop_active_ = 0;
    int8_t volume_ = 0; // the module's global volume, from the global volume effect
    uint8_t volume_slide_ = 0;
    uint8_t vibrato_offset_ = 0; // where a vibrato starts in its wave: 32 for modules with instruments
    uint8_t instrument_based_ = 0;
    uint8_t fast_slides_ = 0;
    uint32_t song_start_ = 0;
    uint32_t pattern_ = 0;

    // The order and row that the last row came from, the pattern loop's state then, the row's first byte, and the
    // address after the 0 that ends it.
    int row_order_ = 0;
    int row_number_ = 0;
    uint32_t row_loop_state_ = 0;
    uint32_t row_data_ = 0;
    uint32_t row_end_ = 0;

    // The audition, and the ticks so far.
    bool audition_ = false;
    uint64_t ticks_ = 0;
};

} // namespace ntdlib::krawall
