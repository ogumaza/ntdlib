// SPDX-License-Identifier: MIT

// An ARM9 binary that the ARM assembler writes, with the SDK's sound routines in the shapes that the SDK's builds have
// and near misses that the rules of the search leave out (ntdlib/ntr/sound_routines.h). The tests of the search and of
// the programs that use it build their binaries with it. No game data.

#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "ntdlib/arm/assembler.h"
#include "ntdlib/ntr/code.h"

namespace ntdlib::testing::sound_routines_code
{

using ntdlib::arm::ArmAssembler;
using ntdlib::arm::Condition;

constexpr uint32_t kBase = 0x02000000;

// Instructions that the assembler doesn't write: ldr r0, [r1, #0x14], moveq r0, #0, ldmfdeq sp!, {r3, r4, r5, pc}
// and b to itself.
constexpr uint32_t kLoadCompressedEnd = 0xE5910014;
constexpr uint32_t kMoveqR0 = 0x03A00000;
constexpr uint32_t kPopeqR3R4R5Pc = 0x08BD8038;
constexpr uint32_t kLoop = 0xEAFFFFFE;

// blx to the Thumb code 8 bytes on.
constexpr uint32_t kBlxThumb = 0xFA000000;

// OS_WaitIrq in ARM code, with Mario Kart DS's words (0x0200C894) and the interrupt check word at `check`.
inline void WaitIrq(ArmAssembler& a, uint32_t check)
{
    constexpr uint32_t kBeqStore = 0x0A000005;    // beq to the routine's second call
    constexpr uint32_t kMvnR2R4 = 0xE1E02004;     // mvn r2, r4
    constexpr uint32_t kLoadCheck = 0xE5913FF8;   // ldr r3, [r1, #0xFF8]
    constexpr uint32_t kAndR2R3R2 = 0xE0032002;   // and r2, r3, r2
    constexpr uint32_t kStoreCheck = 0xE5812FF8;  // str r2, [r1, #0xFF8]
    constexpr uint32_t kLoadCheckR0 = 0xE5900FF8; // ldr r0, [r0, #0xFF8]
    constexpr uint32_t kAndsR0R4R0 = 0xE0140000;  // ands r0, r4, r0
    constexpr uint32_t kPopneR4R5R6Lr = 0x18BD4070;
    constexpr uint32_t kBxneLr = 0x112FFF1E;
    constexpr uint32_t kHigh = 0x3000;

    const int leaf = a.NewLabel();
    a.Push(0x4070);
    a.MovRegister(5, 0);
    a.MovRegister(4, 1);
    a.Bl(leaf);
    a.Cmp(5, 0);
    a.Word(kBeqStore);
    a.LoadConstant(1, check - kHigh - 0xFF8);
    a.Word(kMvnR2R4);
    a.Add(1, 1, kHigh);
    a.Word(kLoadCheck);
    a.Word(kAndR2R3R2);
    a.Word(kStoreCheck);
    a.Bl(leaf);
    a.LoadConstant(1, check - kHigh - 0xFF8);
    a.Add(0, 1, kHigh);
    a.Word(kLoadCheckR0);
    a.Word(kAndsR0R4R0);
    a.Word(kPopneR4R5R6Lr);
    a.Word(kBxneLr);
    a.MovRegister(0, 5);
    a.Bl(leaf);
    a.Pop(0x8070);
    a.Bind(leaf);
    a.Bx(14);
}

// A binary with each routine, and the addresses of its labels by name.
class Binary
{
public:
    Binary() : a_(kBase)
    {
        for (const char* name : {"receive", "a", "b", "c", "flush", "get_info", "start_inner", "load_inner",
                                 "other_inner", "other", "load_bank", "wait_irq", "decompressor", "exit"})
        {
            labels_[name] = a_.NewLabel();
        }
    }

    // The entry code that calls the decompressor, and the decompressor that returns at once for 0.
    void Startup()
    {
        a_.Word(kLoadCompressedEnd);
        a_.Bl(labels_["decompressor"]);
        a_.Word(kLoop);
        Bind("decompressor");
        a_.Cmp(0, 0);
        a_.B(labels_["exit"], Condition::kEq);
        a_.MovRegister(0, 0);
        a_.MovRegister(0, 0);
        Bind("exit");
        a_.Bx(14);
    }

    // The update, plain or with its receive in Thumb code. Two near misses: a load among the calls, and calls that
    // take the routine's first argument.
    enum class UpdateKind
    {
        kPlain,
        kThumb,
        kLoad,
        kArgument,
    };

