// SPDX-License-Identifier: MIT

// The DS's main memory: 4 MiB from 0x02000000. The memory repeats up to 0x02FFFFFF. A DSi in DSi mode has 16 MiB. A
// copy of main memory, such as Machine::MainMemory, is a span whose first byte is the byte at kMainMemory.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>

#include "xsflib/bytes.h"
#include "xsflib/text.h"

namespace ntdlib::ntr
{

// The address of main memory's first byte, and the memory's size.
inline constexpr uint32_t kMainMemory = 0x02000000;
inline constexpr uint32_t kMainMemorySize = 0x400000;
inline constexpr uint32_t kDsiMainMemorySize = 0x1000000;

// The end of the area of the address space in which main memory repeats.
inline constexpr uint32_t kMainMemoryAreaEnd = 0x03000000;

// Whether `memory`, a copy of main memory, has the byte at `address`.
inline bool InMainMemory(std::span<const uint8_t> memory, uint32_t address)
{
    return xsflib::Holds(memory.size(), kMainMemory, address, 1);
}

// Whether `memory`, a copy of main memory, has the byte at `address` and the `bytes` bytes from it. With 0 bytes, the
// byte at `address` must still be there.
inline bool InMainMemory(std::span<const uint8_t> memory, uint32_t address, std::size_t bytes)
{
    return xsflib::Holds(memory.size(), kMainMemory, address, std::max<std::size_t>(bytes, 1));
}

// Throws std::runtime_error when `memory`, a copy of main memory, doesn't have the `bytes` bytes at `address`.
inline void CheckInMainMemory(std::span<const uint8_t> memory, uint32_t address, std::size_t bytes)
{
    if (!InMainMemory(memory, address, bytes))
    {
        throw std::runtime_error(xsflib::Hex(address, 8, true) + " is outside main memory");
    }
}

// The byte, the little-endian halfword or the little-endian word at `address` of `memory`, a copy of main memory.
// Each throws std::runtime_error when `memory` doesn't have every byte of it.
inline uint8_t MainMemoryByte(std::span<const uint8_t> memory, uint32_t address)
{
    CheckInMainMemory(memory, address, 1);

    return memory[address - kMainMemory];
}

inline uint16_t MainMemoryHalf(std::span<const uint8_t> memory, uint32_t address)
{
    CheckInMainMemory(memory, address, 2);

    return xsflib::LoadLe16(&memory[address - kMainMemory]);
}

inline uint32_t MainMemoryWord(std::span<const uint8_t> memory, uint32_t address)
{
    CheckInMainMemory(memory, address, 4);

    return xsflib::LoadLe32(&memory[address - kMainMemory]);
}

// Whether `memory`, a copy of main memory, contains `data` at `address`.
inline bool MainMemoryContains(std::span<const uint8_t> memory, uint32_t address, std::span<const uint8_t> data)
{
    if (!InMainMemory(memory, address, data.size()))
    {
        return false;
    }

    return std::ranges::equal(memory.subspan(address - kMainMemory, data.size()), data);
}

} // namespace ntdlib::ntr
