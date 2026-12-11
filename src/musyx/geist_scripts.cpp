// SPDX-License-Identifier: MIT

#include "musyx/geist_scripts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/binary.h"
#include "xsflib/text.h"

#include "musyx/catalogue_parts.h"
#include "ntdlib/disc/game.h"
#include "ntdlib/dol.h"
#include "ntdlib/musyx/geist_levels.h"
#include "ntdlib/nspace/song.h"
#include "ntdlib/rounding.h"

namespace ntdlib::musyx::detail
{
namespace
{

constexpr uint32_t kOlcVersion = 3;
constexpr std::size_t kOlcHeader = 0x10, kChunkHeader = 0x10;
constexpr uint32_t kModuleChunk = 0xF;
constexpr uint16_t kModuleVersion = 8;
constexpr std::size_t kModuleHeader = 0x24, kFunctionEntry = 12, kRelocationEntry = 12;
constexpr uint8_t kStringRelocation = 2, kStringSection = 2;
constexpr uint8_t kDefaultVolume = 0x7F;

// An SLT table: its version, its header, an entry, a descriptor, and the most descriptors of an entry.
constexpr uint32_t kSltVersion = 4;
constexpr std::size_t kSltHeader = 0x88, kSltNameBytes = 0x80, kSltEntry = 0x34, kSltDescriptor = 0xC;
constexpr std::size_t kSltDescriptors = 3;

// The operations of the script machine that the reader follows (the handlers' table at 0x80398148).
enum Operation : uint32_t
{
    kMove = 1,
    kLoad = 3,
    kLoadUpper = 4,
    kStore = 6,
    kArithmetic = 8,
    kJump = 12,
    kSwitch = 14,
    kLogic = 17,
    kCall = 19,
    kFrame = 20,
    kBranch = 21,
};

// The sub-operations: a load of a word or of a float, a logic operation's "or", a call of a function and the frame's
// allocation. A call's immediate below 0x8F00 is the function's number. From 0x8F00 it calls the system.
constexpr uint32_t kWord = 4, kFloat = 6, kOr = 1, kCallFunction = 0, kAllocate = 0;
constexpr uint32_t kFirstSystemCall = 0x8F00;

// Whether a store of sub-operation `sub` stores a whole word. The store (0x80083F88) ignores the low bit: 0 and 1 store
// a byte, 2 and 3 a half, 4 and 5 a word, and 6 and 7 a float.
bool StoresWord(uint32_t sub)
{
    return (sub & ~1U) == kWord;
}

// The registers: 0 holds 0, 1 is the stack and 3 takes a call's result. A callee keeps 4 to 7.
constexpr uint32_t kZero = 0, kStack = 1, kResult = 3, kFirstKept = 4, kLastKept = 7, kRegisters = 16;

// A word of code, decoded.
struct Instruction
{
    uint32_t operation = 0;
    uint32_t sub = 0;
    uint32_t a = 0;
    uint32_t d = 0;
    uint32_t immediate = 0;

    int32_t Offset() const
    {
        return static_cast<int16_t>(immediate);
    }
};

Instruction Decode(uint32_t word)
{
    return {.operation = word & 0x1F,
            .sub = (word >> 5) & 7,
            .a = (word >> 8) & 0xF,
            .d = (word >> 12) & 0xF,
            .immediate = word >> 16};
}

// What the reader knows of a register: nothing, a constant, the string at an offset in the strings, the script's
// object, a word of the object at an offset, the song that a load returned, or the handle of a track that
// VNSAddAudioStream returned. A song and a track keep their names in `text`.
struct Value
{
    enum class Kind : uint8_t
    {
        kUnknown,
        kConstant,
        kString,
        kObject,
        kObjectWord,
        kSong,
        kTrack,
    };

