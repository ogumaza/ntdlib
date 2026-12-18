// SPDX-License-Identifier: MIT

// The ARM9 binary of a cartridge image and its overlays as the console runs them, decompressed.
//
// The SDK compresses a binary from its end backwards, in place. The last 8 bytes of the compressed part are a footer:
// the length of the compressed part (24 bits) and the footer's length (8 bits), then how many bytes longer the
// decompressed part is. The bytes before the compressed part stay as they are. The stream runs from below the footer
// down to the compressed part's start. Each flag byte gives 8 steps, from its top bit: a 0 copies one byte, and a 1
// reads two bytes as a 16-bit value. Its top 4 bits plus 3 give the count of bytes to copy, and its low 12 bits plus 3
// how far above the output's current end they are. The output grows downwards from the end of the decompressed part.
//
// The ARM9 binary's module parameters are nine words: the start and the end of the autoload list, the start of the
// autoloaded blocks, the start and the end of the static part's BSS, the address where the compressed part ends (0 for
// a binary that isn't compressed), the SDK's version, then 0xDEC00621 and 0x2106C0DE. An overlay's flags mark a
// compressed overlay (bit 24) and give the compressed part's length (bits 0 to 23).
//
// The binary's entry code calls the start-up decompressor with the word at 0x14 of the module parameters, the
// compressed part's end. The decompressor returns at once for 0: its first two instructions are cmp r0, #0 and a
// branch to its return.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/ntr/rom.h"

namespace ntdlib::ntr
{

// The largest output of UncompressBackward: 256 MiB, the FCRAM of a New 3DS. No console has room for a larger program.
// A damaged footer can ask for up to 4 GiB.
constexpr std::size_t kMaxUncompressedBytes = std::size_t{1} << 28;

// Decompresses `data`, a binary whose compressed part ends at its end. The 3DS compresses a program's code the same
// way. Throws xsflib::FormatError when the footer or the stream reaches outside the data, and when the footer asks for
// more than kMaxUncompressedBytes.
std::vector<uint8_t> UncompressBackward(std::span<const uint8_t> data);

// A binary as the console loads it: its address, its bytes decompressed, and the overlay's ID for an overlay.
struct LoadedCode
{
    uint32_t address = 0;
    std::vector<uint8_t> bytes;
    std::optional<uint32_t> overlay = {};
};

// The word at `address`, a multiple of 4, of `bytes`, code whose first byte is at `start`. Nothing for an address that
// isn't a multiple of 4, or whose word isn't all in `bytes`.
std::optional<uint32_t> WordAt(std::span<const uint8_t> bytes, uint32_t start, uint32_t address);

// The word of `code` at `address`, as WordAt over the bytes of `code` and its address.
std::optional<uint32_t> WordAt(const LoadedCode& code, uint32_t address);

// A word of a game's code that a table expects: the word at `address` of the ARM9 binary, or of the ARM9 overlay
// `overlay`, decompressed. Only the bits of `mask` count.
struct GameWord
{
    friend bool operator==(const GameWord&, const GameWord&) = default;

    uint32_t address = 0;
    uint32_t value = 0;
    int overlay = -1; // -1 for the ARM9 binary
    uint32_t mask = 0xFFFFFFFF;
};

// The first of `words` that `code` doesn't contain at its address (WordAt), in the bits of its mask, or nothing when
// it contains every one. A word of another binary is missing: one whose `overlay` isn't the overlay of `code`, with -1
// for the ARM9 binary.
std::optional<GameWord> MissingWord(const LoadedCode& code, std::span<const GameWord> words);

// A change of a game's code: the word or halfword (`bytes`, 4 or 2) at `address` of the ARM9 binary, `expected` in
// the game, becomes `value`. A patch changes a game's code only where the game can't reach its music otherwise, such as
// a save check that stops the boot without a backup memory.
struct GamePatch
{
    friend bool operator==(const GamePatch&, const GamePatch&) = default;

