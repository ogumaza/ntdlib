// SPDX-License-Identifier: MIT

// Tests of the signatures of PowerPC code (ntdlib/ppc/signatures.h): the fields that a masked word clears and keeps,
// the hash of masked words, and the end of a function.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/ppc/signatures.h"
#include "ntdlib/testing/byte_writer.h"

namespace
{

using ntdlib::ppc::FunctionWords;
using ntdlib::ppc::MaskedHash;
using ntdlib::ppc::MaskedWord;
using xsflib::testing::Check;

constexpr uint32_t kBlr = 0x4e800020;
constexpr uint32_t kNop = 0x60000000;

// The words of `code` in big-endian order.
std::vector<uint8_t> Bytes(const std::vector<uint32_t>& code)
{
    return ntdlib::testing::ByteWriter().U32s(code).Take();
}

// A b or bl keeps its opcode and its AA and LK bits. An addis keeps its registers. A load, store or addi keeps its
// immediate where it addresses the stack (r1), and loses it otherwise. Other words stay.
void TestMaskedWord()
{
    Check(MaskedWord(0x4be1fce9) == 0x48000001, "bl loses its offset");
    Check(MaskedWord(0x48000010) == 0x48000000, "b loses its offset");
    Check(MaskedWord(0x3c608030) == 0x3c600000, "lis loses its immediate");
    Check(MaskedWord(0x3c218030) == 0x3c210000, "addis to r1 loses its immediate too");
    Check(MaskedWord(0x8063abcd) == 0x80630000, "lwz from r3 loses its offset");
    Check(MaskedWord(0x80610014) == 0x80610014, "lwz from the stack keeps its offset");
    Check(MaskedWord(0x38630010) == 0x38630000, "addi to r3 loses its immediate");
    Check(MaskedWord(0x3821ffe0) == 0x3821ffe0, "addi to the stack keeps its immediate");
    Check(MaskedWord(0x7c0802a6) == 0x7c0802a6, "mflr stays");
    Check(MaskedWord(0x4182000c) == 0x4182000c, "a conditional branch stays");
    Check(MaskedWord(kBlr) == kBlr, "blr stays");
}

// With constants, an li (addi from r0) keeps its immediate. An addi from another register still loses it, and so does a
// lis.
void TestMaskedConstants()
{
    Check(MaskedWord(0x38600104) == 0x38600000, "li loses its immediate without constants");
    Check(MaskedWord(0x38600104, true) == 0x38600104, "li keeps its immediate with constants");
    Check(MaskedWord(0x38630010, true) == 0x38630000, "addi to r3 from r3 still loses its immediate");
    Check(MaskedWord(0x3c608030, true) == 0x3c600000, "lis still loses its immediate");
    Check(MaskedHash(Bytes({0x38600104, kBlr}), true) != MaskedHash(Bytes({0x38600105, kBlr}), true),
          "another constant gives another hash");
    Check(MaskedHash(Bytes({0x38600104, kBlr})) == MaskedHash(Bytes({0x38600105, kBlr})),
          "without constants, the constant doesn't count");
}

// Code linked at other addresses gives the same hash, and a changed register or immediate on the stack another.
void TestMaskedHash()
{
    const uint64_t original = MaskedHash(Bytes({0x3c608030, 0x8063abcd, 0x4be1fce9, kBlr}));
    const uint64_t moved = MaskedHash(Bytes({0x3c608041, 0x80631234, 0x4bf00001, kBlr}));
    const uint64_t other_register = MaskedHash(Bytes({0x3c808030, 0x8063abcd, 0x4be1fce9, kBlr}));
    const uint64_t other_stack = MaskedHash(Bytes({0x3c608030, 0x80610018, 0x4be1fce9, kBlr}));
    const uint64_t on_stack = MaskedHash(Bytes({0x3c608030, 0x80610014, 0x4be1fce9, kBlr}));

    Check(moved == original, "the same code at other addresses");
    Check(other_register != original, "another register");
    Check(other_stack != on_stack, "another offset on the stack");
    Check(MaskedHash({}) == 0xcbf29ce484222325, "no code gives FNV-1a's offset");
}

// A function ends at its first blr, bctr, b back out of it or tail call forward that no forward branch passes. A tail
// call forward goes past the limit or the code, or to a place right after a blr, a bctr or padding. A b back inside the
// function, a b forward inside it, a conditional blr and a tail call that a forward branch passes don't end it. A tail
// call doesn't extend the function. A b forward over an early return can't be told from a tail call, and ends it too.
void TestFunctionWords()
{
    const std::vector<uint8_t> plain = Bytes({kNop, kBlr, kNop});
    const std::vector<uint8_t> passed = Bytes({0x41820008, kBlr, kNop, kBlr, kNop});
    const std::vector<uint8_t> bctr = Bytes({kNop, 0x4e800420, kNop});
    const std::vector<uint8_t> tail_call = Bytes({kNop, 0x4bfffff0, kNop});
    const std::vector<uint8_t> loop = Bytes({kNop, 0x4bfffffc, kNop, kBlr});
    const std::vector<uint8_t> conditional = Bytes({0x4d820020, kNop, kBlr});
    const std::vector<uint8_t> far = Bytes({0x48004000, kBlr, kNop});
    const std::vector<uint8_t> passed_far = Bytes({0x41820008, 0x48004000, kBlr, kNop});
    const std::vector<uint8_t> past_code = Bytes({kNop, 0x48000100, kNop, kBlr});
    const std::vector<uint8_t> after_blr = Bytes({kNop, 0x48000008, kBlr, kNop, kBlr});
    const std::vector<uint8_t> after_bctr = Bytes({kNop, 0x48000008, 0x4e800420, kNop, kBlr});
    const std::vector<uint8_t> after_padding = Bytes({kNop, 0x48000008, 0, kNop, kBlr});
    const std::vector<uint8_t> over_body = Bytes({0x48000008, kNop, 0x4182fffc, kBlr, kNop});
    const std::vector<uint8_t> early_return = Bytes({kNop, 0x4800000c, 0x38600000, kBlr, kNop, kBlr});
    const std::vector<uint8_t> no_exit = Bytes({kNop, kNop, kNop});

    Check(FunctionWords(plain) == 2, "ends at blr");
    Check(FunctionWords(passed) == 4, "a forward bc passes the first blr");
    Check(FunctionWords(bctr) == 2, "ends at bctr");
    Check(FunctionWords(tail_call) == 2, "ends at a b to a place before it");
    Check(FunctionWords(loop) == 4, "a b back inside it goes on");
    Check(FunctionWords(conditional) == 3, "a conditional blr goes on");
    Check(FunctionWords(far, 16) == 1, "ends at a b past the limit");
    Check(FunctionWords(passed_far, 16) == 3, "a passed b past the limit goes on and doesn't extend it");
    Check(FunctionWords(past_code) == 2, "ends at a b past the code");
    Check(FunctionWords(after_blr) == 2, "ends at a b forward to a place right after a blr");
    Check(FunctionWords(after_bctr) == 2, "ends at a b forward to a place right after a bctr");
    Check(FunctionWords(after_padding) == 2, "ends at a b forward to a place right after padding");
    Check(FunctionWords(over_body) == 4, "a b forward over a loop's body goes on");
    Check(FunctionWords(early_return) == 2, "a b forward over an early return ends it, as a tail call does");
    Check(FunctionWords(no_exit) == 3, "without an exit, every word");
    Check(FunctionWords(no_exit, 2) == 2, "without an exit, up to the limit");
}

} // namespace

int main()
{
    TestMaskedWord();
    TestMaskedConstants();
    TestMaskedHash();
    TestFunctionWords();

    return xsflib::testing::Summary("ppc signatures");
}