    Kind kind = Kind::kUnknown;
    uint32_t number = 0;
    std::string text;
};

// The wrappers of the song queue and of the streams (StreamCall).
enum class Wrapper : uint8_t
{
    kLoad,
    kPlay,
    kPlayWithVolume,
    kFade,
    kFadeWithVolume,
    kStream,
};

// The wrapper of each function that the reader follows by name, and the kind of a stream's call.
struct WrapperOf
{
    Wrapper wrapper = Wrapper::kLoad;
    StreamCall::Kind stream = StreamCall::Kind::kPlayRta;
};

std::optional<WrapperOf> WrapperNamed(const std::string& name)
{
    using Kind = StreamCall::Kind;
    static const std::map<std::string, WrapperOf> kWrappers = {
        {"VNSLoadMidi", {Wrapper::kLoad}},
        {"VNSPlayMidi", {Wrapper::kPlay}},
        {"VNSPlayMidiV", {Wrapper::kPlayWithVolume}},
        {"VNSFadeMidi", {Wrapper::kFade}},
        {"VNSFadeMidiV", {Wrapper::kFadeWithVolume}},
        {"VNSPlayRTA", {Wrapper::kStream, Kind::kPlayRta}},
        {"VNSPreloadRTA", {Wrapper::kStream, Kind::kPreloadRta}},
        {"VNSAddAudioStream", {Wrapper::kStream, Kind::kAddAudioStream}},
        {"VNSRemoveAudioStream", {Wrapper::kStream, Kind::kRemoveAudioStream}},
        {"VNSRemoveAllAudioStreams", {Wrapper::kStream, Kind::kRemoveAllAudioStreams}},
        {"VNSPlayStreamingAudio", {Wrapper::kStream, Kind::kPlayStreamingAudio}},
        {"VNSStopStreamingAudio", {Wrapper::kStream, Kind::kStopStreamingAudio}},
        {"VNSRepeatOne", {Wrapper::kStream, Kind::kRepeatOne}},
        {"VNSRepeatAll", {Wrapper::kStream, Kind::kRepeatAll}},
        {"VNSRepeatNone", {Wrapper::kStream, Kind::kRepeatNone}},
        {"VNSCreateTimer", {Wrapper::kStream, Kind::kCreateTimer}}};
    const auto found = kWrappers.find(name);

    return found == kWrappers.end() ? std::nullopt : std::optional<WrapperOf>(found->second);
}

// The stack offset of the argument that gives a call's volume, or none for a wrapper that passes 0x7F.
std::optional<int32_t> VolumeArgument(Wrapper wrapper)
{
    if (wrapper == Wrapper::kPlayWithVolume)
    {
        return 4;
    }
    if (wrapper == Wrapper::kFadeWithVolume)
    {
        return 12;
    }

    return std::nullopt;
}

// A script module's sections, and the offset of its code in the OLC file.
struct Module
{
    std::span<const uint8_t> functions, names, code, strings;
    std::map<uint32_t, uint32_t> string_relocations; // offset in the code -> offset in the strings
    std::size_t function_count = 0;
    std::size_t code_offset = 0;
};

// The text at `offset` of `section`, up to its zero byte. Throws FormatError, naming `what`, if it has none.
std::string TextAt(std::span<const uint8_t> section, uint32_t offset, const std::string& what)
{
    const std::span<const uint8_t> rest = section.subspan(std::min<std::size_t>(offset, section.size()));
    if (std::find(rest.begin(), rest.end(), uint8_t{0}) == rest.end())
    {
        throw xsflib::FormatError(what + " runs past the end of its file");
    }

    return TextBeforeZero(rest);
}

// The script module of the chunk at `offset` of `olc`, whose data have `size` bytes. `name` names the file in the
// errors.
Module ReadModule(std::span<const uint8_t> olc, std::size_t offset, std::size_t size, const std::string& name)
{
    const std::string what = name + "'s script module";
    const std::span<const uint8_t> data = Part(olc, offset, size, what.c_str());
    const std::span<const uint8_t> top = Part(data, 0, kModuleHeader, what.c_str());
    if (xsflib::LoadBe16(top.data()) != kModuleVersion)
    {
        throw xsflib::FormatError(what + " isn't version 8");
    }

    std::array<std::span<const uint8_t>, 6> sections;
    std::array<std::size_t, 6> starts{};
    std::size_t start = kModuleHeader;
    for (std::size_t s = 0; s < sections.size(); s++)
    {
        const uint32_t section_size = xsflib::LoadBe32(top.data() + 8 + s * 4);
        sections[s] = Part(data, start, section_size, what.c_str());
        starts[s] = start;
        start += section_size;
    }

    Module module{.functions = sections[0], .names = sections[2], .code = sections[3], .strings = sections[5]};
    module.function_count = xsflib::LoadBe16(top.data() + 4);
    module.code_offset = offset + starts[3];
    Part(module.functions, 0, module.function_count * kFunctionEntry, what.c_str());
    for (std::size_t r = 0; r + kRelocationEntry <= sections[1].size(); r += kRelocationEntry)
    {
        const uint8_t* relocation = sections[1].data() + r;
        if (relocation[8] == kStringRelocation && relocation[9] == kStringSection)
        {
            module.string_relocations[xsflib::LoadBe32(relocation)] = xsflib::LoadBe32(relocation + 4);
        }
    }

    return module;
}

// A chunk of an OLC file: its type, and the offset and the size of its data in the file.
struct Chunk
{
    uint32_t type = 0;
    std::size_t offset = 0;
    std::size_t size = 0;
};

// The chunks of `olc`, in the file's order. `name` names the file in the errors.
std::vector<Chunk> ChunksOf(std::span<const uint8_t> olc, const std::string& name)
{
    const std::span<const uint8_t> header = Part(olc, 0, kOlcHeader, (name + "'s header").c_str());
    if (xsflib::LoadLe32(header.data()) != kOlcVersion)
    {
        throw xsflib::FormatError(name + " isn't an OLC file of version 3");
    }

    const uint32_t chunk_count = xsflib::LoadLe32(header.data() + 4);
    std::vector<Chunk> chunks;
    std::size_t next = kOlcHeader;
    for (uint32_t i = 0; i < chunk_count; i++)
    {
        const std::span<const uint8_t> chunk = Part(olc, next, kChunkHeader, (name + "'s chunk").c_str());
        const uint32_t size = xsflib::LoadLe32(chunk.data());
        Part(olc, next + kChunkHeader, size, (name + "'s chunk").c_str()); // throws if the data run past the end
        chunks.push_back({.type = xsflib::LoadLe32(chunk.data() + 4), .offset = next + kChunkHeader, .size = size});
        next += kChunkHeader + AlignUp(std::size_t{size}, 4);
    }

    return chunks;
}

// The script module of the last module chunk of `olc`, or none if the file has no module. The game keeps that module.
std::optional<Module> FindModule(std::span<const uint8_t> olc, const std::string& name)
{
    std::optional<Chunk> last;
    for (const Chunk& chunk : ChunksOf(olc, name))
    {
        if (chunk.type == kModuleChunk)
        {
            last = chunk;
        }
    }

    if (!last)
    {
        return std::nullopt;
    }

    return ReadModule(olc, last->offset, last->size, name);
}

// A function of a module: its name and the bytes of its code.
struct Function
{
    std::string name;
    uint32_t start = 0;
    uint32_t end = 0;
};

// The functions of `module`, in its table's order, each up to the start of the next one in the code.
std::vector<Function> FunctionsOf(const Module& module, const std::string& what)
{
    std::vector<Function> functions;
    for (std::size_t i = 0; i < module.function_count; i++)
    {
        const uint8_t* entry = module.functions.data() + i * kFunctionEntry;
        functions.push_back({.name = TextAt(module.names, xsflib::LoadBe32(entry), what + "'s function name"),
                             .start = xsflib::LoadBe32(entry + 4)});
    }

    std::vector<uint32_t> starts;
    for (const Function& function : functions)
    {
        starts.push_back(function.start);
    }
    std::sort(starts.begin(), starts.end());
    for (Function& function : functions)
    {
        const auto later = std::upper_bound(starts.begin(), starts.end(), function.start);
        function.end = later == starts.end() ? static_cast<uint32_t>(module.code.size()) : *later;
        if (function.start > function.end || function.end > module.code.size())
        {
            throw xsflib::FormatError(what + "'s function " + function.name + " runs past the end of its code");
        }
    }

    return functions;
}

// A call of a wrapper that queues a song, as the reader found it: the offset of its word in the code, the argument that
// names the song, and the volume.
struct FoundCall
{
    uint32_t offset = 0;
    Value song;
    std::optional<uint8_t> volume;
};

// A call of a stream's wrapper, as the reader found it: the call with the offset of its word in the code, and the
// argument that gives VNSRemoveAudioStream's track.
struct FoundStreamCall
{
    StreamCall call;
    Value track;
};

// The calls of the song queue and of the streams in one function, with the songs and the tracks that it stores in its
// object's words, and the cases of its dispatch.
class FunctionReader
{
public:
    FunctionReader(const Module& module, const std::vector<std::optional<WrapperOf>>& wrappers, const std::string& what)
        : module_(module), wrappers_(wrappers), what_(what)
    {
        registers_[kZero] = {.kind = Value::Kind::kConstant};
    }

