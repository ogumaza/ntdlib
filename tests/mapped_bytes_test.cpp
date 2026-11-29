// SPDX-License-Identifier: MIT

// Checks MappedBytes in mapped_bytes.h: reads by address in little-endian order, the bounds of the bytes, and the 0
// that a read outside them gives.

#include "ntdlib/mapped_bytes.h"

#include <cstdint>
#include <vector>

#include "xsflib/testing/check.h"

namespace
{

using ntdlib::MappedBytes;
using xsflib::testing::Check;

constexpr uint32_t kBase = 0x08000000;

const std::vector<uint8_t> kBytes = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0};

void TestReads()
{
    const MappedBytes bytes(kBytes, kBase);

    Check(bytes.U8(kBase) == 0x12, "the first byte is at the base");
    Check(bytes.S8(kBase + 4) == int8_t(0x9A), "a signed byte keeps its sign");
    Check(bytes.U16(kBase + 1) == 0x5634, "a halfword reads in little-endian order at any address");
    Check(bytes.U32(kBase) == 0x78563412, "a word reads in little-endian order");
    Check(bytes.S32(kBase + 4) == int32_t(0xF0DEBC9A), "a signed word keeps its sign");
    Check(bytes.Ptr(kBase + 2) == kBytes.data() + 2, "a pointer points into the bytes");
}

void TestBounds()
{
    const MappedBytes bytes(kBytes, kBase);

    Check(bytes.Contains(kBase, 8), "the bytes contain all of themselves");
    Check(!bytes.Contains(kBase, 9), "the bytes don't contain one more");
    Check(!bytes.Contains(kBase - 1), "the bytes don't contain the address before the base");
    Check(!bytes.Contains(0xFFFFFFFF, 2), "a read past the end of the address space is outside");
    Check(bytes.End() == kBase + 8, "the end is just past the last byte");
    Check(bytes.Size() == 8, "the size is the count of the bytes");
}

void TestOutside()
{
    const MappedBytes bytes(kBytes, kBase);

    Check(bytes.U8(kBase + 8) == 0 && bytes.U8(kBase - 1) == 0, "a byte outside reads as 0");
    Check(bytes.U16(kBase + 7) == 0x00F0, "a halfword across the end reads 0 past it");
    Check(bytes.U32(kBase + 6) == 0x0000F0DE, "a word across the end reads 0 past it");
    Check(bytes.Ptr(kBase + 8) == nullptr, "a pointer outside is null");
    Check(MappedBytes().Size() == 0 && MappedBytes().U8(0) == 0, "an empty view reads 0 everywhere");
}

void TestBaseZero()
{
    const MappedBytes bytes(kBytes, 0);

    Check(bytes.U8(0) == 0x12 && bytes.U8(7) == 0xF0, "a view at base 0 reads by offset");
    Check(bytes.U8(8) == 0, "a view at base 0 reads 0 past its end");
}

} // namespace

int main()
{
    TestReads();
    TestBounds();
    TestOutside();
    TestBaseZero();

    return xsflib::testing::Summary("mapped_bytes");
}
