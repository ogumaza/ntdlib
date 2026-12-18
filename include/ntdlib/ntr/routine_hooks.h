// SPDX-License-Identifier: MIT

// Hooks at the entries of a game's ARM9 routines on ntr::Machine. An SWI takes the place of each hooked routine's first
// instruction, a push. In ARM code that is an STMDB SP! without the SP and the PC. In Thumb code it is a PUSH of low
// registers, with or without the LR. The SWI's handler (Machine::on_arm9_swi) then pushes the registers as the
// instruction does, and the routine goes on from its second instruction with r0 to r3 and the LR of its entry. Apply
// puts each SWI in place wherever the memory contains the push, so a hook follows code that the boot unpacks or an
// overlay that loads again. Another overlay that contains the same push at the address gets the SWI too.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ntdlib/arm/cpu.h"
#include "ntdlib/ntr/machine.h"

namespace ntdlib::ntr
{

class RoutineHooks
{
public:
    // The SWI comment of the first ARM hook. Each further ARM hook takes the next comment.
    static constexpr uint32_t kFirstComment = 0xC0DE00;

    // The SWI comment of the first Thumb hook, whose comment has 8 bits. Each further Thumb hook takes the next
    // comment, up to 0xFF. The BIOS's SWIs are below it.
    static constexpr uint32_t kFirstThumbComment = 0xE0;

    // Hooks the routine at `address`, whose first instruction is `push`: an ARM routine at an even address, or a Thumb
    // routine at an odd address, with the push in the low 16 bits. Returns the hook's number, from 0 in the order of
    // the calls. Throws std::invalid_argument when `push` isn't a push that a hook can replace, and std::length_error
    // when every Thumb comment is taken.
    std::size_t Add(uint32_t address, uint32_t push);

    // Puts each hook's SWI in place of its push where the memory of the ARM9 contains the push.
    void Apply(Machine& machine) const;

    // For Machine::on_arm9_swi: the hook of the SWI with `comment` that the ARM9 runs, in ARM or Thumb code, once its
    // handler has pushed the registers of the push that the SWI replaced. Nothing for any other SWI, which the handler
    // leaves alone.
    std::optional<std::size_t> Enter(arm::Cpu& cpu, uint32_t comment) const;

    // The address of hook `hook`, odd for a Thumb routine.
    uint32_t Address(std::size_t hook) const;

private:
    struct Hook
    {
        uint32_t address = 0;
        uint32_t push = 0;
        uint32_t comment = 0;
        uint32_t registers = 0; // the registers that the push stores, a bit for each
    };

    std::vector<Hook> hooks_;
    std::vector<std::size_t> arm_hooks_;   // by comment from kFirstComment
    std::vector<std::size_t> thumb_hooks_; // by comment from kFirstThumbComment
};

} // namespace ntdlib::ntr