    uint32_t address = 0;
    uint32_t expected = 0;
    uint32_t value = 0;
    uint32_t bytes = 4;
};

// Whether `arm9`, the ARM9 binary decompressed, contains `patch.expected` at the patch's address, as a word or a
// halfword at a multiple of its size.
bool PatchMatches(const LoadedCode& arm9, const GamePatch& patch);

// `patch` as a patch that expects its value. It checks code that is already patched.
inline GamePatch PatchedWord(const GamePatch& patch)
{
    GamePatch patched = patch;
    patched.expected = patch.value;

    return patched;
}

// Writes `patch` into `arm9`, the ARM9 binary decompressed. `arm9` starts at `base`.
void ApplyPatch(std::span<uint8_t> arm9, uint32_t base, const GamePatch& patch);

// A change of a game's code that plays the fix of a known bug of its driver (xsflib/known_bugs.h): each word of
// `original` becomes the word of `fixed` at the same index, at the same address.
struct CodeFix
{
    const xsflib::KnownBug* bug = nullptr;
    std::span<const GameWord> original;
    std::span<const GameWord> fixed;
};

// The fixes of `fixes` whose original words `code` contains (MissingWord), in their order.
std::vector<CodeFix> CodeFixesIn(const LoadedCode& code, std::span<const CodeFix> fixes);

// The words of the ARM9 binary that contain the string `text` and the 0 after it, from `address`. The address may be
// any byte's. A word that the string covers in part has a mask of the string's bytes.
std::vector<GameWord> TextWords(uint32_t address, std::string_view text);

// A routine of a game's ARM9 binary that a table gives. Its first two words show that an image is the release that the
// table was read from. They don't show what the routine does.
struct GameRoutine
{
    uint32_t address = 0;               // with bit 0 set for Thumb
    std::array<uint32_t, 2> words = {}; // its first two words, from its address rounded down to a multiple of 4
};

// The words of the ARM9 binary that `routine` expects: its first word at its address rounded down to a multiple of 4,
// and its second 4 bytes on. A Thumb routine at an address of 2 modulo 4 starts in the high half of the first word.
std::array<GameWord, 2> WordsOf(const GameRoutine& routine);

// The words that a row of a table of games expects: `literals`, then the words of each of `routines` (WordsOf), in
// order.
std::vector<GameWord> RowWords(std::vector<GameWord> literals, std::initializer_list<const GameRoutine*> routines);

// The ARM9 binary, decompressed when its module parameters mark it compressed. The bytes after the compressed part
// follow the decompressed part. Throws xsflib::FormatError when the compressed part doesn't decompress.
LoadedCode Arm9Code(const Rom& rom);

// What a search of a table of games found: the row, or with no row the first word that the code doesn't contain of the
// first row that the search tried. `missing` is empty when the search tried no row: the table has no row of the game.
template <typename Row>
struct GameRowMatch
{
    const Row* row = nullptr;
    std::optional<GameWord> missing;
};

// A test of an image's header that every row passes.
struct AnyHeader
{
    template <typename Row>
    bool operator()(const Row& /*row*/, const RomHeader& /*header*/) const
    {
        return true;
    }
};

namespace detail
{

// The first of `rows` that `tried(row)` takes and whose words (`words_of(row)`) the code that `arm9()` gives contains.
// `arm9()` is called only once a row is tried.
template <typename Row, typename Tried, typename Arm9Of, typename WordsOfRow>
GameRowMatch<Row> MatchGameRow(std::span<const Row> rows, const Tried& tried, const Arm9Of& arm9,
                               const WordsOfRow& words_of)
{
    GameRowMatch<Row> match;
    for (const Row& row : rows)
    {
        if (!tried(row))
        {
            continue;
        }

        const std::optional<GameWord> missing = MissingWord(arm9(), words_of(row));
        if (!missing)
        {
            return {&row, std::nullopt};
        }
        if (!match.missing)
        {
            match.missing = missing;
        }
    }

    return match;
}

} // namespace detail

// The first row of `rows`, a table of games by game code (`Row::code`), whose code is `game_code` and whose words
// (`words_of(row)`) `arm9` contains (MissingWord). A game may have a row for each release: the search tries each row of
// the code in order.
template <typename Row, typename WordsOfRow>
GameRowMatch<Row> MatchGameRow(std::span<const Row> rows, std::string_view game_code, const LoadedCode& arm9,
                               const WordsOfRow& words_of)
{
    const auto of_code = [&](const Row& row)
    {
        return std::string_view(row.code) == game_code;
    };
    const auto code = [&]() -> const LoadedCode&
    {
        return arm9;
    };

    return detail::MatchGameRow(rows, of_code, code, words_of);
}

// MatchGameRow for the image `rom`: its game code and its ARM9 binary. The search tries only the rows that also pass
// `header_test(row, header)`, such as a test of the header's version. The binary is decompressed only for a row that
// the search tries.
template <typename Row, typename WordsOfRow, typename HeaderTest = AnyHeader>
GameRowMatch<Row> MatchGameRow(std::span<const Row> rows, const Rom& rom, const WordsOfRow& words_of,
                               const HeaderTest& header_test = {})
{
    const RomHeader& header = rom.Header();
    const auto tried = [&](const Row& row)
    {
        return std::string_view(row.code) == header.game_code && header_test(row, header);
    };
    std::optional<LoadedCode> arm9;
    const auto code = [&]() -> const LoadedCode&
    {
        if (!arm9)
        {
            arm9 = Arm9Code(rom);
        }

        return *arm9;
    };

    return detail::MatchGameRow(rows, tried, code, words_of);
}

// The row that MatchGameRow finds, or null for another game, or for code that differs from each row of the game, such
// as another release's.
//
// A module's table of games has one form: a constant array of rows, `Games()` that returns it, `WordsOf(row)` that
// lists a row's words through RowWords, and two `GameOf` overloads, by game code and ARM9 binary or by image, that
// call GameRowOf with `WordsOf`. The modules `nspace`, `inis` and `rockstar` have it. `Games` and the two `GameOf` are
// forwards of one statement. The search and the match are here, and the four functions are the module's public API.
template <typename Row, typename WordsOfRow>
const Row* GameRowOf(std::span<const Row> rows, std::string_view game_code, const LoadedCode& arm9,
                     const WordsOfRow& words_of)
{
    return MatchGameRow(rows, game_code, arm9, words_of).row;
}

// The row that MatchGameRow finds for the image `rom`, or null.
template <typename Row, typename WordsOfRow, typename HeaderTest = AnyHeader>
const Row* GameRowOf(std::span<const Row> rows, const Rom& rom, const WordsOfRow& words_of,
                     const HeaderTest& header_test = {})
{
    return MatchGameRow(rows, rom, words_of, header_test).row;
}

// The ARM9 binary (Arm9Code), then each ARM9 overlay in the order of its table, each decompressed (OverlayBytes). An
// overlay that doesn't decompress is left out.
std::vector<LoadedCode> Arm9CodeAndOverlays(const Rom& rom);

// Whether the flags of `overlay` mark it compressed.
bool OverlayCompressed(const Overlay& overlay);

// The bytes of `overlay` as the console loads them, from `file`, the overlay's file. A compressed overlay decompresses
// from the compressed size in its flags. A size of 0, or one past the file's end, takes the whole file. Throws
// xsflib::FormatError when a compressed overlay doesn't decompress.
std::vector<uint8_t> OverlayBytes(std::span<const uint8_t> file, const Overlay& overlay);

// Clears the flags of entry `index` of the ARM9 overlay table in `image`, a cartridge image. The console then loads the
// overlay's file as it is. Throws std::out_of_range when the table has no such entry.
void ClearArm9OverlayFlags(std::span<uint8_t> image, std::size_t index);

// The ARM9 binary's module parameters, and their offset in the binary.
struct ModuleParams
{
    friend bool operator==(const ModuleParams&, const ModuleParams&) = default;

