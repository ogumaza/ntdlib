// SPDX-License-Identifier: MIT

// Tests of the decompressed ARM9 binary and overlays (ntdlib/ntr/code.h), on a hand-made compressed stream and on
// images that testing/nds_files.h builds. Then the words that a table of games expects, the module parameters and the
// start-up decompressor, on hand-made code.

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/testing/game_words.h"
#include "ntdlib/testing/nds_files.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace nds_files = ntdlib::testing::nds_files;
namespace ntr = ntdlib::ntr;

using Bytes = std::vector<uint8_t>;

Bytes Text(const std::string& text)
{
    return {text.begin(), text.end()};
}

// "HEAD", then a compressed part that gives "xyz" six times. Read from its end, the stream's flag byte (0x10) gives
// three bytes to copy ('z', 'y', 'x') and a reference (0xC000): 15 bytes from 3 bytes above. The footer gives the
// compressed part's 14 bytes, the footer's 8, and 4 bytes more once decompressed.
Bytes Compressed()
{
    Bytes data = Text("HEAD");
    const Bytes stream = {0x00, 0xC0, 'x', 'y', 'z', 0x10};
    data.insert(data.end(), stream.begin(), stream.end());
    data.insert(data.end(), {14, 0, 0, 8, 4, 0, 0, 0});

    return data;
}

Bytes Decompressed()
{
    Bytes data = Text("HEAD");
    for (int i = 0; i < 6; i++)
    {
        const Bytes xyz = Text("xyz");
        data.insert(data.end(), xyz.begin(), xyz.end());
    }

    return data;
}

void TestUncompressBackward()
{
    XSFLIB_CHECK(ntr::UncompressBackward(Compressed()) == Decompressed());
}

// A footer that gives more than the data, a reference above the output, a footer that asks for one byte more than
// kMaxUncompressedBytes, and data shorter than a footer.
void TestDamagedData()
{
    Bytes too_long = Compressed();
    too_long[too_long.size() - 8] = 40;
    Bytes too_far = Compressed();
    too_far[4] = 0xFF;
    too_far[5] = 0xCF;
    Bytes too_large = Compressed();
    const std::size_t growth = ntr::kMaxUncompressedBytes - too_large.size() + 1;
    xsflib::StoreLe32(&too_large[too_large.size() - 4], static_cast<uint32_t>(growth));

    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { ntr::UncompressBackward(too_long); }) ==
                 "the compressed binary is damaged");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { ntr::UncompressBackward(too_far); }) ==
                 "the compressed binary is damaged");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { ntr::UncompressBackward(too_large); }) ==
                 "the compressed binary is damaged");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { ntr::UncompressBackward(Bytes(4, 0)); }) ==
                 "the compressed binary is damaged");
}

// An ARM9 binary whose module parameters give the compressed part's end, followed by `after`.
Bytes CompressedArm9(const Bytes& after)
{
    Bytes params(0x24, 0);
    Bytes binary = Compressed();
    binary.insert(binary.begin(), params.begin(), params.end());
    xsflib::StoreLe32(&binary[0x14], 0x02000000 + static_cast<uint32_t>(binary.size()));
    xsflib::StoreLe32(&binary[0x1C], 0xDEC00621);
    xsflib::StoreLe32(&binary[0x20], 0x2106C0DE);
    binary.insert(binary.end(), after.begin(), after.end());

    return binary;
}