    // Follows the code from `start` to `end`.
    void Read(uint32_t start, uint32_t end)
    {
        for (uint32_t offset = start; offset + 4 <= end; offset += 4)
        {
            Step(offset, Decode(xsflib::LoadBe32(module_.code.data() + offset)));
        }
    }

    // The calls of the song queue that the function made, in its order, each with the song that the function stored in
    // the word that it passes. `function` names the function, and the code starts at `code_offset` in the file.
    std::vector<QueueCall> Calls(const std::string& function, std::size_t code_offset) const
    {
        std::vector<QueueCall> calls;
        for (const FoundCall& call : calls_)
        {
            QueueCall found{.function = function,
                            .offset = static_cast<uint32_t>(code_offset + call.offset),
                            .volume = call.volume};
            if (call.song.kind == Value::Kind::kSong)
            {
                found.song = call.song.text;
            }
            else if (call.song.kind == Value::Kind::kObjectWord)
            {
                found.song = Stored(call.song.number, Value::Kind::kSong);
            }

            calls.push_back(std::move(found));
        }

        return calls;
    }

    // The calls of the streams that the function made, in its order, each in the case of the function's dispatch that
    // contains it. `function` and `code_offset` are as in Calls.
    std::vector<StreamCall> StreamCalls(const std::string& function, std::size_t code_offset) const
    {
        std::vector<StreamCall> calls;
        for (const FoundStreamCall& found : stream_calls_)
        {
            StreamCall call = found.call;
            const auto after = cases_.upper_bound(call.offset);
            if (after != cases_.begin())
            {
                call.message = std::prev(after)->second;
            }

            if (found.track.kind == Value::Kind::kTrack)
            {
                call.path = found.track.text;
            }
            else if (found.track.kind == Value::Kind::kObjectWord)
            {
                call.path = Stored(found.track.number, Value::Kind::kTrack);
            }

            call.function = function;
            call.offset = static_cast<uint32_t>(code_offset + call.offset);
            calls.push_back(std::move(call));
        }

        return calls;
    }

private:
    Value Get(uint32_t r) const
    {
        return registers_[r];
    }

