// SPDX-License-Identifier: MIT

// Bytes mapped at a base address: a cartridge image, a file or a block of memory that code reads by the addresses that
// a console gives it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace ntdlib
{

// A view of bytes whose first byte has the address `base`. All reads take addresses and are bounds-checked: a read
// outside the bytes returns 0 rather than failing. Callers check addresses with Contains() where it matters. The view
// keeps no copy: the bytes have to outlive it.
class MappedBytes
{
public:
    MappedBytes() = default;

    MappedBytes(std::span<const uint8_t> bytes, uint32_t base) : bytes_(bytes), base_(base)
    {
    }

    bool Contains(uint32_t addr, uint32_t len = 1) const
    {
        return addr >= base_ && uint64_t(addr) - base_ + len <= bytes_.size();
    }

    uint8_t U8(uint32_t addr) const
    {
        return Contains(addr) ? bytes_[addr - base_] : 0;
    }

    int8_t S8(uint32_t addr) const
    {
        return int8_t(U8(addr));
    }

    uint16_t U16(uint32_t addr) const
    {
        return uint16_t(U8(addr) | (U8(addr + 1) << 8));
    }

    uint32_t U32(uint32_t addr) const
    {
        return U16(addr) | (uint32_t(U16(addr + 2)) << 16);
    }

    int32_t S32(uint32_t addr) const
    {
        return int32_t(U32(addr));
    }

    // Returns a pointer to the byte at `addr`, or nullptr if the address is outside the bytes.
    const uint8_t* Ptr(uint32_t addr) const
    {
        return Contains(addr) ? &bytes_[addr - base_] : nullptr;
    }

    // Returns the address of the first byte.
    uint32_t Base() const
    {
        return base_;
    }

    // Returns the address just past the bytes.
    uint32_t End() const
    {
        return base_ + uint32_t(bytes_.size());
    }

    size_t Size() const
    {
        return bytes_.size();
    }

private:
    std::span<const uint8_t> bytes_;
    uint32_t base_ = 0;
};

} // namespace ntdlib
