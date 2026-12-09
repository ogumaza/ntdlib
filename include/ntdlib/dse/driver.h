// SPDX-License-Identifier: MIT

// A model of the ARM9's part of Procyon Studio's sound driver for the DS (DSE). The driver's thread runs a tick every
// 10 ms, or every 16.715 ms where a game's settings ask for it. A tick runs the song's sequence and those of the sound
// effects, then each voice's envelope and LFOs, and sends the ARM7's SND driver a list of commands for the hardware
// channels. The model keeps the driver's state as the driver keeps it, and follows the driver's arithmetic, the widths
// of its fields included. The addresses in the comments are those in Pokémon Mystery Dungeon: Explorers of Sky's ARM9
// binary (North America).
//
// A song and each sound effect play as a sequence. Each track of a sequence plays on a channel of the sequence's
// synth. A channel holds the bank, the program, the volume, the pan and the LFO settings that its tracks' events set.
// A note takes a voice for each split of the channel's program that holds the note's key and velocity. Voice n plays
// on hardware channel n, with its envelope and up to 4 LFOs. The sound effects play on a pool of sequences that the
// driver sets up at its start: kEffectSequences of them, each with kEffectTracks tracks and as many channels.
//
// The model plays songs and sound effects. It doesn't play streams or the driver's capture of its output.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/dse/formats.h"
#include "ntdlib/ntr/snd/driver.h"

namespace ntdlib::dse
{

// The most commands that a track runs in one tick. The driver has no such limit. A track that loops without waiting
// runs for ever there, and the console hangs. The model's tick stops and throws a Hang instead. A sequence that doesn't
// hang runs far fewer commands in a tick.
constexpr int kCommandBudget = 100000;

// What a tick throws when a track runs kCommandBudget commands in it: the sequence would hang the console. The driver's
// state is then that of the commands run so far. Restore a snapshot of it, or start again.
class Hang : public std::runtime_error
{
public:
    Hang(int track, uint32_t offset);

    // The track's number in its sequence.
    int TrackIndex() const;

    // The offset in the sequence's file of the command that the track would run next.
    uint32_t Offset() const;

private:
    int track_;
    uint32_t offset_;
};

// How a song or a sound effect starts (0x0206DB7C and 0x0206DD70). `flags` selects the values that the start sets:
// 1 the tempo, 2 the bend, 4 the volume and 8 the pan. Each value fades to its target over its time, in milliseconds.
// A time of 0 sets it at once. The sequence's synth keeps a value that isn't selected: a volume of 127 and a pan of
// 0x40 after the sequence's reset. The tempo scales the tempo of the sequence's events by 1/256. 0 counts as 0x100.
struct StartParameters
{
    uint8_t flags = 4;
    int16_t delay_ms = 0; // the time before the sequence's first tick. A negative time counts as 0.
    int16_t tempo = 0x100;
    uint16_t tempo_ms = 0;
    int16_t bend = 0;
    uint16_t bend_ms = 0;
    int16_t volume = 127;
    uint16_t volume_ms = 0;
    uint16_t pan = 0x40; // the low byte
    uint16_t pan_ms = 0;
};

// A note that a track of the followed sequence plays, for a performer (SequenceHooks). The driver has no such event.
struct NoteEvent
{
    uint32_t number = 0; // the driver's notes count from 1
    int track = 0;       // the track's slot in the sequence
    int channel = 0;     // the channel of the sequence's synth
    uint8_t key = 0;
    uint8_t velocity = 0;
    uint64_t voices = 0; // the voices that the note started, a bit for each
    bool legato = false; // the note went on in the voices of the track's previous key (0x02073E10), and started none
    uint32_t offset = 0; // the note's code, in the file of the song or of the bank of sound effects
    uint32_t length = 0; // the note's length in ticks, after the track's multiplier
    // The note's splits that found no voice to take: every voice of the key group's range is taken, where the range
    // leaves out some of the driver's voices, or every one of the driver's voices is taken.
    int refused_in_group = 0;
    int refused_by_all = 0;
};

// An event that a track of the followed sequence runs, for a performer (SequenceHooks). The driver has no such event.
struct EventStart
{
    int track = 0;       // the track's slot in the sequence
    uint32_t offset = 0; // the event's code, in the file of the song or of the bank of sound effects
    uint32_t next = 0;   // the offset after the event's arguments, or after its code for a code that stops the track
    uint8_t code = 0;
    uint8_t repeats = 0; // the repeats (0x9C) that the track runs inside
};

// An LFO's settings: a program gives them to its channel, and a channel's events change them. `type` 0 is off. Its
// output is 1 the pitch, 2 the volume and 3 the pan. A cycle takes `phase_ms`.
struct LfoValues
{
    friend bool operator==(const LfoValues&, const LfoValues&) = default;

