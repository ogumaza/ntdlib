// SPDX-License-Identifier: MIT

// Tests of the 6502 interpreter (ntdlib/mos6502/cpu.h). The opcodes, the addressing modes and the flags come from MOS
// Technology's MCS6500 programming manual, and the values are worked out by hand from it. The programs are hand
// assembled. The NES's CPU ignores the D flag in ADC and SBC.

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/mos6502/cpu.h"

namespace
{

using ntdlib::mos6502::kBreak;
using ntdlib::mos6502::kCarry;
using ntdlib::mos6502::kDecimal;
using ntdlib::mos6502::kInterruptDisable;
using ntdlib::mos6502::kIrqVector;
using ntdlib::mos6502::kNegative;
using ntdlib::mos6502::kNmiVector;
using ntdlib::mos6502::kOverflow;
using ntdlib::mos6502::kResetVector;
using ntdlib::mos6502::kUnused;
using ntdlib::mos6502::kZero;
using ntdlib::mos6502::Registers;

constexpr uint16_t kCode = 0x8000;

// The registers of the runs. Each addressing mode below then has an operand at an address of its own.
constexpr uint8_t kX = 0x04;
constexpr uint8_t kY = 0x06;

struct Machine final : public ntdlib::mos6502::Bus
{
    Machine() : cpu(*this), memory(0x10000)
    {
        Registers registers;
        registers.x = kX;
        registers.y = kY;
        registers.s = 0xFF;
        registers.pc = kCode;
        cpu.SetRegs(registers);
    }

    uint8_t Read(uint16_t address) override
    {
        return memory[address];
    }

    void Write(uint16_t address, uint8_t value) override
    {
        memory[address] = value;
        writes.push_back(address);
    }

    void Put(uint16_t address, std::initializer_list<uint8_t> bytes)
    {
        size_t offset = address;
        for (const uint8_t byte : bytes)
        {
            memory[offset++] = byte;
        }
    }

    // Runs `code` from kCode, `steps` instructions of it.
    void Run(std::initializer_list<uint8_t> code, int steps = 1)
    {
        Put(kCode, code);
        Registers registers = cpu.Regs();
        registers.pc = kCode;
        cpu.SetRegs(registers);
        for (int step = 0; step < steps; step++)
        {
            cpu.Step();
        }
    }

    void SetA(uint8_t value)
    {
        Registers registers = cpu.Regs();
        registers.a = value;
        cpu.SetRegs(registers);
    }

    void SetP(uint8_t value)
    {
        Registers registers = cpu.Regs();
        registers.p = value;
        cpu.SetRegs(registers);
    }

