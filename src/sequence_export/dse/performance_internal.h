// SPDX-License-Identifier: MIT

// Definitions that the parts of DSE's performer share (performance.cpp, performance_recording.cpp and
// performance_loop.cpp): the performer, its state and the helpers that read the driver. The three files build as one
// translation unit. The definitions therefore keep internal linkage. Only those files include this header.

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "seqlib/midi/performance.h"
#include "seqlib/midi/recorder.h"
#include "xsflib/bytes.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/dse/tables.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sequence_export/dse/instruments.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/passes.h"
#include "ntdlib/sequence_export/performance_base.h"
#include "sequence_export/bend_changes.h"
#include "sequence_export/lengths.h"
#include "sequence_export/ntr/frame_performer.h"

namespace ntdlib::sequence_export::dse
{

namespace
{

using ntdlib::dse::ChannelView;
using ntdlib::dse::EventStart;
using ntdlib::dse::NoteEvent;
using ntdlib::dse::Player;
using ntdlib::dse::VoiceView;
using ntdlib::sequence_export::BendChanges;
using ntdlib::sequence_export::LoopChoice;
using ntdlib::sequence_export::LoopReplay;
using ntdlib::sequence_export::MainLoopPasses;
using ntdlib::sequence_export::PassStart;
using ntdlib::sequence_export::detail::FrameProbe;
using ntdlib::sequence_export::detail::FrameState;
using ntdlib::sequence_export::detail::kFrameLoopRules;
using ntdlib::sequence_export::detail::PendingLoop;
using seqlib::midi::TrackOutput;

// Leaves out what a performance that ends at tick `end` doesn't reach: the notes that never start, and the cuts.
void DropEventsFrom(Performance& out, uint32_t end)
{
    std::erase_if(out.unstarted, [end](const UnstartedNote& note) { return note.tick >= end; });

    for (NoteVoices& note : out.note_channels)
    {
        if (note.cut_tick >= end)
        {
            note.cut_tick.reset();
        }
    }
}

// How much longer or shorter a note of a settled pass may last than its twin in the next pass
// (ntdlib::sequence_export::PassTest::kSettled): an eighth of the sequence's timebase. That is 6 ticks at 48 a quarter
// note. The driver's ticks place the ends of repeating notes up to a tick apart.
constexpr double kSettledLengthShare = 1.0 / 8.0;

// The most voices of a build: the arrays of the voices have this size, and the driver has VoiceCount of them.
constexpr int kVoices = ntdlib::dse::Driver::kRevolutionVoices;
constexpr int kMidiTracks = 16;

// The event that ends a pass of a repeat.
constexpr uint8_t kRepeatEnd = 0x9D;

// The volume and the pan from which the editor's changes count (Performance::mix).
constexpr std::array<int16_t, 2> kStartMix = {127, 0};

// The envelope's full level. A release falls silent at InaudibleLevel at the latest.
constexpr uint8_t kFullLevel = 127;

// The highest hardware volume of a voice.
constexpr uint8_t kFullVolume = 127;

// The full level of a voice and of a send on AX, for the revolution build.
constexpr double kAxFullLevel = 32768.0;

// The CC11 that a part would take without its mutes (PartMuted): an event of the performer alone. The pass test
// compares the passes by these values. A mute starts where a voice's hardware volume falls to 0, and in each pass that
// can fall in another driver's tick of the sequence's tick. The values of a fade during a mute would then differ from
// pass to pass, and so would the value at a note that a mute covers in one pass only. The performance leaves the
// events out (Performer::Run).
constexpr seqlib::midi::EventKind kUnmutedExpression = seqlib::midi::ControlKind(3);

// The largest difference in semitones between the timer's pitches of a note's voices that counts as one pitch, and the
// pass test's margin on the timer's departure from a bend: half a cent, for the zones' whole cents.
constexpr double kHalfCent = 0.005;

// The departure of a note's timer from its bend at its start, in semitones, above which the note takes a part to
// itself.
constexpr double kOwnPartDeparture = 0.05;

// The approximations that several places of the performer list.
constexpr char kCutLine[] = "note cut short by another note's voice (rings on in its release)";
constexpr char kTailLine[] =
    "note silent at the end of its envelope on a part that sounds (rings on in SoundFont and SFZ)";
constexpr char kPhaseLine[] = "note over a sounding note of its key and wave (their sum depends on their phase)";
constexpr char kMovedPanLine[] =
    "channel pan changed during a note of a split off the centre (its zones keep the note-on pan)";

// The most by which two sounds may differ for the quieter to count: 20 dB, a factor of 10 in the hardware's volumes. A
// sound 20 dB under another moves their sum by under 1 dB. The phase of two voices of one wave at one pitch counts
// within it (Performer::KeepStarts).
constexpr int kMaskingRatio = 10;

// The most by which a fitted envelope that rings on may lie under the loudest other note of its part for the tail line
// to count: 6 dB, a factor of 2 in the hardware's volumes (Performer::ListSilentNotes).
constexpr int kTailRatio = 2;

// The approximations of the stages of a volume envelope, by the stage (Performer::CompareEnvelope).
enum class Stage
{
    kAttack,
    kDecay,
    kRelease,
};
constexpr std::array<const char*, 3> kStageLines = {
    "volume envelope's attack (a rise linear in amplitude in SoundFont and SFZ)",
    "volume envelope's decay (a fall linear in dB in SoundFont and SFZ)",
    "volume envelope's release (a fall linear in dB in SoundFont and SFZ)",
};

// A zone that plays a note: its wave's slot in the bank, the fit of its envelope (EnvelopeFitOf) and its split's pan.
struct ZoneFit
{
    uint16_t wave = 0;
    EnvelopeFit fit;
    uint8_t pan = 0x40;
};

// The comparison of a voice's envelope with the fit of its zone, in each of the driver's ticks
// (Performer::CompareEnvelope).
struct VoiceFit
{
    uint32_t note = 0;              // the note that the comparison follows, or 0
    std::optional<EnvelopeFit> fit; // the fit of the zone that plays the voice's wave
    uint8_t peak = 0;               // the highest level of the envelope so far
    bool fell = false;              // the level has fallen from its peak
    uint32_t run = 0;               // the driver's ticks in a row in which the fit departs
    Stage stage = Stage::kAttack;   // the stage of the run's first tick, or the release where the run starts again
};

// A note that a new note's exclusive class cuts in the MIDI file (PresetZone::exclusive_class): the voice that the new
// note took from it, and its MIDI track, part and preset.
struct ExclusiveCut
{
    int voice = 0;
    int track = 0;
    uint8_t part = 0;
    uint32_t preset = 0;
};

// Where CC120 stopped a part whose notes are all released and silent: the tick and the place after it
// (StopSilentParts). A stop that a cut makes (Performer::LeaveVoice) also counts the cut notes whose releases would
// ring on in the MIDI file. CC120 ends those releases, as the console does. A lift of the stop lets them ring on.
struct PartStop
{
    uint32_t tick = 0;
    double after = 0.0;
    uint32_t cuts = 0;
};

// A note of the sequence, while a voice plays it: its MIDI note and its voices.
struct MidiNote
{
    bool held = false; // the MIDI note is on
    int track = 0;     // the MIDI track: the sequence's channel
    uint8_t part = 0;
    uint8_t key = 0;       // the MIDI note's key. A legato to another key moves the voices' key, and the part's pitch
    uint32_t id = 0;       // the recorder's id
    uint64_t voices = 0;   // the voices that play it
    uint32_t preset = 0;   // the part's preset at its note-on
    bool own_part = false; // the note takes its part to itself (kOwnPartDeparture)
    bool stopped = false;  // CC120 stopped its part while its voices fell silent (StopSilentParts)
    bool silent = false;   // it is listed as silent on a part that sounds (ListSilentNotes)
    uint64_t frame = 0;    // the driver's tick that started it (State::frame)
    UnstartedNote event;   // its event, for the notes that the driver never started (Performer::Unstart)
    std::vector<ZoneFit> zones;   // the zones that play it, for the comparisons of its voices' envelopes
    std::array<bool, 3> listed{}; // the stages of its envelopes that it has listed, by Stage
    uint32_t tail_ticks = 0;      // the driver's ticks in a row in which its fit rings on (ListSilentNotes)
    uint8_t peak_volume = 0;      // the loudest hardware volume of its voices while it was held
    uint8_t release_volume = 0;   // the loudest hardware volume of its voices where it released
    uint64_t release_frame = 0;   // the driver's tick in which it released
    // The pan of its part that its strike's tick leaves (Performer::ChannelPan), and whether a change of the channel's
    // pan during the note is counted (Performer::SyncChannel). Until the strike's tick ends, the pan of its event, and
    // `settling` is set (Performer::SettleStrikes).
    uint8_t strike_pan = 64;
    bool pan_reported = false;
    bool settling = false;
    // The notes whose voices it took and that its exclusive class cuts in the MIDI file. They ring on in their release
    // where Unstart takes its note-on back.
    std::vector<ExclusiveCut> exclusive_cuts;
    // Until the end of the driver's tick that started it: the approximations of its start, the time of its start, and
    // the other voices of the sequence that play its wave at its pitch (Performer::KeepStarts).
    bool starting = false;
    uint64_t doubled = 0;
    std::map<std::string, uint32_t> start_lines;
    double start_ms = 0.0;
};

// The pitch in semitones that a part sends, the bend that the pitch stands for, and the most by which the two differ.
struct PartSend
{
    float pitch = 0.0f;
    float bend = 0.0f;
    double rounding = 0.0;
};

// The event that a track ran last, for the editor's stretches: whether it ran one, its offset, the offset after it, and
// its code.
struct LastEvent
{
    bool ran = false;
    uint32_t offset = 0;
    uint32_t next = 0;
    uint8_t code = 0;
};

// The MIDI track, tick and key of each of some notes.
using StrikePlaces = std::set<std::tuple<int, uint32_t, uint8_t>>;

// The notes that the driver never started, for the pass test.
struct UnstartedStrikes
{
    StrikePlaces released; // the notes released in the driver's tick that started them

