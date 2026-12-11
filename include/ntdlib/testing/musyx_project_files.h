// SPDX-License-Identifier: MIT

// A builder of MusyX project files for tests (ntdlib/musyx/project.h), in MusyX 2's big-endian layout for the
// GameCube. A group starts with a header of 0x28 bytes: the offset of the next group, the group's ID and type in
// halves, then the offsets of its lists of macros (+0x08), samples (+0x0C), tables (+0x10), keymaps (+0x14) and layers
// (+0x18). A song group gives the offsets of its pages (+0x1C), its drum pages (+0x20) and its MIDI setups (+0x24). An
// effects group gives the offset of its table of effects at +0x1C. Every offset counts from the file's start, and an
// offset of 0 gives an empty list. The groups follow each other on 4-byte boundaries, and a word 0xFFFFFFFF ends them.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ntdlib/testing/big_endian_bytes.h"

namespace ntdlib::testing::musyx_project_files
{

// A page of a song group: its object, priority, most voices and program.
struct Page
{
    uint16_t object = 0;
    uint8_t priority = 0;
    uint8_t max_voices = 0;
    uint8_t program = 0;
};

// The settings of one channel in a MIDI setup: program, volume, pan, reverb and chorus.
using Channel = std::array<uint8_t, 5>;

// A song's MIDI setup.
struct Setup
{
    uint16_t song = 0;
    std::array<Channel, 16> channels{};
};

// A setup whose channels all have MIDI's defaults: program 0, volume 127, pan 64, no sends.
inline Setup DefaultSetup(uint16_t song)
{
    Setup setup{.song = song};
    setup.channels.fill({0, 127, 64, 0, 0});

    return setup;
}

// A row of an effects group's table: the effect's ID, its object, its most voices, priority, volume, pan, key and
// volume group.
struct EffectRow
{
    uint16_t id = 0;
    uint16_t object = 0;
    uint8_t max_voices = 1;
    uint8_t priority = 0;
    uint8_t volume = 127;
    uint8_t pan = 64;
    uint8_t key = 60;
    uint8_t volume_group = 0;
};

// A group. Each list of IDs holds its entries as the file gives them, without the end marker 0xFFFF: an entry with bit
// 15 set starts a range up to the next entry. An empty list gets the offset 0. The pages get the end marker, a page
// whose program is 0xFF. The MIDI setups run to the group's end.
struct Group
{
    uint16_t id = 0;
    bool effects = false;
    std::vector<uint16_t> macros, samples, tables, keymaps, layers;
    std::vector<Page> pages, drum_pages;
    std::vector<Setup> setups;
    std::vector<EffectRow> effect_rows;
};

// A project file of `groups`, in that order. Each list follows its group's header, in the order of the header's
// offsets.
inline std::vector<uint8_t> Project(const std::vector<Group>& groups)
{
    constexpr std::size_t kHeader = 0x28;

    BigEndianBytes b;
    for (const Group& group : groups)
    {
        const std::size_t start = b.Size();
        b.PadTo(start + kHeader);
        b.Put16(start + 4, group.id);
        b.Put16(start + 6, group.effects ? 1 : 0);
        const auto ids = [&](std::size_t field, const std::vector<uint16_t>& list)
        {
            if (!list.empty())
            {
                b.Put32(start + field, static_cast<uint32_t>(b.Size()));
                for (const uint16_t entry : list)
                {
                    b.U16(entry);
                }
                b.U16(0xFFFF);
            }
        };
        const auto pages = [&](std::size_t field, const std::vector<Page>& list)
        {
            if (!list.empty())
            {
                b.Put32(start + field, static_cast<uint32_t>(b.Size()));
                for (const Page& page : list)
                {
                    b.U16(page.object).U8(page.priority).U8(page.max_voices).U8(page.program).U8(0);
                }
                b.U16(0).U8(0).U8(0).U8(0xFF).U8(0);
            }
        };

        ids(0x08, group.macros);
        ids(0x0C, group.samples);
        ids(0x10, group.tables);
        ids(0x14, group.keymaps);
        ids(0x18, group.layers);
        if (group.effects)
        {
            b.Put32(start + 0x1C, static_cast<uint32_t>(b.Size()));
            b.U16(static_cast<uint32_t>(group.effect_rows.size())).U16(0);
            for (const EffectRow& row : group.effect_rows)
            {
                b.U16(row.id).U16(row.object).U8(row.max_voices).U8(row.priority).U8(row.volume).U8(row.pan);
                b.U8(row.key).U8(row.volume_group);
            }
        }
        else
        {
            pages(0x1C, group.pages);
            pages(0x20, group.drum_pages);
            if (!group.setups.empty())
            {
                b.Put32(start + 0x24, static_cast<uint32_t>(b.Size()));
                for (const Setup& setup : group.setups)
                {
                    b.U16(setup.song).U16(0);
                    for (const Channel& channel : setup.channels)
                    {
                        for (const uint8_t value : channel)
                        {
                            b.U8(value);
                        }
                    }
                }
            }
        }

        b.Align(4);
        b.Put32(start, static_cast<uint32_t>(b.Size()));
    }
    b.U32(0xFFFFFFFF);

    return b.Data();
}

} // namespace ntdlib::testing::musyx_project_files