    ntdlib::mos6502::Cpu cpu;
    std::vector<uint8_t> memory;
    std::vector<uint16_t> writes;
};

// The addressing modes of an operand in memory, in the order of the tables' columns.
enum ModeColumn : size_t
{
    kImmediate,
    kZeroPage,
    kZeroPageX,
    kZeroPageY,
    kAbsolute,
    kAbsoluteX,
    kAbsoluteY,
    kIndirectX,
    kIndirectY,
    kModeColumns,
};

// An instruction's opcode in each mode, or 0 where it has none.
using Opcodes = std::array<uint8_t, kModeColumns>;

// The bytes after the opcode, and the operand's address with X at kX and Y at kY.
struct ModeCase
{
    std::vector<uint8_t> bytes;
    uint16_t address = 0;
};

const std::array<ModeCase, kModeColumns> kModeCases = {{
    {{0x00}, kCode + 1},
    {{0x20}, 0x0020},
    {{0x20}, 0x0024},
    {{0x20}, 0x0026},
    {{0x10, 0x03}, 0x0310},
    {{0x10, 0x03}, 0x0314},
    {{0x10, 0x03}, 0x0316},
    {{0x30}, 0x0345}, // the pointer at $34
    {{0x38}, 0x0356}, // the pointer at $38, and Y
}};

// The opcodes that a test ran.
std::set<uint8_t> opcodes_run;

// Puts the instruction `opcode` in the mode `mode` at kCode, and the modes' pointers into the zero page.
void PutInstruction(Machine& m, uint8_t opcode, size_t mode)
{
    m.Put(0x0034, {0x45, 0x03});
    m.Put(0x0038, {0x50, 0x03});

    m.memory[kCode] = opcode;
    for (size_t i = 0; i < kModeCases[mode].bytes.size(); i++)
    {
        m.memory[kCode + 1 + i] = kModeCases[mode].bytes[i];
    }

    opcodes_run.insert(opcode);
}

uint16_t EndOf(size_t mode)
{
    return static_cast<uint16_t>(kCode + 1 + kModeCases[mode].bytes.size());
}

// An instruction that reads its operand: the accumulator and P before it, the operand, and the registers after it.
struct ReadCase
{
    const char* name = nullptr;
    uint8_t a = 0;
    uint8_t p = 0;
    uint8_t operand = 0;
    Registers after;
    Opcodes opcodes;
};

Registers After(uint8_t a, uint8_t x, uint8_t y, uint8_t p)
{
    Registers registers;
    registers.a = a;
    registers.x = x;
    registers.y = y;
    registers.s = 0xFF;
    registers.p = p;

    return registers;
}

void TestReads()
{
    // The opcodes' columns: immediate, zero page, zero page,X, zero page,Y, absolute, absolute,X, absolute,Y,
    // (indirect,X) and (indirect),Y.
    const std::vector<ReadCase> cases = {
        {"ADC", 0x50, kCarry, 0x0F, After(0x60, kX, kY, 0), {0x69, 0x65, 0x75, 0, 0x6D, 0x7D, 0x79, 0x61, 0x71}},
        {"AND", 0xCC, 0, 0xAA, After(0x88, kX, kY, kNegative), {0x29, 0x25, 0x35, 0, 0x2D, 0x3D, 0x39, 0x21, 0x31}},
        {"BIT", 0x0F, 0, 0xC0, After(0x0F, kX, kY, kNegative | kOverflow | kZero), {0, 0x24, 0, 0, 0x2C, 0, 0, 0, 0}},
        {"CMP",
         0x40,
         0,
         0x40,
         After(0x40, kX, kY, kZero | kCarry),
         {0xC9, 0xC5, 0xD5, 0, 0xCD, 0xDD, 0xD9, 0xC1, 0xD1}},
        {"CPX", 0, 0, 0x05, After(0, kX, kY, kNegative), {0xE0, 0xE4, 0, 0, 0xEC, 0, 0, 0, 0}},
        {"CPY", 0, 0, 0x05, After(0, kX, kY, kCarry), {0xC0, 0xC4, 0, 0, 0xCC, 0, 0, 0, 0}},
        {"EOR", 0xF0, 0, 0xFF, After(0x0F, kX, kY, 0), {0x49, 0x45, 0x55, 0, 0x4D, 0x5D, 0x59, 0x41, 0x51}},
        {"LDA", 0x11, 0, 0x99, After(0x99, kX, kY, kNegative), {0xA9, 0xA5, 0xB5, 0, 0xAD, 0xBD, 0xB9, 0xA1, 0xB1}},
        {"LDX", 0, 0, 0x7E, After(0, 0x7E, kY, 0), {0xA2, 0xA6, 0, 0xB6, 0xAE, 0, 0xBE, 0, 0}},
        {"LDY", 0, 0, 0x7E, After(0, kX, 0x7E, 0), {0xA0, 0xA4, 0xB4, 0, 0xAC, 0xBC, 0, 0, 0}},
        {"ORA", 0x80, 0, 0x01, After(0x81, kX, kY, kNegative), {0x09, 0x05, 0x15, 0, 0x0D, 0x1D, 0x19, 0x01, 0x11}},
        {"SBC", 0x60, kCarry, 0x10, After(0x50, kX, kY, kCarry), {0xE9, 0xE5, 0xF5, 0, 0xED, 0xFD, 0xF9, 0xE1, 0xF1}},
    };
    for (const ReadCase& c : cases)
    {
        for (size_t mode = 0; mode < kModeColumns; mode++)
        {
            if (c.opcodes[mode] == 0)
            {
                continue;
            }

            Machine m;
            m.SetA(c.a);
            m.SetP(c.p);
            PutInstruction(m, c.opcodes[mode], mode);
            m.memory[kModeCases[mode].address] = c.operand;

            m.cpu.Step();

            Registers expected = c.after;
            expected.pc = EndOf(mode);
            XSFLIB_CHECK(m.cpu.Regs() == expected);
            XSFLIB_CHECK(m.writes.empty());
        }
    }
}

void TestStores()
{
    const std::vector<std::pair<uint8_t, Opcodes>> cases = {
        {0xA5, {0, 0x85, 0x95, 0, 0x8D, 0x9D, 0x99, 0x81, 0x91}}, // STA
        {kX, {0, 0x86, 0, 0x96, 0x8E, 0, 0, 0, 0}},               // STX
        {kY, {0, 0x84, 0x94, 0, 0x8C, 0, 0, 0, 0}},               // STY
    };
    for (const auto& [value, opcodes] : cases)
    {
        for (size_t mode = 0; mode < kModeColumns; mode++)
        {
            if (opcodes[mode] == 0)
            {
                continue;
            }

            Machine m;
            m.SetA(0xA5);
            m.SetP(kZero | kNegative | kCarry);
            PutInstruction(m, opcodes[mode], mode);

            m.cpu.Step();

            Registers expected = After(0xA5, kX, kY, kZero | kNegative | kCarry);
            expected.pc = EndOf(mode);
            XSFLIB_CHECK(m.cpu.Regs() == expected);
            XSFLIB_CHECK(m.memory[kModeCases[mode].address] == value);
            XSFLIB_CHECK(m.writes == std::vector<uint16_t>{kModeCases[mode].address});
        }
    }
}

// An instruction that changes its operand.
struct ModifyCase
{
    const char* name = nullptr;
    uint8_t p = 0;
    uint8_t before = 0;
    uint8_t after = 0;
    uint8_t p_after = 0;
    Opcodes opcodes;
    uint8_t accumulator = 0; // the opcode of the accumulator's form, or 0
};

void TestModifies()
{
    const std::vector<ModifyCase> cases = {
        {"ASL", kCarry, 0xC1, 0x82, kNegative | kCarry, {0, 0x06, 0x16, 0, 0x0E, 0x1E, 0, 0, 0}, 0x0A},
        {"LSR", kCarry, 0x81, 0x40, kCarry, {0, 0x46, 0x56, 0, 0x4E, 0x5E, 0, 0, 0}, 0x4A},
        {"ROL", kCarry, 0x40, 0x81, kNegative, {0, 0x26, 0x36, 0, 0x2E, 0x3E, 0, 0, 0}, 0x2A},
        {"ROR", kCarry, 0x02, 0x81, kNegative, {0, 0x66, 0x76, 0, 0x6E, 0x7E, 0, 0, 0}, 0x6A},
        {"INC", kCarry, 0xFF, 0x00, kZero | kCarry, {0, 0xE6, 0xF6, 0, 0xEE, 0xFE, 0, 0, 0}},
        {"DEC", 0, 0x00, 0xFF, kNegative, {0, 0xC6, 0xD6, 0, 0xCE, 0xDE, 0, 0, 0}},
    };
    for (const ModifyCase& c : cases)
    {
        for (size_t mode = 0; mode < kModeColumns; mode++)
        {
            if (c.opcodes[mode] == 0)
            {
                continue;
            }

            Machine m;
            m.SetP(c.p);
            PutInstruction(m, c.opcodes[mode], mode);
            m.memory[kModeCases[mode].address] = c.before;

            m.cpu.Step();

            Registers expected = After(0, kX, kY, c.p_after);
            expected.pc = EndOf(mode);
            XSFLIB_CHECK(m.cpu.Regs() == expected);
            XSFLIB_CHECK(m.memory[kModeCases[mode].address] == c.after);
        }

        if (c.accumulator != 0)
        {
            Machine m;
            m.SetA(c.before);
            m.SetP(c.p);
            opcodes_run.insert(c.accumulator);

            m.Run({c.accumulator});

            Registers expected = After(c.after, kX, kY, c.p_after);
            expected.pc = kCode + 1;
            XSFLIB_CHECK(m.cpu.Regs() == expected);
            XSFLIB_CHECK(m.writes.empty());
        }
    }
}

void TestShiftsByCarry()
{
    // ASL and LSR ignore C. A rotation brings it in. A bit that leaves sets C, or clears it.
    struct Case
    {
        uint8_t opcode = 0;
        uint8_t p = 0;
        uint8_t before = 0;
        uint8_t after = 0;
        uint8_t p_after = 0;
    };

    const std::vector<Case> cases = {
        {0x0A, 0, 0x80, 0x00, kZero | kCarry}, {0x4A, 0, 0x01, 0x00, kZero | kCarry},
        {0x2A, 0, 0x80, 0x00, kZero | kCarry}, {0x2A, kCarry, 0x00, 0x01, 0},
        {0x6A, 0, 0x01, 0x00, kZero | kCarry}, {0x6A, kCarry, 0x00, 0x80, kNegative},
    };
    for (const Case& c : cases)
    {
        Machine m;
        m.SetA(c.before);
        m.SetP(c.p);

        m.Run({c.opcode});

        XSFLIB_CHECK(m.cpu.Regs().a == c.after && m.cpu.Regs().p == c.p_after);
    }
}

// The accumulator and P after ADC (0x69) or SBC (0xE9) of an immediate operand.
struct SumCase
{
    uint8_t a = 0;
    uint8_t operand = 0;
    uint8_t p = 0;
    uint8_t sum = 0;
    uint8_t p_after = 0;
};

void CheckSums(uint8_t opcode, const std::vector<SumCase>& cases)
{
    for (const SumCase& c : cases)
    {
        Machine m;
        m.SetA(c.a);
        m.SetP(c.p);

        m.Run({opcode, c.operand});

        XSFLIB_CHECK(m.cpu.Regs().a == c.sum && m.cpu.Regs().p == c.p_after);
    }
}

void TestAdc()
{
    CheckSums(0x69, {
                        // Two positives that pass 127 overflow. So do two negatives that pass -128.
                        {0x50, 0x50, 0, 0xA0, kNegative | kOverflow},
                        {0xD0, 0x90, 0, 0x60, kOverflow | kCarry},
                        // A positive and a negative never overflow.
                        {0x50, 0x90, 0, 0xE0, kNegative},
                        {0x50, 0xD0, 0, 0x20, kCarry},
                        {0xD0, 0xD0, 0, 0xA0, kNegative | kCarry},
                        // C adds 1, and it can be what overflows or carries.
                        {0x7F, 0x00, kCarry, 0x80, kNegative | kOverflow},
                        {0xFF, 0x00, kCarry, 0x00, kZero | kCarry},
                        // V and C are cleared.
                        {0x01, 0x01, kOverflow, 0x02, 0},
                        // The D flag changes nothing: the NES's CPU has no decimal mode.
                        {0x09, 0x01, kDecimal, 0x0A, kDecimal},
                    });
}

void TestSbc()
{
    CheckSums(0xE9, {
                        // C set means no borrow, before and after.
                        {0x50, 0xF0, kCarry, 0x60, 0},
                        {0x50, 0x30, kCarry, 0x20, kCarry},
                        {0x50, 0x50, kCarry, 0x00, kZero | kCarry},
                        {0x50, 0x50, 0, 0xFF, kNegative},
                        // A positive minus a negative can overflow, and a negative minus a positive.
                        {0x50, 0xB0, kCarry, 0xA0, kNegative | kOverflow},
                        {0xD0, 0x70, kCarry, 0x60, kOverflow | kCarry},
                        {0x10, 0x01, kCarry | kDecimal, 0x0F, kCarry | kDecimal},
                    });
}

void TestCompares()
{
    // Each compare sets C when the register isn't below the operand, and N by the difference's bit 7. V stays.
    struct Case
    {
        uint8_t a = 0;
        uint8_t operand = 0;
        uint8_t p_after = 0;
    };

    const std::vector<Case> cases = {{0x40, 0x41, kNegative | kOverflow},
                                     {0x40, 0x3F, kCarry | kOverflow},
                                     {0x80, 0x01, kCarry | kOverflow},
                                     {0x01, 0x80, kNegative | kOverflow},
                                     {0xFF, 0x00, kNegative | kCarry | kOverflow}};
    for (const Case& c : cases)
    {
        Machine m;
        m.SetA(c.a);
        m.SetP(kOverflow);

        m.Run({0xC9, c.operand}); // CMP #
        XSFLIB_CHECK(m.cpu.Regs().p == c.p_after && m.cpu.Regs().a == c.a);

        m.SetP(kOverflow);
        m.Run({0xAA, 0xE0, c.operand}, 2); // TAX; CPX #
        XSFLIB_CHECK(m.cpu.Regs().p == c.p_after && m.cpu.Regs().x == c.a);

        m.SetP(kOverflow);
        m.Run({0xA8, 0xC0, c.operand}, 2); // TAY; CPY #
        XSFLIB_CHECK(m.cpu.Regs().p == c.p_after && m.cpu.Regs().y == c.a);
    }
}

void TestBit()
{
    // BIT takes N and V from the operand's bits 7 and 6, and Z from the AND with the accumulator.
    Machine m;
    m.SetA(0x01);
    m.memory[0x20] = 0x41;
    m.Run({0x24, 0x20});
    XSFLIB_CHECK(m.cpu.Regs().p == kOverflow && m.cpu.Regs().a == 0x01);

    m.memory[0x20] = 0x80;
    m.Run({0x24, 0x20});
    XSFLIB_CHECK(m.cpu.Regs().p == (kNegative | kZero));
}

void TestLoadFlags()
{
    Machine m;
    m.SetP(kNegative | kCarry);
    m.Run({0xA9, 0x00}); // LDA #0
    XSFLIB_CHECK(m.cpu.Regs().p == (kZero | kCarry));

    m.Run({0xA2, 0x80}); // LDX #$80
    XSFLIB_CHECK(m.cpu.Regs().p == (kNegative | kCarry));

    m.Run({0xA0, 0x01}); // LDY #1
    XSFLIB_CHECK(m.cpu.Regs().p == kCarry);
}

void TestWraps()
{
    // An indexed address in the zero page stays there.
    Machine m;
    m.memory[0x0003] = 0x77;
    m.memory[0x0103] = 0x88;
    m.Run({0xB5, 0xFF}); // LDA $FF,X
    XSFLIB_CHECK(m.cpu.Regs().a == 0x77);

    // A pointer at $FF takes its high byte from $00, in both indirect modes.
    m.memory[0x00FF] = 0x10;
    m.memory[0x0000] = 0x03;
    m.memory[0x0100] = 0x05;
    m.memory[0x0310] = 0x5A;
    m.memory[0x0316] = 0x6B;
    m.Run({0xA1, 0xFB}); // LDA ($FB,X)
    XSFLIB_CHECK(m.cpu.Regs().a == 0x5A);

    m.Run({0xB1, 0xFF}); // LDA ($FF),Y
    XSFLIB_CHECK(m.cpu.Regs().a == 0x6B);

    // An indexed absolute address carries into the next page, and past 0xFFFF to 0.
    m.memory[0x0402] = 0x91;
    m.Run({0xBD, 0xFE, 0x03}); // LDA $03FE,X
    XSFLIB_CHECK(m.cpu.Regs().a == 0x91);

    m.memory[0x0005] = 0x92;
    m.Run({0xB9, 0xFF, 0xFF}); // LDA $FFFF,Y
    XSFLIB_CHECK(m.cpu.Regs().a == 0x92);

    // The stack wraps in its page.
    Registers registers = m.cpu.Regs();
    registers.s = 0x00;
    registers.a = 0x3C;
    m.cpu.SetRegs(registers);
    m.Run({0x48}); // PHA
    XSFLIB_CHECK(m.memory[0x0100] == 0x3C && m.cpu.Regs().s == 0xFF);

    m.Run({0x68}); // PLA
    XSFLIB_CHECK(m.cpu.Regs().a == 0x3C && m.cpu.Regs().s == 0x00);
}

void TestBranches()
{
    struct Case
    {
        uint8_t opcode = 0;
        uint8_t flag = 0;
        bool taken_when_set = false;
    };

    const std::vector<Case> cases = {{0x10, kNegative, false}, {0x30, kNegative, true}, {0x50, kOverflow, false},
                                     {0x70, kOverflow, true},  {0x90, kCarry, false},   {0xB0, kCarry, true},
                                     {0xD0, kZero, false},     {0xF0, kZero, true}};
    for (const Case& c : cases)
    {
        opcodes_run.insert(c.opcode);

        Machine m;
        m.SetP(c.flag);
        m.Run({c.opcode, 0x10});
        XSFLIB_CHECK(m.cpu.Regs().pc == (c.taken_when_set ? kCode + 0x12 : kCode + 2));

        // Every other flag is set.
        m.SetP(static_cast<uint8_t>(~(c.flag | kBreak | kUnused)));
        m.Run({c.opcode, 0x10});
        XSFLIB_CHECK(m.cpu.Regs().pc == (c.taken_when_set ? kCode + 2 : kCode + 0x12));
    }

    // Backward, into the page before.
    Machine m;
    m.Run({0xD0, 0x80}); // BNE -128
    XSFLIB_CHECK(m.cpu.Regs().pc == kCode + 2 - 0x80);

    // To itself.
    m.Run({0xD0, 0xFE});
    XSFLIB_CHECK(m.cpu.Regs().pc == kCode);
}

void TestJumps()
{
    opcodes_run.insert({0x4C, 0x6C, 0x20, 0x60});

    Machine m;
    m.Run({0x4C, 0x34, 0x12}); // JMP $1234
    XSFLIB_CHECK(m.cpu.Regs().pc == 0x1234);

    m.Put(0x0320, {0x78, 0x56});
    m.Run({0x6C, 0x20, 0x03}); // JMP ($0320)
    XSFLIB_CHECK(m.cpu.Regs().pc == 0x5678);

    // A pointer at the end of a page takes its high byte from the page's start.
    m.memory[0x03FF] = 0x9A;
    m.memory[0x0300] = 0x07;
    m.memory[0x0400] = 0x0F;
    m.Run({0x6C, 0xFF, 0x03});
    XSFLIB_CHECK(m.cpu.Regs().pc == 0x079A);

    // JSR pushes the address of its last byte, and RTS goes on after it.
    m.memory[0x0400] = 0x60; // RTS
    m.Run({0x20, 0x00, 0x04});
    XSFLIB_CHECK(m.cpu.Regs().pc == 0x0400 && m.cpu.Regs().s == 0xFD);
    XSFLIB_CHECK(m.memory[0x01FF] == 0x80 && m.memory[0x01FE] == 0x02);

    m.cpu.Step();
    XSFLIB_CHECK(m.cpu.Regs().pc == kCode + 3 && m.cpu.Regs().s == 0xFF);
}

void TestTransfers()
{
    opcodes_run.insert({0xAA, 0xA8, 0xBA, 0x8A, 0x9A, 0x98, 0xE8, 0xCA, 0xC8, 0x88});

    Machine m;
    m.SetA(0x80);
    m.Run({0xAA}); // TAX
    XSFLIB_CHECK(m.cpu.Regs().x == 0x80 && m.cpu.Regs().p == kNegative);

    m.SetA(0x00);
    m.Run({0xA8}); // TAY
    XSFLIB_CHECK(m.cpu.Regs().y == 0x00 && m.cpu.Regs().p == kZero);

    m.Run({0x8A}); // TXA
    XSFLIB_CHECK(m.cpu.Regs().a == 0x80 && m.cpu.Regs().p == kNegative);

    m.Run({0x98}); // TYA
    XSFLIB_CHECK(m.cpu.Regs().a == 0x00 && m.cpu.Regs().p == kZero);

    // TXS sets no flags. TSX does.
    m.Run({0x9A});
    XSFLIB_CHECK(m.cpu.Regs().s == 0x80 && m.cpu.Regs().p == kZero);

    m.Run({0xA2, 0x01, 0xBA}, 2); // LDX #1; TSX
    XSFLIB_CHECK(m.cpu.Regs().x == 0x80 && m.cpu.Regs().p == kNegative);

    m.Run({0xA2, 0x7F, 0xE8}, 2); // LDX #$7F; INX
    XSFLIB_CHECK(m.cpu.Regs().x == 0x80 && m.cpu.Regs().p == kNegative);

    m.Run({0xA2, 0x01, 0xCA}, 2); // LDX #1; DEX
    XSFLIB_CHECK(m.cpu.Regs().x == 0x00 && m.cpu.Regs().p == kZero);

    m.Run({0xA0, 0xFF, 0xC8}, 2); // LDY #$FF; INY
    XSFLIB_CHECK(m.cpu.Regs().y == 0x00 && m.cpu.Regs().p == kZero);

    m.Run({0x88}); // DEY
    XSFLIB_CHECK(m.cpu.Regs().y == 0xFF && m.cpu.Regs().p == kNegative);
}

void TestFlagInstructions()
{
    opcodes_run.insert({0x18, 0x38, 0x58, 0x78, 0xB8, 0xD8, 0xF8, 0xEA});

    constexpr uint8_t kAll = kNegative | kOverflow | kDecimal | kInterruptDisable | kZero | kCarry;
    Machine m;
    for (const auto& [opcode, flag] :
         {std::pair{0x38, kCarry}, std::pair{0x78, kInterruptDisable}, std::pair{0xF8, kDecimal}})
    {
        m.SetP(0);
        m.Run({static_cast<uint8_t>(opcode)});
        XSFLIB_CHECK(m.cpu.Regs().p == flag);
    }

    for (const auto& [opcode, flag] : {std::pair{0x18, kCarry}, std::pair{0x58, kInterruptDisable},
                                       std::pair{0xB8, kOverflow}, std::pair{0xD8, kDecimal}})
    {
        m.SetP(kAll);
        m.Run({static_cast<uint8_t>(opcode)});
        XSFLIB_CHECK(m.cpu.Regs().p == (kAll & ~flag));
    }

    const Registers before = m.cpu.Regs();
    m.Run({0xEA}); // NOP
    XSFLIB_CHECK(m.cpu.Regs() == before);
}

void TestStack()
{
    opcodes_run.insert({0x08, 0x28, 0x48, 0x68});

    // PHP's copy of P has bits 4 and 5 set.
    Machine m;
    m.SetP(kCarry | kNegative);
    m.Run({0x08});
    XSFLIB_CHECK(m.memory[0x01FF] == (kCarry | kNegative | kBreak | kUnused));
    XSFLIB_CHECK(m.cpu.Regs().p == (kCarry | kNegative) && m.cpu.Regs().s == 0xFE);

    // PLP ignores them.
    m.SetP(0);
    m.Run({0x28});
    XSFLIB_CHECK(m.cpu.Regs().p == (kCarry | kNegative) && m.cpu.Regs().s == 0xFF);

    // PLA sets N and Z. PHA sets nothing.
    m.SetP(0);
    m.SetA(0x80);
    m.Run({0x48, 0xA9, 0x01, 0x68}, 2); // PHA; LDA #1
    XSFLIB_CHECK(m.memory[0x01FF] == 0x80 && m.cpu.Regs().p == 0);

    m.cpu.Step();
    XSFLIB_CHECK(m.cpu.Regs().a == 0x80 && m.cpu.Regs().p == kNegative && m.cpu.Regs().s == 0xFF);
}

void TestInterrupts()
{
    opcodes_run.insert({0x00, 0x40});

    // The NMI pushes the PC and P, with bit 4 clear and bit 5 set, and the D flag stays.
    Machine m;
    m.Put(kNmiVector, {0x00, 0x90});
    m.Put(kResetVector, {0x00, 0xC0});
    m.Put(kIrqVector, {0x00, 0xA0});
    m.SetP(kCarry | kDecimal);

    m.cpu.Nmi();
    XSFLIB_CHECK(m.cpu.Regs().pc == 0x9000 && m.cpu.Regs().s == 0xFC);
    XSFLIB_CHECK(m.cpu.Regs().p == (kCarry | kDecimal | kInterruptDisable));
    XSFLIB_CHECK(m.memory[0x01FF] == 0x80 && m.memory[0x01FE] == 0x00);
    XSFLIB_CHECK(m.memory[0x01FD] == (kCarry | kDecimal | kUnused));

    // RTI goes back to the same address with the same P.
    m.memory[0x9000] = 0x40;
    m.cpu.Step();
    XSFLIB_CHECK(m.cpu.Regs().pc == kCode && m.cpu.Regs().s == 0xFF);
    XSFLIB_CHECK(m.cpu.Regs().p == (kCarry | kDecimal));

    // The I flag doesn't stop an NMI.
    m.SetP(kInterruptDisable);
    m.cpu.Nmi();
    XSFLIB_CHECK(m.cpu.Regs().pc == 0x9000);

    m.cpu.Step();
    XSFLIB_CHECK(m.cpu.Regs().pc == kCode && m.cpu.Regs().p == kInterruptDisable);

    // BRK pushes the address past the byte after it, and P with bit 4 set.
    m.SetP(kZero);
    m.Run({0x00, 0xEA});
    XSFLIB_CHECK(m.cpu.Regs().pc == 0xA000 && m.cpu.Regs().p == (kZero | kInterruptDisable));
    XSFLIB_CHECK(m.memory[0x01FF] == 0x80 && m.memory[0x01FE] == 0x02);
    XSFLIB_CHECK(m.memory[0x01FD] == (kZero | kBreak | kUnused));
}

void TestReset()
{
    // At power-on, every register is 0. S goes down by 3.
    Machine m;
    m.Put(kResetVector, {0x34, 0xC0});
    m.cpu.SetRegs({});
    m.cpu.Reset();
    Registers expected;
    expected.s = 0xFD;
    expected.p = kInterruptDisable;
    expected.pc = 0xC034;
    XSFLIB_CHECK(m.cpu.Regs() == expected);
    XSFLIB_CHECK(m.writes.empty());

    // A later reset leaves A, X, Y and the other flags.
    expected.a = 1;
    expected.x = 2;
    expected.y = 3;
    expected.p = kCarry;
    m.cpu.SetRegs(expected);
    m.cpu.Reset();
    expected.s = 0xFA;
    expected.p = kCarry | kInterruptDisable;
    XSFLIB_CHECK(m.cpu.Regs() == expected);
}

// Adds 1 to 10 in a loop with a subroutine, through a pointer.
void TestProgram()
{
    Machine m;
    m.Put(0x9000, {
                      0xA9, 0x00,       // LDA #0
                      0x85, 0x40,       // STA $40
                      0xA9, 0x05,       // LDA #5
                      0x85, 0x41,       // STA $41
                      0xA0, 0x0A,       // LDY #10
                      0xA9, 0x00,       // LDA #0
                      0x20, 0x20, 0x90, // loop: JSR $9020
                      0x88,             // DEY
                      0xD0, 0xFA,       // BNE loop
                      0x91, 0x40,       // STA ($40),Y
                      0x4C, 0x14, 0x90, // JMP self
                  });
    m.Put(0x9020, {0x84, 0x42, 0x18, 0x65, 0x42, 0x60}); // STY $42; CLC; ADC $42; RTS

    Registers registers = m.cpu.Regs();
    registers.pc = 0x9000;
    m.cpu.SetRegs(registers);
    for (int step = 0; step < 100; step++)
    {
        m.cpu.Step();
    }

    XSFLIB_CHECK(m.memory[0x0500] == 55 && m.cpu.Regs().pc == 0x9014 && m.cpu.Regs().s == 0xFF);
}

// Runs last: every opcode that no test above ran is undocumented, and an error that leaves the registers.
void TestUndocumented()
{
    XSFLIB_CHECK(opcodes_run.size() == 151);

    for (int opcode = 0; opcode < 256; opcode++)
    {
        if (opcodes_run.contains(static_cast<uint8_t>(opcode)))
        {
            continue;
        }

        Machine m;
        const Registers before = m.cpu.Regs();

        XSFLIB_CHECK(xsflib::testing::Throws<std::runtime_error>([&] { m.Run({static_cast<uint8_t>(opcode)}); }));
        XSFLIB_CHECK(m.cpu.Regs() == before && m.writes.empty());
    }

    Machine m;
    const std::string error = xsflib::testing::ErrorOf([&m] { m.Run({0x02}); });
    XSFLIB_CHECK(error == "The 6502 code at 0x8000 has the undocumented opcode 0x02.");
}

} // namespace

int main()
{
    TestReads();
    TestStores();
    TestModifies();
    TestShiftsByCarry();
    TestAdc();
    TestSbc();
    TestCompares();
    TestBit();
    TestLoadFlags();
    TestWraps();
    TestBranches();
    TestJumps();
    TestTransfers();
    TestFlagInstructions();
    TestStack();
    TestInterrupts();
    TestReset();
    TestProgram();
    TestUndocumented();

    return xsflib::testing::Summary("6502");
}
