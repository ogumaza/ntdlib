// SPDX-License-Identifier: MIT

// Tests of the copy of a file's bytes in a byte order (src/common/byte_order_copy.h), on bytes made by hand.

#include "common/byte_order_copy.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/testing/check.h"

namespace
{

using ntdlib::detail::ByteOrderCopy;
using xsflib::testing::ErrorOf;
using Bytes = std::vector<uint8_t>;

// Each field goes into the copy in the copy's order, with the value that the file gives in its order. Bytes read as
// they are stay, and so does each byte that no read reaches. A field read again is written once.
void TestFields()
{
    const Bytes file = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0, 0x11, 0x22};
    ByteOrderCopy copy(file, true, false);

    const uint32_t word = copy.U32(0);
    const uint16_t half = copy.U16(4);
    const uint16_t again = copy.U16(4);
    const uint8_t byte = copy.U8(6);
    const std::span<const uint8_t> kept = copy.Bytes(7, 2);
    const bool marked = copy.Marked(8);
    const bool unmarked = copy.Marked(9);
    const Bytes out = copy.Take();

    XSFLIB_CHECK(word == 0x12345678 && half == 0x9ABC && again == 0x9ABC && byte == 0xDE);
    XSFLIB_CHECK(kept.size() == 2 && kept[0] == 0xF0 && kept[1] == 0x11);
    XSFLIB_CHECK(marked && !unmarked);
    XSFLIB_CHECK((out == Bytes{0x78, 0x56, 0x34, 0x12, 0xBC, 0x9A, 0xDE, 0xF0, 0x11, 0x22}));
}

// A copy in the file's order keeps every byte. The reads give the values of the file's order.
void TestSameOrder()
{
    const Bytes file = {0x01, 0x02, 0x03, 0x04};
    ByteOrderCopy copy(file, false, false);

    const uint16_t first = copy.U16(0);
    const uint16_t second = copy.U16(2);

    XSFLIB_CHECK(first == 0x0201 && second == 0x0403);
    XSFLIB_CHECK(copy.Take() == file);
}

// A field that overlaps another field throws, and so does a read past the end. Bytes read as they are overlap a wider
// field too.
void TestRefusals()
{
    const Bytes file(8, 0);
    ByteOrderCopy copy(file, true, false);
    copy.U32(0);

    const std::string inside = ErrorOf<xsflib::FormatError>([&] { copy.U16(2); });
    const std::string across = ErrorOf<xsflib::FormatError>([&] { copy.U32(2); });
    const std::string bytes = ErrorOf<xsflib::FormatError>([&] { copy.Bytes(3, 1); });
    const std::string past = ErrorOf<xsflib::FormatError>([&] { copy.U32(6); });

    XSFLIB_CHECK(inside == "structures that overlap" && across == "structures that overlap");
    XSFLIB_CHECK(bytes == "structures that overlap");
    XSFLIB_CHECK(past == "read out of bounds at offset 6");
}

} // namespace

int main()
{
    TestFields();
    TestSameOrder();
    TestRefusals();

    return xsflib::testing::Summary("byte order copy");
}