    void Set(uint32_t r, Value value)
    {
        if (r != kZero)
        {
            registers_[r] = std::move(value);
        }
    }

    // The one song or track (`kind`) that the function stores in the object's word at `offset`, or none.
    std::optional<std::string> Stored(uint32_t offset, Value::Kind kind) const
    {
        const auto found = stored_.find(offset);
        if (found == stored_.end())
        {
            return std::nullopt;
        }

        std::optional<std::string> one;
        for (const Value& value : found->second)
        {
            if (value.kind != kind)
            {
                continue;
            }

            if (one && *one != value.text)
            {
                return std::nullopt;
            }

            one = value.text;
        }

        return one;
    }

    // A call or a return. Registers 0 and 4 to 7 keep their values, and the stack's arguments are gone.
    void AfterCall(Value result)
    {
        for (uint32_t r = 0; r < kRegisters; r++)
        {
            if (r != kZero && (r < kFirstKept || r > kLastKept))
            {
                registers_[r] = {};
            }
        }
        registers_[kResult] = std::move(result);
        arguments_.clear();
    }

    // The argument at `stack_offset` of the call that the code prepares.
    Value Argument(int32_t stack_offset) const
    {
        const auto found = arguments_.find(stack_offset);

        return found == arguments_.end() ? Value{} : found->second;
    }

    // The constant at `stack_offset` of the call that the code prepares, or none.
    std::optional<uint32_t> ConstantArgument(int32_t stack_offset) const
    {
        const Value value = Argument(stack_offset);

        return value.kind == Value::Kind::kConstant ? std::optional(value.number) : std::nullopt;
    }