    std::size_t offset = 0;
    uint32_t autoload_list = 0;
    uint32_t autoload_list_end = 0;
    uint32_t autoload_start = 0;
    uint32_t static_bss_start = 0;
    uint32_t static_bss_end = 0;
    uint32_t compressed_end = 0; // 0 for a binary that isn't compressed
    uint32_t sdk_version = 0;
};

// The module parameters of `arm9`, an ARM9 binary as the image stores it or decompressed. Nothing when the binary has
// no module parameters.
std::optional<ModuleParams> ReadModuleParams(std::span<const uint8_t> arm9);

// Writes the first seven words of `params` at its offset in `arm9`. Throws std::out_of_range when the nine words don't
// fit there.
void WriteModuleParams(std::span<uint8_t> arm9, const ModuleParams& params);

// The ARM9 binary decompressed (Arm9Code), with the compressed part's end in its module parameters set to 0. The
// console runs it as it is: the start-up decompressor returns at once.
std::vector<uint8_t> UncompressedArm9(const Rom& rom);

// The start-up decompressor and its call in the entry code. Its body is from `body` up to its return.
struct StartupDecompressor
{
    friend bool operator==(const StartupDecompressor&, const StartupDecompressor&) = default;

    uint32_t call = 0;    // the bl in the entry code
    uint32_t routine = 0; // cmp r0, #0
    uint32_t body = 0;    // the instruction after the branch to the return
    uint32_t exit = 0;    // the return: bx lr
};

// The start-up decompressor of `code`, the ARM9 binary at its address: the routine that the entry code calls with the
// word at 0x14 of the module parameters. The call is a ldr r0, [rn, #0x14] and a bl within 0x400 bytes of `entry`. The
// routine starts with cmp r0, #0 and a beq to its return, a bx lr within 0x200 bytes. Nothing when the code doesn't
// have that shape.
std::optional<StartupDecompressor> FindStartupDecompressor(const LoadedCode& code, uint32_t entry);

} // namespace ntdlib::ntr