    uint8_t type = 0;
    uint8_t output = 0;
    uint8_t waveform = 0;
    int32_t amplitude = 0;
    uint16_t phase_ms = 0;
    uint16_t delay_ms = 0;
    uint16_t envelope_ms = 0;
};

// An envelope's values: a split's, or those that a channel's events set over them. The values above 0x7F of an
// override leave the split's.
struct EnvelopeValues
{
    friend bool operator==(const EnvelopeValues&, const EnvelopeValues&) = default;

    uint8_t multiplier = 0xFF;
    uint8_t attack_begin = 0xFF;
    uint8_t attack_time = 0xFF;
    uint8_t decay_time = 0xFF;
    uint8_t sustain_level = 0xFF;
    uint8_t hold_time = 0xFF;
    uint8_t sustain_time = 0xFF;
    uint8_t release_time = 0xFF;
};

// What a performer reads of a channel of the followed sequence's synth.
struct ChannelView
{
    friend bool operator==(const ChannelView&, const ChannelView&) = default;

    uint16_t bank = 0;
    uint16_t program = 0;     // the program's slot in the bank
    bool has_program = false; // the channel's bank holds its program
    uint8_t volume = 0;       // the value of the channel's volume fade (0xE0 and 0xE1)
    uint8_t expression = 0;   // 0xE3
    int8_t synth_volume = 0;  // the synth's volume with the global volume's
    // The volume that the updates of the channel's voices take: the synth's volume times the fade's and the expression,
    // over 127 × 127.
    uint16_t voices_volume = 0;
    int16_t pan = 0x40;       // the channel's pan with the synth's: a voice adds its split's pan, less 0x40
    uint16_t bend = 0;        // the tuning, the bend and the synth's bend, in 256ths of a semitone
    int16_t key_bend = 0;     // the bend of the key bend (0xD7), over its range
    uint8_t bend_range = 0;   // in semitones, or 0 for the split's
    bool damper = false;      // the channel holds its voices past their keys' release
    int16_t jitter = 0;       // the range of the notes' random changes of pitch (0xD6)
    bool random_keys = false; // the notes take random keys (0xD5)
    int8_t lfo_level = 0;
    std::array<LfoValues, 4> lfos = {};
    EnvelopeValues envelope = {}; // the channel's override
    // The revolution build's three send levels of the channel, for the effects (0xCB). 0 in the other builds.
    std::array<uint8_t, 3> sends = {};
};

// What a performer reads of a voice.
struct VoiceView
{
    friend bool operator==(const VoiceView&, const VoiceView&) = default;

