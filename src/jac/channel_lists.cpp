// SPDX-License-Identifier: MIT

#include "ntdlib/jac/channel_lists.h"

#include <cstdint>

namespace ntdlib::jac
{

ChannelLists::ChannelLists(uint32_t global, const ChannelListRules& rules) : global_(global), rules_(rules)
{
}

void ChannelLists::FillGlobal(uint32_t channels)
{
    for (uint32_t channel = 0; channel < channels; channel++)
    {
        ListAdd(global_, ManagerLists::kFree, channel);
        ChannelAt(channel).manager = global_;
    }
    ManagerAt(global_).count = channels;
}

void ChannelLists::InitOneShot(uint32_t manager, uint32_t count)
{
    // Init_1shot (0x2783c0 in main, 0x801aa380 in Luigi's Mansion's main.dol).
    if (ManagerAt(manager).count != 0)
    {
        FixReleaseAll(manager);
    }
    InitManager(manager);
    FixAlloc(manager, count);
    ManagerAt(manager).stealing = count != 0 || rules_.every_manager_steals;
}

uint32_t ChannelLists::FixAlloc(uint32_t manager, uint32_t count)
{
    // FixAllocChannel (0x274370 in main): up to `count` channels from the global manager's free list.
    uint32_t moved = 0;
    while (moved < count)
    {
        const uint32_t channel = ListGet(global_, ManagerLists::kFree);
        if (channel == kNone)
        {
            break;
        }

        ListAdd(manager, ManagerLists::kFree, channel);
        ChannelAt(channel).manager = manager;
        moved++;
    }

    ManagerAt(manager).count += moved;
    ManagerAt(global_).count -= moved;

    return moved;
}

void ChannelLists::FixRelease(uint32_t channel)
{
    // FixReleaseChannel (0x2743e0 in main): into the global manager's free list. The game doesn't cut the channel
    // from its list first.
    ListChannel& c = ChannelAt(channel);
    ListAdd(global_, ManagerLists::kFree, channel);
    ManagerAt(c.manager).count--;
    ManagerAt(global_).count++;
    c.manager = global_;
}

void ChannelLists::FixReleaseAll(uint32_t manager)
{
    // FixReleaseChannelAll (0x274430 in main). The game never ends the move of the global manager onto itself.
    if (manager == global_)
    {
        return;
    }

    FixMove(manager, global_);
    ManagerAt(global_).count += ManagerAt(manager).count;
    ManagerAt(manager).count = 0;
}

void ChannelLists::FixMoveAll(uint32_t from, uint32_t to)
{
    // FixMoveChannelAll (0x2745e0 in main).
    if (from == to)
    {
        return;
    }

    FixMove(from, to);
    ManagerAt(to).count += ManagerAt(from).count;
    ManagerAt(from).count = 0;
    if (rules_.move_allocations)
    {
        ManagerAt(to).allocations += ManagerAt(from).allocations;
        ManagerAt(from).allocations = 0;
    }
}

void ChannelLists::FixMove(uint32_t from, uint32_t to)
{
    // Each list's channels in turn, each at the head of the same list of `to`. A channel that plays or releases is
    // marked as moved. A waiting channel that holds a slot of the queue loses the slot and goes into the free list.
    for (uint8_t list = ManagerLists::kFree; list < ManagerLists::kLists; list++)
    {
        for (uint32_t channel = ListGet(from, list); channel != kNone; channel = ListGet(from, list))
        {
            ListChannel& c = ChannelAt(channel);
            c.manager = to;
            if (list == ManagerLists::kActive || list == ManagerLists::kReleasing)
            {
                c.moved = true;
            }

            const bool queued = list == ManagerLists::kWaiting && LeaveQueue(channel);
            ListAdd(to, queued ? uint8_t{ManagerLists::kFree} : list, channel);
        }
    }
}

uint32_t ChannelLists::ListCount(uint32_t manager, uint8_t list) const
{
    // List_CountChannel (0x274270 in main).
    uint32_t count = 0;
    for (uint32_t channel = ManagerAt(manager).lists[list]; channel != kNone; channel = ChannelAt(channel).next)
    {
        count++;
    }

    return count;
}

int32_t ChannelLists::ListCut(uint32_t channel)
{
    // List_CutChannel (0x2742a0 in main). The game reads through a null list and crashes. The model gives -1.
    ListChannel& c = ChannelAt(channel);
    if (c.list_manager == kNone)
    {
        return -1;
    }

    uint32_t& head = ManagerAt(c.list_manager).lists[c.list];
    if (head == channel)
    {
        head = c.next;
        c.list_manager = kNone;
        return 0;
    }

    int32_t place = 0;
    for (uint32_t before = head; before != kNone; before = ChannelAt(before).next)
    {
        place++;
        if (ChannelAt(before).next == channel)
        {
            ChannelAt(before).next = c.next;
            c.list_manager = kNone;
            return place;
        }
    }

    return -1;
}

uint32_t ChannelLists::ListGet(uint32_t manager, uint8_t list)
{
    // List_GetChannel (0x274300 in main).
    uint32_t& head = ManagerAt(manager).lists[list];
    const uint32_t channel = head;
    if (channel != kNone)
    {
        head = ChannelAt(channel).next;
        ChannelAt(channel).list_manager = kNone;
    }

    return channel;
}

void ChannelLists::ListAddTail(uint32_t manager, uint8_t list, uint32_t channel)
{
    // List_AddChannelTail (0x274320 in main).
    ListChannel& c = ChannelAt(channel);
    c.list_manager = manager;
    c.list = list;
    uint32_t& head = ManagerAt(manager).lists[list];
    if (head == kNone)
    {
        head = channel;
    }
    else
    {
        uint32_t last = head;
        while (ChannelAt(last).next != kNone)
        {
            last = ChannelAt(last).next;
        }
        ChannelAt(last).next = channel;
    }
    c.next = kNone;
}

void ChannelLists::ListAdd(uint32_t manager, uint8_t list, uint32_t channel)
{
    // List_AddChannel (0x274350 in main).
    ListChannel& c = ChannelAt(channel);
    uint32_t& head = ManagerAt(manager).lists[list];
    c.list_manager = manager;
    c.list = list;
    c.next = head;
    head = channel;
}

void ChannelLists::Move(uint32_t from, uint32_t list, uint32_t to)
{
    const uint32_t channel = ListGet(from, ManagerLists::kFree);
    if (channel == kNone)
    {
        return;
    }

    ManagerAt(from).count--;
    ListAdd(list, ManagerLists::kFree, channel);
    ManagerAt(to).count++;
    ChannelAt(channel).manager = to;
}

void ChannelLists::GiveBack(uint32_t manager, uint32_t parent)
{
    if (ManagerAt(manager).count != 0)
    {
        Move(manager, parent, parent);
    }
}

ChannelLists::Taken ChannelLists::Take(uint32_t manager)
{
    // Get_LogicalChannel (0x279330 in main, 0x801ab5a0 in Luigi's Mansion's main.dol).
    Taken taken{.channel = ListGet(manager, ManagerLists::kFree)};
    if (taken.channel != kNone || FixAlloc(manager, 1) == 0)
    {
        return taken;
    }

    ManagerLists& m = ManagerAt(manager);
    m.allocations++;
    taken.channel = ListGet(manager, ManagerLists::kFree);
    if (!m.stealing)
    {
        return taken;
    }

    taken.stopped = ListGet(manager, ManagerLists::kReleasing);
    if (taken.stopped == kNone)
    {
        taken.stopped = ListGet(manager, ManagerLists::kActive);
    }
    if (taken.stopped != kNone)
    {
        ListAdd(manager, ManagerLists::kWaiting, taken.stopped);
    }

    return taken;
}

bool ChannelLists::MoveToReleasing(uint32_t channel)
{
    if (ListCut(channel) == -1)
    {
        return false;
    }

    ListAddTail(ChannelAt(channel).manager, ManagerLists::kReleasing, channel);

    return true;
}

void ChannelLists::MoveToFree(uint32_t channel)
{
    if (ListCut(channel) != -1)
    {
        ListAdd(ChannelAt(channel).manager, ManagerLists::kFree, channel);
    }
}

bool ChannelLists::End(uint32_t channel)
{
    const uint32_t manager = ChannelAt(channel).manager;
    if (ListCut(channel) == -1)
    {
        return false;
    }

    ManagerLists& m = ManagerAt(manager);
    if (m.allocations != 0)
    {
        m.allocations--;
        FixRelease(channel);
    }
    else
    {
        ListAdd(manager, ManagerLists::kFree, channel);
    }

    return true;
}

} // namespace ntdlib::jac