    // The notes that got no voice, and the notes whose voices other notes took, or the driver freed, in the driver's
    // tick that started them.
    StrikePlaces voiceless;
};

// What the performer records, apart from the player: FrameState, with the performance and what DSE's driver adds. A
// frame of FrameState is a tick of the driver, `frame_ms` long. A probe copies the state and puts it back
// (Performer::PlayOn).
struct State : FrameState
{
    State(const LoopReplay& replay, double frame_ms, double level_scale, const std::array<uint8_t, 16>& part_limits)
        : FrameState(replay, frame_ms, 10.0, level_scale, part_limits)
    {
        mixed.fill(kStartMix);
    }

    Performance out;

    std::map<uint32_t, MidiNote> notes;     // by the driver's number of the note
    std::array<uint32_t, kVoices> voices{}; // the note that each voice plays, or 0
    std::array<bool, kVoices> started{};    // the voice's envelope has run since its note took it
    std::array<uint8_t, kVoices> levels{};  // the voice's envelope level at the end of the last driver's tick
    std::array<uint8_t, kVoices> volumes{}; // the voice's hardware volume then (VoiceView::volume)
    std::array<std::optional<int32_t>, kVoices> release_ticks{}; // the voice's VoiceView::release_ticks then
    std::array<VoiceFit, kVoices> fits{};     // the comparison of the voice's envelope with its zone's fit
    std::array<uint8_t, kVoices> exclusive{}; // the key group of the voice's note where it allows one voice, or 0
    std::map<std::pair<int, uint8_t>, int> part_pans;  // the oldest build: the pan of the notes that sound on a part
    std::map<std::pair<int, uint8_t>, PartStop> stops; // the parts that CC120 stopped and no note has started on since
    std::map<int, uint32_t> pass_starts;               // each track's tick at the start of its pass of its loop
    std::map<int, uint32_t> loop_lengths;              // the ticks of each track's last pass of its loop
    UnstartedStrikes unstarted_strikes;                // the notes that the driver never started (ListUnstarted)
    // In this driver's tick: the exclusive cuts of the notes that Unstart took back. They ring on in their release
    // unless a later note of the tick cuts them in the MIDI file (Performer::OnNote).
    std::vector<ExclusiveCut> unstarted_cuts;
    BendChanges bend_changes;             // the bends that each part's pitches stand for, for the pass test
    std::set<int> looped;                 // the tracks that have gone back to their loop's start
    std::set<int> ended;                  // the tracks that have ended
    std::optional<uint32_t> owner_length; // the length of the owner's passes
    bool reported_channels = false;