void TestWordAt()
{
    const ntr::LoadedCode code{.address = 0x02000000, .bytes = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99}};

    XSFLIB_CHECK(ntr::WordAt(code, 0x02000000) == 0x44332211u);
    XSFLIB_CHECK(ntr::WordAt(code, 0x02000004) == 0x88776655u);

    // An address that isn't a multiple of 4, before the code, or whose word runs past the code's end.
    XSFLIB_CHECK(!ntr::WordAt(code, 0x02000002));
    XSFLIB_CHECK(!ntr::WordAt(code, 0x01FFFFFC));
    XSFLIB_CHECK(!ntr::WordAt(code, 0x02000008));
    XSFLIB_CHECK(!ntr::WordAt(ntr::LoadedCode{}, 0));

    // The same rule over bytes and the address of their first byte.
    XSFLIB_CHECK(ntr::WordAt(code.bytes, 0x02000000, 0x02000004) == 0x88776655u);
    XSFLIB_CHECK(!ntr::WordAt(code.bytes, 0x02000000, 0x02000006));
    XSFLIB_CHECK(!ntr::WordAt(code.bytes, 0x02000000, 0x02000008));
    XSFLIB_CHECK(!ntr::WordAt(std::span<const uint8_t>(code.bytes).first(3), 0x02000000, 0x02000000));
}

void TestMissingWord()
{
    const ntr::LoadedCode code{.address = 0x02000000, .bytes = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88}};
    const std::vector<ntr::GameWord> words = {{.address = 0x02000000, .value = 0x44332211},
                                              {.address = 0x02000004, .value = 0x88776655}};
    const std::vector<ntr::GameWord> other = {words[0], {.address = 0x02000004, .value = 0x88776656}, words[1]};
    const std::vector<ntr::GameWord> outside = {words[0], {.address = 0x02000008, .value = 0}};

    XSFLIB_CHECK(!ntr::MissingWord(code, words));
    XSFLIB_CHECK(ntr::MissingWord(code, other) == other[1]);
    XSFLIB_CHECK(ntr::MissingWord(code, outside) == outside[1]);
    XSFLIB_CHECK(!ntr::MissingWord(code, {}));

    // A word of an overlay is missing from the ARM9 binary, and a word of the ARM9 binary from an overlay, at the same
    // address and with the same value.
    const std::vector<ntr::GameWord> overlay_words = {{.address = 0x02000000, .value = 0x44332211, .overlay = 3}};
    XSFLIB_CHECK(ntr::MissingWord(code, overlay_words) == overlay_words[0]);
    ntr::LoadedCode overlay = code;
    overlay.overlay = 3;
    XSFLIB_CHECK(!ntr::MissingWord(overlay, overlay_words));
    XSFLIB_CHECK(ntr::MissingWord(overlay, words) == words[0]);
    overlay.overlay = 4;
    XSFLIB_CHECK(ntr::MissingWord(overlay, overlay_words) == overlay_words[0]);

    // Only the bits of the mask count.
    const std::vector<ntr::GameWord> masked = {{.address = 0x02000000, .value = 0x00332200, .mask = 0x00FFFF00}};
    XSFLIB_CHECK(!ntr::MissingWord(code, masked));
    const std::vector<ntr::GameWord> masked_other = {{.address = 0x02000000, .value = 0x00342200, .mask = 0x00FFFF00}};
    XSFLIB_CHECK(ntr::MissingWord(code, masked_other) == masked_other[0]);
}