    bool allocated = false; // the voice plays for a channel
    bool followed = false;  // for a channel of the followed sequence's synth
    int channel = -1;       // that channel
    int track = -1;         // the track whose note started it, of the sequence that played the note
    uint32_t note = 0;      // the number of the note that started it (NoteEvent)
    uint8_t key = 0;
    bool started = false;   // the voice's envelope runs: the voice sounds or releases
    bool releasing = false; // the envelope releases
    uint8_t level = 0;      // the envelope's level, from 0 to 127
    // The note's volume, from its velocity and the volumes of the program and the split. The volume LFO's output over
    // 64 moves it in the update of a voice.
    uint8_t note_volume = 0;
    int16_t key_bend = 0; // the key bend (0xD7) over the voice's range, in 256ths of a semitone
    int16_t jitter = 0;   // the note's random change of pitch (0xD6), in 256ths of a semitone
    int16_t tuning = 0;   // the split's change of the key's pitch, in 256ths of a semitone
    int8_t wave = 0;      // the wave's index in the bank
    uint8_t format = 0;   // the wave's byte 0x13 (VoiceTimer)
    uint32_t rate = 0;    // the wave's sample rate, at byte 0x20
    // The volume that the voice's last update gave its hardware channel, from 0 to 127 (0x02074194). The update divides
    // the product of the channel's volume, the note's volume and the level by 8032, squares the quotient and divides
    // the square by 512. A quotient under 23 gives 0, and the voice is silent. A voice that the driver hasn't updated
    // since its note took it gives the volume of its envelope's starting level. In the revolution build, the volume is
    // the voice's level on AX (mix_level) times 127 over 32,768, rounded up: a voice is silent only at a level of 0.
    // The one exception is a hook in the tick that starts the voice, such as SequenceHooks::on_note. The driver then
    // hasn't stepped the voice's envelope or updated the voice. The volume then comes from the level that the
    // envelope's first step gives, at the channel's volume and the note's volume of the hook. The fields of the voice's
    // side on AX below (frequency, ratio, mix_level, pan, mix and sends) still contain what the voice's last update
    // gave them: the values of the voice's previous note, or their defaults for a voice that hasn't played.
    uint8_t volume = 0;
    // The ticks in which the envelope releases to 0: the rest of its release, or a whole release from `level`. The
    // level falls in a straight line. Empty for a release that never ends, and for a voice without an envelope.
    std::optional<int32_t> release_ticks;
    // The split's key group, and the voices of the channel that the group allows, or 0 for any number. A note of a
    // group that allows one voice takes the voice of the group's last note on the channel.
    uint8_t key_group = 0;
    uint8_t key_group_voices = 0;
    // The outputs of the voice's LFOs in the last tick, by output: 1 the pitch, 2 the volume and 3 the pan (LfoValues).
    std::array<int16_t, 4> lfo_outputs = {};
    // The marks of what the voice's next update writes: 1 its start, 2 its stop, 0x10 its pitch, 0x20 its volume, 0x40
    // its pan, and 0x80 its send levels in the revolution build (0xCB). The driver clears the marks when it writes the
    // voice's commands at the end of each tick: a view in a hook during a tick (SequenceHooks) shows the marks that the
    // tick has made so far.
    uint16_t marks = 0;
    // The revolution build's side of the voice on AX, 0 in the other builds (0x80150B00 and 0x801515DC): the voice's
    // frequency in Hz, the ratio of AX's 32,000 Hz that its last update gave it (16.16), its level, the mix levels of
    // its level by its pan (left, right), and the levels of its sends to buses A and B, all out of 32,768. `playing`:
    // AX plays the voice's wave. A one-shot wave stops once AX passes its last sample.
    int32_t frequency = 0;
    uint32_t ratio = 0;
    uint16_t mix_level = 0;
    uint8_t pan = 0x40; // the voice's pan from 0 to 127: the split's, the channel's and the LFO's
    std::array<uint16_t, 2> mix = {};
    std::array<uint16_t, 2> sends = {};
    bool playing = false;
};

// Hooks for a performer, of the sequence that it follows (Driver::Follow): each runs inside Driver::Tick.
struct SequenceHooks
{
    std::function<void()> on_tick;                   // the start of each of the sequence's ticks, before its notes end
    std::function<void(const EventStart&)> on_event; // a track of the sequence runs an event, before the event
    std::function<void(const NoteEvent&)> on_note;   // a note of the sequence
    std::function<void(int voice)> on_release;       // a voice of the sequence releases
    std::function<void(int track)> on_loop_start;    // a track of the sequence passes its loop's start (0x99)
    std::function<void(int track)> on_loop;          // a track of the sequence goes back to its loop's start (0x98)
};

// The builds of the driver. The earlier build keeps no list of the notes that its channels hold. Each voice counts the
// ticks of its note and releases itself. A new note releases no voice of its key, and a legato moves the key of one
// voice. The earlier build stops the voices of a channel as it frees them. Each freed voice stays in the stops of the
// lists that follow until the voice starts again. Each list ends with a start and a stop of channels, empty or not. Its
// sequences have no delay, and step their fades on every tick. A sequence that has faded out stops before its fades
// step. A change of a synth's volume, pan or bend only marks the synth. Its channels take the change when the voices
// update. The later build stops a freed voice once, with the list's stop. It sends the start and the stop only when
// they name a channel.
//
// The middle build keeps no list of notes. A change of a synth only marks the synth. Both follow the earlier build, and
// so do the handlers, apart from the octave at the end of a repeat. The lists, the stops and the delay of a sequence
// follow the later build. A sequence steps its fades only while a fade runs. Channels and synths keep their marks from
// tick to tick. Each voice of a marked channel therefore updates on every tick. A key bend marks the pitch of the
// channel too. The late middle build is the middle build with the list of notes and the program changes of the later
// build: a program change clears the bend range. A sequence ends a fade-out as in the later build, but never silences
// its voices.
//
// The oldest build is the earlier build with other rules in its start, its LFOs, its envelopes and its writer. Luminous
// Arc's driver is of that build, and reads files of version 0x402. A song's start keeps the global volume of the
// synth's reset and makes no second reset of the channels. A freed voice gets no stop. A program takes only LFOs of
// type 1 or 3 whose output is the pitch, the volume or the pan. An LFO waits a whole phase before its first, and its
// output replaces the last LFO's in place of adding to it. Waveforms 2 and 3 turn at every phase, and waveform 3 makes
// each phase after the first twice as long. Waveform 5 is waveform 4, and waveform 7 subtracts the whole amplitude. A
// split's envelope multiplier of 16 or more plays as 1. The writer sends no pan: a voice's pan changes only when the
// voice starts.
//
// The revolution build is the driver's form on the Wii, which calls itself SSD and reads big-endian files (formats.h).
// Its sequencer, its channels and its lists of notes follow the later build. Of its 112 handlers, only the one of code
// 0xCB differs from the later build's: it sets one of the channel's three send levels and marks the channel's voices,
// where the later build skips the two bytes. The addresses of SSD's code below are those in Line Attack Heroes' main
// program (WiiWare, Japan, title 00010001-5743384A): the table of handlers at 0x802F7AF8, 0xCB's handler at
// 0x8014DDA0. The Pokémon Fushigi no Dungeon games on WiiWare contain the same handlers, apart from the order of their
// instructions and two notices to the game in 0x98 and 0x99 that change no track or channel. The model plays the
// sequencer of SSD. SSD's envelopes, LFOs, key groups and choice of a voice follow the later build too, with the same
// tables of times and keys and kRevolutionVoices voices. Their hardware side is the Wii's AX: a frequency from SSD's
// table and a ratio of AX's rate in place of a timer, a level and the mix levels of a pan table in place of the DS's
// volume and pan, and the sends to buses A and B (VoiceView, RevolutionFrequency and the functions after it). The
// driver sends no commands. It plays each AX voice's position in its wave instead, and a voice of a one-shot wave ends
// once AX passes the wave's last sample. AX takes a tick's settings in the frame after the tick. SSD's check of its
// voices (0x8015104C) reads the state of each voice's AXVPB, and AX copies the DSP's end of a wave there one frame
// later: SSD frees the voice in the tick after the frame in which the wave ends. The driver frees it in the same tick
// (Tick).
//
// BuildOf (ntdlib/dse/build.h) finds a game's build.
enum class Build
{
    kLater,
    kEarlier,
    kMiddle,
    kLateMiddle,
    kOldest,
    kRevolution,
};

// The build whose rules `build` follows in its sequencer, channels, envelopes and LFOs: the later build for the
// revolution build, and `build` itself for the others. A converter takes the rules of the DS's builds from it.
constexpr Build RulesOf(Build build)
{
    return build == Build::kRevolution ? Build::kLater : build;
}

class Driver
{
public:
    // The voices and the length of a tick, in microseconds, that the driver starts with. A game's settings give the
    // tick (ntdlib/dse/ticks.h). In the later build, byte 0x11 of 0 gives kTickMicroseconds and any other value
    // kSlowTickMicroseconds (0x0206C3E0).
    static constexpr int kVoices = 16;
    static constexpr int kTickMicroseconds = 10'000;
    static constexpr int kSlowTickMicroseconds = 16'715;