    // For the editor: each track's last event, and each channel's changes of its volume and pan, with the values that
    // they gave last.
    std::vector<LastEvent> last_events;
    std::array<std::vector<MixChange>, kMidiTracks> channel_mix{};
    std::array<std::array<int16_t, 2>, kMidiTracks> mixed{};

    double last_note_ms = 0.0; // the time of the last note-on

    // The revolution build: the channels whose tracks have run a bank event (0xA8 to 0xAA), the notes on channels
    // without a program by the track's slot and the note's event, and the bank ids that a channel selected and no bank
    // of the files holds, with their notes (Performer::CountSilentNote).
    std::set<int> bank_channels;
    std::map<int, std::set<uint32_t>> programless_notes;
    std::map<uint16_t, std::set<uint32_t>> missing_banks;
};

class Performer
{
public:
    // Multiply CC11 by `level_scale` (LevelPeak). Give each MIDI track at most `part_limits` parts. Make the main
    // loop's first choices as an earlier run made them (`replay`, from LoopChoices). Then choose the rest.
    Performer(const SequenceFiles& files, const PerformOptions& options, double level_scale,
              const std::array<uint8_t, 16>& part_limits, const LoopReplay& replay);

    Performance Run();

    double LevelPeak() const
    {
        return s_.recorder.LevelPeak();
    }

