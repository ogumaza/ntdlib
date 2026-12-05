// SPDX-License-Identifier: MIT

// The channel managers of the C JAudio (driverinterface): which channels each manager has, the four lists that it keeps
// them in, and the rules that move a channel from one list or manager to another. Each track has a manager. The global
// manager has the channels that no track has. A note takes a free channel of its track's manager, or of the nearest
// manager above it that has one. Without a free channel, the note takes one from the global manager. The track's
// manager may then stop the note of another channel.
//
// The class contains no state of the DSP, of the oscillators or of the notes' levels. Its users store the channels and
// the managers. The channels and the managers refer to one another by index. kNone stands for the game's null pointer.
// The addresses are in the main of Pikmin's Switch port, unless the text names another game's main.dol.

#pragma once

#include <array>
#include <cstdint>

namespace ntdlib::jac
{

constexpr uint32_t kNone = 0xffffffff;

// The part of a channel manager that the lists use.
struct ManagerLists
{
    enum List : uint8_t
    {
        kFree = 0,
        kActive = 1,
        kReleasing = 2,
        kWaiting = 3,
        kLists = 4,
    };

    uint32_t count = 0;       // the channels that the manager has
    uint32_t allocations = 0; // the channels that it took from the global manager for its notes
    std::array<uint32_t, kLists> lists{kNone, kNone, kNone, kNone}; // each list's first channel
    bool stealing = true; // a note may take a channel that plays or releases when the manager has none free
};

// The part of a channel that the lists use.
struct ListChannel
{
    uint32_t manager = kNone;
    uint32_t list_manager = kNone; // the list that contains the channel: its manager and the list, or kNone
    uint8_t list = ManagerLists::kFree;
    uint32_t next = kNone; // the next channel of the list

    // The channel moved to the global manager or to another track's while it played or released
    // (FixReleaseChannelAll and FixMoveChannelAll). UpdateJcToDSP then writes only the mixers' targets and the pitch.
    bool moved = false;
};

// The rules in which the games' builds of the library differ.
struct ChannelListRules
{
    // Whether a manager without channels stops notes too. In Pikmin, Init_1shot (0x2783c0) sets a flag of the manager
    // only for a count above 0, and Get_LogicalChannel stops nothing without the flag (0x80015760 to 0x80015768 in the
    // GameCube's main.dol). Get_LogicalChannel in Luigi's Mansion reads no flag (0x801ab5fc to 0x801ab684).
    bool every_manager_steals = false;

    // Whether a note looks for a free channel in the managers of all the tracks above its track, as in Luigi's Mansion
    // (0x801a8d08 to 0x801a8d44), or only in the manager of its parent, as in Super Mario Sunshine (0x8031a884 to
    // 0x8031a8c0).
    bool every_ancestor = true;

    // Whether FixMoveChannelAll gives a closed track's allocations to the manager that takes its channels, as Pikmin
    // does on the Switch. In Luigi's Mansion it moves the lists and adds the count (0x8019fa60 to 0x8019fb20), and the
    // allocations stay with the closed track.
    bool move_allocations = true;
};

class ChannelLists
{
public:
    // What Get_LogicalChannel gives a note: its channel, and the channel whose note stops for it. kNone for none.
    struct Taken
    {
        uint32_t channel = kNone;
        uint32_t stopped = kNone;
    };

    // `global` is the index of the global manager.
    explicit ChannelLists(uint32_t global, const ChannelListRules& rules = {});
    virtual ~ChannelLists() = default;

    // The managers (Init_1shot, FixAllocChannel, FixReleaseChannel, FixReleaseChannelAll and FixMoveChannelAll).
    // Init_1shot gives a manager `count` channels, and sets whether its notes stop others (ChannelListRules).
    void InitOneShot(uint32_t manager, uint32_t count);
    uint32_t FixAlloc(uint32_t manager, uint32_t count);
    void FixRelease(uint32_t channel);
    void FixReleaseAll(uint32_t manager);
    void FixMoveAll(uint32_t from, uint32_t to);