    // The tick of the revolution build. SSD's start-up (0x80145638) takes 3,003 us where byte 0x11 of the game's
    // settings is 0, and kSlowTickMicroseconds otherwise. The callback that SSD gives AX (0x8014CAFC) wakes SSD's
    // thread once an AX frame of 3 ms, and each wake runs one tick.
    static constexpr int kRevolutionTickMicroseconds = 3'003;

    // The voices of the revolution build: SSD's settings give it voices 0 to 63 by default (0x8014516C). A title may
    // give it fewer (SetVoiceCount). VoiceCount gives a driver's voices.
    static constexpr int kRevolutionVoices = 64;

    // The pool of sequences of the sound effects, as the driver's default settings give it (0x0206C1C0).
    static constexpr int kEffectSequences = 4;
    static constexpr int kEffectTracks = 4;

    // The driver of `build` after its start-up (0x0206C3E0), with a tick of `tick_microseconds`. `bugs` says whether
    // the driver plays its known bugs (dse/known_bugs.h) or their fixes. A copy goes on from the same state, with the
    // same hooks and the same banks' files.
    explicit Driver(Build build = Build::kLater, int tick_microseconds = kTickMicroseconds,
                    xsflib::KnownBugs bugs = {});
    ~Driver();
    Driver(const Driver& other);
    Driver& operator=(const Driver& other);

