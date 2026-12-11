// SPDX-License-Identifier: MIT

// Checks the decoder of Windows-1252 text (windows1252.h). The expected text comes from Microsoft's table of code page
// 1252, as Unicode publishes it (CP1252.TXT).

#include "ntdlib/windows1252.h"

#include <cstdint>
#include <string>
#include <vector>

#include "xsflib/testing/check.h"

namespace
{

using ntdlib::DecodeWindows1252;
using xsflib::testing::Check;

std::string Decode(const std::vector<uint8_t>& bytes)
{
    return DecodeWindows1252(bytes);
}

// ASCII stays as it is, and Latin-1 takes two bytes of UTF-8.
void TestAsciiAndLatin1()
{
    Check(Decode({'G', 'A', 'X'}) == "GAX", "ASCII decodes as itself");
    Check(Decode({0xA0, 0xA9, 0xE9, 0xFF}) == "\xC2\xA0\xC2\xA9\xC3\xA9\xC3\xBF",
          "Latin-1 decodes to U+00A0 to U+00FF");
}

// Bytes 0x80 to 0x9F follow the table: 0x92 is the right single quotation mark, 0x80 the euro sign. The five codes that
// the table leaves undefined become %XX.
void TestCodesFrom0x80()
{
    Check(Decode({'I', 0x92, 'm'}) == "I\xE2\x80\x99m", "0x92 decodes to U+2019");
    Check(Decode({0x80, 0x9F}) == "\xE2\x82\xAC\xC5\xB8", "0x80 and 0x9F decode to U+20AC and U+0178");
    Check(Decode({0x81, 0x8D, 0x8F, 0x90, 0x9D}) == "%81%8D%8F%90%9D", "the undefined codes become %XX");
}

} // namespace

int main()
{
    TestAsciiAndLatin1();
    TestCodesFrom0x80();

    return xsflib::testing::Summary("windows1252");
}