    const std::array<uint8_t, 16>& PartsUsed() const
    {
        return s_.recorder.PartsUsed();
    }

    const std::vector<LoopChoice>& LoopChoices() const
    {
        return s_.main_loop.Choices();
    }

private:
    const ntdlib::dse::Driver& Driver() const
    {
        return player_ ? player_->Driver() : *driver_;
    }

    ntdlib::dse::Driver& Driver()
    {
        return player_ ? player_->Driver() : *driver_;
    }

    // The machine that plays the sequence: dse::Player for the DS's builds, and the driver alone for the revolution
    // build. LoadBanks returns the ids of the banks that the driver refuses. StartSequence returns false where the
    // driver refuses the sound effect. A revolution build's sequence sounds while AX plays a voice of it.
    std::vector<uint16_t> LoadBanks();
    bool StartSequence();
    void RunTick();

    // The revolution build: counts a note of `e` on channel `channel`, which has no program, for the warnings
    // (State::programless_notes and State::missing_banks), and adds the warnings at the end of the performance.
    void CountSilentNote(const NoteEvent& e, const ChannelView& channel);
    void WarnOfSilentNotes();

    // --- The driver's hooks ---
    void OnTick();
    void OnEvent(const EventStart& e);
    void OnNote(const NoteEvent& e);
    void OnRelease(int voice);
    void OnLoopStart(int track);
    void OnLoop(int track);

    // --- Recording ---
    void SyncTempo();
    void SyncChannels(double after);
    void SyncChannel(int channel, double after);

    // Records the editor's event of MIDI note `id` (`e`), and channel `number`'s volume and pan.
    void RecordNote(uint32_t id, const NoteEvent& e);
    void RecordMix(int number, const ChannelView& channel);

    // Lists what the SoundFont and SFZ files can't follow in the zones of preset `preset` (`key`) that play MIDI key
    // `midi_key` at `velocity`: a level of the volume LFOs more than kVolumeLfoDepartureDb from the driver's in the
    // SoundFont (VolumeLfoDepartureDb, or MeanPowerDepartureDb for a target that plays no LFO), and a zone above full
    // level, whose SoundFont zone stops at full level (ZoneHeadroomDb below 0, in the revolution build). The lines go
    // in `lines`, the note's start (KeepStarts). Returns the zones with the fits of their envelopes (CompareEnvelope).
    std::vector<ZoneFit> ListZones(const PresetKey& key, uint32_t preset, uint8_t midi_key, uint8_t velocity,
                                   std::map<std::string, uint32_t>& lines);

    // Whether a split of program `program` of bank `bank` has a pan off the centre, 64 (off_centre_).
    bool PlaysOffCentre(uint16_t bank, uint16_t program);

