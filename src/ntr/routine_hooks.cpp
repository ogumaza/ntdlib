// SPDX-License-Identifier: MIT

#include "ntdlib/ntr/routine_hooks.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

#include "ntdlib/arm/cpu.h"
#include "ntdlib/ntr/machine.h"

namespace ntdlib::ntr
{

namespace
{

constexpr uint32_t kSwiOpcode = 0xEF000000;        // an ARM SWI, always, with its comment in the low 24 bits
constexpr uint32_t kPushOpcode = 0xE92D0000;       // an ARM STMDB SP!, always
constexpr uint32_t kPushOpcodeBits = 0xFFFF0000;   // the bits of the push's opcode
constexpr uint32_t kPushRegisterBits = 0x0000FFFF; // the registers that the push stores
constexpr uint32_t kPushBadRegisters = 0xA000;     // the SP and the PC, which a hooked push may not store
constexpr uint32_t kThumbSwiOpcode = 0xDF00;       // a Thumb SWI, with its comment in the low 8 bits
constexpr uint32_t kThumbPushOpcode = 0xB400;      // a Thumb PUSH
constexpr uint32_t kThumbPushOpcodeBits = 0xFE00;  // the bits of the Thumb push's opcode
constexpr uint32_t kThumbPushLowBits = 0x00FF;     // the low registers that the Thumb push stores
constexpr uint32_t kThumbPushLr = 0x0100;          // the Thumb push's bit of the LR
constexpr uint32_t kThumbCommentEnd = 0x100;
constexpr int kSp = 13;
constexpr int kLr = 14;
constexpr int kRegisters = 16;

// The registers that `push` stores, or nothing for a push that a hook can't replace.
std::optional<uint32_t> PushRegisters(bool thumb, uint32_t push)
{
    if (thumb)
    {
        if ((push & ~0xFFFFu) != 0 || (push & kThumbPushOpcodeBits) != kThumbPushOpcode ||
            (push & (kThumbPushLowBits | kThumbPushLr)) == 0)
        {
            return std::nullopt;
        }

        return (push & kThumbPushLowBits) | ((push & kThumbPushLr) != 0 ? 1u << kLr : 0);
    }

    if ((push & kPushOpcodeBits) != kPushOpcode || (push & kPushBadRegisters) != 0)
    {
        return std::nullopt;
    }

    return push & kPushRegisterBits;
}

} // namespace

std::size_t RoutineHooks::Add(uint32_t address, uint32_t push)
{
    const bool thumb = (address & 1) != 0;
    const std::optional<uint32_t> registers = PushRegisters(thumb, push);
    if (!registers)
    {
        throw std::invalid_argument("a hooked routine must start with a push without the SP and the PC");
    }

    std::vector<std::size_t>& by_comment = thumb ? thumb_hooks_ : arm_hooks_;
    const uint32_t first = thumb ? kFirstThumbComment : kFirstComment;
    if (thumb && first + by_comment.size() >= kThumbCommentEnd)
    {
        throw std::length_error("every SWI comment of a Thumb hook is taken");
    }

    const uint32_t comment = first + static_cast<uint32_t>(by_comment.size());
    by_comment.push_back(hooks_.size());
    hooks_.push_back({.address = address, .push = push, .comment = comment, .registers = *registers});

    return hooks_.size() - 1;
}

void RoutineHooks::Apply(Machine& machine) const
{
    arm::Cpu& cpu = machine.Arm9();
    bool stored = false;
    for (const Hook& hook : hooks_)
    {
        const bool thumb = (hook.address & 1) != 0;
        const uint32_t at = hook.address & ~1u;
        const int size = thumb ? 2 : 4;
        if (cpu.Load(at, size) == hook.push)
        {
            cpu.Store(at, size, (thumb ? kThumbSwiOpcode : kSwiOpcode) | hook.comment);
            stored = true;
        }
    }

    if (stored)
    {
        cpu.InvalidatePages();
    }
}

std::optional<std::size_t> RoutineHooks::Enter(arm::Cpu& cpu, uint32_t comment) const
{
    const bool thumb = (cpu.Cpsr() & arm::psr::kT) != 0;
    const std::vector<std::size_t>& by_comment = thumb ? thumb_hooks_ : arm_hooks_;
    const uint32_t first = thumb ? kFirstThumbComment : kFirstComment;
    if (comment < first || comment - first >= by_comment.size())
    {
        return std::nullopt;
    }

    // The push: the registers in order, the lowest at the lowest address.
    const std::size_t hook = by_comment[comment - first];
    const uint32_t registers = hooks_[hook].registers;
    uint32_t sp = cpu.Reg(kSp) - 4 * static_cast<uint32_t>(std::popcount(registers));
    cpu.SetReg(kSp, sp);
    for (int r = 0; r < kRegisters; r++)
    {
        if ((registers & 1u << r) != 0)
        {
            cpu.Store(sp, 4, cpu.Reg(r));
            sp += 4;
        }
    }

    return hook;
}

uint32_t RoutineHooks::Address(std::size_t hook) const
{
    return hooks_.at(hook).address;
}

} // namespace ntdlib::ntr
