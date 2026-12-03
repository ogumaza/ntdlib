// SPDX-License-Identifier: MIT

#include "ntdlib/mos6502/cpu.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

#include "xsflib/text.h"

namespace ntdlib::mos6502
{
namespace
{

// How an instruction gives its operand.
enum class Mode : uint8_t
{
    kImplied, // none, or the accumulator
    kImmediate,
    kZeroPage,
    kZeroPageX,
    kZeroPageY,
    kAbsolute,
    kAbsoluteX,
    kAbsoluteY,
    kIndirect,  // JMP
    kIndirectX, // (zero page,X)
    kIndirectY, // (zero page),Y
    kRelative,
};

// The instructions, by their mnemonics. The shifts and rotations of the accumulator are apart from those of memory.
enum class Operation : uint8_t
{
    kUndocumented,
    kAdc,
    kAnd,
    kAsl,
    kAslA,
    kBcc,
    kBcs,
    kBeq,
    kBit,
    kBmi,
    kBne,
    kBpl,
    kBrk,
    kBvc,
    kBvs,
    kClc,
    kCld,
    kCli,
    kClv,
    kCmp,
    kCpx,
    kCpy,
    kDec,
    kDex,
    kDey,
    kEor,
    kInc,
    kInx,
    kIny,
    kJmp,
    kJsr,
    kLda,
    kLdx,
    kLdy,
    kLsr,
    kLsrA,
    kNop,
    kOra,
    kPha,
    kPhp,
    kPla,
    kPlp,
    kRol,
    kRolA,
    kRor,
    kRorA,
    kRti,
    kRts,
    kSbc,
    kSec,
    kSed,
    kSei,
    kSta,
    kStx,
    kSty,
    kTax,
    kTay,
    kTsx,
    kTxa,
    kTxs,
    kTya,
};

struct Instruction
{
    Operation operation = Operation::kUndocumented;
    Mode mode = Mode::kImplied;
};

// The instruction of each opcode, from the manual's table of opcodes.
constexpr std::array<Instruction, 256> MakeInstructions()
{
    using enum Mode;
    using enum Operation;

    std::array<Instruction, 256> instructions = {};

    // The eight instructions of the accumulator and memory have one pattern: the opcode's bits 2 to 4 give the mode.
    constexpr std::array kAccumulatorModes = {kIndirectX, kZeroPage,  kImmediate, kAbsolute,
                                              kIndirectY, kZeroPageX, kAbsoluteY, kAbsoluteX};
    constexpr std::array kAccumulatorOperations = {kOra, kAnd, kEor, kAdc, kSta, kLda, kCmp, kSbc};
    for (size_t operation = 0; operation < kAccumulatorOperations.size(); operation++)
    {
        for (size_t mode = 0; mode < kAccumulatorModes.size(); mode++)
        {
            instructions[operation << 5 | mode << 2 | 1] = {kAccumulatorOperations[operation], kAccumulatorModes[mode]};
        }
    }

    // STA has no immediate operand.
    instructions[0x89] = {};

    instructions[0x06] = {kAsl, kZeroPage};
    instructions[0x0A] = {kAslA, kImplied};
    instructions[0x0E] = {kAsl, kAbsolute};
    instructions[0x16] = {kAsl, kZeroPageX};
    instructions[0x1E] = {kAsl, kAbsoluteX};
    instructions[0x26] = {kRol, kZeroPage};
    instructions[0x2A] = {kRolA, kImplied};
    instructions[0x2E] = {kRol, kAbsolute};
    instructions[0x36] = {kRol, kZeroPageX};
    instructions[0x3E] = {kRol, kAbsoluteX};
    instructions[0x46] = {kLsr, kZeroPage};
    instructions[0x4A] = {kLsrA, kImplied};
    instructions[0x4E] = {kLsr, kAbsolute};
    instructions[0x56] = {kLsr, kZeroPageX};
    instructions[0x5E] = {kLsr, kAbsoluteX};
    instructions[0x66] = {kRor, kZeroPage};
    instructions[0x6A] = {kRorA, kImplied};
    instructions[0x6E] = {kRor, kAbsolute};
    instructions[0x76] = {kRor, kZeroPageX};
    instructions[0x7E] = {kRor, kAbsoluteX};
    instructions[0xC6] = {kDec, kZeroPage};
    instructions[0xCE] = {kDec, kAbsolute};
    instructions[0xD6] = {kDec, kZeroPageX};
    instructions[0xDE] = {kDec, kAbsoluteX};
    instructions[0xE6] = {kInc, kZeroPage};
    instructions[0xEE] = {kInc, kAbsolute};
    instructions[0xF6] = {kInc, kZeroPageX};
    instructions[0xFE] = {kInc, kAbsoluteX};

    instructions[0xA2] = {kLdx, kImmediate};
    instructions[0xA6] = {kLdx, kZeroPage};
    instructions[0xAE] = {kLdx, kAbsolute};
    instructions[0xB6] = {kLdx, kZeroPageY};
    instructions[0xBE] = {kLdx, kAbsoluteY};
    instructions[0xA0] = {kLdy, kImmediate};
    instructions[0xA4] = {kLdy, kZeroPage};
    instructions[0xAC] = {kLdy, kAbsolute};
    instructions[0xB4] = {kLdy, kZeroPageX};
    instructions[0xBC] = {kLdy, kAbsoluteX};
    instructions[0x86] = {kStx, kZeroPage};
    instructions[0x8E] = {kStx, kAbsolute};
    instructions[0x96] = {kStx, kZeroPageY};
    instructions[0x84] = {kSty, kZeroPage};
    instructions[0x8C] = {kSty, kAbsolute};
    instructions[0x94] = {kSty, kZeroPageX};
    instructions[0xE0] = {kCpx, kImmediate};
    instructions[0xE4] = {kCpx, kZeroPage};
    instructions[0xEC] = {kCpx, kAbsolute};
    instructions[0xC0] = {kCpy, kImmediate};
    instructions[0xC4] = {kCpy, kZeroPage};
    instructions[0xCC] = {kCpy, kAbsolute};
    instructions[0x24] = {kBit, kZeroPage};
    instructions[0x2C] = {kBit, kAbsolute};

    instructions[0x10] = {kBpl, kRelative};
    instructions[0x30] = {kBmi, kRelative};
    instructions[0x50] = {kBvc, kRelative};
    instructions[0x70] = {kBvs, kRelative};
    instructions[0x90] = {kBcc, kRelative};
    instructions[0xB0] = {kBcs, kRelative};
    instructions[0xD0] = {kBne, kRelative};
    instructions[0xF0] = {kBeq, kRelative};
    instructions[0x00] = {kBrk, kImplied};
    instructions[0x20] = {kJsr, kAbsolute};
    instructions[0x40] = {kRti, kImplied};
    instructions[0x4C] = {kJmp, kAbsolute};
    instructions[0x60] = {kRts, kImplied};
    instructions[0x6C] = {kJmp, kIndirect};

    instructions[0x08] = {kPhp, kImplied};
    instructions[0x18] = {kClc, kImplied};
    instructions[0x28] = {kPlp, kImplied};
    instructions[0x38] = {kSec, kImplied};
    instructions[0x48] = {kPha, kImplied};
    instructions[0x58] = {kCli, kImplied};
    instructions[0x68] = {kPla, kImplied};
    instructions[0x78] = {kSei, kImplied};
    instructions[0x88] = {kDey, kImplied};
    instructions[0x8A] = {kTxa, kImplied};
    instructions[0x98] = {kTya, kImplied};
    instructions[0x9A] = {kTxs, kImplied};
    instructions[0xA8] = {kTay, kImplied};
    instructions[0xAA] = {kTax, kImplied};
    instructions[0xB8] = {kClv, kImplied};
    instructions[0xBA] = {kTsx, kImplied};
    instructions[0xC8] = {kIny, kImplied};
    instructions[0xCA] = {kDex, kImplied};
    instructions[0xD8] = {kCld, kImplied};
    instructions[0xE8] = {kInx, kImplied};
    instructions[0xEA] = {kNop, kImplied};
    instructions[0xF8] = {kSed, kImplied};

    return instructions;
}

constexpr std::array<Instruction, 256> kInstructions = MakeInstructions();

constexpr uint8_t LowByte(uint16_t value)
{
    return static_cast<uint8_t>(value);
}

constexpr uint8_t HighByte(uint16_t value)
{
    return static_cast<uint8_t>(value >> 8);
}

constexpr uint16_t Word(uint8_t low, uint8_t high)
{
    return static_cast<uint16_t>(low | high << 8);
}

// One instruction or interrupt, on the registers and the bus of a Cpu.
class Execution
{
public:
    Execution(Bus& bus, Registers& registers) : bus_(bus), r_(registers)
    {
    }