// A patch matches a word at a multiple of 4 or a halfword at a multiple of 2, in the bits of its size, and nothing
// else. ApplyPatch writes the word or the halfword in little-endian order and leaves the other bytes.
void TestGamePatches()
{
    const ntr::LoadedCode code{.address = 0x02000000, .bytes = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88}};
    const ntr::GamePatch word{.address = 0x02000004, .expected = 0x88776655, .value = 0xE12FFF1E};
    const ntr::GamePatch low_half{.address = 0x02000000, .expected = 0x2211, .value = 0x4770, .bytes = 2};
    const ntr::GamePatch high_half{.address = 0x02000006, .expected = 0x8877, .value = 0xBD10, .bytes = 2};

    std::vector<uint8_t> patched = code.bytes;
    ntr::ApplyPatch(patched, code.address, word);
    ntr::ApplyPatch(patched, code.address, high_half);
    const ntr::LoadedCode after{.address = code.address, .bytes = patched};

    XSFLIB_CHECK(ntr::PatchMatches(code, word) && ntr::PatchMatches(code, low_half) &&
                 ntr::PatchMatches(code, high_half));
    XSFLIB_CHECK(!ntr::PatchMatches(code, {.address = 0x02000004, .expected = 0x88776656}));
    XSFLIB_CHECK(ntr::PatchMatches(code, {.address = 0x02000002, .expected = 0x4433, .bytes = 2}));
    XSFLIB_CHECK(!ntr::PatchMatches(code, {.address = 0x02000001, .expected = 0x3322, .bytes = 2}));
    XSFLIB_CHECK(!ntr::PatchMatches(code, {.address = 0x02000002, .expected = 0x77665544}));
    XSFLIB_CHECK(!ntr::PatchMatches(code, {.address = 0x02000000, .expected = 0x332211, .bytes = 3}));
    XSFLIB_CHECK(!ntr::PatchMatches(code, {.address = 0x02000008, .expected = 0}));
    XSFLIB_CHECK(!ntr::PatchMatches(code, {.address = 0x02000008, .expected = 0, .bytes = 2}));
    XSFLIB_CHECK(patched == std::vector<uint8_t>({0x11, 0x22, 0x33, 0x44, 0x1E, 0xFF, 0x10, 0xBD}));
    XSFLIB_CHECK(ntr::PatchMatches(after, ntr::PatchedWord(high_half)) && !ntr::PatchMatches(after, high_half));
    XSFLIB_CHECK(!ntr::PatchMatches(after, ntr::PatchedWord(word)) && ntr::PatchMatches(after, low_half));
}

void TestTextWords()
{
    // "ab" and its 0 from 0x02000003: the last byte of one word and the first two of the next.
    const std::vector<ntr::GameWord> words = ntr::TextWords(0x02000003, "ab");
    XSFLIB_CHECK(words.size() == 2);
    if (words.size() != 2)
    {
        return;
    }

    XSFLIB_CHECK(words[0].address == 0x02000000 && words[0].value == 0x61000000 && words[0].mask == 0xFF000000);
    XSFLIB_CHECK(words[1].address == 0x02000004 && words[1].value == 0x00000062 && words[1].mask == 0x0000FFFF);

    const ntr::LoadedCode code{.address = 0x02000000, .bytes = {0x11, 0x22, 0x33, 'a', 'b', 0, 0x77, 0x88}};
    XSFLIB_CHECK(!ntr::MissingWord(code, words));
    ntr::LoadedCode other = code;
    other.bytes[5] = 'c';
    XSFLIB_CHECK(ntr::MissingWord(other, words) == words[1]);
    XSFLIB_CHECK(ntr::TextWords(0x02000000, "abc").size() == 1);
}

void TestRoutineWords()
{
    const ntr::GameRoutine arm{.address = 0x02000100, .words = {0xE92D4010, 0xE1A04000}};
    const ntr::GameRoutine thumb{.address = 0x02000201, .words = {0x1C0CB5F8, 0x1C164910}};

    const std::array<ntr::GameWord, 2> arm_words = ntr::WordsOf(arm);
    const std::array<ntr::GameWord, 2> thumb_words = ntr::WordsOf(thumb);

    XSFLIB_CHECK(arm_words[0].address == 0x02000100 && arm_words[1].address == 0x02000104);
    XSFLIB_CHECK(arm_words[0].value == 0xE92D4010 && arm_words[1].value == 0xE1A04000);
    XSFLIB_CHECK(arm_words[0].overlay == -1 && arm_words[1].overlay == -1);
    XSFLIB_CHECK(thumb_words[0].address == 0x02000200 && thumb_words[1].address == 0x02000204);
    XSFLIB_CHECK(thumb_words[0].value == 0x1C0CB5F8 && thumb_words[1].value == 0x1C164910);

    // A Thumb routine at an address of 2 modulo 4: its words start at the multiple of 4 below it.
    const ntr::GameRoutine half{.address = 0x0200011F, .words = {0x22008420, 0x4770DF05}};
    const std::array<ntr::GameWord, 2> half_words = ntr::WordsOf(half);
    XSFLIB_CHECK(half_words[0].address == 0x0200011C && half_words[1].address == 0x02000120);

    // A row's words: the literals, then each routine's two words in order.
    const ntr::GameWord literal{.address = 0x02000300, .value = 7};
    const std::vector<ntr::GameWord> row = ntr::RowWords({literal}, {&arm, &thumb});
    XSFLIB_CHECK(
        (row == std::vector<ntr::GameWord>{literal, arm_words[0], arm_words[1], thumb_words[0], thumb_words[1]}));
    XSFLIB_CHECK(ntr::RowWords({}, {}).empty());
}

