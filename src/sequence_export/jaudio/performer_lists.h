// SPDX-License-Identifier: MIT

// The channel managers of the C JAudio's tracks (ntdlib::jac::ChannelLists), for the notes of the JAudio performer. A
// track has a manager. A list entry is one of the library's 256 channels. It maps to the performer's channel that plays
// its note.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ntdlib/jac/channel_lists.h"
#include "sequence_export/jaudio/performer_records.h"

namespace ntdlib::sequence_export::jaudio
{

class NoteLists final : public ntdlib::jac::ChannelLists
{
public:
    // `root_channels` is the number of channels that a root track takes (SequenceSound::root_channels).
    explicit NoteLists(uint32_t root_channels);

    // The set-up of track `t`'s manager. A track without a parent takes the root's channels, any other takes none.
    void OpenTrack(int t, bool root);

    // The end of track `t`: its channels go to the manager of its parent, or to the global manager without one.
    void CloseTrack(int t, int parent);

    // A tick of track `t`, before its commands.
    void Tick(int t, int parent)
    {
        GiveBack(ManagerOf(t), ManagerOf(parent));
    }

    // The search of a note on track `t` for a free channel. The note plays on the manager of track `target`.
    template <typename ParentOf>
    void FindChannel(int t, int target, ParentOf parent_of)
    {
        const auto parent_manager = [&](uint32_t manager)
        {
            const int parent = parent_of(static_cast<int>(manager) - 1);
            return parent < 0 ? ntdlib::jac::kNone : ManagerOf(parent);
        };
        Borrow(ManagerOf(t), ManagerOf(target), parent_manager);
    }

    // A channel for the note of the performer's channel `c`, on the manager of track `target`, and its place among the
    // playing channels. Returns the entry, or kNone with the global manager empty. Sets `stopped` to the performer's
    // channel whose note stops for it, if one does.
    uint32_t Start(int target, std::size_t c, std::optional<std::size_t>& stopped);

    // True if entry `entry` still has the note of the performer's channel `c`.
    bool Has(uint32_t entry, std::size_t c) const
    {
        return notes_[entry] == c;
    }

    // True from the start of the entry's note to the end of its channel.
    bool Plays(uint32_t entry) const
    {
        return plays_[entry];
    }

    // The end of the entry's channel.
    void EndNote(uint32_t entry);

private:
    static constexpr std::size_t kChannels = 256;
    static constexpr uint32_t kGlobal = 0;

    static uint32_t ManagerOf(int t)
    {
        return static_cast<uint32_t>(t) + 1;
    }

    ntdlib::jac::ListChannel& ChannelAt(uint32_t channel) override
    {
        return channels_[channel];
    }

    const ntdlib::jac::ListChannel& ChannelAt(uint32_t channel) const override
    {
        return channels_[channel];
    }

    ntdlib::jac::ManagerLists& ManagerAt(uint32_t manager) override
    {
        return managers_[manager];
    }

    const ntdlib::jac::ManagerLists& ManagerAt(uint32_t manager) const override
    {
        return managers_[manager];
    }

    void InitManager(uint32_t manager) override
    {
        managers_[manager] = {};
    }

    // The performer's channels don't wait for a DSP channel.
    bool LeaveQueue(uint32_t) override
    {
        return false;
    }

    uint32_t root_channels_;
    std::array<ntdlib::jac::ListChannel, kChannels> channels_;
    std::array<std::optional<std::size_t>, kChannels> notes_; // the performer's channel of each entry's last note
    std::array<bool, kChannels> plays_{};
    std::vector<ntdlib::jac::ManagerLists> managers_; // the global manager, then each track's
};

} // namespace ntdlib::sequence_export::jaudio