    void Step();

    // Pushes the PC and `status`, sets the I flag and jumps to the address at `vector`.
    void Interrupt(uint8_t status, uint16_t vector);

    uint16_t ReadWord(uint16_t address);

private:
    uint8_t Fetch();
    uint16_t FetchWord();

    // The 16-bit word at `address` and the next address of the same page. An address at the page's end takes its high
    // byte from the page's start.
    uint16_t ReadPointer(uint16_t address);

    // Reads the operand's bytes and returns its address: the byte's for an immediate operand, the target for a branch
    // or a jump, and 0 for no operand.
    uint16_t OperandAddress(Mode mode);

    void Run(Operation operation, uint16_t address);

    void Push(uint8_t value);
    void PushWord(uint16_t value);
    uint8_t Pull();
    uint16_t PullWord();

    // P as a copy on the stack gives it back: without the two bits that exist only there.
    uint8_t PullStatus();

    bool Flag(uint8_t flag) const;
    void SetFlag(uint8_t flag, bool set);

    // Sets N and Z by `value` and returns it.
    uint8_t Result(uint8_t value);

    void Load(uint8_t& destination, uint16_t address);
    void Add(uint8_t value);
    void Compare(uint8_t value, uint16_t address);
    void Branch(bool taken, uint16_t target);