    // Sets the key of each note struck since the last call to the pan that its tick leaves on its part, at the start of
    // the next tick and at the end of the driver's tick. A note of a program with a split off the centre whose key then
    // contains another pan moves its note-on to the preset of that key (FrameState::left_presets). The note then lists
    // its zones (ListZones) and the step of the pan in its key. The voices of the oldest build keep the pan of their
    // event (PartPan).
    void SettleStrikes();

    // Compares the envelope of voice `voice` (`view`) with the fit of the zone that plays its wave, at the end of a
    // driver's tick (State::fits). A voice whose envelope hasn't stepped yet has no level. The fit is that of a note
    // held since its start, or released where the note released. The stage departs where the voice's hardware volume is
    // above 0 and the fit's amplitude differs from the square of the level over full level by more than
    // kEnvelopeDepartureDb. A note lists a stage once, after kEnvelopeDepartureMs in a row that depart. The run's first
    // tick names the stage: the release, the attack while the level stays below full level and hasn't fallen, and the
    // decay after. A run of the attack or the decay that goes on into the release starts again there once its stage is
    // listed.
    void CompareEnvelope(int voice, const VoiceView& view);

    // The pitch in semitones that note `number` plays at against its MIDI note: the channel's bend, the voice's key
    // bend and jitter, and the key that a legato has moved it to.
    float NotePitch(uint32_t number) const;

    // The pitch of a new note's voice `voice` in semitones (NotePitch).
    float VoicePitch(int voice, uint8_t key) const;

    // Whether a note of MIDI track `track` sounds on part `part`.
    bool PartSounds(int track, uint8_t part) const;

    // Whether a note that takes its part to itself sounds on part `part` of MIDI track `track` (MidiNote::own_part).
    bool PartOwned(int track, uint8_t part) const;

    // Whether a note of preset `preset` on part `part` of the new note `e`'s channel plays on a voice of a key group that
    // allows one voice, of a group that a voice of `e` plays (State::exclusive). The driver keeps that note, and an
    // exclusive class of the group would cut it in SoundFont and SFZ (PresetZone::exclusive_class). The notes that `e`
    // cut have left State::notes.
    bool KeepsClass(const NoteEvent& e, uint8_t part, uint32_t preset) const;

    // The hardware pan of channel `track`'s pan (dse::tables::kPanCurve, which maps each pan to itself). SSD's table of
    // mix levels takes the same pan in the revolution build (PanPositionOf).
    int ChannelPan(int track) const;

    // The pan that part `part` of channel `track` plays: `channel_pan`, or in the oldest build, the pan that the notes
    // sounding on the part started with. The oldest build's writer never pans a voice again once it has started it
    // (0x020C4DDC in Luminous Arc's ARM9 binary).
    int PartPan(int track, uint8_t part, int channel_pan) const;

    // Whether voice `voice` can be heard: its envelope hasn't run since its note took it, or its hardware volume wasn't
    // 0 at the end of the last driver's tick. For a voice that the driver hasn't updated yet, that is the first
    // update's volume (VoiceView::volume). The first update comes in the note's driver's tick in some passes and in the
    // next tick in others.
    bool VoiceAudible(int voice) const;

    // Whether a note of MIDI track `track` that can be heard sounds on part `part`: a voice of the note is audible
    // (VoiceAudible).
    bool PartAudible(int track, uint8_t part) const;

    // Whether a note is held on part `part` of MIDI track `track`.
    bool PartHolds(int track, uint8_t part) const;

    // Whether a note is held on part `part` of MIDI track `track`, and none of the part's notes can be heard. The part
    // then takes a CC11 of 0.
    bool PartMuted(int track, uint8_t part) const;

    // Stops each part whose notes are all released and none of them can be heard, with CC120 `after` the last tick.
    // The notes stay until their voices end: the parts that later notes take don't depend on the driver's tick in
    // which a release falls silent.
    void StopSilentParts(double after);

    // Lifts the stop of each part that a stopped note sounds on again, `after` the last tick: a voice of the note
    // sounds again before its envelope ends, through the channel's volume, a fade or a volume LFO. The part's CC120
    // becomes a CC11 of 0, and the part's CC11 stays 0 up to there (State::stops). A note that has started on the part
    // since the stop would lose its CC11. Such a part keeps its stop.
    void LiftStops(double after);

