// SPDX-License-Identifier: MIT

// Builders of Geist's level files (OLC) for tests: the chunks of a file and a script module with its functions, the
// strings that they load and the words of the script machine's code. The layouts are those that the game's loaders
// read (the module at 0x80085150, its relocations at 0x800853BC and the machine at 0x80083360 in its main.dol). The
// offsets are written out here, apart from the library's reader.
//
// An OLC file starts with a little-endian header of four words: the version, 3, the number of chunks and two zeros.
// Each chunk has a little-endian header of four words, its size, its type and two zeros, then its data, padded to 4
// bytes. A chunk of type 0xF holds the script module.
//
// The module is big-endian. Its header of 0x24 bytes holds the version (a half, 8), the magic half 0xBABE, the number
// of functions (a half), a zero half, and the sizes of seven sections: the functions, the relocations, the names, the
// code, the data, the strings, and one this builder leaves empty. The first six sections follow in that order. A
// function's entry holds the offset of its name, the offset of its code and a word of flags. A relocation of 12 bytes
// holds the offset of a word of code, the offset of a string, its type (2) and its section (2), and a zero half.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/testing/big_endian_bytes.h"
#include "ntdlib/testing/byte_writer.h"

namespace ntdlib::testing::olc_files
{

// A word of the script machine's code: the operation in bits 0 to 4, the sub-operation in bits 5 to 7, two registers
// in bits 8 to 11 and 12 to 15, and the immediate in bits 16 to 31.
inline uint32_t Word(uint32_t operation, uint32_t sub, uint32_t a, uint32_t d, uint32_t immediate)
{
    return operation | sub << 5 | a << 8 | d << 12 | immediate << 16;
}

// The words that the tests use. Register 0 holds 0 and register 1 is the stack.
inline uint32_t Allocate(uint32_t frame)
{
    return Word(20, 0, 0, 0, frame);
}

inline uint32_t LoadWord(uint32_t d, uint32_t a, uint32_t offset)
{
    return Word(3, 4, a, d, offset);
}

inline uint32_t StoreWord(uint32_t d, uint32_t a, uint32_t offset)
{
    return Word(6, 4, a, d, offset);
}

// A store of the low byte of register `d` (sub-operation 0 of the store at 0x80083F88).
inline uint32_t StoreByte(uint32_t d, uint32_t a, uint32_t offset)
{
    return Word(6, 0, a, d, offset);
}

inline uint32_t LoadUpper(uint32_t d, uint32_t immediate)
{
    return Word(4, 0, 0, d, immediate);
}

inline uint32_t OrImmediate(uint32_t d, uint32_t a, uint32_t immediate)
{
    return Word(17, 1, a, d, immediate);
}

inline uint32_t Call(uint32_t function)
{
    return Word(19, 0, 0, 0, function);
}

inline uint32_t Return()
{
    return Word(19, 1, 0, 0, 0);
}

// A function of a module: its name, its code, and the strings that its code loads, each with the index of the word that
// loads the string's upper half. The word after it loads the lower half.
struct Function
{
    std::string name;
    std::vector<uint32_t> code;
    std::vector<std::pair<std::size_t, std::string>> strings;
};

// A script module of version 8 with `functions`, in that order. The strings follow each other with their zero bytes.
inline std::vector<uint8_t> ScriptModule(const std::vector<Function>& functions, uint16_t version = 8)
{
    BigEndianBytes table, relocations, names, code, strings;
    for (const Function& function : functions)
    {
        const auto start = static_cast<uint32_t>(code.Size());
        table.U32(static_cast<uint32_t>(names.Size())).U32(start).U32(0);
        names.Text(function.name.c_str()).U8(0);
        for (const auto& [word, text] : function.strings)
        {
            relocations.U32(start + static_cast<uint32_t>(word) * 4).U32(static_cast<uint32_t>(strings.Size()));
            relocations.U8(2).U8(2).U16(0);
            strings.Text(text.c_str()).U8(0);
        }
        code.U32s(function.code);
    }

    BigEndianBytes b;
    b.U16(version).U16(0xBABE).U16(static_cast<uint32_t>(functions.size())).U16(0);
    b.U32(static_cast<uint32_t>(table.Size())).U32(static_cast<uint32_t>(relocations.Size()));
    b.U32(static_cast<uint32_t>(names.Size())).U32(static_cast<uint32_t>(code.Size()));
    b.U32(0).U32(static_cast<uint32_t>(strings.Size())).U32(0);
    b.Append(table.Data()).Append(relocations.Data()).Append(names.Data()).Append(code.Data());
    b.Append(strings.Data());

    return b.Data();
}

// An OLC file of `chunks`, each a type and its data.
inline std::vector<uint8_t> Olc(const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& chunks)
{
    ByteWriter b(false);
    b.U32(3).U32(static_cast<uint32_t>(chunks.size())).U32(0).U32(0);
    for (const auto& [type, data] : chunks)
    {
        b.U32(static_cast<uint32_t>(data.size())).U32(type).U32(0).U32(0);
        b.Append(data).Align(4);
    }

    return b.Data();
}

} // namespace ntdlib::testing::olc_files
