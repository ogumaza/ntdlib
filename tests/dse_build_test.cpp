// SPDX-License-Identifier: MIT

// Tests of the build of DSE's driver in a game's code (ntdlib/dse/build.h), on made-up ARM code: a table of 112
// handlers, the handlers, and a function that they call. The revolution build's tests use made-up PowerPC code in a
// DOL: the table in a data section, and the handlers in a text section.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/dol.h"
#include "ntdlib/dse/build.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ppc/branch.h"
#include "ntdlib/testing/byte_writer.h"
#include "ntdlib/testing/dol_files.h"

namespace
{

namespace dse = ntdlib::dse;

constexpr uint32_t kReturn = 0xE12FFF1E; // bx lr
constexpr std::size_t kHandlers = 112;

// The parts of a made-up driver's code. A test can change one of them.
struct Driver
{
    uint32_t constant = 0x00001234; // a word in the literal pool of the called function
    uint8_t first_handler_value = 1;
};

bool Unsupported(std::size_t code)
{
    return code % 8 == 3 || code % 8 == 5 || code == kHandlers - 1;
}

// The driver's code at `base`: the table, the shared handler of the unsupported codes, a handler for each other code
// (mov r0, #value; bl helper; bx lr), then the helper. The helper loads a pointer into its code and a constant.
std::vector<uint8_t> DriverCode(uint32_t base, const Driver& driver)
{
    const uint32_t unsupported = base + 4 * kHandlers;
    const uint32_t first = unsupported + 4;
    std::size_t supported = 0;
    for (std::size_t code = 0; code < kHandlers; code++)
    {
        supported += Unsupported(code) ? 0 : 1;
    }
    const uint32_t helper = first + 12 * static_cast<uint32_t>(supported);

    std::vector<uint32_t> words;
    for (std::size_t code = 0, handler = 0; code < kHandlers; code++)
    {
        words.push_back(Unsupported(code) ? unsupported : first + 12 * static_cast<uint32_t>(handler++));
    }
    words.push_back(kReturn);
    for (std::size_t handler = 0; handler < supported; handler++)
    {
        const uint32_t at = first + 12 * static_cast<uint32_t>(handler);
        const uint32_t value = handler == 0 ? driver.first_handler_value : static_cast<uint32_t>(handler + 1);
        words.push_back(0xE3A00000 | value);
        words.push_back(0xEB000000 | ((helper - (at + 4 + 8)) >> 2 & 0xFFFFFF));
        words.push_back(kReturn);
    }
    words.push_back(0xE59F1004); // ldr r1, [pc, #4]
    words.push_back(0xE59F2004); // ldr r2, [pc, #4]
    words.push_back(kReturn);
    words.push_back(helper);
    words.push_back(driver.constant);

    return ntdlib::testing::ByteWriter(false).U32s(words).Take();
}

std::vector<dse::DriverCode> Find(uint32_t base, const Driver& driver)
{
    const std::vector<uint8_t> bytes = DriverCode(base, driver);
    const std::vector<dse::CodeBlock> code = {{base, bytes}};

    return dse::FindDriverCode(code);
}

// The table, and the code that it reaches: the shared handler, 83 handlers and the helper.
void TestFindsTheTable()
{
    const std::vector<dse::DriverCode> found = Find(0x02000000, {});

    XSFLIB_CHECK(found.size() == 1);
    XSFLIB_CHECK(found.at(0).table == 0x02000000);
    XSFLIB_CHECK(found.at(0).block == 0);
    XSFLIB_CHECK(found.at(0).functions == 85);
    XSFLIB_CHECK(found.at(0).words == 1 + 83 * 3 + 3);
}

// The same code at another address, or in an overlay after another block, gives the same fingerprint.
void TestFingerprintMovesWithTheCode()
{
    const uint64_t at_start = Find(0x02000000, {}).at(0).fingerprint;
    const std::vector<uint8_t> moved = DriverCode(0x02180000, {});
    const std::vector<uint8_t> other(0x400, 0);
    const std::vector<dse::CodeBlock> code = {{0x02000000, other}, {0x02180000, moved}};

    const std::vector<dse::DriverCode> found = dse::FindDriverCode(code);

    XSFLIB_CHECK(Find(0x02100000, {}).at(0).fingerprint == at_start);
    XSFLIB_CHECK(found.size() == 1);
    XSFLIB_CHECK(found.at(0).block == 1);
    XSFLIB_CHECK(found.at(0).table == 0x02180000);
    XSFLIB_CHECK(found.at(0).fingerprint == at_start);
}

// A changed immediate in a handler, or a changed constant in the pool of a function that the handlers call, gives
// another fingerprint.
void TestFingerprintSeesChangedCode()
{
    const uint64_t original = Find(0x02000000, {}).at(0).fingerprint;

    const uint64_t handler = Find(0x02000000, {.first_handler_value = 0x7F}).at(0).fingerprint;
    const uint64_t constant = Find(0x02000000, {.constant = 0x00001235}).at(0).fingerprint;

    XSFLIB_CHECK(handler != original);
    XSFLIB_CHECK(constant != original);
}

// Made-up code is no build that the model covers, as ARM code or as Thumb code. Code without a table has none, and
// neither has a table that mixes ARM and Thumb handlers.
void TestUnknownBuild()
{
    const std::vector<uint8_t> bytes = DriverCode(0x02000000, {});
    std::vector<uint8_t> thumb = bytes;
    for (std::size_t i = 0; i < kHandlers; i++)
    {
        thumb[4 * i] |= 1;
    }
    std::vector<uint8_t> mixed = bytes;
    mixed[0] |= 1;
    const std::vector<uint8_t> plain(0x1000, 0);

    const std::vector<dse::CodeBlock> made_up = {{0x02000000, bytes}};
    const std::vector<dse::CodeBlock> thumb_code = {{0x02000000, thumb}};
    const std::vector<dse::CodeBlock> mixed_code = {{0x02000000, mixed}};
    const std::vector<dse::CodeBlock> no_table = {{0x02000000, plain}};

    const std::vector<dse::DriverCode> found = dse::FindDriverCode(thumb_code);

    XSFLIB_CHECK(!dse::BuildOf(made_up));
    XSFLIB_CHECK(!dse::BuildOf(std::vector<dse::CodeBlock>{}));
    XSFLIB_CHECK(found.size() == 1);
    XSFLIB_CHECK(found.at(0).thumb);
    XSFLIB_CHECK(found.at(0).table == 0x02000000);
    XSFLIB_CHECK(!dse::BuildOf(thumb_code));
    XSFLIB_CHECK(dse::FindDriverCode(mixed_code).empty());
    XSFLIB_CHECK(dse::FindDriverCode(no_table).empty());
}

// The pointers that a fingerprint leaves out: from 0x01FF8000 up to main memory's end, and from 0x027C0000 up to
// 0x02800000. The words next to each end aren't pointers.
void TestPointsIntoMemory()
{
    XSFLIB_CHECK(!dse::PointsIntoMemory(0x01FF7FFF));
    XSFLIB_CHECK(dse::PointsIntoMemory(0x01FF8000));
    XSFLIB_CHECK(dse::PointsIntoMemory(0x02000000));
    XSFLIB_CHECK(dse::PointsIntoMemory(0x023FFFFF));
    XSFLIB_CHECK(!dse::PointsIntoMemory(0x02400000));
    XSFLIB_CHECK(!dse::PointsIntoMemory(0x027BFFFF));
    XSFLIB_CHECK(dse::PointsIntoMemory(0x027C0000));
    XSFLIB_CHECK(dse::PointsIntoMemory(0x027FFFFF));
    XSFLIB_CHECK(!dse::PointsIntoMemory(0x02800000));
    XSFLIB_CHECK(!dse::PointsIntoMemory(0));
}

// A branch (bits 25 to 27 of 101, under any condition) keeps only its top byte, and a pointer becomes 0x02AAAAAA. Any
// other word gives nothing, 0x02AAAAAA itself included: it is between the two ranges of pointers.
void TestMaskedMovingWord()
{
    XSFLIB_CHECK(dse::MaskedMovingWord(0xEB001234) == 0xEB000000);
    XSFLIB_CHECK(dse::MaskedMovingWord(0x0AFFFFFF) == 0x0A000000);
    XSFLIB_CHECK(dse::MaskedMovingWord(0xFBFFFFFE) == 0xFB000000);
    XSFLIB_CHECK(dse::MaskedMovingWord(0x020A7FAC) == 0x02AAAAAA);
    XSFLIB_CHECK(dse::MaskedMovingWord(0x027C0000) == 0x02AAAAAA);
    XSFLIB_CHECK(dse::MaskedMovingWord(0xE3A00001) == std::nullopt);
    XSFLIB_CHECK(dse::MaskedMovingWord(0x02400000) == std::nullopt);
    XSFLIB_CHECK(dse::MaskedMovingWord(0x02AAAAAA) == std::nullopt);
    XSFLIB_CHECK(dse::MaskedMovingWord(0) == std::nullopt);
}

// The words of `code` as a block at 0x02000000.
std::vector<uint8_t> Bytes(const std::vector<uint32_t>& code)
{
    return ntdlib::testing::ByteWriter(false).U32s(code).Take();
}

// A function ends at its first unconditional exit that no forward branch passes: LDR into pc, a data-processing write
// to pc, or BX. A conditional BX doesn't end it, and a forward branch past 4,096 words doesn't extend it.
void TestArmFunctionWords()
{
    constexpr uint32_t kBase = 0x02000000;
    const std::vector<uint8_t> passed = Bytes({0xE3500000, 0x0A000001, kReturn, 0xE3A00001, 0xE49DF004, 0xE1A00000});
    const std::vector<uint8_t> moved = Bytes({0xE3A00001, 0xE1A0F00E, 0xE1A00000});
    const std::vector<uint8_t> conditional = Bytes({0x112FFF1E, kReturn, 0xE1A00000});
    const std::vector<uint8_t> far = Bytes({0x0A001388, kReturn, 0xE1A00000});

    XSFLIB_CHECK(dse::ArmFunctionWords({kBase, passed}, kBase) == 5);
    XSFLIB_CHECK(dse::ArmFunctionWords({kBase, moved}, kBase) == 2);
    XSFLIB_CHECK(dse::ArmFunctionWords({kBase, conditional}, kBase) == 2);
    XSFLIB_CHECK(dse::ArmFunctionWords({kBase, far}, kBase) == 2);
}

// A block for each part of the code, in order, with the part's address and a view of its bytes.
void TestCodeBlocksOf()
{
    const std::vector<ntdlib::ntr::LoadedCode> code = {{.address = 0x02000000, .bytes = {1, 2, 3, 4}},
                                                       {.address = 0x02180000, .bytes = {5, 6}, .overlay = 3}};

    const std::vector<dse::CodeBlock> blocks = dse::CodeBlocksOf(code);

    XSFLIB_CHECK(blocks.size() == 2);
    XSFLIB_CHECK(blocks.at(0).address == 0x02000000);
    XSFLIB_CHECK(blocks.at(0).bytes.data() == code[0].bytes.data() && blocks.at(0).bytes.size() == 4);
    XSFLIB_CHECK(blocks.at(1).address == 0x02180000);
    XSFLIB_CHECK(blocks.at(1).bytes.data() == code[1].bytes.data() && blocks.at(1).bytes.size() == 2);
    XSFLIB_CHECK(dse::CodeBlocksOf(std::span<const ntdlib::ntr::LoadedCode>()).empty());
}

// A made-up main program with the shape of SSD's table: the handlers in a text section at `base`, and the table in a
// data section 64 KiB on. The shared handler of the unsupported codes is a blr, and each other handler an ori of r3 and
// a blr. The first handler's ori gives `first_value`. With `switch_table`, each handler goes on to a shared blr at the
// end with a b, as the cases of a switch do, and the unsupported codes take that blr.
std::vector<uint8_t> PpcDriverDol(uint32_t base, uint16_t first_value = 1, bool switch_table = false)
{
    constexpr uint32_t kBlr = 0x4E800020;
    constexpr uint32_t kOriR3 = 0x60630000; // ori r3, r3, 0: a li would lose its immediate (ppc::MaskedWord)
    std::size_t supported = 0;
    for (std::size_t code = 0; code < kHandlers; code++)
    {
        supported += Unsupported(code) ? 0 : 1;
    }
    const uint32_t first = base + 4;
    const uint32_t end = first + 8 * static_cast<uint32_t>(supported);

    std::vector<uint32_t> code = {kBlr};
    for (std::size_t handler = 0; handler < supported; handler++)
    {
        const uint32_t at = first + 8 * static_cast<uint32_t>(handler);
        const uint32_t value = handler == 0 ? first_value : static_cast<uint32_t>(handler + 1);
        code.push_back(kOriR3 | value);
        code.push_back(switch_table ? ntdlib::ppc::Branch(at + 4, end) : kBlr);
    }
    code.push_back(kBlr);
    std::vector<uint32_t> table;
    for (std::size_t c = 0, handler = 0; c < kHandlers; c++)
    {
        const uint32_t unsupported = switch_table ? end : base;
        table.push_back(Unsupported(c) ? unsupported : first + 8 * static_cast<uint32_t>(handler++));
    }

    const std::vector<uint8_t> text = ntdlib::testing::ByteWriter().U32s(code).Take();
    std::vector<uint8_t> dol =
        ntdlib::testing::DolWithData(base + 0x10000, ntdlib::testing::ByteWriter().U32s(table).Take());
    ntdlib::testing::SetDolSection(dol, 0, static_cast<uint32_t>(dol.size()), base, static_cast<uint32_t>(text.size()));
    dol.insert(dol.end(), text.begin(), text.end());

    return dol;
}

// The table of a main program, and the code that it reaches: the shared handler and 83 handlers of 2 words. The same
// code at another address gives the same fingerprint, and a changed immediate another.
void TestFindsPpcTable()
{
    const std::vector<uint8_t> file = PpcDriverDol(0x80004000);
    const ntdlib::Dol dol = ntdlib::Dol::ParseMain(file);
    const std::vector<uint8_t> moved_file = PpcDriverDol(0x80200000);
    const std::vector<uint8_t> changed_file = PpcDriverDol(0x80004000, 0x7F);

    const std::vector<dse::DriverCode> found = dse::FindDriverCode(dol);
    const std::vector<dse::DriverCode> moved = dse::FindDriverCode(ntdlib::Dol::ParseMain(moved_file));
    const std::vector<dse::DriverCode> changed = dse::FindDriverCode(ntdlib::Dol::ParseMain(changed_file));

    XSFLIB_CHECK(found.size() == 1);
    XSFLIB_CHECK(found.at(0).table == 0x80014000);
    XSFLIB_CHECK(found.at(0).block == 1);
    XSFLIB_CHECK(found.at(0).lowest_handler == 0x80004000);
    XSFLIB_CHECK(found.at(0).functions == 84);
    XSFLIB_CHECK(found.at(0).words == 1 + 83 * 2);
    XSFLIB_CHECK(moved.size() == 1 && moved.at(0).fingerprint == found.at(0).fingerprint);
    XSFLIB_CHECK(changed.size() == 1 && changed.at(0).fingerprint != found.at(0).fingerprint);
    XSFLIB_CHECK(!dse::BuildOf(dol));
}

// The jump table of a switch points into one function: the first case's function runs on to the shared end. No table
// of SSD's handlers is found there.
void TestRefusesSwitchTable()
{
    const std::vector<uint8_t> file = PpcDriverDol(0x80004000, 1, true);
    const ntdlib::Dol dol = ntdlib::Dol::ParseMain(file);

    const std::vector<dse::DriverCode> found = dse::FindDriverCode(dol);

    XSFLIB_CHECK(found.empty());
    XSFLIB_CHECK(!dse::BuildOf(dol));
}

// A main program without SSD gives no table and no build: one with AX's microcode only, and one whose data section has
// 112 words that point to one blr in its text section.
void TestDolWithoutSsd()
{
    constexpr uint32_t kText = 0x80004000;
    const std::vector<uint8_t> text = ntdlib::testing::ByteWriter().U32s(std::vector<uint32_t>{0x4E800020}).Take();
    const std::vector<uint32_t> words(kHandlers, kText);
    std::vector<uint8_t> one_handler =
        ntdlib::testing::DolWithData(kText + 0x10000, ntdlib::testing::ByteWriter().U32s(words).Take());
    ntdlib::testing::SetDolSection(one_handler, 0, static_cast<uint32_t>(one_handler.size()), kText,
                                   static_cast<uint32_t>(text.size()));
    one_handler.insert(one_handler.end(), text.begin(), text.end());
    const ntdlib::Dol microcode = ntdlib::Dol::ParseMain(ntdlib::testing::MicrocodeDol(0x140, ""));
    const ntdlib::Dol one = ntdlib::Dol::ParseMain(one_handler);

    XSFLIB_CHECK(dse::FindDriverCode(microcode).empty() && !dse::BuildOf(microcode));
    XSFLIB_CHECK(dse::FindDriverCode(one).empty() && !dse::BuildOf(one));
}

// Whether CodeBlocksOf compiles for an argument of type `Code`.
template <typename Code>
constexpr bool kMakesBlocks = requires(Code&& code) { dse::CodeBlocksOf(std::forward<Code>(code)); };

// CodeBlocksOf takes a vector that outlives its blocks, and refuses an rvalue one, const or not, whose blocks would
// dangle.
static_assert(kMakesBlocks<std::vector<ntdlib::ntr::LoadedCode>&>);
static_assert(kMakesBlocks<const std::vector<ntdlib::ntr::LoadedCode>&>);
static_assert(!kMakesBlocks<std::vector<ntdlib::ntr::LoadedCode>>);
static_assert(!kMakesBlocks<const std::vector<ntdlib::ntr::LoadedCode>>);

} // namespace

int main()
{
    TestFindsTheTable();
    TestFingerprintMovesWithTheCode();
    TestFingerprintSeesChangedCode();
    TestUnknownBuild();
    TestPointsIntoMemory();
    TestMaskedMovingWord();
    TestArmFunctionWords();
    TestCodeBlocksOf();
    TestFindsPpcTable();
    TestRefusesSwitchTable();
    TestDolWithoutSsd();

    return xsflib::testing::Summary("DSE build");
}