    // Adds `bank` to the driver's banks, as the driver loads a bank (0x0206D108), and returns the bank's id. The
    // driver refuses a bank whose id it holds already, and the function then returns nothing. `samples` gives the
    // address of the bank's samples in main memory, for a bank that holds them. The driver keeps a reference to `bank`.
    std::optional<uint16_t> AddBank(const WaveBank& bank, uint32_t samples);

    // Places the waves of bank `id` that its main bank holds, from `address` on, as the driver loads them (0x0206D3D8),
    // and returns their size in bytes. Each wave takes (its loop's start + its loop's length) * 4 bytes, in the order
    // of the bank's slots. `main_bank` is the bank that holds the waves.
    uint32_t PlaceWaves(uint16_t id, const WaveBank& main_bank, uint32_t address);

    // Holds the voices of `voices`, a bit for each, for another part of the game, as Ni no Kuni's stream player holds
    // voices 10 to 15 from its start-up on (ticks.h, HeldVoicesOf). The game's player writes DSE's records of those
    // voices with a priority that no note reaches, and their channels play for as long as the game runs. The pick of
    // a voice therefore skips them, and the check of ended channels leaves them alone: the driver sends them nothing.
    // The model doesn't follow one case. A key group at its limit, with no voice of the group below the note's
    // priority, frees the voice at the top of its range (kKeyGroupOverflow). That may be a held voice, and the game's
    // code then takes it for the note. The model takes it too, but keeps it held from then on. The fix of
    // kKeyGroupOverflow takes no held voice.
    void HoldVoices(uint16_t voices);

    // The revolution build: the level of bus A (0) or B (1), from 0 to 127, that a title's start of an aux effect on
    // the bus gives SSD (0x8014C528). It scales the sends of the voices (0x80150B00). A bus without an effect has level
    // 0.
    void SetBusLevel(int bus, uint8_t level);

    // The driver takes voices 0 to `count` - 1, as the game's settings give them. The revolution build takes from 1 to
    // kRevolutionVoices (rvl::snd::SsdVoiceCount): the Pokémon Fushigi no Dungeon titles give SSD 61. The DS's builds
    // take from 1 to kVoices (VoiceCountOf in ticks.h): the later build's start-up takes the last voice from byte 0x16
    // of the settings (0x0206C574), and Nine Hours, Nine Persons, Nine Doors gives 13. The pick of a voice and the
    // driver's loops over the voices stop below `count`, and the driver sends the other voices nothing. GetVoice still
    // gives each of the kVoices voices. Call it before any sequence plays.
    void SetVoiceCount(int count);

