// SPDX-License-Identifier: MIT

// An interpreter of the NES's CPU: MOS Technology's 6502 without the decimal mode. The D flag can be set and cleared,
// and ADC and SBC ignore it. It runs the 151 documented opcodes, the reset and the NMI. An undocumented opcode is an
// error.
//
// Written to run a game's sound driver. The interpreter follows MOS Technology's MCS6500 programming manual. It counts
// no cycles. The caller decides when an NMI comes, by the instructions that have run. The interpreter makes each access
// that an instruction's operation names. It leaves out the accesses that the chip makes beside them: the read before an
// indexed address crosses a page, and the write of the old value by an instruction that changes a byte of memory.

#pragma once

#include <cstdint>

namespace ntdlib::mos6502
{

// The bits of the status register P. Bits 4 and 5 exist only in the copies on the stack.
constexpr uint8_t kCarry = 0x01;
constexpr uint8_t kZero = 0x02;
constexpr uint8_t kInterruptDisable = 0x04;
constexpr uint8_t kDecimal = 0x08;
constexpr uint8_t kBreak = 0x10;  // set in the copy that BRK and PHP push, clear in the copy that an NMI pushes
constexpr uint8_t kUnused = 0x20; // set in every copy
constexpr uint8_t kOverflow = 0x40;
constexpr uint8_t kNegative = 0x80;

// The addresses of the vectors, and the page of the stack.
constexpr uint16_t kNmiVector = 0xFFFA;
constexpr uint16_t kResetVector = 0xFFFC;
constexpr uint16_t kIrqVector = 0xFFFE; // BRK's too
constexpr uint16_t kStackPage = 0x0100;

// The memory and the devices that the CPU accesses.
class Bus
{
public:
    virtual ~Bus() = default;

    virtual uint8_t Read(uint16_t address) = 0;
    virtual void Write(uint16_t address, uint8_t value) = 0;
};

struct Registers
{
    friend bool operator==(const Registers&, const Registers&) = default;

    uint8_t a = 0;
    uint8_t x = 0;
    uint8_t y = 0;
    uint8_t s = 0;
    uint8_t p = 0;   // bits 4 and 5 stay clear
    uint16_t pc = 0; // the address of the next instruction
};

class Cpu
{
public:
    // A CPU with every register at 0. The caller resets it or sets its registers before the first step.
    explicit Cpu(Bus& bus);
    Cpu(const Cpu&) = delete;
    Cpu& operator=(const Cpu&) = delete;

    const Registers& Regs() const;
    void SetRegs(const Registers& registers);

    // The reset: the I flag is set, S goes down by 3 and the PC comes from the reset vector. The other registers keep
    // their values. S is 0xFD after the reset of a new CPU, as on the NES at power-on.
    void Reset();

    // The non-maskable interrupt: pushes the PC and P, sets the I flag and jumps to the address in the NMI vector.
    void Nmi();

    // Runs one instruction. Throws std::runtime_error on an undocumented opcode. The PC stays at that opcode.
    void Step();

private:
    Bus& bus_;
    Registers registers_;
};

} // namespace ntdlib::mos6502
