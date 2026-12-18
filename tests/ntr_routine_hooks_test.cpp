// SPDX-License-Identifier: MIT

// Tests of the hooks at the entries of ARM9 routines (ntdlib/ntr/routine_hooks.h), on a cartridge image whose ARM9
// binary contains an ARM routine and a Thumb routine. Each routine starts with a push and ends with the pop of the same
// registers, so a call returns its sum only when the hook pushed the registers as the push does. The encodings follow
// the ARM Architecture Reference Manual, worked out by hand.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

#include "seqlib/testing/check.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/arm/cpu.h"
#include "ntdlib/ntr/machine.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/routine_hooks.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/testing/nds_files.h"

namespace
{

namespace nds_files = ntdlib::testing::nds_files;
namespace ntr = ntdlib::ntr;
using seqlib::testing::Throws;
using xsflib::testing::Check;

constexpr uint32_t kBase = 0x02000000;
constexpr uint32_t kArmRoutine = kBase + 0x10;
constexpr uint32_t kThumbRoutine = kBase + 0x20;
constexpr uint32_t kStack = 0x02300000;

constexpr uint32_t kArmPush = 0xE92D4010;    // push {r4, lr}
constexpr uint16_t kThumbPush = 0xB510;      // push {r4, lr}
constexpr uint32_t kArmBadPush = 0xE92DA000; // push {sp, pc}

// The ARM9 binary: a branch to itself at the entry, then the ARM routine r0 + r1 + 1 and the Thumb routine r0 + r1.
std::vector<uint8_t> Arm9Binary()
{
    std::vector<uint8_t> code;
    for (const uint32_t word : {0xEAFFFFFEu, 0u, 0u, 0u})
    {
        xsflib::AppendLe32(code, word); // b . and padding to the ARM routine
    }

    for (const uint32_t word : {kArmPush, 0xE0804001u, 0xE2840001u, 0xE8BD8010u})
    {
        xsflib::AppendLe32(code, word); // push {r4, lr}; add r4, r0, r1; add r0, r4, #1; pop {r4, pc}
    }

    for (const uint16_t half : {kThumbPush, uint16_t{0x1840}, uint16_t{0xBD10}, uint16_t{0}})
    {
        xsflib::AppendLe16(code, half); // push {r4, lr}; adds r0, r0, r1; pop {r4, pc}
    }

    return code;
}

std::vector<uint8_t> Image()
{
    nds_files::Image spec;
    spec.arm9 = Arm9Binary();
    spec.arm7 = {};
    for (const uint32_t word : {0xEF060000u, 0xEAFFFFFDu}) // halt, then back to the halt
    {
        xsflib::AppendLe32(spec.arm7, word);
    }

    return nds_files::BuildImage(spec).first;
}

// The hooks replace each routine's push with an SWI, push its registers and let the routine go on, in ARM and in Thumb
// code.
void TestHooksPushAndGoOn()
{
    const std::vector<uint8_t> image = Image();
    const ntr::Rom rom = ntr::Rom::Parse(image);
    ntr::Machine machine(rom);
    ntr::RoutineHooks hooks;
    const std::size_t arm_hook = hooks.Add(kArmRoutine, kArmPush);
    const std::size_t thumb_hook = hooks.Add(kThumbRoutine | 1, kThumbPush);
    std::vector<std::size_t> entered;
    machine.on_arm9_swi = [&](ntdlib::arm::Cpu& cpu, uint32_t comment)
    {
        const std::optional<std::size_t> hook = hooks.Enter(cpu, comment);
        if (hook)
        {
            entered.push_back(*hook);
        }
        return hook.has_value();
    };

    hooks.Apply(machine);
    ntdlib::arm::Cpu& cpu = machine.Arm9();
    const bool other_swi = hooks.Enter(cpu, 0x05).has_value();
    const uint32_t arm_swi = cpu.Load(kArmRoutine, 4);
    const uint32_t thumb_swi = cpu.Load(kThumbRoutine, 2);
    cpu.SetReg(13, kStack);
    std::vector<ntr::SoundOutput> out;
    const uint64_t until = machine.Clock() + ntr::kSystemClockHz;
    const uint32_t arm_sum = machine.Call(kArmRoutine, std::vector<uint32_t>{2, 3}, until, out);
    const uint32_t thumb_sum = machine.Call(kThumbRoutine | 1, std::vector<uint32_t>{4, 5}, until, out);

    Check(arm_hook == 0 && thumb_hook == 1, "the hooks' numbers in the order of the calls");
    Check(hooks.Address(thumb_hook) == (kThumbRoutine | 1), "a Thumb hook's address is odd");
    Check(arm_swi == (0xEF000000 | ntr::RoutineHooks::kFirstComment), "the ARM push becomes an ARM SWI");
    Check(thumb_swi == (0xDF00 | ntr::RoutineHooks::kFirstThumbComment), "the Thumb push becomes a Thumb SWI");
    Check(arm_sum == 6 && thumb_sum == 9, "each routine returns through the registers that its hook pushed");
    Check(entered == std::vector<std::size_t>{arm_hook, thumb_hook}, "each call enters its hook once");
    Check(cpu.Reg(13) == kStack, "the pops leave the stack where it was");
    Check(!other_swi, "another SWI isn't a hook's");
}

// Add refuses a push that a hook can't replace, and a Thumb hook past the last comment.
void TestRefusals()
{
    ntr::RoutineHooks hooks;

    Check(Throws<std::invalid_argument>([&] { hooks.Add(kArmRoutine, kArmBadPush); }),
          "an ARM push of the SP and the PC");
    Check(Throws<std::invalid_argument>([&] { hooks.Add(kArmRoutine, 0xE1A00000); }), "an ARM mov");
    Check(Throws<std::invalid_argument>([&] { hooks.Add(kThumbRoutine | 1, 0xB400); }), "a Thumb push of nothing");
    Check(Throws<std::invalid_argument>([&] { hooks.Add(kThumbRoutine | 1, kArmPush); }),
          "an ARM push at a Thumb routine");
    Check(Throws<std::invalid_argument>([&] { hooks.Add(kArmRoutine, kThumbPush); }), "a Thumb push at an ARM routine");

    for (uint32_t comment = ntr::RoutineHooks::kFirstThumbComment; comment < 0x100; comment++)
    {
        hooks.Add(kThumbRoutine | 1, 0xB401); // push {r0}
    }
    Check(Throws<std::length_error>([&] { hooks.Add(kThumbRoutine | 1, 0xB401); }), "a Thumb hook past comment 0xFF");
}

} // namespace

int main()
{
    TestHooksPushAndGoOn();
    TestRefusals();

    return xsflib::testing::Summary("routine hooks");
}