// A table of games for GameRowOf. The code BBBB has two releases, each with a row and its word. The last row is a copy
// of the second, as a row copied by mistake might be.
struct TestRow
{
    std::string_view code;
    uint32_t word = 0;
    uint8_t version = 0;
};

constexpr std::array<TestRow, 4> kTestRows = {TestRow{"AAAA", 1}, TestRow{"BBBB", 2}, TestRow{"BBBB", 3, 1},
                                              TestRow{"BBBB", 2}};

// The words of `row` (testing::CodeOf finds this function by the row's type).
std::vector<ntr::GameWord> WordsOf(const TestRow& row)
{
    return {{.address = 0x02000100, .value = row.word}};
}

const TestRow* TestGameOf(std::string_view code, const ntr::LoadedCode& arm9)
{
    return ntr::GameRowOf(std::span<const TestRow>(kTestRows), code, arm9, WordsOf);
}

const TestRow* TestGameOfFirst(std::string_view code, const ntr::LoadedCode& arm9)
{
    return ntr::GameRowOf(std::span<const TestRow>(kTestRows).first(3), code, arm9, WordsOf);
}

void TestGameRowOf()
{
    const std::span<const TestRow> rows = kTestRows;
    const ntr::LoadedCode first = ntdlib::testing::CodeOf(kTestRows[0]);
    const ntr::LoadedCode second = ntdlib::testing::CodeOf(kTestRows[1]);
    const ntr::LoadedCode third = ntdlib::testing::CodeOf(kTestRows[2]);
    const ntr::LoadedCode copy = ntdlib::testing::CodeOf(kTestRows[3]);

    // The first row of a code whose words the code contains is found: each release's row. A copy of an earlier row is
    // never found.
    XSFLIB_CHECK(TestGameOf("AAAA", first) == &kTestRows[0]);
    XSFLIB_CHECK(TestGameOf("BBBB", second) == &kTestRows[1]);
    XSFLIB_CHECK(TestGameOf("BBBB", third) == &kTestRows[2]);
    XSFLIB_CHECK(TestGameOf("BBBB", copy) == &kTestRows[1]);
    XSFLIB_CHECK(TestGameOf("BBBB", first) == nullptr);
    XSFLIB_CHECK(TestGameOf("AAAA", second) == nullptr);
    XSFLIB_CHECK(TestGameOf("CCCC", first) == nullptr);
    XSFLIB_CHECK(TestGameOf("AAAA", ntr::LoadedCode{}) == nullptr);

    // FindsEachRow finds the first three rows, and not the copy.
    XSFLIB_CHECK(ntdlib::testing::FindsEachRow(rows.first(3), TestGameOfFirst));
    XSFLIB_CHECK(!ntdlib::testing::FindsEachRow(rows, TestGameOf));

    // Without a row, the first word missing of the code's first row, or nothing for a code without a row.
    const ntr::GameRowMatch<TestRow> differs = ntr::MatchGameRow(rows.first(3), "BBBB", first, WordsOf);
    XSFLIB_CHECK(differs.row == nullptr && differs.missing == WordsOf(kTestRows[1])[0]);
    const ntr::GameRowMatch<TestRow> found = ntr::MatchGameRow(rows, "BBBB", third, WordsOf);
    XSFLIB_CHECK(found.row == &kTestRows[2] && !found.missing);
    const ntr::GameRowMatch<TestRow> unlisted = ntr::MatchGameRow(rows, "CCCC", first, WordsOf);
    XSFLIB_CHECK(unlisted.row == nullptr && !unlisted.missing);
}