    // Starts `song` as a song: the driver loads it (0x0206D808), and resumes it from its start (0x0206D9BC). The driver
    // keeps a copy of the song's bytes. A song that plays already stops first.
    void PlaySong(const Song& song, const StartParameters& parameters = {});

    // Adds `effects` to the driver's banks of sound effects, as the driver loads such a bank (0x0206EA18), and returns
    // the bank's id. The driver refuses a bank whose id it holds already, and the function then returns nothing. The
    // driver keeps a copy of the bank's bytes.
    std::optional<uint16_t> AddEffects(const SoundEffects& effects);

    // Starts sound effect `index` of the bank of sound effects `bank` on a sequence of the pool (0x0206EDFC), and
    // returns whether it starts. The driver refuses an effect missing from the bank, and one with more tracks than a
    // sequence of the pool. Byte 0x1C of an effect's settings gives the most instances of the effect that may play at
    // once, or of the effects of its group where byte 0x1A gives one. 0 allows any number. When that many play, the
    // start stops the oldest of them, or refuses the effect where byte 0x18 has bit 0 set. With flag 0x40 of
    // `parameters`, the start stops the effects of `handle` in place of that check, or refuses the effect while one
    // plays where bit 0 is set. The effect then takes a sequence that doesn't play, else the oldest of those whose byte
    // 0x1B of the settings is at least the effect's, and stops it. The driver refuses the effect when none is.
    bool PlayEffect(uint16_t bank, uint16_t index, const StartParameters& parameters = {}, uint16_t handle = 0);

    // Stops the song (0x0206DA9C). A stop of `ms` milliseconds other than 0 fades the song out over that time while its
    // volume isn't 0, and the song stops once the fade ends. The song's channels keep the notes that they hold.
    void StopSong(uint32_t ms = 0);

    // Stops each sound effect that plays effect `index` of the bank of sound effects `bank`, or only those of `handle`
    // where `handle` isn't 0 (0x0206F38C). The stops take `ms` as StopSong does, and a stop at once frees the notes
    // that the effects' channels hold.
    void StopEffect(uint16_t bank, uint16_t index, uint16_t handle = 0, uint32_t ms = 0);

    // Stops each sound effect of `handle`, as StopEffect does (0x0206F38C).
    void StopHandle(uint16_t handle, uint32_t ms = 0);

    // Stops each sound effect, as StopEffect does (0x0206F4E0).
    void StopEffects(uint32_t ms = 0);

    // Runs a tick of the driver's thread (0x02071014) and returns the commands that it sends. `channel_status` holds a
    // bit for each hardware channel that plays, as the ARM7's driver gives them in the shared work. Throws
    // std::runtime_error where the driver's code breaks its lists of notes: when a song releases the damper while it
    // holds a note that has ended. Throws a Hang when a track runs kCommandBudget commands in a tick.
    // The revolution build sends no commands and ignores `channel_status`: AX first plays a frame of 3 ms with the
    // voices' last settings, and a voice whose one-shot wave ended in the frame before ends (0x8015104C).
    ntr::snd::CommandList Tick(uint16_t channel_status);

    // Whether the song's sequence still plays.
    bool Playing() const;

    // The number of the pool's sequences that play.
    int EffectsPlaying() const;

    // A host's release of the followed sequence's notes. Each note's length runs out in the sequence's next tick, and
    // the note then ends as any note does: a channel's damper keeps it. The driver has no such call. A host that plays
    // a note for as long as a key is down has no other way to let it go.
    void ReleaseFollowedNotes();

    // For a performer, of the sequence that it follows: the song (kSong), or sequence n of the pool of sound
    // effects, from 0. The driver has none of these. The performer follows the song until it chooses another. The
    // views of a sequence without a song or an effect are empty.
    static constexpr int kSong = -1;
    void Follow(int sequence);
    void SetHooks(SequenceHooks hooks);
    const SequenceHooks& GetHooks() const;
    bool SequencePlays() const;
    uint32_t SequenceTick() const;     // the sequence's ticks so far
    uint16_t SequenceTimebase() const; // its ticks in a quarter note: its settings' value, a multiple of 8
    int32_t SequenceTempo() const;     // the length of a quarter note, in microseconds
    int ChannelCount() const;
    ChannelView GetChannel(int channel) const;
    int TrackCount() const;
    bool TrackPlays(int track) const;
    int VoiceCount() const; // the voices that the driver takes: kVoices or kRevolutionVoices, or SetVoiceCount's count
    VoiceView GetVoice(int voice) const;