    // A call of a stream's wrapper of kind `kind` by the word at `offset` in the code. Returns the call's result.
    Value CallStream(uint32_t offset, StreamCall::Kind kind)
    {
        using Kind = StreamCall::Kind;
        FoundStreamCall found{.call = {.kind = kind, .offset = offset}};
        Value result;
        switch (kind)
        {
        case Kind::kPlayRta:
        case Kind::kPreloadRta:
            found.call.id = ConstantArgument(0);
            break;
        case Kind::kAddAudioStream:
            {
                const Value path = Argument(0);
                if (path.kind == Value::Kind::kString)
                {
                    found.call.path = TextAt(module_.strings, path.number, what_ + "'s stream");
                    result = {.kind = Value::Kind::kTrack, .text = *found.call.path};
                }
                found.call.event = ConstantArgument(4);
                break;
            }

        case Kind::kRemoveAudioStream:
            found.track = Argument(0);
            break;
        case Kind::kCreateTimer:
            found.call.milliseconds = ConstantArgument(0);
            found.call.event = ConstantArgument(8);
            break;
        default:
            break;
        }

        stream_calls_.push_back(std::move(found));

        return result;
    }

    // A call of function `function` by the word at `offset` in the code.
    void Call(uint32_t offset, uint32_t function)
    {
        const std::optional<WrapperOf> wrapper = function < wrappers_.size() ? wrappers_[function] : std::nullopt;
        Value result;
        if (wrapper && wrapper->wrapper == Wrapper::kLoad)
        {
            const Value name = Argument(0);
            if (name.kind == Value::Kind::kString)
            {
                result = {.kind = Value::Kind::kSong, .text = TextAt(module_.strings, name.number, what_ + "'s song")};
            }
        }
        else if (wrapper && wrapper->wrapper == Wrapper::kStream)
        {
            result = CallStream(offset, wrapper->stream);
        }
        else if (wrapper)
        {
            FoundCall call{.offset = offset, .song = Argument(0)};
            if (const std::optional<int32_t> at = VolumeArgument(wrapper->wrapper); !at)
            {
                call.volume = kDefaultVolume;
            }
            else if (const Value volume = Argument(*at); volume.kind == Value::Kind::kConstant)
            {
                call.volume = static_cast<uint8_t>(volume.number);
            }
            if (call.volume == 0)
            {
                call.volume = kDefaultVolume;
            }

            calls_.push_back(std::move(call));
        }

        AfterCall(std::move(result));
    }

    // A comparison of a register with a constant that branches when they're equal (sub-operation 0): a case of a
    // dispatch, at the word's offset plus its immediate.
    void Compare(uint32_t offset, const Instruction& in)
    {
        const Value constant = Get(in.d);
        if (in.sub == 0 && constant.kind == Value::Kind::kConstant)
        {
            cases_[static_cast<uint32_t>(static_cast<int32_t>(offset) + in.Offset())] = constant.number;
        }
    }

