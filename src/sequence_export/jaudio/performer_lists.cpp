// SPDX-License-Identifier: MIT

// The performer's side of the channel managers of the C JAudio's tracks (see performer.h and performer_lists.h). In
// Luigi's Mansion, a note can stop an older one of its track. The addresses are in the main.dol of its USA release.

#include "sequence_export/jaudio/performer_lists.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "sequence_export/jaudio/performer.h"

namespace ntdlib::sequence_export::jaudio
{
namespace
{

// The volume of a bus of the mixer that plays a channel at full level (0x804d7918).
constexpr float kMixerLevel = 12000.0f;

// A stopped channel's oscillator falls to 0 in this many sub-frames.
constexpr uint32_t kOscillatorFall = 5;

// The sub-frames from a stop to the end that the DSP reports for a channel whose mixer volumes are 0.
constexpr uint32_t kSilentFall = 2;

} // namespace

NoteLists::NoteLists(uint32_t root_channels)
    : ChannelLists(kGlobal, {.every_manager_steals = true, .move_allocations = false}), root_channels_(root_channels),
      managers_(1)
{
    FillGlobal(kChannels);
}

void NoteLists::OpenTrack(int t, bool root)
{
    const uint32_t manager = ManagerOf(t);
    if (managers_.size() <= manager)
    {
        managers_.resize(manager + 1);
    }
    InitOneShot(manager, root ? root_channels_ : 0);
}

void NoteLists::CloseTrack(int t, int parent)
{
    // 0x801a9c20: FixMoveChannelAll at 0x801a9cec, FixReleaseChannelAll at 0x801a9cf8.
    if (parent < 0)
    {
        FixReleaseAll(ManagerOf(t));
    }
    else
    {
        FixMoveAll(ManagerOf(t), ManagerOf(parent));
    }
}

uint32_t NoteLists::Start(int target, std::size_t c, std::optional<std::size_t>& stopped)
{
    const Taken taken = Take(ManagerOf(target));
    stopped = taken.stopped != ntdlib::jac::kNone ? notes_[taken.stopped] : std::nullopt;
    if (taken.channel != ntdlib::jac::kNone)
    {
        // Play_1shot's start (0x801ab480). A note with a DSP channel goes to the end of the playing list at once.
        ListAddTail(ManagerOf(target), ntdlib::jac::ManagerLists::kActive, taken.channel);
        notes_[taken.channel] = c;
        plays_[taken.channel] = true;
    }

    return taken.channel;
}

void NoteLists::EndNote(uint32_t entry)
{
    End(entry);
    plays_[entry] = false;
}

void Performer::FindListChannel(int t)
{
    if (lists_)
    {
        lists_->FindChannel(t, ChannelsTrack(t), [this](int track) { return TrackAt(track).parent; });
    }
}

void Performer::StartInLists(int t, std::size_t c)
{
    if (!lists_)
    {
        return;
    }

    // The runs of the game's code that show the rule have none of the cases that these approximations name.
    if (std::ranges::count_if(voices_, [](int v) { return v >= 0; }) > kDspChannels)
    {
        Approximate("notes beyond the game's 64 voices kept");
    }
    if (TrackAt(t).open_mode == 4)
    {
        Approximate("notes on a track that shares its parent's voices may stop other notes than in the game");
    }

    std::optional<std::size_t> stopped;
    Channel& ch = channels_[c];
    ch.order = TrackAt(t).note_starts - 1;
    ch.entry = lists_->Start(ChannelsTrack(t), c, stopped);
    if (ch.entry == ntdlib::jac::kNone)
    {
        Approximate("notes beyond the game's 256 channels kept");
    }
    if (stopped)
    {
        out_.channel_stops.push_back({.track = t,
                                      .note = ch.order,
                                      .stopped_track = channels_[*stopped].home,
                                      .stopped_note = channels_[*stopped].order,
                                      .subframe = subframe_});
        StopNote(*stopped);
    }
}

uint32_t Performer::StopFall(const Channel& ch) const
{
    // The oscillator's fall ends the channel, or the fall in the DSP does. The DSP halves the volumes of the buses in
    // each sub-frame (the forced stop, 0x801a12a0) and ends the channel once they are 0. A channel that hasn't played
    // yet has the volumes of its note's start.
    const std::array<float, 2> gains = PanGains(ch);
    const float level = ch.started || ch.silent ? ch.level : ChannelVolume(ch, OscillatorValue(ch, 0));
    const float loudest = level * std::max(gains[0], gains[1]);
    const auto volume = static_cast<uint32_t>(std::clamp(loudest, 0.0f, 1.0f) * kMixerLevel);

    return std::min(kOscillatorFall, kSilentFall + static_cast<uint32_t>(std::bit_width(volume)));
}

void Performer::StopNote(std::size_t c)
{
    Channel& ch = channels_[c];
    const bool heard = Audible(ch);
    ch.stopped = true;
    ch.stop = out_.channel_stops.size() - 1;
    if (!WaveOver(ch))
    {
        // The forced release takes the place of an end of the oscillator that the game hasn't reported yet.
        ch.entry_end.reset();
        std::erase(ending_, c);
    }
    EndInLists(c, StopFall(ch));
    if (ch.midi_id == 0)
    {
        return;
    }

    // A note that stops in the sub-frame of its start plays less than 12.5 ms in the game. It gets no MIDI note.
    if (!ch.started)
    {
        const auto of_note = [&](const TrackEvent& e)
        {
            return (e.kind == EventKind::kNoteOn || e.kind == EventKind::kNoteOff) && e.note == ch.midi_id;
        };
        std::erase_if(out_.tracks[static_cast<std::size_t>(ch.slot)], of_note);
        ch.midi_on = false;
        ch.cut = true;
        return;
    }

    MidiNoteOff(c);
    ch.cut = true;
    const auto sounds = [&](uint8_t part)
    {
        return std::ranges::any_of(voices_,
                                   [&](int v)
                                   {
                                       if (v < 0)
                                       {
                                           return false;
                                       }

                                       const Channel& other = channels_[static_cast<std::size_t>(v)];
                                       return other.midi_id != 0 && other.slot == ch.slot && other.part == part &&
                                              Audible(other);
                                   });
    };
    if (!recorder_.StopPart(out_, Output(ch.home), tick_, ch.part, sounds))
    {
        ch.cut = false;
        if (heard)
        {
            Approximate("immediate channel stop (MIDI release tail remains)");
        }
    }
}

void Performer::ReleaseInLists(std::size_t c)
{
    const Channel& ch = channels_[c];
    if (!lists_ || ch.entry == ntdlib::jac::kNone || !lists_->Has(ch.entry, c))
    {
        return;
    }

    // Stop_1Shot (0x801aa3e0): a channel without a DSP channel ends once more. Jesus1Shot_Update (0x801aa840 to
    // 0x801aa8dc) moves any other to the end of the releasing list when one of its oscillators takes the release. A
    // stopped channel's first oscillator doesn't. In Luigi's Mansion, a track that runs simpleosc 0 and oscroute 0x11
    // gives its notes a second oscillator. Its stopped channels move at their note-offs.
    const auto has = [&ch](std::size_t i)
    {
        return ch.osc_data[i] != nullptr || ch.routed_osc[i];
    };
    if (!lists_->Plays(ch.entry))
    {
        lists_->End(ch.entry);
    }
    else if ((has(0) && !ch.stopped) || has(1))
    {
        lists_->MoveToReleasing(ch.entry);
    }
}

void Performer::ReleaseSlotInLists(int t, uint32_t note_id)
{
    int& slot = TrackAt(t).list_slots[note_id];
    if (slot >= 0)
    {
        ReleaseInLists(static_cast<std::size_t>(slot));
        slot = -1;
    }
}

void Performer::EndInLists(std::size_t c, uint32_t subframes)
{
    Channel& ch = channels_[c];
    if (!lists_ || ch.entry == ntdlib::jac::kNone)
    {
        return;
    }

    const uint64_t end = subframe_ + subframes;
    if (!ch.entry_end)
    {
        ending_.push_back(c);
        ch.entry_end = end;
    }
    ch.entry_end = std::min(*ch.entry_end, end);
}

void Performer::EndEntries()
{
    const auto ended = [this](std::size_t c)
    {
        const Channel& ch = channels_[c];
        if (*ch.entry_end > subframe_)
        {
            return false;
        }

        if (lists_->Has(ch.entry, c) && lists_->Plays(ch.entry))
        {
            lists_->EndNote(ch.entry);
        }
        if (ch.stopped)
        {
            out_.channel_stops[ch.stop].end = subframe_;
        }

        return true;
    };
    std::erase_if(ending_, ended);
}

} // namespace ntdlib::sequence_export::jaudio