void TestGameRowOfImage()
{
    const std::span<const TestRow> rows = kTestRows;
    nds_files::Image spec;
    spec.game_code = "AAAA";
    spec.arm9 = ntdlib::testing::CodeOf(kTestRows[0]).bytes;
    const Bytes image = nds_files::BuildImage(spec).first;
    spec.game_code = "BBBB";
    const Bytes differs = nds_files::BuildImage(spec).first;
    spec.game_code = "CCCC";
    const Bytes other = nds_files::BuildImage(spec).first;
    spec.game_code = "BBBB";
    spec.arm9 = ntdlib::testing::CodeOf(kTestRows[2]).bytes;
    const Bytes release = nds_files::BuildImage(spec).first;
    spec.version = 1;
    const Bytes release_1 = nds_files::BuildImage(spec).first;
    const auto version = [](const TestRow& row, const ntr::RomHeader& header)
    {
        return row.version == header.version;
    };

    // Only the image's game code and its ARM9 binary count.
    XSFLIB_CHECK(ntr::GameRowOf(rows, ntr::Rom::Parse(image), WordsOf) == &kTestRows[0]);
    XSFLIB_CHECK(ntr::GameRowOf(rows, ntr::Rom::Parse(differs), WordsOf) == nullptr);
    XSFLIB_CHECK(ntr::GameRowOf(rows, ntr::Rom::Parse(other), WordsOf) == nullptr);
    XSFLIB_CHECK(ntr::GameRowOf(rows, ntr::Rom::Parse(release), WordsOf) == &kTestRows[2]);

    // A test of the header leaves out the rows that it refuses: the second release's row is found only in an image of
    // version 1.
    XSFLIB_CHECK(ntr::GameRowOf(rows, ntr::Rom::Parse(release), WordsOf, version) == nullptr);
    XSFLIB_CHECK(ntr::GameRowOf(rows, ntr::Rom::Parse(release_1), WordsOf, version) == &kTestRows[2]);
    const ntr::GameRowMatch<TestRow> refused = ntr::MatchGameRow(rows, ntr::Rom::Parse(release), WordsOf, version);
    XSFLIB_CHECK(refused.row == nullptr && refused.missing == WordsOf(kTestRows[1])[0]);
    const ntr::GameRowMatch<TestRow> none = ntr::MatchGameRow(rows, ntr::Rom::Parse(differs), WordsOf, version);
    XSFLIB_CHECK(none.row == nullptr && none.missing == WordsOf(kTestRows[1])[0]);
    spec.arm9 = ntdlib::testing::CodeOf(kTestRows[0]).bytes;
    const Bytes differs_1 = nds_files::BuildImage(spec).first;
    const ntr::GameRowMatch<TestRow> second_missing =
        ntr::MatchGameRow(rows, ntr::Rom::Parse(differs_1), WordsOf, version);
    XSFLIB_CHECK(second_missing.row == nullptr && second_missing.missing == WordsOf(kTestRows[2])[0]);
}

void TestArm9Code()
{
    nds_files::Image compressed;
    compressed.arm9 = CompressedArm9(Text("tail"));
    const Bytes plain_binary = Text("plain ARM9 code");
    nds_files::Image plain;
    plain.arm9 = plain_binary;
    const auto [compressed_image, compressed_ids] = nds_files::BuildImage(compressed);
    const auto [plain_image, plain_ids] = nds_files::BuildImage(plain);
    Bytes expected = CompressedArm9({});
    expected.resize(0x24);
    const Bytes body = Decompressed();
    expected.insert(expected.end(), body.begin(), body.end());
    const Bytes tail = Text("tail");
    expected.insert(expected.end(), tail.begin(), tail.end());

    const ntr::LoadedCode code = ntr::Arm9Code(ntr::Rom::Parse(compressed_image));
    const ntr::LoadedCode as_stored = ntr::Arm9Code(ntr::Rom::Parse(plain_image));

    XSFLIB_CHECK(code.address == 0x02000000);
    XSFLIB_CHECK(code.bytes == expected);
    XSFLIB_CHECK(!code.overlay);
    XSFLIB_CHECK(as_stored.bytes == plain_binary);
}