    void Step(uint32_t offset, const Instruction& in)
    {
        switch (in.operation)
        {
        case kFrame:
            if (in.sub == kAllocate && !frame_)
            {
                frame_ = in.immediate;
            }
            break;
        case kLoadUpper:
            {
                const auto relocation = module_.string_relocations.find(offset);
                Set(in.d, relocation == module_.string_relocations.end()
                              ? Value{.kind = Value::Kind::kConstant, .number = in.immediate << 16}
                              : Value{.kind = Value::Kind::kString, .number = relocation->second});
                break;
            }

        case kLogic:
            {
                const Value a = Get(in.a);
                if (a.kind == Value::Kind::kString && in.sub == kOr)
                {
                    Set(in.d, a);
                }
                else if (a.kind == Value::Kind::kConstant && in.sub < 3)
                {
                    const std::array<uint32_t, 3> results = {a.number & in.immediate, a.number | in.immediate,
                                                             a.number ^ in.immediate};
                    Set(in.d, {.kind = Value::Kind::kConstant, .number = results[in.sub]});
                }
                else
                {
                    Set(in.d, {});
                }
                break;
            }

        case kLoad:
            Load(in);
            break;
        case kStore:
            Store(in);
            break;
        case kArithmetic:
            {
                // Sub-operation 0 adds two registers into the register in bits 16 to 19. Sub-operation 2 adds the
                // immediate to a register.
                const Value a = Get(in.a);
                const Value d = Get(in.d);
                if (in.sub == 2)
                {
                    Set(in.d, {});
                }
                else if (in.sub == 0 && a.kind == Value::Kind::kConstant && d.kind == Value::Kind::kConstant)
                {
                    Set(in.immediate & 0xF, {.kind = Value::Kind::kConstant, .number = a.number + d.number});
                }
                else
                {
                    Set(in.immediate & 0xF, {});
                }
                break;
            }

        case kMove:
            if (in.sub == 0)
            {
                Set(in.d, Get(in.a));
            }
            else if (in.sub == 1)
            {
                Set(in.d, {});
            }
            break;
        case kCall:
            if (in.sub == kCallFunction && in.immediate < kFirstSystemCall)
            {
                Call(offset, in.immediate);
            }
            else
            {
                AfterCall({});
            }
            break;
        case kSwitch:
            Compare(offset, in);
            break;
        case kJump:
        case kBranch:
            break;
        default:
            Set(in.d, {});
            break;
        }
    }

    // A load of a word (sub-operation 4) gives the value that the reader follows. A load of a byte or a half gives an
    // unknown value, and a load of a float leaves the registers alone.
    void Load(const Instruction& in)
    {
        if (in.sub == kFloat)
        {
            return;
        }
        if (in.sub != kWord)
        {
            Set(in.d, {});
            return;
        }

        const int32_t offset = in.Offset();
        Value value;
        if (in.a == kStack && frame_)
        {
            if (offset == static_cast<int32_t>(*frame_))
            {
                value.kind = Value::Kind::kObject;
            }
            else if (offset < static_cast<int32_t>(*frame_))
            {
                const auto found = arguments_.find(offset);
                if (found != arguments_.end())
                {
                    value = found->second;
                }
            }
        }
        else if (in.a != kStack && Get(in.a).kind == Value::Kind::kObject)
        {
            value = {.kind = Value::Kind::kObjectWord, .number = static_cast<uint32_t>(offset)};
        }

        Set(in.d, std::move(value));
    }

    // A store of a word passes the register's value. A store of a byte, a half or a float leaves an argument unknown,
    // and stores no song or track.
    void Store(const Instruction& in)
    {
        const Value value = StoresWord(in.sub) ? Get(in.d) : Value{};
        if (in.a == kStack)
        {
            arguments_[in.Offset()] = value;
        }
        else if (Get(in.a).kind == Value::Kind::kObject &&
                 (value.kind == Value::Kind::kSong || value.kind == Value::Kind::kTrack))
        {
            stored_[static_cast<uint32_t>(in.Offset())].push_back(value);
        }
    }