    // Whether the fix of kKeyGroupOverflow (dse/known_bugs.h) has acted: a note found its key group full, with no voice
    // of the group below its priority, where the game's code frees the last voice of the group's range. A conversion
    // then lists the fix (sequence_export::PerformanceBase::AddFixedBug). A copy of the driver keeps the answer.
    bool FixedKeyGroupOverflow() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

// The driver's arithmetic, for a converter. EnvelopeTicks gives the ticks of `tick_microseconds` that a stage of an
// envelope takes: entry `index` of the table of times, `multiplier` times over, or of the table without a multiplier
// where `multiplier` is 0. An index of 0x7F takes for ever, and gives nothing (0x02074D58). VoiceTimer gives a voice's
// timer at `pitch`, in 256ths of a semitone, for a wave whose byte 0x13 is `format`: 3 and up for the PSG and the noise
// (0x02074194). The voice plays 0xFFB0FF / timer samples a second, or steps of the PSG and the noise.
std::optional<int32_t> EnvelopeTicks(uint8_t multiplier, uint8_t index, int tick_microseconds);
int32_t VoiceTimer(uint16_t pitch, uint8_t format);

// The pan, from 0 for the left to 127 for the right with 64 at the centre, that a voice's update gives the voice
// (0x02074194 and 0x80150B00): the split's pan `wave_pan` and the channel's pan `channel_pan` (ChannelView::pan), less
// 0x40, plus the output of the pan LFO `lfo_output` over 64, held from 0 to 127. The DS's builds look the pan up in
// tables::kPanCurve. That table maps each pan to itself. The revolution build's output mode of stereo maps each pan to
// itself too (0x801461B4).
int VoicePan(int wave_pan, int channel_pan, int lfo_output);

// The revolution build's arithmetic of a voice on AX, for a converter (0x80150B00, 0x80151828 and 0x801515DC):
// - RevolutionFrequency: the frequency in Hz at `pitch`, in 256ths of a semitone (tables::kRevolutionFrequencies).
// - RevolutionRatio: AX's ratio (16.16) of its 32,000 Hz for `frequency`, in single precision and truncated.
// - RevolutionLevel: a voice's level out of 32,768, from the channel's volume, the note's volume with the volume LFO's,
//   and the envelope's level. The product of the volumes over 127 × 127, out of 32,768, stops at 32,768. The level
//   scales it by `level` / 127 and squares it.
// - RevolutionSendLevel: the level of a send out of 32,768, from the channel's send level (0xCB) and the bus's level:
//   their product over 127, squared, over 127 × 127.
// - RevolutionMix: a level's mix levels by pan (tables::kRevolutionPanLevels), left and right.
int32_t RevolutionFrequency(uint16_t pitch);
uint32_t RevolutionRatio(int32_t frequency);
uint16_t RevolutionLevel(uint16_t channel_volume, int32_t note_volume, uint8_t level);
uint16_t RevolutionSendLevel(uint8_t send, uint16_t bus_level);
std::array<uint16_t, 2> RevolutionMix(uint16_t level, uint8_t pan);

// The levels, from 0 to 127, that an envelope of `values` gives a voice in each of its first `ticks` ticks, as the
// driver steps it with a tick of `tick_microseconds` (0x02074E0C and 0x02074F54), for a converter. Every value applies,
// a value above 0x7F included. The envelope releases before the tick `release` where that is given.
std::vector<uint8_t> EnvelopeLevels(const EnvelopeValues& values, int tick_microseconds, int ticks,
                                    std::optional<int> release = {});

// The LFOs that program `program` of `bank` gives a channel that selects it in `build` (0x02073BC8), for a converter.
// Each is off for a program missing from the bank.
std::array<LfoValues, 4> ProgramLfos(const WaveBank& bank, uint16_t program, Build build = Build::kLater);

} // namespace ntdlib::dse