// The parameters of a binary whose module parameters start at 0x10, written back with new values.
void TestModuleParams()
{
    Bytes binary(0x10, 0);
    const Bytes compressed = CompressedArm9({});
    binary.insert(binary.end(), compressed.begin(), compressed.end());
    xsflib::StoreLe32(&binary[0x10], 0x02000100);
    xsflib::StoreLe32(&binary[0x28], 0x04007530);
    Bytes written = binary;

    const std::optional<ntr::ModuleParams> params = ntr::ReadModuleParams(binary);
    ntr::ModuleParams changed = params.value();
    changed.compressed_end = 0;
    changed.static_bss_end = 0x02001234;
    ntr::WriteModuleParams(written, changed);
    ntr::ModuleParams past = changed;
    past.offset = binary.size() - 0x20;

    XSFLIB_CHECK(params->offset == 0x10);
    XSFLIB_CHECK(params->autoload_list == 0x02000100);
    XSFLIB_CHECK(params->compressed_end == 0x02000000 + compressed.size());
    XSFLIB_CHECK(params->sdk_version == 0x04007530);
    XSFLIB_CHECK(ntr::ReadModuleParams(written) == changed);
    XSFLIB_CHECK(xsflib::LoadLe32(&written[0x2C]) == 0xDEC00621);
    XSFLIB_CHECK(!ntr::ReadModuleParams(Text("no parameters")));
    XSFLIB_CHECK(ErrorOf<std::out_of_range>([&] { ntr::WriteModuleParams(written, past); }) ==
                 "the module parameters lie past the binary's end");
}

// The decompressed binary with the compressed part's end set to 0, and a binary that isn't compressed, as it is.
void TestUncompressedArm9()
{
    nds_files::Image compressed;
    compressed.arm9 = CompressedArm9(Text("tail"));
    nds_files::Image plain;
    plain.arm9 = Text("plain ARM9 code");
    const auto [compressed_image, compressed_ids] = nds_files::BuildImage(compressed);
    const auto [plain_image, plain_ids] = nds_files::BuildImage(plain);
    Bytes expected = ntr::Arm9Code(ntr::Rom::Parse(compressed_image)).bytes;
    xsflib::StoreLe32(&expected[0x14], 0);

    const Bytes binary = ntr::UncompressedArm9(ntr::Rom::Parse(compressed_image));

    XSFLIB_CHECK(binary == expected);
    XSFLIB_CHECK(ntr::ReadModuleParams(binary)->compressed_end == 0);
    XSFLIB_CHECK(ntr::UncompressedArm9(ntr::Rom::Parse(plain_image)) == plain.arm9);
}

// Entry code that loads the word at 0x14 of the parameters and calls the decompressor. The decompressor returns at once
// for 0.
Bytes StartupCode(uint32_t branch_to_exit)
{
    const uint32_t words[] = {
        0xE5910014,     // ldr r0, [r1, #0x14]
        0xEB000000,     // bl 0x0200000C
        0xEAFFFFFE,     // b .
        0xE3500000,     // cmp r0, #0
        branch_to_exit, // beq 0x0200001C
        0xE1A00000,     // nop
        0xE1A00000,     // nop
        0xE12FFF1E,     // bx lr
    };
    Bytes code(sizeof(words), 0);
    for (std::size_t i = 0; i < std::size(words); i++)
    {
        xsflib::StoreLe32(&code[4 * i], words[i]);
    }

    return code;
}