    // A shift or a rotation: C gets the bit that leaves, and `carry_in` enters.
    uint8_t ShiftLeft(uint8_t value, bool carry_in);
    uint8_t ShiftRight(uint8_t value, bool carry_in);

    Bus& bus_;
    Registers& r_;
};

void Execution::Step()
{
    const uint16_t start = r_.pc;
    const uint8_t opcode = Fetch();
    const Instruction& instruction = kInstructions[opcode];
    if (instruction.operation == Operation::kUndocumented)
    {
        r_.pc = start;
        throw std::runtime_error("The 6502 code at " + xsflib::Hex(start, 4) + " has the undocumented opcode " +
                                 xsflib::Hex(opcode, 2) + ".");
    }

    Run(instruction.operation, OperandAddress(instruction.mode));
}

void Execution::Interrupt(uint8_t status, uint16_t vector)
{
    PushWord(r_.pc);
    Push(status);
    SetFlag(kInterruptDisable, true);
    r_.pc = ReadWord(vector);
}

uint16_t Execution::ReadWord(uint16_t address)
{
    const uint8_t low = bus_.Read(address);

    return Word(low, bus_.Read(static_cast<uint16_t>(address + 1)));
}

uint8_t Execution::Fetch()
{
    return bus_.Read(r_.pc++);
}

uint16_t Execution::FetchWord()
{
    const uint8_t low = Fetch();

    return Word(low, Fetch());
}

uint16_t Execution::ReadPointer(uint16_t address)
{
    const uint8_t low = bus_.Read(address);
    const uint16_t next = Word(static_cast<uint8_t>(address + 1), HighByte(address));

    return Word(low, bus_.Read(next));
}

uint16_t Execution::OperandAddress(Mode mode)
{
    switch (mode)
    {
    case Mode::kImplied:
        return 0;

    case Mode::kImmediate:
        return r_.pc++;

    case Mode::kZeroPage:
        return Fetch();

    case Mode::kZeroPageX:
        return static_cast<uint8_t>(Fetch() + r_.x);

    case Mode::kZeroPageY:
        return static_cast<uint8_t>(Fetch() + r_.y);

    case Mode::kAbsolute:
        return FetchWord();

    case Mode::kAbsoluteX:
        return static_cast<uint16_t>(FetchWord() + r_.x);

    case Mode::kAbsoluteY:
        return static_cast<uint16_t>(FetchWord() + r_.y);

    case Mode::kIndirect:
        return ReadPointer(FetchWord());

    case Mode::kIndirectX:
        return ReadPointer(static_cast<uint8_t>(Fetch() + r_.x));

    case Mode::kIndirectY:
        return static_cast<uint16_t>(ReadPointer(Fetch()) + r_.y);

    case Mode::kRelative:
        {
            const auto offset = static_cast<int8_t>(Fetch());

            return static_cast<uint16_t>(r_.pc + offset);
        }
    }

    return 0;
}

void Execution::Run(Operation operation, uint16_t address)
{
    switch (operation)
    {
    case Operation::kUndocumented:
        break;

    case Operation::kAdc:
        Add(bus_.Read(address));
        break;

    case Operation::kAnd:
        r_.a = Result(r_.a & bus_.Read(address));
        break;

    case Operation::kAsl:
        bus_.Write(address, ShiftLeft(bus_.Read(address), false));
        break;

    case Operation::kAslA:
        r_.a = ShiftLeft(r_.a, false);
        break;

    case Operation::kBcc:
        Branch(!Flag(kCarry), address);
        break;

    case Operation::kBcs:
        Branch(Flag(kCarry), address);
        break;

    case Operation::kBeq:
        Branch(Flag(kZero), address);
        break;

    case Operation::kBit:
        {
            const uint8_t value = bus_.Read(address);
            SetFlag(kZero, (r_.a & value) == 0);
            SetFlag(kNegative, (value & 0x80) != 0);
            SetFlag(kOverflow, (value & 0x40) != 0);
        }
        break;

    case Operation::kBmi:
        Branch(Flag(kNegative), address);
        break;

    case Operation::kBne:
        Branch(!Flag(kZero), address);
        break;

    case Operation::kBpl:
        Branch(!Flag(kNegative), address);
        break;

    case Operation::kBrk:
        // The return address is past the byte after the opcode.
        r_.pc++;
        Interrupt(r_.p | kBreak | kUnused, kIrqVector);
        break;

    case Operation::kBvc:
        Branch(!Flag(kOverflow), address);
        break;

    case Operation::kBvs:
        Branch(Flag(kOverflow), address);
        break;

    case Operation::kClc:
        SetFlag(kCarry, false);
        break;

    case Operation::kCld:
        SetFlag(kDecimal, false);
        break;

    case Operation::kCli:
        SetFlag(kInterruptDisable, false);
        break;

    case Operation::kClv:
        SetFlag(kOverflow, false);
        break;

    case Operation::kCmp:
        Compare(r_.a, address);
        break;

    case Operation::kCpx:
        Compare(r_.x, address);
        break;

    case Operation::kCpy:
        Compare(r_.y, address);
        break;

    case Operation::kDec:
        bus_.Write(address, Result(static_cast<uint8_t>(bus_.Read(address) - 1)));
        break;

    case Operation::kDex:
        r_.x = Result(static_cast<uint8_t>(r_.x - 1));
        break;

    case Operation::kDey:
        r_.y = Result(static_cast<uint8_t>(r_.y - 1));
        break;

    case Operation::kEor:
        r_.a = Result(r_.a ^ bus_.Read(address));
        break;

    case Operation::kInc:
        bus_.Write(address, Result(static_cast<uint8_t>(bus_.Read(address) + 1)));
        break;

    case Operation::kInx:
        r_.x = Result(static_cast<uint8_t>(r_.x + 1));
        break;

    case Operation::kIny:
        r_.y = Result(static_cast<uint8_t>(r_.y + 1));
        break;

    case Operation::kJmp:
        r_.pc = address;
        break;

    case Operation::kJsr:
        // The return address on the stack is the address of the instruction's last byte.
        PushWord(static_cast<uint16_t>(r_.pc - 1));
        r_.pc = address;
        break;

    case Operation::kLda:
        Load(r_.a, address);
        break;

    case Operation::kLdx:
        Load(r_.x, address);
        break;

    case Operation::kLdy:
        Load(r_.y, address);
        break;

    case Operation::kLsr:
        bus_.Write(address, ShiftRight(bus_.Read(address), false));
        break;

    case Operation::kLsrA:
        r_.a = ShiftRight(r_.a, false);
        break;

    case Operation::kNop:
        break;

    case Operation::kOra:
        r_.a = Result(r_.a | bus_.Read(address));
        break;

    case Operation::kPha:
        Push(r_.a);
        break;

    case Operation::kPhp:
        Push(r_.p | kBreak | kUnused);
        break;

    case Operation::kPla:
        r_.a = Result(Pull());
        break;

    case Operation::kPlp:
        r_.p = PullStatus();
        break;

    case Operation::kRol:
        bus_.Write(address, ShiftLeft(bus_.Read(address), Flag(kCarry)));
        break;

    case Operation::kRolA:
        r_.a = ShiftLeft(r_.a, Flag(kCarry));
        break;

    case Operation::kRor:
        bus_.Write(address, ShiftRight(bus_.Read(address), Flag(kCarry)));
        break;

    case Operation::kRorA:
        r_.a = ShiftRight(r_.a, Flag(kCarry));
        break;

    case Operation::kRti:
        r_.p = PullStatus();
        r_.pc = PullWord();
        break;

    case Operation::kRts:
        r_.pc = static_cast<uint16_t>(PullWord() + 1);
        break;

    case Operation::kSbc:
        // A - M - (1 - C) is A + ~M + C.
        Add(static_cast<uint8_t>(~bus_.Read(address)));
        break;

    case Operation::kSec:
        SetFlag(kCarry, true);
        break;

    case Operation::kSed:
        SetFlag(kDecimal, true);
        break;

    case Operation::kSei:
        SetFlag(kInterruptDisable, true);
        break;

    case Operation::kSta:
        bus_.Write(address, r_.a);
        break;

    case Operation::kStx:
        bus_.Write(address, r_.x);
        break;

    case Operation::kSty:
        bus_.Write(address, r_.y);
        break;

    case Operation::kTax:
        r_.x = Result(r_.a);
        break;

    case Operation::kTay:
        r_.y = Result(r_.a);
        break;

    case Operation::kTsx:
        r_.x = Result(r_.s);
        break;

    case Operation::kTxa:
        r_.a = Result(r_.x);
        break;

    case Operation::kTxs:
        r_.s = r_.x;
        break;

    case Operation::kTya:
        r_.a = Result(r_.y);
        break;
    }
}

void Execution::Push(uint8_t value)
{
    bus_.Write(kStackPage | r_.s, value);
    r_.s--;
}

void Execution::PushWord(uint16_t value)
{
    Push(HighByte(value));
    Push(LowByte(value));
}

uint8_t Execution::Pull()
{
    r_.s++;

    return bus_.Read(kStackPage | r_.s);
}

uint16_t Execution::PullWord()
{
    const uint8_t low = Pull();

    return Word(low, Pull());
}

uint8_t Execution::PullStatus()
{
    return Pull() & static_cast<uint8_t>(~(kBreak | kUnused));
}

bool Execution::Flag(uint8_t flag) const
{
    return (r_.p & flag) != 0;
}

void Execution::SetFlag(uint8_t flag, bool set)
{
    r_.p = static_cast<uint8_t>(set ? r_.p | flag : r_.p & ~flag);
}

uint8_t Execution::Result(uint8_t value)
{
    SetFlag(kZero, value == 0);
    SetFlag(kNegative, (value & 0x80) != 0);

    return value;
}

void Execution::Load(uint8_t& destination, uint16_t address)
{
    destination = Result(bus_.Read(address));
}

void Execution::Add(uint8_t value)
{
    const int sum = r_.a + value + (Flag(kCarry) ? 1 : 0);
    const auto result = static_cast<uint8_t>(sum);
    SetFlag(kCarry, sum > 0xFF);
    SetFlag(kOverflow, ((r_.a ^ result) & (value ^ result) & 0x80) != 0);
    r_.a = Result(result);
}

void Execution::Compare(uint8_t value, uint16_t address)
{
    const uint8_t operand = bus_.Read(address);
    SetFlag(kCarry, value >= operand);
    Result(static_cast<uint8_t>(value - operand));
}

void Execution::Branch(bool taken, uint16_t target)
{
    if (taken)
    {
        r_.pc = target;
    }
}

uint8_t Execution::ShiftLeft(uint8_t value, bool carry_in)
{
    SetFlag(kCarry, (value & 0x80) != 0);

    return Result(static_cast<uint8_t>(value << 1 | (carry_in ? 1 : 0)));
}

uint8_t Execution::ShiftRight(uint8_t value, bool carry_in)
{
    SetFlag(kCarry, (value & 0x01) != 0);

    return Result(static_cast<uint8_t>(value >> 1 | (carry_in ? 0x80 : 0)));
}

} // namespace

Cpu::Cpu(Bus& bus) : bus_(bus)
{
}

const Registers& Cpu::Regs() const
{
    return registers_;
}

void Cpu::SetRegs(const Registers& registers)
{
    registers_ = registers;
}

void Cpu::Reset()
{
    registers_.s = static_cast<uint8_t>(registers_.s - 3);
    registers_.p |= kInterruptDisable;
    registers_.pc = Execution(bus_, registers_).ReadWord(kResetVector);
}

void Cpu::Nmi()
{
    Execution(bus_, registers_).Interrupt(registers_.p | kUnused, kNmiVector);
}

void Cpu::Step()
{
    Execution(bus_, registers_).Step();
}

} // namespace ntdlib::mos6502