    // Lists each note on a part that sounds, once its voices fall silent: the part's CC11 can't mute it, and CC120
    // can't stop it. A held note above InaudibleLevel plays at its level in the MIDI file. The fit of a note that has
    // faded out or released rings on. It counts after kEnvelopeDepartureMs in a row in which its volume lies within
    // kTailRatio of the loudest voice of the part's other notes (TailVolume). A note that CC120 has stopped stays
    // stopped.
    void ListSilentNotes();

    // The hardware volume at which the fits of note `number`'s voices play it now (State::fits): from its peak volume
    // while it is held, or from its volume where it released.
    double TailVolume(uint32_t number, const MidiNote& note) const;

    // The loudest hardware volume of the voices of the notes on part `part` of MIDI track `track`, apart from note
    // `number`.
    int LoudestOther(int track, uint8_t part, uint32_t number) const;

    // The newest note that sounds on the part, or the newest that is held there where `held`. 0 for none.
    uint32_t NewestOn(int track, uint8_t part, bool held) const;

    // The part's pitch in semitones: that of its newest held note, else of its newest note, else the channel's bend.
    float PartPitch(int track, uint8_t part) const;

    // The pitch in semitones at which voice `voice` plays MIDI key `key` through its zone at its timer's rate
    // (TimerBend), or nothing where the timer gives no rate. A pitch of 0 stays 0: the zone's tuning gives the timer's
    // rate there.
    std::optional<double> VoiceTimerPitch(int voice, uint8_t key) const;

    // The driver's pitch of voice `voice` in 256ths of a semitone: the channel's bend, the split's tuning, the random
    // pitch, the key and the key bend. The voice's timer takes it with the wave's rate.
    uint16_t DriverPitch(int voice) const;

    // The other voices of the sequence's notes that sound the wave of the first of `voices` at its pitch: the same
    // wave of the same bank at the same driver's pitch (DriverPitch). The two voices then play the same frequency, and
    // their sum depends on the phase between them. The driver starts each voice on the ARM7's frame after its tick, and
    // the MIDI file starts each note at its tick's time. MIDI can't hold that phase. KeepStarts lists the note where
    // one of them plays within kMaskingRatio of its volume.
    uint64_t DoubledVoices(uint64_t voices) const;

    // The timer's pitch of note `number` (VoiceTimerPitch) for MIDI key `key`, where `voices` play it: nothing where
    // the voices' pitches differ by more than kHalfCent, or where one has none.
    std::optional<double> TimerPitch(uint64_t voices, uint32_t number, uint8_t key) const;

    // The pitch that a part sends for note `note` alone, numbered `number`, from its pitch `plain` (NotePitch): the
    // timer's pitch, or `plain` where the note has none. The timers' rates span 117 semitones at most, within MIDI's
    // bend range of 127.
    PartSend AlonePitch(uint32_t number, const MidiNote& note, float plain) const;

    // The pitch that part `part` of track `track` sends: AlonePitch where one note sounds on it, else PartPitch.
    // Nothing where no note sounds on the part and its last pitch stands for the channel's bend already.
    std::optional<PartSend> PartPitchToSend(int track, uint8_t part) const;

    // Records that part `part` of track `track` sends a pitch for `send.bend`, from `after` the last tick, if it
    // differs from the part's last record (State::bend_changes).
    void SetPartBend(int track, uint8_t part, const PartSend& send, double after);

    // The voice `voice` no longer plays its note: the note ends when it has no other voice. A note that ends stops its
    // part where nothing else there sounds or is held, and the part's other notes take the stop (State::stops). The
    // stop counts a cut note whose release would ring on (PartStop::cuts). Without a stop, a cut note whose release
    // rings on is returned.
    std::optional<MidiNote> LeaveVoice(int voice, bool cut, double after);

    // Takes back the MIDI note of note `number`, whose voices all stopped playing it in the driver's tick that started
    // it, and lists the note among those that the driver never started, with its strike in `strikes` (ListUnstarted).
    // The driver sets a voice's hardware channel up only once its tick has run the sequence (dse::Driver::Tick). A
    // voice that another note takes, that releases or that the driver frees before then never plays the note. The
    // driver still starts a freed voice's channel for a tick, at the volume that the voice's last note left it. The
    // performer takes that volume as 0, the volume of a voice that no note has played. A voice whose last note left it
    // a volume above 0 would sound for that tick. The notes that the note's exclusive class cut
    // (MidiNote::exclusive_cuts) ring on in their release in the MIDI file, where the console stops them. They wait in
    // State::unstarted_cuts for a later note of the tick that cuts them, and EndFrame lists the rest.
    void Unstart(uint32_t number, StrikePlaces& strikes);