// The decompressor's call and body, and code whose branch doesn't reach a return or which has no load of the word.
void TestFindStartupDecompressor()
{
    const ntr::LoadedCode code{.address = 0x02000000, .bytes = StartupCode(0x0A000001)};
    const ntr::LoadedCode no_return{.address = 0x02000000, .bytes = StartupCode(0x0A000000)};
    ntr::LoadedCode no_load = code;
    xsflib::StoreLe32(&no_load.bytes[0], 0xE5910010);

    const ntr::StartupDecompressor expected{
        .call = 0x02000004, .routine = 0x0200000C, .body = 0x02000014, .exit = 0x0200001C};

    const std::optional<ntr::StartupDecompressor> found = ntr::FindStartupDecompressor(code, 0x02000000);

    XSFLIB_CHECK(found == expected);
    XSFLIB_CHECK(!ntr::FindStartupDecompressor(no_return, 0x02000000));
    XSFLIB_CHECK(!ntr::FindStartupDecompressor(no_load, 0x02000000));
    XSFLIB_CHECK(!ntr::FindStartupDecompressor(code, 0x02000020));
}

// An overlay whose flags mark it compressed, and the same overlay with damaged data. The damaged overlay is left out.
void TestOverlays()
{
    nds_files::Image spec;
    spec.arm9_overlay = Compressed();
    auto [image, ids] = nds_files::BuildImage(spec);
    const uint32_t table = xsflib::LoadLe32(&image[0x50]);
    xsflib::StoreLe32(&image[table + 28], 1u << 24 | static_cast<uint32_t>(spec.arm9_overlay.size()));
    nds_files::Image damaged_spec = spec;
    damaged_spec.arm9_overlay[damaged_spec.arm9_overlay.size() - 8] = 40;
    auto [damaged, damaged_ids] = nds_files::BuildImage(damaged_spec);
    xsflib::StoreLe32(&damaged[table + 28], 1u << 24);

    const std::vector<ntr::LoadedCode> code = ntr::Arm9CodeAndOverlays(ntr::Rom::Parse(image));
    const std::vector<ntr::LoadedCode> without = ntr::Arm9CodeAndOverlays(ntr::Rom::Parse(damaged));

    XSFLIB_CHECK(code.size() == 2);
    XSFLIB_CHECK(code.at(1).address == 0x02100000);
    XSFLIB_CHECK(code.at(1).overlay == 0u);
    XSFLIB_CHECK(code.at(1).bytes == Decompressed());
    XSFLIB_CHECK(without.size() == 1);
}

// An overlay's bytes come from the compressed size in its flags. The size leaves out padding after the compressed part.
// Cleared flags load the file as it is.
void TestOverlayFlags()
{
    Bytes padded = Compressed();
    padded.insert(padded.end(), 4, 0xFF);
    ntr::Overlay overlay{.flags = 1u << 24 | static_cast<uint32_t>(Compressed().size())};
    XSFLIB_CHECK(ntr::OverlayCompressed(overlay));
    XSFLIB_CHECK(ntr::OverlayBytes(padded, overlay) == Decompressed());
    XSFLIB_CHECK(ntr::OverlayBytes(Compressed(), {.flags = 1u << 24}) == Decompressed());
    XSFLIB_CHECK(ntr::OverlayBytes(padded, {}) == padded);

    nds_files::Image spec;
    spec.arm9_overlay = Compressed();
    auto [image, ids] = nds_files::BuildImage(spec);
    const uint32_t table = xsflib::LoadLe32(&image[0x50]);
    xsflib::StoreLe32(&image[table + 28], 1u << 24);
    ntr::ClearArm9OverlayFlags(image, 0);
    const ntr::Rom rom = ntr::Rom::Parse(image);
    XSFLIB_CHECK(rom.Arm9Overlays().at(0).flags == 0 && !ntr::OverlayCompressed(rom.Arm9Overlays().at(0)));
    XSFLIB_CHECK(!ErrorOf<std::out_of_range>([&] { ntr::ClearArm9OverlayFlags(image, 1); }).empty());
}

} // namespace

int main()
{
    TestUncompressBackward();
    TestDamagedData();
    TestWordAt();
    TestMissingWord();
    TestGamePatches();
    TestTextWords();
    TestRoutineWords();
    TestGameRowOf();
    TestGameRowOfImage();
    TestArm9Code();
    TestModuleParams();
    TestUncompressedArm9();
    TestFindStartupDecompressor();
    TestOverlays();
    TestOverlayFlags();

    return xsflib::testing::Summary("DS code");
}
