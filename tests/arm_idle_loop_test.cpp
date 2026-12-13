// SPDX-License-Identifier: MIT

// Tests of the skip of idle loops (Cpu::SetIdleLoopSkip). Each test runs twin CPUs on the same program, one with the
// skip and one without, and checks that both end with the same registers, CPSR, PC and cycles. arm_test.cpp says how
// the tests are built.

#include <cstdint>
#include <initializer_list>

#include "arm_test_util.h"

namespace arm_tests
{
namespace
{

// A flag in RAM that the wait loops read, set to 1.
constexpr uint32_t kFlag = 0x9000;

// The budgets of the runs that end at every point of the first passes, and the budget of a long run.
constexpr uint64_t kShortBudgets = 2000;
constexpr uint64_t kLongBudget = uint64_t{1} << 21;

// A machine that skips idle loops beside one that runs every pass, on the same program.
struct Twins
{
    explicit Twins(Architecture architecture);

    // Puts the program at kCode in both and starts both there: ARM words, or Thumb halfwords.
    void LoadArm(std::initializer_list<uint32_t> program);
    void LoadThumb(std::initializer_list<uint16_t> program);

    // Runs both for `cycles` and checks that they stop for the same reason in the same state.
    void Run(uint64_t cycles);

    // Sets r0 to 1, r1 to kFlag and the flag to 1 in both.
    void SetUpWait();