    const Module& module_;
    const std::vector<std::optional<WrapperOf>>& wrappers_;
    const std::string& what_;
    std::array<Value, kRegisters> registers_{};
    std::map<int32_t, Value> arguments_;
    std::optional<uint32_t> frame_;
    std::map<uint32_t, std::vector<Value>> stored_;
    std::map<uint32_t, uint32_t> cases_; // the offset of a case's code -> its message
    std::vector<FoundCall> calls_;
    std::vector<FoundStreamCall> stream_calls_;
};

// The calls of the song queue and of the streams in a level's OLC file.
struct ScriptCalls
{
    std::vector<QueueCall> queue;
    std::vector<StreamCall> streams;
};

// The calls in `olc`, in the order of the script's code. `name` names the file in the errors.
ScriptCalls ReadScript(std::span<const uint8_t> olc, const std::string& name)
{
    const std::optional<Module> module = FindModule(olc, name);
    if (!module)
    {
        return {};
    }

    const std::string what = name + "'s script module";
    const std::vector<Function> functions = FunctionsOf(*module, what);
    std::vector<std::optional<WrapperOf>> wrappers;
    for (const Function& function : functions)
    {
        wrappers.push_back(WrapperNamed(function.name));
    }

    std::vector<const Function*> in_order;
    for (const Function& function : functions)
    {
        in_order.push_back(&function);
    }
    const auto by_start = [](const Function* a, const Function* b)
    {
        return a->start < b->start;
    };
    std::stable_sort(in_order.begin(), in_order.end(), by_start);

    ScriptCalls calls;
    for (const Function* function : in_order)
    {
        FunctionReader reader(*module, wrappers, what);
        reader.Read(function->start, function->end);
        const std::vector<QueueCall> queue = reader.Calls(function->name, module->code_offset);
        calls.queue.insert(calls.queue.end(), queue.begin(), queue.end());
        const std::vector<StreamCall> streams = reader.StreamCalls(function->name, module->code_offset);
        calls.streams.insert(calls.streams.end(), streams.begin(), streams.end());
    }

    return calls;
}

// The SLT table in the chunk of type `type` at `offset` of `olc`, whose data have `size` bytes. `name` names the file
// in the errors.
SltTable ReadSltTable(std::span<const uint8_t> olc, uint32_t type, std::size_t offset, std::size_t size,
                      const std::string& name)
{
    const std::string what = name + "'s SLT table";
    const std::span<const uint8_t> data = Part(olc, offset, size, what.c_str());
    const std::span<const uint8_t> header = Part(data, 0, kSltHeader, what.c_str());
    if (xsflib::LoadLe32(header.data()) != kSltVersion)
    {
        throw xsflib::FormatError(what + " isn't version 4");
    }

    const uint32_t count = xsflib::LoadLe32(header.data() + 4);
    if (size != kSltHeader + std::size_t{count} * kSltEntry)
    {
        throw xsflib::FormatError(what + " has another size than its entries give");
    }

    SltTable table{.chunk_type = type,
                   .pack = TextBeforeZero(header.subspan(8, kSltNameBytes)),
                   .data = {data.begin(), data.end()}};
    for (uint32_t e = 0; e < count; e++)
    {
        const uint8_t* entry = data.data() + kSltHeader + e * kSltEntry;
        const auto descriptor_count = static_cast<int8_t>(entry[8]);
        if (descriptor_count < 0 || static_cast<std::size_t>(descriptor_count) > kSltDescriptors)
        {
            throw xsflib::FormatError(what + " has an entry with " + std::to_string(descriptor_count) + " descriptors");
        }

        SltEntry slt{.id = xsflib::LoadLe32(entry),
                     .first_sector = xsflib::LoadLe32(entry + 4),
                     .total_sectors = xsflib::LoadLe32(entry + 0x30)};
        for (int d = 0; d < descriptor_count; d++)
        {
            const uint8_t* descriptor = entry + 0xC + d * kSltDescriptor;
            slt.descriptors.push_back({.type = static_cast<char>(descriptor[0]),
                                       .count = descriptor[1],
                                       .sectors = xsflib::LoadLe16(descriptor + 2),
                                       .last_sector = xsflib::LoadLe16(descriptor + 4),
                                       .frames = xsflib::LoadLe16(descriptor + 6),
                                       .start = xsflib::LoadLe16(descriptor + 0xA)});
        }
        table.entries.push_back(std::move(slt));
    }

    return table;
}

} // namespace

std::vector<QueueCall> ReadQueueCalls(std::span<const uint8_t> olc, const std::string& name)
{
    return ReadScript(olc, name).queue;
}

std::vector<std::string> LevelScripts(const AnyCaseFiles& files, const disc::GameFiles& game, uint32_t levels)
{
    constexpr uint32_t kLevelEntry = 20;

    std::vector<std::string> paths;
    std::vector<std::string> lower_paths;
    const auto add = [&](const std::string& lower)
    {
        const std::string* path = files.Find(lower);
        if (path != nullptr && std::find(lower_paths.begin(), lower_paths.end(), lower) == lower_paths.end())
        {
            lower_paths.push_back(lower);
            paths.push_back(*path);
        }
    };

    if (levels != 0)
    {
        const Dol dol = Dol::ParseMain(game.dol);
        for (uint32_t address = levels;; address += kLevelEntry)
        {
            const uint32_t name = dol.Word(address, "the table of levels");
            if (name == 0)
            {
                break;
            }

            const std::string level = xsflib::AsciiLower(dol.Text(name, kLongestText, "a level's name"));
            add(level + "/" + level + ".olc");
        }
    }

    for (const auto& [lower, path] : files.Paths())
    {
        const std::size_t slash = lower.find('/');
        if (slash != std::string::npos && lower.ends_with(".olc") &&
            lower.substr(slash + 1) == lower.substr(0, slash) + ".olc")
        {
            add(lower);
        }
    }

    return paths;
}

} // namespace ntdlib::musyx::detail

