// SPDX-License-Identifier: MIT

// The performance of a song or a sound effect of DSE, Procyon Studio's sound driver for the DS, for MIDI, a SoundFont
// and SFZ files. The model of DSE's driver plays the sequence on dse::Player, with the model of the DS's sound driver
// and the sound unit. A sound effect plays on the first sequence of the driver's pool. The performer records what the
// driver plays: each note with its voices, the settings of each channel of the sequence, and a preset for each program
// with the channel's envelope and LFOs. The model follows the game's driver tick by tick. The notes whose voices the
// driver gives to other notes are therefore the ones that the console cuts, and a voice whose wave ends without a loop
// ends as on the console.
//
// The revolution build, SSD on the Wii, plays on the driver alone: AX plays each voice's wave, and a voice of a
// one-shot wave ends where AX passes the wave's last sample (dse::Driver::Tick). A tick is an AX frame of 3 ms. The
// model gives a note no voice where every voice of its key group's range is taken, or every voice that the title gives
// SSD (rvl::snd::SsdVoiceCount). The performance keeps the model's choice. In each tick of a song of the titles of
// rvl/snd/ssd_setups.h, the model starts the voices that SSD starts, with the same waves and ratios, and drops the
// notes that SSD drops. A note on a channel without a program plays nothing, as in SSD. The performance warns of
// each track that plays such notes, and of each bank id that a channel selects and no bank of the files contains.
//
// Each channel of the sequence is a MIDI track: the channels hold the settings, and every track plays on one. The
// performance plays the main loop the number of times that the options give, and marks the pass that a player looping
// on the markers repeats as the game plays the next pass (ntdlib/sequence_export/passes.h).

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <vector>

#include "seqlib/midi/performance.h"
#include "xsflib/known_bugs.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/performance_base.h"

namespace ntdlib::sequence_export::dse
{

// The events of a performance's tracks, from seqlib.
using EventKind = seqlib::midi::EventKind;
using TrackEvent = seqlib::midi::TrackEvent;

// What a song or a sound effect plays (ntdlib/dse/player.h). The driver refuses a bank whose id it holds already.
using ntdlib::dse::SequenceFiles;

// The settings of a note that a MIDI channel can't hold. Each distinct key makes a SoundFont preset.
struct PresetKey
{
    bool operator==(const PresetKey&) const = default;

    uint16_t bank = 0;
    uint16_t program = 0;
    ntdlib::dse::EnvelopeValues envelope = {}; // the channel's override of the splits' envelopes
    std::array<ntdlib::dse::LfoValues, 4> lfos = {};
    int8_t lfo_level = 0; // the level of the LFOs of type 3 (0xBE)

    // The build of the driver. The zones and the LFOs follow the rules of dse::RulesOf(build) (PresetZones,
    // PresetLfos). The revolution build's zones take AX's pitch and SSD's pans (PresetZone::build).
    ntdlib::dse::Build build = ntdlib::dse::Build::kLater;

    // The pan of the note's part that the strike's tick leaves, from 0 to 127 with 64 at the centre, in steps of
    // PerformOptions::pan_step (KeyTrackPan): the channel's pan that CC10 contains. The driver adds a split's pan to
    // the channel's pan (dse::VoicePan). The zones of a program with a split off the centre then contain the summed pan
    // against the part's pan (ZoneBalanceOf). Every other note keeps 64, and so does every note of files for a mixer
    // that pans linearly (PerformOptions::linear_pans).
    uint8_t channel_pan = 64;
};

// A note that the driver never started, for an editor: it found no voice, its program plays nothing at its key and
// velocity, or its voices all stopped playing it in the driver's tick that started it. The driver sets a voice up on
// its hardware channel at the end of its tick. A later note of the same tick can take the voice first, and a second
// note of the key, or the end of the note's length, can release it.
struct UnstartedNote
{
    bool operator==(const UnstartedNote&) const = default;

    uint32_t tick = 0;
    uint32_t length = 0; // the note's length in ticks, or 0 for a note that its channel holds
    uint8_t track = 0;   // the track's slot in the sequence
    uint8_t key = 0;
    uint8_t velocity = 0;
    uint32_t offset = 0; // the note's event, as NoteCommand's
};

// What the driver did with a MIDI note's voices, for an editor.
struct NoteVoices
{
    bool operator==(const NoteVoices&) const = default;

