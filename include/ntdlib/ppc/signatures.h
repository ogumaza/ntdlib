// SPDX-License-Identifier: MIT

// Signatures of PowerPC code that leave out what the linker fills in. The same function linked at another address, or
// against data at other addresses, gives the same masked words. A function whose code differs in any other field gives
// other ones.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "xsflib/bytes.h"

#include "ntdlib/ppc/branch.h"

namespace ntdlib::ppc
{

// Whether `opcode` is that of addi, addis or a D-form load or store. The linker may fill in their immediates.
constexpr bool IsDForm(uint32_t opcode)
{
    return opcode == 14 || opcode == 15 || (opcode >= 32 && opcode <= 55);
}

// A word of code with the fields that the linker fills in cleared: the offset of a b or bl, and the immediate of an
// addis or of a load, store or add that doesn't address the stack (r1). With `constants`, the immediate of an li (an
// addi from r0) stays: a constant that the code passes. A signature can then cover the constant.
constexpr uint32_t MaskedWord(uint32_t word, bool constants = false)
{
    const uint32_t opcode = word >> 26;
    const uint32_t base = word >> 16 & 31;
    if (opcode == 18)
    {
        return word & kBranchBits;
    }
    if (constants && opcode == 14 && base == 0)
    {
        return word;
    }
    if (IsDForm(opcode) && (opcode == 15 || base != 1))
    {
        return word & 0xffff0000;
    }

    return word;
}

// The FNV-1a hash of `code`'s masked words (MaskedWord, with `constants`), each in big-endian order.
inline uint64_t MaskedHash(std::span<const uint8_t> code, bool constants = false)
{
    uint64_t hash = 0xcbf29ce484222325;
    for (std::size_t i = 0; i + 4 <= code.size(); i += 4)
    {
        const uint32_t word = MaskedWord(xsflib::LoadBe32(&code[i]), constants);
        for (int shift = 24; shift >= 0; shift -= 8)
        {
            hash ^= word >> shift & 0xff;
            hash *= 0x100000001b3;
        }
    }

    return hash;
}

// The words of the function that starts at `code`'s first byte, up to its first exit that no forward branch of the
// function passes, at most `limit`. An exit always leaves the function: blr, bctr, a b to a place before the function,
// or a tail call forward. A b forward is a tail call where its target is `limit` words or more from the start, past
// `code`, or right after a blr, a bctr or a word of padding (0): such a target starts a later function. A b forward
// over an early return to the rest of the function has the same shape, and the function ends at that b. Another forward
// branch counts where its target is within `limit` words of the start. Without an exit within `limit` words, or in
// `code`, it gives the words up to there.
inline std::size_t FunctionWords(std::span<const uint8_t> code, std::size_t limit = 4096)
{
    constexpr uint32_t kBlr = 0x4e800020;
    constexpr uint32_t kBctr = 0x4e800420;
    const std::size_t words = std::min(code.size() / 4, limit);
    const auto starts_function = [&code, words](std::size_t target)
    {
        if (target >= words)
        {
            return true;
        }

        const uint32_t before = xsflib::LoadBe32(&code[4 * (target - 1)]);
        return before == kBlr || before == kBctr || before == 0;
    };

    std::size_t reach = 0;
    for (std::size_t i = 0; i < words; i++)
    {
        const uint32_t word = xsflib::LoadBe32(&code[4 * i]);
        const uint32_t opcode = word >> 26;
        const bool b = (word & kBranchBits) == kB;
        int32_t offset = 0;
        if (b)
        {
            offset = BranchOffset(word);
        }
        else if (opcode == 16 && (word & 3) == 0)
        {
            offset = static_cast<int16_t>(word & 0xfffc);
        }
        const std::size_t target = i + static_cast<std::size_t>(offset / 4);
        const bool back_out = b && offset < 0 && static_cast<std::size_t>(-offset / 4) > i;
        const bool forward_out = b && offset > 0 && starts_function(target);
        const bool exit = word == kBlr || word == kBctr || back_out || forward_out;
        if (exit && i >= reach)
        {
            return i + 1;
        }

        if (offset > 0 && target < limit && !forward_out)
        {
            reach = std::max(reach, target);
        }
    }

    return words;
}

} // namespace ntdlib::ppc