    // The lists (List_CountChannel, List_CutChannel, List_GetChannel, List_AddChannelTail and List_AddChannel).
    // ListCut gives the channel's place in its list, or -1 when it is in no list.
    uint32_t ListCount(uint32_t manager, uint8_t list) const;
    int32_t ListCut(uint32_t channel);
    uint32_t ListGet(uint32_t manager, uint8_t list);
    void ListAddTail(uint32_t manager, uint8_t list, uint32_t channel);
    void ListAdd(uint32_t manager, uint8_t list, uint32_t channel);

    // A tick of a track (Jam_SeqmainNote): manager `manager` gives one of its free channels back to `parent`, the
    // manager of the track above.
    void GiveBack(uint32_t manager, uint32_t parent);

    // The start of a note on track `track` that plays on manager `target` (NoteON): the search for a free channel, in
    // the track's manager and then in those of the tracks above. A channel found in a manager other than `target` goes
    // to the track's free list and counts in `target`. `parent_of(track)` gives the track above, or kNone.
    template <typename ParentOf>
    void Borrow(uint32_t track, uint32_t target, ParentOf parent_of)
    {
        uint32_t from = track;
        uint32_t up = parent_of(track);
        while (!HasFree(from))
        {
            if (up == kNone || (from != track && !rules_.every_ancestor))
            {
                from = track;
                break;
            }

            from = up;
            up = parent_of(up);
        }

        if (from != target)
        {
            Move(from, track, target);
        }
    }

    // A channel for a note on manager `manager` (Get_LogicalChannel): its first free one, or one more from the global
    // manager. A manager whose notes stop others then takes its first releasing channel, or else its first playing one,
    // and moves it to its waiting list. The caller stops that channel's note. With the global manager empty, the note
    // gets no channel and stops none.
    Taken Take(uint32_t manager);

    // The release of a channel's note: the channel moves to the end of its manager's releasing list. False if no list
    // contains it.
    bool MoveToReleasing(uint32_t channel);

    // Moves a channel to the head of its manager's free list. A channel that is in no list stays out.
    void MoveToFree(uint32_t channel);

    // The end of a channel's note (Jesus1Shot_Update, 0x278500): the channel goes back to the global manager while its
    // manager counts channels from there, and to its manager's free list otherwise. False if no list contains it.
    bool End(uint32_t channel);

protected:
    ChannelLists(const ChannelLists&) = default;
    ChannelLists& operator=(const ChannelLists&) = default;

    virtual ListChannel& ChannelAt(uint32_t channel) = 0;
    virtual const ListChannel& ChannelAt(uint32_t channel) const = 0;
    virtual ManagerLists& ManagerAt(uint32_t manager) = 0;
    virtual const ManagerLists& ManagerAt(uint32_t manager) const = 0;

    // Sets a manager to its first state (InitJcs).
    virtual void InitManager(uint32_t manager) = 0;

    // Takes a channel out of the queue of the channels that wait for a DSP channel. False if it isn't there.
    virtual bool LeaveQueue(uint32_t channel) = 0;

    // Puts channels 0 to `channels` - 1 in the global manager's free list, the last one first (InitGlobalChannel).
    void FillGlobal(uint32_t channels);

private:
    bool HasFree(uint32_t manager) const
    {
        const ManagerLists& m = ManagerAt(manager);

        return m.count != 0 && m.lists[ManagerLists::kFree] != kNone;
    }

    // Moves the first free channel of manager `from`, if it has one, to the free list of manager `list`. The channel
    // then belongs to manager `to`.
    void Move(uint32_t from, uint32_t list, uint32_t to);

    void FixMove(uint32_t from, uint32_t to);

    uint32_t global_;
    ChannelListRules rules_;
};

} // namespace ntdlib::jac