    // the tick where a later note took the note's last voice while its channel held it
    std::optional<uint32_t> cut_tick;
};

// A recorded sequence: PerformanceBase, with its presets.
//
// For an editor, it also holds the stretches of each track's events, by the track's slot in the sequence, in the order
// that they ran. A stretch begins where its track starts, and at each event that doesn't follow the one before it:
// after the end of a pass of the track's loop (0x98), a repeat's end (0x9D) or a repeat's exit (0x9E). The event before
// it says how it began: a repeat's end begins a loop, and the others a jump. An event that waits for the channel's
// voices (0x95) runs again in later ticks, in the same stretch. A stretch's depth counts the repeats that the track
// runs inside. The performance also holds the event of each MIDI note and the slot of the track that ran it, at the
// note's ID less 1 (TrackEvent::note). Offsets count from the start of the file of the song or of the bank of sound
// effects. A performance that stops at the end of a pass leaves out the stretches that begin in the end's tick: they
// belong to the next pass.
//
// Each track's changes of its channel's volume and pan come in the order of their ticks, with each setting's value at
// the end of its tick. The volume runs from 0 to 127: the value of the channel's volume fade (0xE0 and 0xE1). The pan
// runs from -64 for the left to 63 for the right: the channel's pan, with the synth's. The changes count from a volume
// of 127 and the centre. Tracks that play on one channel take the same changes. The editor's changes hold no sends.
struct Performance : PerformanceBase
{
    std::vector<PresetKey> presets;
    std::vector<std::set<uint8_t>> preset_keys; // the keys that each preset's notes play, by the preset's index

    std::vector<std::vector<Stretch>> stretches;
    std::vector<NoteCommand> note_commands;
    std::vector<uint8_t> note_tracks;
    std::vector<NoteVoices> note_channels; // at the note's ID less 1
    std::vector<std::vector<MixChange>> mix;
    std::vector<UnstartedNote> unstarted;

    // The length of the driver's tick that the sequence played with (PerformOptions::tick_microseconds). The
    // presets' envelopes and LFOs use it.
    int tick_microseconds = ntdlib::dse::Driver::kTickMicroseconds;
};

// Options for playing a sequence.
struct PerformOptions
{
    // Main loop repetitions, at least 1. The default plays the intro and one loop, with MIDI loop markers.
    int loops = 1;
    ntdlib::dse::Build build = ntdlib::dse::Build::kLater; // the build of DSE's driver (dse::BuildOf)

    // The length of the driver's tick that the game's settings give (dse::PlayerOptions::tick_microseconds). It sets
    // the times of the driver's ticks, and with them the MIDI tempo, the lengths and the envelopes. A converter reads
    // it from the game's profile (dse::TickOf).
    int tick_microseconds = ntdlib::dse::Driver::kTickMicroseconds;

    // How the game starts a song, such as the level of one of its states (ntdlib::dse::StartOf). A sound effect starts
    // with the defaults.
    ntdlib::dse::StartParameters song_start = {};

    // The voices that the game holds from its start-up on (dse::HeldVoicesOf). No note plays on them.
    uint16_t held_voices = 0;

    // Whether the files are for a mixer that pans linearly, as the sound unit of the DS does, rather than for SoundFont
    // and SFZ players. CC10 then contains the pan of the driver, and CC11 contains no level of the pan (linear_pan.h).
    // ConvertSequence writes the pans of the splits into the zones with no level of the pan. It builds no SFZ files.
    bool linear_pans = false;

    // Whether the SoundFont is for a target that plays no volume LFO, such as a console's bank made from it. Each zone
    // then plays at the mean power of the level that its volume LFOs give (VolumeSwing::power_mean), in place of their
    // shift, and the SoundFont holds no volume LFO. The SFZ files keep the volume LFOs.
    bool volume_lfos_as_mean_power = false;

    // Whether the regions of the target of volume_lfos_as_mean_power have no velocity ranges, as a bank of the DS. Each
    // split then stays one zone, at the mean power of its highest velocity, in place of a zone for each range of
    // velocities (MeanPowerRanges).
    bool one_velocity_range = false;

    // The revolution build: the levels of aux buses A and B, from 0 to 127, that the game's start of an effect on each
    // gives SSD (dse::Driver::SetBusLevel, rvl::snd::SsdSetupOf). A bus without an effect has level 0. CC91 takes each
    // channel's send to bus A at bus A's level, against the voice's level (dse::RevolutionSendLevel). The DS's builds
    // have no sends, and their CC91 is 0.
    std::array<uint8_t, 2> bus_levels = {};

    // The voices that the game's settings give the driver (dse::Driver::SetVoiceCount): the count that a title's
    // settings give SSD (rvl::snd::SsdVoiceCount), or a DS game's count (dse::VoiceCountOf). A DS driver takes
    // dse::Driver::kVoices where the count is more.
    int voices = ntdlib::dse::Driver::kRevolutionVoices;

    // How the driver plays its known bugs (ntdlib/dse/known_bugs.h), in every build. By default it plays them as the
    // game does. kFix plays their fixes. The performance resolves the setting as a run in the console's mode:
    // KnownBugs(known_bugs, false).
    xsflib::KnownBugSetting known_bugs = xsflib::KnownBugSetting::kFollowMode;

    // The step of the channel's pan in a preset's key (PresetKey::channel_pan, KeyTrackPan), from 1 to kWidestPanStep.
    // ConvertSequence doubles it while the SoundFont passes the format's limits (SettlePanStep).
    int pan_step = 1;
};

// Plays the song or the sound effect of `files` and records it. Throws std::invalid_argument for files with neither.
// A sound effect that the driver refuses records nothing, with a warning. Throws dse::Hang when a track hangs the
// driver.
Performance Perform(const SequenceFiles& files, const PerformOptions& options = {});

} // namespace ntdlib::sequence_export::dse