namespace ntdlib::musyx
{

const SltDescriptor* SltEntry::Audio() const
{
    const auto audio = [](const SltDescriptor& descriptor)
    {
        return descriptor.type == 'A';
    };
    const auto found = std::find_if(descriptors.begin(), descriptors.end(), audio);

    return found == descriptors.end() ? nullptr : &*found;
}

std::vector<SltTable> ReadSltTables(std::span<const uint8_t> olc, const std::string& name)
{
    std::vector<SltTable> tables;
    for (const detail::Chunk& chunk : detail::ChunksOf(olc, name))
    {
        if (chunk.type == kSltLevelChunk || chunk.type == kSltCommonChunk)
        {
            tables.push_back(detail::ReadSltTable(olc, chunk.type, chunk.offset, chunk.size, name));
        }
    }

    return tables;
}

uint32_t SltId(std::string_view name)
{
    return nspace::NameHash(name) % 0xFFFFFFFFU;
}

std::vector<GeistLevelPack> GeistLevelPacks(const disc::GameFiles& game, uint32_t levels)
{
    const detail::AnyCaseFiles files(game);
    std::vector<GeistLevelPack> packs;
    for (const std::string& script : detail::LevelScripts(files, game, levels))
    {
        for (SltTable& table : ReadSltTables(files.Read(script), script))
        {
            if (table.chunk_type != kSltLevelChunk)
            {
                continue;
            }

            // The game opens "/<name>/<name><extension>" (0x8016B710).
            const std::string stem = table.pack.substr(0, table.pack.rfind('.'));
            const std::string* pack = files.Find(xsflib::AsciiLower(stem + "/" + table.pack));
            packs.push_back({.script = script, .pack = pack ? *pack : std::string(), .table = std::move(table)});
        }
    }

    return packs;
}

std::vector<std::string> GeistLevelScripts(const disc::GameFiles& game, uint32_t levels)
{
    return detail::LevelScripts(detail::AnyCaseFiles(game), game, levels);
}

std::vector<StreamCall> ReadStreamCalls(std::span<const uint8_t> olc, const std::string& name)
{
    return detail::ReadScript(olc, name).streams;
}

std::optional<uint32_t> GeistSoundMessage(StreamCall::Kind kind)
{
    using Kind = StreamCall::Kind;
    switch (kind)
    {
    case Kind::kAddAudioStream:
        return 0x2403;
    case Kind::kRemoveAudioStream:
        return 0x2404;
    case Kind::kRemoveAllAudioStreams:
        return 0x2405;
    case Kind::kPlayStreamingAudio:
        return 0x2406;
    case Kind::kStopStreamingAudio:
        return 0x2407;
    case Kind::kRepeatOne:
        return 0x240b;
    case Kind::kRepeatAll:
        return 0x240c;
    case Kind::kRepeatNone:
        return 0x240d;
    case Kind::kPlayRta:
    case Kind::kPreloadRta:
    case Kind::kCreateTimer:
        break;
    }

    return std::nullopt;
}

std::string GeistTrackName(std::string_view path)
{
    // The file name follows the last separator of the drive and the folders, and its extension starts at its last dot.
    const std::size_t separator = path.find_last_of("\\/:");
    const std::string_view name = separator == std::string_view::npos ? path : path.substr(separator + 1);

    return std::string(name.substr(0, name.rfind('.')));
}

std::optional<std::string> GeistTrackFile(const disc::GameFiles& game, std::string_view path)
{
    const detail::AnyCaseFiles files(game);
    const std::string* found = files.Find("Audio/" + GeistTrackName(path) + ".adp");

    return found ? std::optional<std::string>(*found) : std::nullopt;
}

} // namespace ntdlib::musyx