    Machine skipping;
    Machine running;
};

Twins::Twins(Architecture architecture) : skipping(architecture), running(architecture)
{
    skipping.cpu.SetIdleLoopSkip(true);
}

void Twins::LoadArm(std::initializer_list<uint32_t> program)
{
    for (Machine* m : {&skipping, &running})
    {
        m->bus.Put32(kCode, program);
        m->cpu.Jump(kCode, CurrentMode(m->cpu));
    }
}

void Twins::LoadThumb(std::initializer_list<uint16_t> program)
{
    for (Machine* m : {&skipping, &running})
    {
        m->bus.Put16(kCode, program);
        m->cpu.Jump(kCode | 1, CurrentMode(m->cpu));
    }
}

void Twins::Run(uint64_t cycles)
{
    const StopReason skipped = skipping.cpu.Run(cycles);
    const StopReason ran = running.cpu.Run(cycles);

    XSFLIB_CHECK(skipped == ran);
    XSFLIB_CHECK(SameState(skipping.cpu, running.cpu));
    XSFLIB_CHECK(running.cpu.IdleLoopCycles() == 0);
}

void Twins::SetUpWait()
{
    for (Machine* m : {&skipping, &running})
    {
        m->cpu.SetReg(0, 1);
        m->cpu.SetReg(1, kFlag);
        m->bus.Put32(kFlag, {1});
    }
}

// The wait loop of ARM code: ldrh r2, [r1]; ands r2, r2, r0; bne back. A pass takes 3 instructions and 4 cycles.
void LoadArmWait(Twins& twins)
{
    twins.LoadArm({0xE1D120B0, 0xE0122000, 0x1AFFFFFC});
}

// The same in Thumb code: ldrh r2, [r1]; tst r2, r0; bne back.
void LoadThumbWait(Twins& twins)
{
    twins.LoadThumb({0x880A, 0x4202, 0xD1FC});
}

// Runs a wait loop with every budget up to kShortBudgets, where each run ends at every point of a pass, and with
// budgets that end at each point of a pass after the long run. The long runs skip.
void CheckEveryBudget(Architecture architecture, void (*load)(Twins&))
{
    for (uint64_t budget = 1; budget <= kShortBudgets; ++budget)
    {
        Twins twins(architecture);
        load(twins);
        twins.SetUpWait();

        twins.Run(budget);
    }

    for (uint64_t extra = 0; extra < 4; ++extra)
    {
        Twins twins(architecture);
        load(twins);
        twins.SetUpWait();

        twins.Run(kLongBudget + extra);

        XSFLIB_CHECK(twins.skipping.cpu.IdleLoopCycles() > kLongBudget / 2);
    }
}

void TestWaitLoops()
{
    for (const Architecture architecture : {kV4, kV5})
    {
        CheckEveryBudget(architecture, &LoadArmWait);
        CheckEveryBudget(architecture, &LoadThumbWait);
    }
}

// A branch to itself, in ARM state (b .) and in Thumb state (b .), skips too.
void TestBranchToItself()
{
    Twins arm(kV5);
    arm.LoadArm({0xEAFFFFFE});

    arm.Run(kLongBudget + 1);

    XSFLIB_CHECK(arm.skipping.cpu.IdleLoopCycles() > kLongBudget / 2);

    Twins thumb(kV5);
    thumb.LoadThumb({0xE7FE});

    thumb.Run(kLongBudget + 1);

    XSFLIB_CHECK(thumb.skipping.cpu.IdleLoopCycles() > kLongBudget / 2);
}

// Runs that end at each point of a pass, then the flag cleared between runs: both CPUs leave the loop at the same
// cycle. The run after the change starts the skip afresh, even where the last run ended between the load of the flag
// and the branch.
void TestFlagClearedBetweenRuns()
{
    for (const bool thumb : {false, true})
    {
        for (uint64_t extra = 0; extra < 4; ++extra)
        {
            Twins twins(kV5);
            if (thumb)
            {
                LoadThumbWait(twins);
            }
            else
            {
                LoadArmWait(twins);
            }
            twins.SetUpWait();
            const uint32_t after_loop = thumb ? (kCode + 6) | 1 : kCode + 12;
            twins.skipping.cpu.SetStopAddress(after_loop & ~1u);
            twins.running.cpu.SetStopAddress(after_loop & ~1u);

            twins.Run(kLongBudget + 1);
            twins.Run(kLongBudget + extra);
            const uint64_t skipped = twins.skipping.cpu.IdleLoopCycles();
            twins.skipping.bus.Put32(kFlag, {0});
            twins.running.bus.Put32(kFlag, {0});
            twins.Run(100);

            XSFLIB_CHECK(skipped > kLongBudget);
            XSFLIB_CHECK(twins.skipping.cpu.Pc() == after_loop);
        }
    }
}

// Loops that must not skip: a countdown, a loop that stores, a loop that reads an I/O register, and a loop with an
// SWI. Each runs the same with the skip, and passes no cycle.
void TestLoopsThatRun()
{
    // subs r0, r0, #1; bne back. The registers change on each pass, and the loop ends.
    Twins countdown(kV5);
    countdown.LoadArm({0xE2500001, 0x1AFFFFFD});
    countdown.skipping.cpu.SetReg(0, 100000);
    countdown.running.cpu.SetReg(0, 100000);
    countdown.skipping.cpu.SetStopAddress(kCode + 8);
    countdown.running.cpu.SetStopAddress(kCode + 8);

    countdown.Run(kLongBudget);

    XSFLIB_CHECK(countdown.skipping.cpu.Pc() == kCode + 8);
    XSFLIB_CHECK(countdown.skipping.cpu.IdleLoopCycles() == 0);

    // str r3, [r4]; then the wait loop.
    Twins store(kV5);
    store.LoadArm({0xE5843000, 0xE1D120B0, 0xE0122000, 0x1AFFFFFB});
    store.SetUpWait();
    store.skipping.cpu.SetReg(4, kData);
    store.running.cpu.SetReg(4, kData);

    store.Run(kLongBudget);

    XSFLIB_CHECK(store.skipping.cpu.IdleLoopCycles() == 0);

    // ldr r2, [r5]; ands r2, r2, r0; bne back, with r5 at an I/O register that reads as 1. Both CPUs read it as often.
    Twins io(kV5);
    io.LoadArm({0xE5952000, 0xE0122000, 0x1AFFFFFC});
    io.SetUpWait();
    for (Machine* m : {&io.skipping, &io.running})
    {
        m->cpu.SetReg(5, kIo);
        m->bus.SetIo32(kIo, 1);
    }

    io.Run(uint64_t{1} << 14);

    XSFLIB_CHECK(io.skipping.cpu.IdleLoopCycles() == 0);
    XSFLIB_CHECK(!io.skipping.bus.Accesses().empty());
    XSFLIB_CHECK(io.skipping.bus.Accesses().size() == io.running.bus.Accesses().size());

    // swi 0; then the wait loop, with a handler that counts the SWIs. Both CPUs call it as often.
    Twins swi(kV5);
    swi.LoadArm({0xEF000000, 0xE1D120B0, 0xE0122000, 0x1AFFFFFB});
    swi.SetUpWait();
    int skipping_calls = 0;
    int running_calls = 0;
    swi.skipping.cpu.SetSwiHandler([&skipping_calls](Cpu&, uint32_t) { return ++skipping_calls > 0; });
    swi.running.cpu.SetSwiHandler([&running_calls](Cpu&, uint32_t) { return ++running_calls > 0; });

    swi.Run(uint64_t{1} << 14);

    XSFLIB_CHECK(swi.skipping.cpu.IdleLoopCycles() == 0);
    XSFLIB_CHECK(skipping_calls > 0 && skipping_calls == running_calls);
}

// Runs a loop with an effect on every pass for a long budget, and checks that it passes no cycle.
void CheckRunsEveryPass(Twins& twins)
{
    twins.Run(kLongBudget);

    XSFLIB_CHECK(twins.skipping.cpu.IdleLoopCycles() == 0);
}

// Loops whose registers and CPSR are the same at each branch but whose passes change something else: a halfword and a
// byte stored to an I/O register, the SP of another mode, the SPSR and CP15's control register.
void TestOtherEffects()
{
    // strh r3, [r9] and strb r3, [r9], each before the wait loop, with r9 at an I/O register. Both CPUs write it as
    // often.
    for (const uint32_t store : {0xE1C930B0u, 0xE5C93000u})
    {
        Twins io(kV5);
        io.LoadArm({store, 0xE1D120B0, 0xE0122000, 0x1AFFFFFB});
        io.SetUpWait();
        io.skipping.cpu.SetReg(9, kIo);
        io.running.cpu.SetReg(9, kIo);

        CheckRunsEveryPass(io);

        XSFLIB_CHECK(io.skipping.bus.Accesses() == io.running.bus.Accesses());
    }

    // msr cpsr_c, r11 (IRQ mode); add sp, sp, #4; msr cpsr_c, r6 (system mode); b back. The SP of IRQ mode grows by 4
    // on each pass.
    Twins banked(kV5);
    banked.LoadArm({0xE121F00B, 0xE28DD004, 0xE121F006, 0xEAFFFFFB});
    for (Machine* m : {&banked.skipping, &banked.running})
    {
        m->cpu.SetReg(11, 0xD2);
        m->cpu.SetReg(6, kSystemCpsr);
    }

    CheckRunsEveryPass(banked);
    banked.skipping.cpu.SetCpsr(0xD2);
    banked.running.cpu.SetCpsr(0xD2);

    XSFLIB_CHECK(banked.skipping.cpu.Reg(13) == banked.running.cpu.Reg(13));

    // In supervisor mode: mrs r0, spsr; eor r0, r0, #0x10000000; msr spsr_f, r0; mov r0, #0; b back. The SPSR's V flag
    // changes on each pass.
    Twins spsr(kV5);
    spsr.skipping.cpu.Jump(kCode, Mode::kSupervisor);
    spsr.running.cpu.Jump(kCode, Mode::kSupervisor);
    spsr.LoadArm({0xE14F0000, 0xE2200201, 0xE168F000, 0xE3A00000, 0xEAFFFFFA});

    CheckRunsEveryPass(spsr);

    XSFLIB_CHECK(spsr.skipping.cpu.Spsr() == spsr.running.cpu.Spsr());

    // mrc p15, 0, r0, c1, c0, 0; eor r0, r0, #0x10000; mcr p15, 0, r0, c1, c0, 0; mov r0, #0; b back. The data TCM's
    // enable bit changes on each pass.
    Twins cp15(kV5);
    cp15.LoadArm({0xEE110F10, 0xE2200801, 0xEE010F10, 0xE3A00000, 0xEAFFFFFA});

    CheckRunsEveryPass(cp15);

    XSFLIB_CHECK(cp15.skipping.cpu.Cp15Control() == cp15.running.cpu.Cp15Control());
}

// Loops that look idle to a weaker test. Two backward branches take turns with the same registers: a pass runs from
// one branch to the same branch again. And movcs r5, #0; movcc r5, #1; movs r5, r5, lsr #1 leaves r5 at 0 and turns
// the carry over on each pass: the registers match, the CPSR doesn't.
void TestLoopsWithTwoStates()
{
    // ldrh r2, [r1]; b ahead; ldrh r2, [r1]; b to the first; mov r0, r0; b to the second.
    Twins branches(kV5);
    branches.LoadArm({0xE1D120B0, 0xEA000001, 0xE1D120B0, 0xEAFFFFFB, 0xE1A00000, 0xEAFFFFFB});
    branches.SetUpWait();

    CheckRunsEveryPass(branches);

    Twins carry(kV5);
    carry.LoadArm({0x23A05000, 0x33A05001, 0xE1B050A5, 0xEAFFFFFB});

    CheckRunsEveryPass(carry);
}

// An SWI whose handler runs a function through Cpu::Call with a long limit, then the wait loop. The run that called
// the handler keeps its end, and its loop skips.
void TestCallInsideRun()
{
    constexpr uint32_t kFunction = 0x2000;
    const auto call_function = [](Cpu& cpu, uint32_t)
    {
        cpu.Call(kFunction, {}, kLongBudget * 4);
        return true;
    };
    Twins twins(kV5);
    twins.LoadArm({0xEF000000, 0xE1D120B0, 0xE0122000, 0x1AFFFFFC});
    twins.SetUpWait();
    for (Machine* m : {&twins.skipping, &twins.running})
    {
        // bx lr
        m->bus.Put32(kFunction, {0xE12FFF1E});
        m->cpu.SetSwiHandler(call_function);
    }

    twins.Run(kLongBudget);

    XSFLIB_CHECK(twins.skipping.cpu.IdleLoopCycles() > kLongBudget / 2);
}

} // namespace

int RunTests()
{
    TestWaitLoops();
    TestBranchToItself();
    TestFlagClearedBetweenRuns();
    TestLoopsThatRun();
    TestOtherEffects();
    TestLoopsWithTwoStates();
    TestCallInsideRun();

    return xsflib::testing::Summary("ARM CPU idle loops");
}

} // namespace arm_tests

int main()
{
    return arm_tests::RunTests();
}