    void Update(UpdateKind kind)
    {
        Start("update");
        a_.Push(0x4030);
        a_.MovRegister(5, 0);
        a_.Mov(4, 0);
        const int loop = a_.NewLabel();
        a_.Bind(loop);
        a_.MovRegister(0, 4);
        if (kind == UpdateKind::kThumb)
        {
            thumb_receive_ = a_.Here() + 8 + 4 * (kBlxThumb & 0xFF);
            a_.Word(kBlxThumb);
        }
        else
        {
            a_.Bl(labels_["receive"]);
        }
        a_.Cmp(0, 0);
        a_.B(loop, Condition::kNe);
        if (kind == UpdateKind::kArgument)
        {
            a_.MovRegister(0, 5);
        }
        a_.Bl(labels_["a"]);
        if (kind == UpdateKind::kLoad)
        {
            a_.Ldr(0, 4, 0);
        }
        a_.Bl(labels_["b"]);
        a_.Bl(labels_["c"]);
        a_.Mov(0, 0);
        a_.Bl(labels_["flush"]);
        a_.Pop(0x8030);
    }

    // The start. Without `player`, the routine reads only two fields of the record: a near miss.
    void SequenceStart(bool player)
    {
        Start("start");
        a_.Push(0x4038);
        a_.MovRegister(4, 1);
        a_.MovRegister(5, 0);
        a_.MovRegister(0, 4);
        a_.Bl(labels_["get_info"]);
        a_.Cmp(0, 0);
        a_.Word(kMoveqR0);
        a_.Word(kPopeqR3R4R5Pc);
        if (player)
        {
            a_.Ldrb(1, 0, 9);
        }
        a_.Ldrh(2, 0, 4);
        a_.Ldrb(3, 0, 8);
        a_.MovRegister(0, 5);
        a_.Bl(labels_["start_inner"]);
        a_.Pop(0x8038);
    }

    // A load's wrapper that calls `inner` with (sequence, 0xFF, heap, 1, null).
    void LoadWrapper(const std::string& name, const std::string& inner)
    {
        Start(name);
        a_.Push(0x4008);
        a_.MovRegister(2, 1);
        a_.Mov(12, 0);
        a_.Mov(1, 0xFF);
        a_.Mov(3, 1);
        a_.Str(12, 13, 0);
        a_.Bl(labels_[inner]);
        a_.Pop(0x8008);
    }

    // The loads' callees: the sequence's reads the record and passes its other arguments on to the bank's load. The
    // other calls another routine. A third reads the record and loads nothing.
    void LoadInners()
    {
        Start("load_inner");
        a_.Push(0x40F0);
        a_.MovRegister(5, 1);
        a_.MovRegister(6, 2);
        a_.MovRegister(7, 3);
        a_.Bl(labels_["get_info"]);
        a_.Ldrh(0, 0, 4);
        a_.MovRegister(1, 5);
        a_.MovRegister(2, 6);
        a_.MovRegister(3, 7);
        a_.Bl(labels_["load_bank"]);
        a_.Pop(0x80F0);
        Start("other_inner");
        a_.Push(0x4010);
        a_.Bl(labels_["other"]);
        a_.Pop(0x8010);
        Start("parameter");
        a_.Push(0x4010);
        a_.Bl(labels_["get_info"]);
        a_.Add(0, 0, 4);
        a_.Pop(0x8010);
    }

    // The wait. Its first call goes to Thumb code, as the SDK's does.
    void Wait()
    {
        Start("wait");
        a_.Push(0x4008);
        a_.Mov(0, 1);
        a_.Word(kBlxThumb);
        a_.Mov(0, 1);
        a_.MovRegister(1, 0);
        a_.Bl(labels_["wait_irq"]);
        a_.Pop(0x8008);
    }

    // OS_WaitIrq as the wait (WaitIrq), with the interrupt check word at `check`, in place of OS_WaitVBlankIntr.
    void IrqWait(uint32_t check)
    {
        Start("wait");
        WaitIrq(a_, check);
    }

    // The routines that the others call, each a bx lr.
    void Leaves()
    {
        for (const char* name :
             {"receive", "a", "b", "c", "flush", "get_info", "start_inner", "other", "load_bank", "wait_irq"})
        {
            Bind(name);
            a_.Bx(14);
        }
    }

    ntdlib::ntr::LoadedCode Finish()
    {
        return {.address = kBase, .bytes = a_.Finish()};
    }

    uint32_t At(const std::string& name) const
    {
        return addresses_.at(name);
    }

    // The Thumb routine that the update's blx calls, with bit 0 set.
    uint32_t ThumbReceive() const
    {
        return thumb_receive_ | 1;
    }

private:
    void Bind(const std::string& name)
    {
        addresses_[name] = a_.Here();
        a_.Bind(labels_.at(name));
    }

    void Start(const std::string& name)
    {
        addresses_[name] = a_.Here();
        if (labels_.contains(name))
        {
            a_.Bind(labels_.at(name));
        }
    }

    ArmAssembler a_;
    std::map<std::string, int> labels_;
    std::map<std::string, uint32_t> addresses_;
    uint32_t thumb_receive_ = 0;
};

} // namespace ntdlib::testing::sound_routines_code