    // The notes that started in this driver's tick and still play keep what their start recorded: its approximations
    // (MidiNote::start_lines), the time of the last change and the last note-on, and the end of their part's stop
    // (State::stops). A note that Unstart takes back keeps none of them. A note over a voice that plays its wave at its
    // pitch (MidiNote::doubled) is listed where the two hardware volumes at the end of the tick lie within
    // kMaskingRatio of each other.
    void KeepStarts();

    // Lists note `event` among the notes that the driver never started, and its strike on MIDI track `track` with key
    // `key` in `strikes`, one of the lists of State::unstarted_strikes. Two notes of a key can stop in the tick that
    // started them at one place, and the last note listed there decides the list.
    //
    // Each test of the passes leaves out a strike whose twin in the other pass was released in the driver's tick that
    // started it. The driver's ticks fall otherwise against the sequence's ticks in each pass, and a note of one tick
    // can start in one pass and not in the next. Such a difference never settles: a later pass that repeats exactly
    // does so by chance. A twin that got no voice, or whose voices other notes took or the driver freed in the driver's
    // tick that started it, leaves its strike out in the last test only (PassTest::kExcused). The strike can be a full
    // note, and the difference can belong to the first pass alone.
    //
    // Where another note of the key starts in the same tick of the sequence, that note is the twin, and the strike
    // counts.
    void ListUnstarted(const UnstartedNote& event, int track, uint8_t key, StrikePlaces& strikes);

    // The end of the driver's tick: the settings and the voices' ends.
    void EndFrame();

    // Runs a tick of the driver. Returns false once the sequence has ended.
    bool Advance();

    bool AnySounding() const;

    // --- The main loop ---
    // A copy of the performer's state plays on up to `until`, or until it has played the owner's first `enough` passes
    // to their end where `enough` isn't 0. Returns the test of the copy's passes (RepeatsAsTheGame).
    FrameProbe PlayOn(uint32_t until, std::size_t enough);
    bool RestartAtTrackEnds();
    bool EveryTrackLooped() const;

    // The whole period of the tracks that play, over the owner's last pass (ntdlib::sequence_export::WholeSpan).
    std::size_t WholeSpan() const;
    bool MarkSteadyPass();
    bool HoldsSound(uint32_t start) const;
    void DecideLoop();
    std::optional<double> HeldSoundEnd(uint32_t start) const;
    void EndPerformance(bool finished);

    void Approximate(const std::string& what)
    {
        s_.out.approximations[what]++;
    }

    SequenceFiles files_;
    std::vector<uint8_t> track_channels_; // the channel of each of the sequence's tracks, by the tracks' slots
    PerformOptions options_;
    std::unique_ptr<Player> player_;              // the DS's builds
    std::unique_ptr<ntdlib::dse::Driver> driver_; // the revolution build
    std::set<uint16_t> bank_ids_;                 // the ids of the banks of the files

    // The driver's nominal tick in milliseconds, for which a sequence's tempo counts. State::frame_ms holds the
    // driver's tick.
    double nominal_tick_ms_ = 0.0;
    State s_;
    bool stop_ = false;
    std::optional<uint32_t> stop_tick_;
    std::optional<double> held_sound_end_;
    std::map<uint32_t, std::vector<PresetZone>> preset_zones_; // the zones of each preset, by its index (ListZones)
    // By the bank and the program: whether a split of the program has a pan off the centre (PlaysOffCentre).
    std::map<std::pair<uint16_t, uint16_t>, bool> off_centre_;
    // By the start and end of a pass that passed the pass test: the strikes that the test left out, whose twins the
    // driver never started (State::unstarted_strikes).
    std::map<std::pair<uint32_t, uint32_t>, std::size_t> excused_;
};

} // namespace

} // namespace ntdlib::sequence_export::dse
