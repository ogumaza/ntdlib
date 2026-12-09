// SPDX-License-Identifier: MIT

// DSE's performer: the recording of the channels' settings, parts, pitches and pans, and the end of each tick (see
// performance.cpp).

#include "performance_internal.h"

namespace ntdlib::sequence_export::dse
{

namespace
{

void Performer::SyncTempo()
{
    const int32_t tempo = Driver().SequenceTempo();
    if (tempo <= 0 || s_.out.timebase == 0)
    {
        return;
    }

    // A tick of the sequence takes tempo / timebase microseconds of the driver's nominal ticks.
    s_.ms_per_tick = tempo / 1000.0 / s_.out.timebase * (s_.frame_ms / nominal_tick_ms_);
    s_.recorder.SetTempo(s_.out, s_.tick, 60000.0 / s_.ms_per_tick / s_.out.timebase);
}

void Performer::SettleStrikes()
{
    const bool oldest = ntdlib::dse::RulesOf(options_.build) == ntdlib::dse::Build::kOldest;
    for (auto& [number, note] : s_.notes)
    {
        if (!note.settling)
        {
            continue;
        }

        // The driver sets the voices' pans once the sequence's ticks have run.
        note.settling = false;
        const int pan = oldest ? note.strike_pan : ChannelPan(note.track);
        note.strike_pan = static_cast<uint8_t>(pan);
        PresetKey key = s_.out.presets[note.preset];
        const bool off_centre = !options_.linear_pans && PlaysOffCentre(key.bank, key.program);
        if (off_centre && KeyTrackPan(pan, options_.pan_step) != pan)
        {
            note.start_lines["channel pan at a note's start in steps of " + std::to_string(options_.pan_step) +
                             " (the SoundFont's limits)"]++;
        }

        // The note-on moves to the preset of the new key, as if the strike had taken it.
        if (off_centre && KeyTrackPan(pan, options_.pan_step) != key.channel_pan)
        {
            key.channel_pan = static_cast<uint8_t>(KeyTrackPan(pan, options_.pan_step));
            note.preset =
                detail::MoveNoteToPreset(s_, s_.out, note.track, note.part, note.id, note.key, note.preset, key);
        }

        const auto velocity = static_cast<uint8_t>(std::clamp<int>(note.event.velocity, 1, 127));
        note.zones = ListZones(key, note.preset, note.key, velocity, note.start_lines);
    }
}

void Performer::SyncChannels(double after)
{
    const int count = std::min(Driver().ChannelCount(), kMidiTracks);
    for (int c = 0; c < count; c++)
    {
        SyncChannel(c, after);
    }
}

void Performer::SyncChannel(int number, double after)
{
    using seqlib::midi::EventKind;
    TrackOutput& output = s_.outputs[static_cast<std::size_t>(number)];
    const ChannelView channel = Driver().GetChannel(number);

    // CC7 and CC11 take the square of their value. So do the volumes of the driver: the volume of a voice is the square
    // of the product of the fade, expression and synth volume of the channel, the volume of the note and the level of
    // the envelope. CC11 contains the expression, the synth volume and the level of the channel pan (PanGain). The
    // zones contain the rest of the level of the pan. CC10 contains the position of the pan. The driver gives the sound
    // unit the hardware pan of its pan. For a mixer that pans linearly (PerformOptions::linear_pans), CC10 contains the
    // pan, and CC11 contains no level of the pan. The revolution build mixes the pan by SSD's table (PanPositionOf).
    RecordMix(number, channel);
    const int channel_pan = ChannelPan(number);

    // The send to bus A in the revolution build: the send level of the channel at the level of the bus, squared,
    // against the level of the voice (dse::RevolutionSendLevel). CC91 takes it in steps of 1/127. The DS's builds have
    // no reverb send. CC91 is then 0: a synth that follows General MIDI 2 gives a channel without CC91 a send of 40.
    const auto reverb =
        options_.build == ntdlib::dse::Build::kRevolution
            ? static_cast<uint8_t>(std::min<long>(
                  std::lround(127.0 * ntdlib::dse::RevolutionSendLevel(channel.sends[0], options_.bus_levels[0]) /
                              kAxFullLevel),
                  127))
            : uint8_t{0};

    // A note keeps the zones of the part's pan that its strike's tick leaves (SettleStrikes), and CC10 and CC11 follow
    // the channel. A note of a split off the centre then plays the sum of the split's pan and the channel's pan only
    // while the channel stays at that pan. A change in the strike's tick doesn't count. The voices of the oldest build
    // keep their pan (PartPan), and files for a mixer that pans linearly keep the pans apart.
    const auto off_centre = [](const ZoneFit& zone)
    {
        return zone.pan != 0x40;
    };
    if (!options_.linear_pans && ntdlib::dse::RulesOf(options_.build) != ntdlib::dse::Build::kOldest)
    {
        for (auto& [number_of_note, note] : s_.notes)
        {
            if (note.track == number && !note.settling && !note.pan_reported && note.strike_pan != channel_pan &&
                std::ranges::any_of(note.zones, off_centre))
            {
                note.pan_reported = true;
                Approximate(kMovedPanLine);
            }
        }
    }

    // The part that new notes go to, and every part on which a note of the channel sounds. The voices that release
    // follow the channel's settings, as MIDI's notes do. The oldest build's voices keep the pan that they start with: a
    // part that sounds notes keeps their pan (PartPan).
    std::set<uint8_t> parts = {output.part};
    for (const auto& [number_of_note, note] : s_.notes)
    {
        if (note.track == number)
        {
            parts.insert(note.part);
        }
    }

    for (const uint8_t part : parts)
    {
        const int pan = PartPan(number, part, channel_pan);
        const double pan_level = options_.linear_pans ? 1.0 : std::sqrt(PanGainOf(options_.build, pan));
        const double level = channel.expression * std::clamp<int>(channel.synth_volume, 0, 127) / 127.0 * pan_level;
        s_.recorder.RaiseLevelPeak(level);
        const uint8_t unmuted = s_.recorder.Expression(level);
        const uint8_t expression = PartMuted(number, part) ? 0 : unmuted;

        const std::array<std::pair<EventKind, uint8_t>, 5> settings = {{
            {EventKind::kVolume, static_cast<uint8_t>(std::min<int>(channel.volume, 127))},
            {EventKind::kExpression, expression},
            {kUnmutedExpression, unmuted},
            {EventKind::kPan, options_.linear_pans ? static_cast<uint8_t>(std::clamp(pan, 0, 127))
                                                   : PanControllerOf(options_.build, pan)},
            {EventKind::kReverb, reverb},
        }};

        // A mute is no change of the settings, and the CC11 without it is (kUnmutedExpression). A quiet note under a
        // volume LFO can fall silent and sound again every few ticks. A held sound would then never end kHoldSeconds
        // after its last change.
        bool changed = false;
        for (const auto& [kind, value] : settings)
        {
            const bool sent = s_.recorder.SendSetting(s_.out, output, s_.tick, kind, value, part);
            changed = (sent && kind != EventKind::kExpression) || changed;
        }
        if (const std::optional<PartSend> send = PartPitchToSend(number, part))
        {
            changed = s_.recorder.SendPitch(s_.out, output, s_.tick, send->pitch, part, after) || changed;
            SetPartBend(number, part, *send, after);
        }
        if (changed)
        {
            s_.last_change_ms = s_.TickMs(s_.tick);
        }
    }
}

void Performer::RecordNote(uint32_t id, const NoteEvent& e)
{
    // The note's event ran in its track's last stretch.
    std::vector<NoteCommand>& commands = s_.out.note_commands;
    if (commands.size() < id)
    {
        commands.resize(id);
        s_.out.note_tracks.resize(id);
        s_.out.note_channels.resize(id);
    }

    const auto t = static_cast<std::size_t>(e.track);
    const std::size_t stretches = t < s_.out.stretches.size() ? s_.out.stretches[t].size() : 0;
    commands[id - 1] = {e.offset, static_cast<uint32_t>(stretches > 0 ? stretches - 1 : 0)};
    s_.out.note_tracks[id - 1] = static_cast<uint8_t>(e.track);
}

void Performer::RecordMix(int number, const ChannelView& channel)
{
    const auto c = static_cast<std::size_t>(number);
    const std::array<std::pair<Mix, int16_t>, 2> values = {
        {{Mix::kVolume, static_cast<int16_t>(std::min<int>(channel.volume, 127))},
         {Mix::kPan, static_cast<int16_t>(std::clamp<int>(channel.pan - 0x40, -64, 63))}}};
    ntdlib::sequence_export::detail::RecordMixValues(s_.channel_mix[c], s_.mixed[c], values, s_.tick);
}

float Performer::VoicePitch(int voice, uint8_t key) const
{
    const VoiceView view = Driver().GetVoice(voice);
    const ChannelView channel = Driver().GetChannel(view.channel);
    const int32_t bend = static_cast<int16_t>(channel.bend) + view.key_bend + view.jitter;
    return static_cast<float>(bend) / 256.0f + static_cast<float>(view.key - key);
}

float Performer::NotePitch(uint32_t number) const
{
    // A voice that the driver has freed in this tick still counts among the note's until the tick ends (EndFrame).
    const MidiNote& note = s_.notes.at(number);
    for (int v = 0; v < Driver().VoiceCount(); v++)
    {
        if ((note.voices & (uint64_t{1} << v)) == 0)
        {
            continue;
        }

        const VoiceView view = Driver().GetVoice(v);
        if (view.allocated && view.followed && view.note == number)
        {
            return VoicePitch(v, note.key);
        }
    }

    return static_cast<float>(static_cast<int16_t>(Driver().GetChannel(note.track).bend)) / 256.0f;
}

bool Performer::PartSounds(int track, uint8_t part) const
{
    return std::ranges::any_of(
        s_.notes, [&](const auto& entry) { return entry.second.track == track && entry.second.part == part; });
}

bool Performer::KeepsClass(const NoteEvent& e, uint8_t part, uint32_t preset) const
{
    std::set<uint8_t> groups;
    for (int v = 0; v < Driver().VoiceCount(); v++)
    {
        if ((e.voices & (uint64_t{1} << v)) == 0)
        {
            continue;
        }

        const VoiceView view = Driver().GetVoice(v);
        if (view.key_group_voices == 1 && view.key_group != 0)
        {
            groups.insert(view.key_group);
        }
    }
    if (groups.empty())
    {
        return false;
    }

    for (const auto& [number, note] : s_.notes)
    {
        if (note.track != e.channel || note.part != part || note.preset != preset)
        {
            continue;
        }

        for (int v = 0; v < Driver().VoiceCount(); v++)
        {
            const auto index = static_cast<std::size_t>(v);
            if ((note.voices & (uint64_t{1} << v)) != 0 && s_.voices[index] == number &&
                groups.contains(s_.exclusive[index]))
            {
                return true;
            }
        }
    }
    return false;
}

int Performer::ChannelPan(int track) const
{
    return ntdlib::dse::tables::kPanCurve[std::clamp<int>(Driver().GetChannel(track).pan, 0, 127)];
}

int Performer::PartPan(int track, uint8_t part, int channel_pan) const
{
    if (ntdlib::dse::RulesOf(options_.build) != ntdlib::dse::Build::kOldest || !PartSounds(track, part))
    {
        return channel_pan;
    }

    const auto found = s_.part_pans.find({track, part});
    return found != s_.part_pans.end() ? found->second : channel_pan;
}

bool Performer::PartOwned(int track, uint8_t part) const
{
    return std::ranges::any_of(s_.notes,
                               [&](const auto& entry)
                               {
                                   const MidiNote& note = entry.second;
                                   return note.track == track && note.part == part && note.own_part;
                               });
}

bool Performer::VoiceAudible(int voice) const
{
    const auto index = static_cast<std::size_t>(voice);
    return !s_.started[index] || s_.volumes[index] > 0;
}

bool Performer::PartAudible(int track, uint8_t part) const
{
    const auto audible = [&](const auto& entry)
    {
        const MidiNote& note = entry.second;
        if (note.track != track || note.part != part)
        {
            return false;
        }

        for (int v = 0; v < Driver().VoiceCount(); v++)
        {
            if ((note.voices & (uint64_t{1} << v)) != 0 && VoiceAudible(v))
            {
                return true;
            }
        }

        return false;
    };
    return std::ranges::any_of(s_.notes, audible);
}

bool Performer::PartHolds(int track, uint8_t part) const
{
    const auto held = [&](const auto& entry)
    {
        return entry.second.track == track && entry.second.part == part && entry.second.held;
    };
    return std::ranges::any_of(s_.notes, held);
}

bool Performer::PartMuted(int track, uint8_t part) const
{
    return PartHolds(track, part) && !PartAudible(track, part);
}

void Performer::StopSilentParts(double after)
{
    std::set<std::pair<int, uint8_t>> parts;
    for (const auto& [number, note] : s_.notes)
    {
        parts.insert({note.track, note.part});
    }

    for (const auto& [track, part] : parts)
    {
        const auto on_part = [&](const auto& entry)
        {
            return entry.second.track == track && entry.second.part == part;
        };
        const auto stopped = [&](const auto& entry)
        {
            return !on_part(entry) || entry.second.stopped;
        };
        const auto sounds = [&](uint8_t stopping)
        {
            return PartHolds(track, stopping) || PartAudible(track, stopping);
        };
        if (std::ranges::all_of(s_.notes, stopped) ||
            !s_.recorder.StopPart(s_.out, s_.outputs[static_cast<std::size_t>(track)], s_.tick, part, sounds, after))
        {
            continue;
        }

        for (auto& entry : s_.notes)
        {
            if (on_part(entry))
            {
                entry.second.stopped = true;
            }
        }

        s_.stops[{track, part}] = {s_.tick, after};
    }
}

void Performer::LiftStops(double after)
{
    for (auto stop = s_.stops.begin(); stop != s_.stops.end();)
    {
        const auto [track, part] = stop->first;
        const auto stopped_here = [&](const auto& entry)
        {
            const MidiNote& note = entry.second;
            return note.track == track && note.part == part && note.stopped;
        };
        if (!PartAudible(track, part) || !std::ranges::any_of(s_.notes, stopped_here))
        {
            ++stop;
            continue;
        }

        // The releases of the notes that a cut ended under the stop ring on once the stop is lifted.
        if (stop->second.cuts > 0)
        {
            s_.out.approximations[kCutLine] += stop->second.cuts;
        }

        // The part's CC120 becomes a CC11 of 0, and so does each CC11 of the part after it. The part's CC11 then goes
        // back to its last value.
        const std::pair<uint32_t, double> from = {stop->second.tick, stop->second.after};
        for (TrackEvent& e : s_.out.tracks[static_cast<std::size_t>(track)])
        {
            if (e.part != part || std::pair(e.tick, e.after) < from)
            {
                continue;
            }

            if (e.kind == EventKind::kSoundOff && std::pair(e.tick, e.after) == from)
            {
                e.kind = EventKind::kExpression;
                e.value = 0;
            }
            else if (e.kind == EventKind::kExpression)
            {
                e.value = 0;
            }
        }

        TrackOutput& output = s_.outputs[static_cast<std::size_t>(track)];
        const auto sent = output.sent.find({part, EventKind::kExpression});
        if (sent != output.sent.end())
        {
            s_.recorder.Emit(
                s_.out, output, s_.tick,
                {.kind = EventKind::kExpression, .value = static_cast<uint8_t>(sent->second), .after = after}, part);
        }

        for (auto& [number, note] : s_.notes)
        {
            if (note.track == track && note.part == part)
            {
                note.stopped = false;
            }
        }
        stop = s_.stops.erase(stop);
    }
}

void Performer::ListSilentNotes()
{
    for (auto& [number, note] : s_.notes)
    {
        if (note.silent || note.stopped || note.voices == 0 || !PartAudible(note.track, note.part))
        {
            note.tail_ticks = 0;
            continue;
        }

        // Each voice's hardware volume is 0. Where the envelope's level would be heard, the channel and the note play
        // too quietly for the console's volumes. Below InaudibleLevel, the envelope has faded out.
        bool silent = true;
        bool faded = false;
        for (int v = 0; v < Driver().VoiceCount(); v++)
        {
            const auto index = static_cast<std::size_t>(v);
            if ((note.voices & (uint64_t{1} << v)) == 0)
            {
                continue;
            }

            silent = silent && s_.started[index] && s_.volumes[index] == 0;
            faded = faded || s_.levels[index] < InaudibleLevel(options_.build);
        }
        if (!silent)
        {
            note.tail_ticks = 0;
            continue;
        }

        if (note.held && !faded)
        {
            note.silent = true;
            Approximate("note below the lowest console volume on a part that sounds (plays at its level)");
            continue;
        }

        // The fit of a faded or released note rings on in the files. It counts once it has played near the part's
        // other notes for kEnvelopeDepartureMs.
        const int loudest = LoudestOther(note.track, note.part, number);
        if (loudest == 0 || TailVolume(number, note) * kTailRatio < loudest)
        {
            note.tail_ticks = 0;
            continue;
        }

        note.tail_ticks++;
        if (static_cast<double>(note.tail_ticks) * s_.frame_ms >= kEnvelopeDepartureMs)
        {
            note.silent = true;
            Approximate(kTailLine);
        }
    }
}

double Performer::TailVolume(uint32_t number, const MidiNote& note) const
{
    const double ms = static_cast<double>(s_.frame - (note.held ? note.frame : note.release_frame)) * s_.frame_ms;
    double amplitude = 0.0;
    for (int v = 0; v < Driver().VoiceCount(); v++)
    {
        const VoiceFit& f = s_.fits[static_cast<std::size_t>(v)];
        if ((note.voices & (uint64_t{1} << v)) != 0 && f.note == number && f.fit)
        {
            amplitude = std::max(amplitude, note.held ? f.fit->Held(ms) : f.fit->Released(ms));
        }
    }

    return (note.held ? note.peak_volume : note.release_volume) * amplitude;
}

int Performer::LoudestOther(int track, uint8_t part, uint32_t number) const
{
    int loudest = 0;
    for (const auto& [other_number, other] : s_.notes)
    {
        if (other_number == number || other.track != track || other.part != part)
        {
            continue;
        }

        for (int v = 0; v < Driver().VoiceCount(); v++)
        {
            if ((other.voices & (uint64_t{1} << v)) != 0)
            {
                loudest = std::max<int>(loudest, s_.volumes[static_cast<std::size_t>(v)]);
            }
        }
    }

    return loudest;
}

uint32_t Performer::NewestOn(int track, uint8_t part, bool held) const
{
    uint32_t newest = 0;
    for (const auto& [number, note] : s_.notes)
    {
        if (note.track == track && note.part == part && (note.held || !held))
        {
            newest = std::max(newest, number);
        }
    }

    return newest;
}

float Performer::PartPitch(int track, uint8_t part) const
{
    if (const uint32_t held = NewestOn(track, part, true); held != 0)
    {
        return NotePitch(held);
    }
    if (const uint32_t newest = NewestOn(track, part, false); newest != 0)
    {
        return NotePitch(newest);
    }

    return static_cast<float>(static_cast<int16_t>(Driver().GetChannel(track).bend)) / 256.0f;
}

std::optional<double> Performer::VoiceTimerPitch(int voice, uint8_t key) const
{
    if (VoicePitch(voice, key) == 0.0f)
    {
        return 0.0;
    }

    const VoiceView view = Driver().GetVoice(voice);
    PresetZone zone;
    zone.tuning = view.tuning;
    zone.format = view.format;
    zone.build = options_.build;

    return TimerBend(zone, SampleRateOf(view.format, view.rate), key, DriverPitch(voice));
}

uint16_t Performer::DriverPitch(int voice) const
{
    const VoiceView view = Driver().GetVoice(voice);
    const ChannelView channel = Driver().GetChannel(view.channel);
    return static_cast<uint16_t>(channel.bend + view.tuning + view.jitter + (view.key << 8) + view.key_bend);
}

uint64_t Performer::DoubledVoices(uint64_t voices) const
{
    int first = 0;
    while (first < Driver().VoiceCount() && (voices & (uint64_t{1} << first)) == 0)
    {
        first++;
    }
    if (first == Driver().VoiceCount())
    {
        return 0;
    }

    const VoiceView played = Driver().GetVoice(first);
    const uint16_t bank = Driver().GetChannel(played.channel).bank;
    const uint16_t pitch = DriverPitch(first);
    uint64_t doubled = 0;
    for (int v = 0; v < Driver().VoiceCount(); v++)
    {
        const VoiceView view = Driver().GetVoice(v);
        if ((voices & (uint64_t{1} << v)) != 0 || s_.voices[static_cast<std::size_t>(v)] == 0 || !view.allocated ||
            !view.followed || !view.started || !VoiceAudible(v))
        {
            continue;
        }

        if (view.wave == played.wave && view.format == played.format && view.rate == played.rate &&
            Driver().GetChannel(view.channel).bank == bank && DriverPitch(v) == pitch)
        {
            doubled |= uint64_t{1} << v;
        }
    }

    return doubled;
}

std::optional<double> Performer::TimerPitch(uint64_t voices, uint32_t number, uint8_t key) const
{
    std::optional<double> pitch;
    for (int v = 0; v < Driver().VoiceCount(); v++)
    {
        const VoiceView view = Driver().GetVoice(v);
        if ((voices & (uint64_t{1} << v)) == 0 || !view.allocated || !view.followed || view.note != number)
        {
            continue;
        }

        const std::optional<double> voice = VoiceTimerPitch(v, key);
        if (!voice || (pitch && std::abs(*voice - *pitch) > kHalfCent))
        {
            return std::nullopt;
        }
        pitch = pitch.value_or(*voice);
    }

    return pitch;
}

PartSend Performer::AlonePitch(uint32_t number, const MidiNote& note, float plain) const
{
    const std::optional<double> timer = TimerPitch(note.voices, number, note.key);
    if (!timer)
    {
        return {plain, plain, 0.0};
    }

    return {static_cast<float>(*timer), plain, std::abs(*timer - plain) + kHalfCent};
}

std::optional<PartSend> Performer::PartPitchToSend(int track, uint8_t part) const
{
    const float plain = PartPitch(track, part);
    std::optional<uint32_t> alone;
    for (const auto& [number, note] : s_.notes)
    {
        if (note.track != track || note.part != part)
        {
            continue;
        }
        if (alone)
        {
            return PartSend{plain, plain, 0.0};
        }
        alone = number;
    }

    if (alone)
    {
        return AlonePitch(*alone, s_.notes.at(*alone), plain);
    }

    // A part without a note keeps a timer's pitch for the same bend: nothing sounds there.
    const auto changes = s_.bend_changes.find({track, part});
    if (changes != s_.bend_changes.end() && !changes->second.empty() && changes->second.back().bend == plain)
    {
        return std::nullopt;
    }

    return PartSend{plain, plain, 0.0};
}

void Performer::SetPartBend(int track, uint8_t part, const PartSend& send, double after)
{
    // A record that repeats the last one changes nothing that BendOf finds.
    const auto found = s_.bend_changes.find({track, part});
    if (found != s_.bend_changes.end() && !found->second.empty())
    {
        const ntdlib::sequence_export::BendChange& last = found->second.back();
        if (last.bend == send.bend && last.rounding == send.rounding &&
            std::pair(last.tick, last.after) <= std::pair(s_.tick, after))
        {
            return;
        }
    }

    AddBendChange(s_.bend_changes, track, part, {s_.tick, after, send.bend, send.rounding});
}

std::optional<MidiNote> Performer::LeaveVoice(int voice, bool cut, double after)
{
    uint32_t& number = s_.voices[static_cast<std::size_t>(voice)];
    const auto found = s_.notes.find(number);
    number = 0;
    if (found == s_.notes.end())
    {
        return std::nullopt;
    }

    MidiNote& note = found->second;
    note.voices &= ~(uint64_t{1} << voice);
    if (note.voices != 0)
    {
        return std::nullopt;
    }

    // A note whose last voice goes in the driver's tick that started it never played.
    if (note.frame == s_.frame)
    {
        Unstart(found->first, s_.unstarted_strikes.voiceless);
        return std::nullopt;
    }

    const MidiNote ended = note;
    s_.notes.erase(found);

    if (ended.held)
    {
        s_.recorder.NoteOff(s_.out, static_cast<uint8_t>(ended.track), s_.tick, ended.part, ended.key, ended.id, after);
    }
    if (cut && ended.held && ended.id >= 1 && ended.id <= s_.out.note_channels.size())
    {
        s_.out.note_channels[ended.id - 1].cut_tick = s_.tick;
    }

    // A cut note plays its release in MIDI, where it stops at once on the console. A release below hearing doesn't
    // count, and neither does one that falls below hearing within a tick: the level falls in a straight line.
    bool rings = false;
    if (cut && VoiceAudible(voice))
    {
        const uint8_t level = s_.levels[static_cast<std::size_t>(voice)];
        const std::optional<int32_t> release = s_.release_ticks[static_cast<std::size_t>(voice)];
        rings = !release || int64_t{*release} * (level - InaudibleLevel(options_.build)) > level;
    }

    // The note's voices no longer sound. CC120 stops its part where no other note that can be heard sounds there and
    // no note is held there, and stops those below hearing with it. A held note below hearing can sound again, and
    // CC120 would end it. CC120 ends a cut note's release too, until LiftStops lifts the stop.
    const auto sounds = [&](uint8_t part)
    {
        return PartAudible(ended.track, part) || PartHolds(ended.track, part);
    };
    const std::pair<int, uint8_t> part = {ended.track, ended.part};
    if (ended.stopped && !sounds(ended.part))
    {
        if (const auto stop = s_.stops.find(part); stop != s_.stops.end() && rings)
        {
            stop->second.cuts++;
        }
        return std::nullopt;
    }
    if (s_.recorder.StopPart(s_.out, s_.outputs[static_cast<std::size_t>(ended.track)], s_.tick, ended.part, sounds,
                             after))
    {
        // The part's other notes are released and silent, and a voice of theirs can sound again (LiftStops).
        bool others = false;
        for (auto& [other_number, other] : s_.notes)
        {
            if (other.track == ended.track && other.part == ended.part)
            {
                other.stopped = true;
                others = true;
            }
        }
        if (others)
        {
            s_.stops[part] = {.tick = s_.tick, .after = after, .cuts = rings ? 1u : 0u};
        }
        return std::nullopt;
    }

    if (rings)
    {
        return ended;
    }

    return std::nullopt;
}

void Performer::Unstart(uint32_t number, StrikePlaces& strikes)
{
    const auto found = s_.notes.find(number);
    const MidiNote& note = found->second;
    std::vector<TrackEvent>& events = s_.out.tracks[static_cast<std::size_t>(note.track)];
    const auto is_note_on = [&note](const TrackEvent& e)
    {
        return e.kind == EventKind::kNoteOn && e.note == note.id;
    };
    const auto note_on = std::find_if(events.rbegin(), events.rend(), is_note_on);
    if (note_on != events.rend())
    {
        events.erase(std::next(note_on).base());
    }
    ListUnstarted(note.event, note.track, note.key, strikes);
    s_.unstarted_cuts.insert(s_.unstarted_cuts.end(), note.exclusive_cuts.begin(), note.exclusive_cuts.end());

    for (uint32_t& voice : s_.voices)
    {
        if (voice == number)
        {
            voice = 0;
        }
    }
    s_.notes.erase(found);
}

void Performer::KeepStarts()
{
    for (auto& [number, note] : s_.notes)
    {
        if (!note.starting)
        {
            continue;
        }

        for (const auto& [what, count] : note.start_lines)
        {
            s_.out.approximations[what] += count;
        }
        note.start_lines.clear();
        note.starting = false;

        // The phase of two voices of one wave at one pitch moves their sum by under 1 dB where one plays at under a
        // tenth of the other's volume.
        const auto first = static_cast<std::size_t>(std::countr_zero(note.voices));
        const auto within_masking = [&](int v)
        {
            const int older = s_.volumes[static_cast<std::size_t>(v)];
            const int newer = first < s_.volumes.size() ? s_.volumes[first] : 0;
            return (note.doubled & (uint64_t{1} << v)) != 0 && s_.voices[static_cast<std::size_t>(v)] != 0 &&
                   older > 0 && newer > 0 && std::max(older, newer) <= kMaskingRatio * std::min(older, newer);
        };
        if (std::ranges::any_of(std::views::iota(0, Driver().VoiceCount()), within_masking))
        {
            s_.out.approximations[kPhaseLine]++;
        }
        note.doubled = 0;
        s_.stops.erase({note.track, note.part});
        s_.last_change_ms = std::max(s_.last_change_ms, note.start_ms);
        s_.last_note_ms = std::max(s_.last_note_ms, note.start_ms);
    }
}

void Performer::ListUnstarted(const UnstartedNote& event, int track, uint8_t key, StrikePlaces& strikes)
{
    s_.out.unstarted.push_back(event);
    const std::tuple place(track, event.tick, key);
    s_.unstarted_strikes.released.erase(place);
    s_.unstarted_strikes.voiceless.erase(place);
    strikes.insert(place);
}

void Performer::CompareEnvelope(int voice, const VoiceView& view)
{
    const auto index = static_cast<std::size_t>(voice);
    const uint32_t number = s_.voices[index];
    const auto found = s_.notes.find(number);
    if (!s_.started[index] || view.level > kFullLevel || found == s_.notes.end())
    {
        return;
    }

    // The voice plays the first zone of its note whose wave it plays. The driver keeps the wave's slot in a byte.
    MidiNote& note = found->second;
    VoiceFit& f = s_.fits[index];
    if (f.note != number)
    {
        f = {.note = number};
        const auto plays = [&view](const ZoneFit& z)
        {
            return static_cast<int8_t>(z.wave) == view.wave;
        };
        if (const auto zone = std::ranges::find_if(note.zones, plays); zone != note.zones.end())
        {
            f.fit = zone->fit;
        }
    }
    if (!f.fit)
    {
        return;
    }

    // The stage of this tick, and the fit's amplitude at the note's age: held since its start, or released.
    const uint8_t level = view.level;
    if (level > f.peak)
    {
        f.peak = level;
    }
    else if (level < f.peak)
    {
        f.fell = true;
    }
    const Stage stage = !note.held ? Stage::kRelease : !f.fell && level < kFullLevel ? Stage::kAttack : Stage::kDecay;
    const double age_ms = (static_cast<double>(s_.frame - note.frame) + 0.5) * s_.frame_ms;
    double fitted = f.fit->Held(age_ms);
    if (!note.held)
    {
        const double held_ms = (static_cast<double>(note.release_frame - note.frame) + 0.5) * s_.frame_ms;
        fitted = f.fit->Held(held_ms) * f.fit->Released(age_ms - held_ms);
    }

    // The driver's amplitude is the square of the level.
    const double driver = LevelAmplitude(level);
    const bool departs = view.volume > 0 && driver > 0.0 && fitted > 0.0 &&
                         std::abs(20.0 * std::log10(fitted / driver)) > kEnvelopeDepartureDb;
    if (!departs)
    {
        f.run = 0;
        return;
    }

    // A run counts for the stage in which it started. Once that stage is listed, a run that goes on into the release
    // starts again there and counts for the release.
    const bool run_listed = note.listed[static_cast<std::size_t>(f.stage)];
    if (f.run == 0 || (stage == Stage::kRelease && f.stage != Stage::kRelease && run_listed))
    {
        f.stage = stage;
        f.run = 0;
    }
    f.run++;
    const auto stage_index = static_cast<std::size_t>(f.stage);
    if (static_cast<double>(f.run) * s_.frame_ms >= kEnvelopeDepartureMs && !note.listed[stage_index])
    {
        note.listed[stage_index] = true;
        Approximate(kStageLines[stage_index]);
    }
}

void Performer::EndFrame()
{
    if (!s_.ticked)
    {
        s_.frame++;
        return;
    }

    SettleStrikes();

    // A voice that the driver has freed, stopped or given to another note no longer plays its note. The notes leave
    // their parts once every voice that goes on has its volume: a voice that sounds again in this tick keeps its part
    // from a stop.
    const double after = s_.FrameAfter();
    std::vector<int> left;
    for (int v = 0; v < Driver().VoiceCount(); v++)
    {
        const auto index = static_cast<std::size_t>(v);
        if (s_.voices[index] == 0)
        {
            continue;
        }

        const VoiceView view = Driver().GetVoice(v);
        if (!view.allocated || !view.followed || view.note != s_.voices[index] || (s_.started[index] && !view.started))
        {
            left.push_back(v);
            s_.fits[index] = {};
            continue;
        }

        s_.started[index] = s_.started[index] || view.started;
        s_.levels[index] = view.level;
        s_.volumes[index] = view.volume;
        s_.release_ticks[index] = view.release_ticks;
        if (const auto note = s_.notes.find(s_.voices[index]); note != s_.notes.end() && note->second.held)
        {
            note->second.peak_volume = std::max(note->second.peak_volume, view.volume);
        }
        CompareEnvelope(v, view);
    }

    for (const int v : left)
    {
        LeaveVoice(v, false, after);
    }

    // The cuts of the notes that never started, where no later note of the tick cut them in the MIDI file.
    if (!s_.unstarted_cuts.empty())
    {
        s_.out.approximations[kCutLine] += static_cast<uint32_t>(s_.unstarted_cuts.size());
        s_.unstarted_cuts.clear();
    }

    KeepStarts();
    LiftStops(after);
    ListSilentNotes();
    StopSilentParts(after);
    SyncChannels(after);

    s_.FinishFrame(AnySounding());
}

bool Performer::Advance()
{
    RunTick();
    EndFrame();
    return Driver().SequencePlays();
}

bool Performer::AnySounding() const
{
    if (player_)
    {
        return player_->BusyChannels() != 0;
    }

    return std::ranges::any_of(std::views::iota(0, Driver().VoiceCount()),
                               [this](int v) { return Driver().GetVoice(v).playing; });
}

} // namespace

} // namespace ntdlib::sequence_export::dse
