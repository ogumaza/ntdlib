// SPDX-License-Identifier: MIT

// A synthetic game with Amaze Entertainment's module player for tests (amaze/run.h). Its program at 0x02000000 puts the
// data TCM at 0x027C0000, sets the stacks and the IRQ handler, turns on the vertical blank's IRQ, calls the save set-up
// and then, each frame, the loop routine and the wait for the vertical blank. The IRQ handler acknowledges the IRQ,
// sets the BIOS's flags and calls the VBlank's sound work, which calls the tick of player 0. The test writes the tick.
//
// play(number, section) sets up the record at kRecord, from the section's order (order 0 for kTableSection), and
// queues one command. volume(player, keep, level, frames) sets the record's volume, writes IE to kEnabledAtVolume and
// sets kVolumeInterrupt in IE.
// The program also has the shapes of the SDK's routines that the search of a run finds. No game data.

#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/bytes.h"

#include "ntdlib/amaze/game.h"
#include "ntdlib/amaze/run.h"
#include "ntdlib/arm/assembler.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/testing/nds_files.h"

namespace ntdlib::testing::amaze_game
{

using Bytes = std::vector<uint8_t>;

// The program's address, the addresses of the players' list, the player's record, the queued command, the options and
// IE at the volume call, IE and the bit of it that volume sets, the record's byte of the music number, the command of
// play, the loop routine's size (the room of the stub) and the tempo at which play starts a number.
constexpr uint32_t kBase = 0x02000000;
constexpr uint32_t kPlayers = 0x02100000;
constexpr uint32_t kRecord = 0x02100100;
constexpr uint32_t kCommand = 0x02100200;
constexpr uint32_t kOptions = 0x02100300;
constexpr uint32_t kEnabledAtVolume = 0x02100304; // IE at the volume call
constexpr uint32_t kInterruptEnable = 0x04000210;
constexpr uint32_t kVolumeInterrupt = 1 << 13; // the GBA slot's IRQ, which no test raises
constexpr uint32_t kNumberField = 0x1C;
constexpr uint32_t kPlayCommand = 0x0C;
constexpr uint32_t kLoopRoutineSize = 0x100;
constexpr uint32_t kTestTempo = 150;

// The game's row and its image.
struct SyntheticGame
{
    Bytes image;
    amaze::Game game;
};

// Writes the tick routine of the player, tick(player), from its first instruction to its return. The routine calls
// the queue of a command through CallQueue with `queue`.
using TickRoutine = std::function<void(arm::ArmAssembler& a, int queue)>;

// Queues a command: queue(id, a0, a1, a2, a3) with the id and a0 to a2 in r0 to r3 and a3 in r12.
inline void CallQueue(arm::ArmAssembler& a, int queue)
{
    a.Push(1 << 12);
    a.Bl(queue);
    a.Add(13, 13, 4);
}

// The start of a tick routine: pushes r4 and lr, and goes to `done` unless the routine ticks player 0 and the player
// plays. Leaves the player's record in r4.
inline void EnterPlayingTick(arm::ArmAssembler& a, int done)
{
    a.Push(0x4010);
    a.Cmp(0, 0);
    a.B(done, arm::Condition::kNe);
    a.LoadConstant(4, kPlayers);
    a.Ldr(4, 4);
    a.Cmp(4, 0);
    a.B(done, arm::Condition::kEq);
    a.Ldrb(0, 4, amaze::kPlayerState);
    a.Cmp(0, amaze::kPlaying);
    a.B(done, arm::Condition::kNe);
}

// The synthetic game with `tick_routine` as the tick of the player, and `files` in its image.
inline SyntheticGame BuildSyntheticGame(const TickRoutine& tick_routine,
                                        const std::vector<std::pair<std::string, Bytes>>& files = {})
{
    arm::ArmAssembler a(kBase);
    const auto label = [&]
    {
        return a.NewLabel();
    };
    const int irq = label();
    const int main_loop = label();
    const int save_setup = label();
    const int loop_routine = label();
    const int wait = label();
    const int wait_irq = label();
    const int leaf = label();
    const int queue = label();
    const int alloc = label();
    const int push_command = label();
    const int effects_option = label();
    const int music_option = label();
    const int play = label();
    const int volume = label();
    const int tick = label();
    const int vblank_sound = label();
    const int defaults = label();

    // The entry: the data TCM, the stacks, the IRQ handler and the vertical blank's IRQ.
    a.LoadConstant(0, 0x027C000A);
    a.Word(0xEE090F11); // mcr p15, 0, r0, c9, c1, 0
    a.Word(0xEE110F10); // mrc p15, 0, r0, c1, c0, 0
    a.Word(0xE3800801); // orr r0, r0, #0x10000
    a.Word(0xEE010F10); // mcr p15, 0, r0, c1, c0, 0
    a.SetControl(arm::kModeIrq | arm::kIrqsOff | arm::kFiqsOff);
    a.LoadConstant(13, 0x027C3F00);
    a.SetControl(arm::kModeSupervisor | arm::kIrqsOff | arm::kFiqsOff);
    a.LoadConstant(13, 0x027C3E00);
    a.SetControl(arm::kModeSystem | arm::kIrqsOff | arm::kFiqsOff);
    a.LoadConstant(13, 0x027C3D00);
    a.LoadAddress(0, irq);
    a.LoadConstant(1, 0x027C3FFC);
    a.Str(0, 1);
    a.Mov(4, 0x04000000);
    a.Mov(0, 8);
    a.Strh(0, 4, 4); // DISPSTAT: the vertical blank's IRQ
    a.Mov(0, 1);
    a.Str(0, 4, 0x210); // IE
    a.Str(0, 4, 0x208); // IME
    a.SetControl(arm::kModeSystem | arm::kFiqsOff);
    a.Bl(save_setup);
    a.Bind(main_loop);
    a.Bl(loop_routine);
    a.Bl(wait);
    a.B(main_loop);

    a.Bind(irq);
    a.Push(0x4010);
    a.Mov(0, 0x04000000);
    a.Ldr(1, 0, 0x214);
    a.Str(1, 0, 0x214); // IF: acknowledged
    a.LoadConstant(2, 0x027C3FF8);
    a.Ldr(3, 2);
    a.OrrRegister(3, 3, 1);
    a.Str(3, 2); // the BIOS's flags
    a.Bl(vblank_sound);
    a.Pop(0x8010);

    a.Bind(save_setup);
    a.Push(0x4010);
    a.Pop(0x8010);

    // The loop routine, which the stub takes the place of.
    a.Bind(loop_routine);
    const uint32_t loop_start = a.Here();
    a.Push(0x4010);
    while (a.Here() < loop_start + kLoopRoutineSize - 4)
    {
        a.Mov(0, 0);
    }
    a.Pop(0x8010);

    // OS_WaitVBlankIntr: two calls, the first with 1, the second with 1 and 1. The second waits in the BIOS.
    a.Bind(wait);
    a.Push(0x4008);
    a.Mov(0, 1);
    a.Bl(leaf);
    a.Mov(0, 1);
    a.Mov(1, 1);
    a.Bl(wait_irq);
    a.Pop(0x8008);
    a.Bind(wait_irq);
    a.Swi(0x05); // VBlankIntrWait
    a.Bx(14);
    a.Bind(leaf);
    a.Bx(14);

    // The queue of a command, in the SDK's shape: (id, a0, a1, a2), a3 on the stack.
    a.Bind(queue);
    a.Push(0x40F8);
    a.MovRegister(7, 0);
    a.Mov(0, 1);
    a.MovRegister(6, 1);
    a.MovRegister(5, 2);
    a.MovRegister(4, 3);
    a.Bl(alloc);
    a.Cmp(0, 0);
    a.Word(0x08BD80F8); // popeq {r3-r7, pc}
    a.Str(7, 0, 4);
    a.Str(6, 0, 8);
    a.Str(5, 0, 0xC);
    a.Ldr(1, 13, 0x18);
    a.Str(4, 0, 0x10);
    a.Str(1, 0, 0x14);
    a.Bl(push_command);
    a.Pop(0x80F8);
    a.Bind(alloc);
    a.LoadConstant(0, kCommand);
    a.Bx(14);
    a.Bind(push_command);
    a.Bx(14);

    for (const auto& [setter, offset] : {std::pair{effects_option, 0}, std::pair{music_option, 1}})
    {
        a.Bind(setter);
        a.Push(0x4010);
        a.LoadConstant(4, kOptions);
        a.Strb(0, 4, offset);
        a.Pop(0x8010);
    }

    a.Bind(play);
    a.Push(0x4010);
    a.LoadConstant(4, kRecord);
    a.Strb(0, 4, kNumberField);
    const int order = label();
    a.Cmp(1, amaze::kTableSection);
    a.B(order, arm::Condition::kNe);
    a.Mov(1, 0);
    a.Bind(order);
    a.Strb(1, 4, amaze::kPlayerOrder);
    a.Mov(0, 0);
    a.Strb(0, 4, amaze::kPlayerTick);
    a.Mov(0, kTestTempo);
    a.Strb(0, 4, amaze::kPlayerTempo);
    a.Mov(0, amaze::kFullVolume);
    a.Strb(0, 4, amaze::kPlayerVolume);
    a.Mov(0, amaze::kPlaying);
    a.Strb(0, 4, amaze::kPlayerState);
    a.LoadConstant(0, kPlayers);
    a.Str(4, 0);
    a.Mov(12, 0);
    a.Mov(0, kPlayCommand);
    a.Mov(1, 1);
    a.Mov(2, 0);
    a.Mov(3, 0);
    CallQueue(a, queue);
    a.Pop(0x8010);

    a.Bind(volume);
    a.Push(0x4010);
    a.LoadConstant(4, kRecord);
    a.Strb(2, 4, amaze::kPlayerVolume);
    a.LoadConstant(0, kInterruptEnable);
    a.Ldr(0, 0);
    a.LoadConstant(1, kEnabledAtVolume);
    a.Str(0, 1);
    a.Orr(0, 0, kVolumeInterrupt);
    a.LoadConstant(1, kInterruptEnable);
    a.Str(0, 1);
    a.Pop(0x8010);

    a.Bind(vblank_sound);
    a.Push(0x4010);
    a.Mov(0, 0);
    a.Bl(tick);
    a.Pop(0x8010);

    a.Bind(tick);
    tick_routine(a, queue);

    a.Pool();
    a.Bind(defaults);
    for (int i = 0; i < 3; i++)
    {
        a.Word(0); // the text and the options' bytes, written below
    }

    Bytes code = a.Finish();
    const uint32_t defaults_at = a.Address(defaults);
    const Bytes defaults_bytes = {'T', 'E', 'S', 'T', '0', '0', '0', 'A', 0, 0x7F, 0x5F, 0};
    std::copy(defaults_bytes.begin(), defaults_bytes.end(), code.begin() + (defaults_at - kBase));

    const auto routine = [&](int routine_label)
    {
        const uint32_t address = a.Address(routine_label);
        return ntr::GameRoutine{
            .address = address,
            .words = {xsflib::LoadLe32(&code[address - kBase]), xsflib::LoadLe32(&code[address - kBase + 4])}};
    };

    SyntheticGame synthetic;
    synthetic.game = {.code = "ATST",
                      .loop_routine = routine(loop_routine),
                      .loop_routine_size = kLoopRoutineSize,
                      .save_setup = routine(save_setup),
                      .effects_option = routine(effects_option),
                      .music_option = routine(music_option),
                      .option_defaults = defaults_at,
                      .defaults_text = "TEST000A",
                      .play = routine(play),
                      .volume = routine(volume),
                      .tick = routine(tick),
                      .vblank_sound = routine(vblank_sound),
                      .players = kPlayers};

    nds_files::Image spec;
    spec.arm9 = std::move(code);
    spec.arm7 = {};
    spec.files = files;
    for (const uint32_t word : {0xEF060000u, 0xEAFFFFFDu}) // halt, then back to the halt
    {
        xsflib::AppendLe32(spec.arm7, word);
    }
    synthetic.image = nds_files::BuildImage(spec).first;

    return synthetic;
}

} // namespace ntdlib::testing::amaze_game
