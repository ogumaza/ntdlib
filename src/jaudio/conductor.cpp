// SPDX-License-Identifier: MIT

#include "ntdlib/jaudio/conductor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

#include "xsflib/binary.h"

namespace ntdlib::jaudio
{

namespace
{

// The bytes of each object of a file: its values, and the bytes that the game skips around them
// (JADUtility::PrmSetBase::load, 0x800ba610). The game skips 17 bytes after the conductor's values (0x8033d5c4), 3
// before and after each track's (0x80339718 and 0x80339760), and 21 after each module's (0x8033a378).
constexpr std::size_t kConductorValueBytes = 3;
constexpr std::size_t kConductorAfterBytes = 17;
constexpr std::size_t kTrackAroundBytes = 3;
constexpr std::size_t kTrackValueBytes = 14;
constexpr std::size_t kModuleValueBytes = 19;
constexpr std::size_t kModuleAfterBytes = 21;
constexpr std::size_t kNameBytes = 8;

// The requests to the conductor's code.
constexpr uint32_t kRequestConductor = 0x300;
constexpr uint32_t kRequestTrack = 0x600;
constexpr uint32_t kRequestModule = 0x800;
constexpr uint32_t kRequestCycleLoop = 0x900;
constexpr uint32_t kRequestCycleTop = 0xa00;
constexpr uint32_t kRequestClearLength = 0xb00;
constexpr uint32_t kRequestPlay = 0xc00;
constexpr uint32_t kRequestCloser = 0xd00;

// The ports that the requests use: the tables of lists, high halves first, the module's bank and program, the phrase's
// offset, high half first, and the length.
constexpr uint32_t kPortPhraseTable = 2;
constexpr uint32_t kPortLengthTable = 4;
constexpr uint32_t kPortModule = 3;
constexpr uint32_t kPortPhrase = 6;
constexpr uint32_t kPortLength = 8;

// The track that no track follows.
constexpr uint8_t kFollowsNone = 16;

// The longest list that the game's count of a list can reach, and the entries that end a list of phrases (3 bytes)
// and of lengths (2 bytes).
constexpr uint32_t kMaxList = 255;
constexpr uint32_t kPhraseEnd = 0xffffff;
constexpr uint32_t kLengthEnd = 0xffff;

// The wait that a start answers: 120 ticks for each beat, and 60 more for a start half a beat later.
uint16_t StartWait(uint8_t half_beat, uint16_t start_beats)
{
    return static_cast<uint16_t>((half_beat == 1 ? 60u : 0u) + start_beats * 120u);
}

ConductorModule ModuleAt(const xsflib::Reader& r, std::size_t at)
{
    ConductorModule module;
    module.start_beats = r.U16(at);
    module.beats = r.S16(at + 2);
    module.in_order = r.U8(at + 5);
    module.bank = r.U8(at + 6);
    module.program = r.U8(at + 7);
    module.phrase_list = r.U16(at + 8);
    module.length_list = r.U16(at + 10);
    module.phrases = r.U8(at + 12);
    module.rests = r.U8(at + 13);
    module.transpose = r.S16(at + 14);
    module.volume = r.U8(at + 16);
    module.pan = r.U8(at + 17);
    module.half_beat = r.U8(at + 18);

    return module;
}

// The values of the track at `at`, without its modules. The name ends at its first zero byte. All 8 bytes of it have
// to be inside the file.
ConductorTrack TrackAt(const xsflib::Reader& r, std::size_t at)
{
    ConductorTrack track;
    track.start_beats = r.U16(at + 1);
    track.half_beat = r.U8(at + 3);
    r.Sub(at + 4, kNameBytes);
    for (std::size_t c = 0; c < kNameBytes && r.U8(at + 4 + c) != 0; c++)
    {
        track.name += static_cast<char>(r.U8(at + 4 + c));
    }
    track.follows = r.U8(at + 12);
    track.send = r.U8(at + 13);

    return track;
}

} // namespace

ConductorFile ReadConductor(std::span<const uint8_t> bytes, bool big_endian)
{
    // JADUtility::PrmSetRc::load (0x8033cf38): the conductor's values, then its tracks (PSAutoBgm::Track's
    // constructor, 0x803394f8), each with its modules.
    const xsflib::Reader r(bytes, big_endian);
    ConductorFile file;
    file.poll = r.U8(0);
    file.tempo = r.U8(1);
    const uint8_t track_count = r.U8(2);
    std::size_t at = kConductorValueBytes + kConductorAfterBytes;

    for (uint8_t t = 0; t < track_count; t++)
    {
        at += kTrackAroundBytes;
        const uint8_t module_count = r.U8(at);
        ConductorTrack track = TrackAt(r, at);
        at += kTrackValueBytes + kTrackAroundBytes;

        for (uint8_t m = 0; m < module_count; m++)
        {
            track.modules.push_back(ModuleAt(r, at));
            at += kModuleValueBytes + kModuleAfterBytes;
        }
        file.tracks.push_back(std::move(track));
    }

    return file;
}

float ConductorLevel(uint8_t value)
{
    return static_cast<float>(std::min<uint8_t>(value, 127)) / 127.0f;
}

Conductor::Conductor(ConductorFile file, ConductorRules rules) : file_(std::move(file)), rules_(rules)
{
    for (const ConductorTrack& track : file_.tracks)
    {
        TrackState state;
        state.modules.resize(track.modules.size());
        for (ModuleState& module : state.modules)
        {
            module.length = rules_.unset;
        }
        tracks_.push_back(std::move(state));
    }
}

bool Conductor::TakesRequest(uint32_t request)
{
    switch (request)
    {
    case kRequestConductor:
    case kRequestTrack:
    case kRequestModule:
    case kRequestCycleLoop:
    case kRequestCycleTop:
    case kRequestClearLength:
    case kRequestPlay:
    case kRequestCloser:
        return true;

    default:
        return false;
    }
}

std::optional<uint16_t> Conductor::Request(ConductorHost& host, uint32_t request)
{
    switch (request)
    {
    case kRequestConductor:
        return Start(host);

    case kRequestTrack:
    case kRequestModule:
        return TrackRequest(host, request);

    case kRequestCycleLoop:
    case kRequestCycleTop:
    case kRequestClearLength:
    case kRequestPlay:
    case kRequestCloser:
        return ModuleRequest(host, request);

    default:
        return std::nullopt;
    }
}

std::optional<uint32_t> Conductor::CurrentModule(uint32_t number) const
{
    if (number >= tracks_.size() || tracks_[number].module >= tracks_[number].modules.size())
    {
        return std::nullopt;
    }

    return tracks_[number].module;
}

void Conductor::CountBeat()
{
    for (TrackState& track : tracks_)
    {
        if (track.module < track.modules.size())
        {
            track.modules[track.module].beats++;
        }
    }
}

bool Conductor::Done() const
{
    for (std::size_t i = 0; i < tracks_.size(); i++)
    {
        const ConductorTrack& track = file_.tracks[i];
        const TrackState& state = tracks_[i];
        if (track.modules.empty())
        {
            continue;
        }
        if (state.module + 1u != track.modules.size() ||
            state.modules[state.module].beats < track.modules[state.module].beats)
        {
            return false;
        }
    }

    return true;
}

uint16_t Conductor::Fail(const char* message)
{
    if (rules_.strict)
    {
        throw xsflib::FormatError(message);
    }
    unmodelled_++;

    return 0;
}

std::optional<uint32_t> Conductor::Followed(uint32_t number) const
{
    const uint8_t follows = file_.tracks[number].follows;
    if (follows == kFollowsNone || follows >= tracks_.size())
    {
        return std::nullopt;
    }

    return follows;
}

std::optional<Conductor::Picks> Conductor::FollowedPicks(uint32_t number)
{
    const std::optional<uint32_t> followed = Followed(number);
    if (!followed)
    {
        return std::nullopt;
    }

    const TrackState& other = tracks_[*followed];
    if (other.module >= other.modules.size())
    {
        unmodelled_++;
        return Picks{rules_.unset, rules_.unset};
    }

    const ModuleState& module = other.modules[other.module];
    return Picks{module.phrase, module.length};
}

uint16_t Conductor::Start(ConductorHost& host)
{
    // The conductor's start: the track takes the conductor's tempo, and ports 2 to 5 give the offsets of the tables of
    // the lists of phrases and of lengths in the sequence's data, high halves first (Conductor::createTables,
    // 0x80339404). The answer is the number of the conductor's tracks, the tracks to open.
    host.SetTempo(file_.tempo);
    phrase_table_ = uint32_t{host.ReadPort(kPortPhraseTable)} << 16 | host.ReadPort(kPortPhraseTable + 1);
    length_table_ = uint32_t{host.ReadPort(kPortLengthTable)} << 16 | host.ReadPort(kPortLengthTable + 1);

    return static_cast<uint16_t>(tracks_.size());
}

uint16_t Conductor::TrackRequest(ConductorHost& host, uint32_t request)
{
    // Conductor::seqCpuSync_AutoBgm passes the request to the conductor's track with the requesting track's number.
    // The game's code fails on a number that the conductor has no track for.
    const int number = host.TrackNumber();
    if (number < 0 || static_cast<std::size_t>(number) >= tracks_.size())
    {
        return Fail("a track that the conductor doesn't list calls it");
    }
    const auto index = static_cast<uint32_t>(number);
    const ConductorTrack& track = file_.tracks[index];
    if (rules_.strict && track.follows != kFollowsNone && track.follows >= index)
    {
        throw xsflib::FormatError("a track of the conductor follows a later track");
    }
    if (request == kRequestModule)
    {
        return NextModule(host, index);
    }

    // Track::seqCpuSync_AutoBgm_Track (0x80339c38): the track starts before its first module, and its modules find
    // their lists again. The answer is the wait before the track starts. A track that follows another takes the other's
    // half beat.
    TrackState& state = tracks_[index];
    state.module = kNoModule;
    for (ModuleState& module : state.modules)
    {
        module.tables = false;
    }
    const std::optional<uint32_t> followed = Followed(index);

    return StartWait(followed ? file_.tracks[*followed].half_beat : track.half_beat, track.start_beats);
}

uint16_t Conductor::NextModule(ConductorHost& host, uint32_t number)
{
    // The track's next module, or its last again (Track::incCurModule, 0x80339da8). Without one, the answer is 0.
    const ConductorTrack& track = file_.tracks[number];
    TrackState& state = tracks_[number];
    if (state.module == kNoModule)
    {
        state.module = 0;
    }
    else if (state.module + 1u < track.modules.size())
    {
        state.module++;
    }
    if (state.module >= track.modules.size())
    {
        return 0;
    }

    // Module::seqCpuSync_AutoBgm_Module (0x8033ab20): the module's bank and program at port 3, its volume and pan, its
    // transpose, and the start of its rounds. The answer is the wait before the module starts. A track that follows
    // another takes the half beat of the other's first module.
    const ConductorModuleRef ref{number, state.module};
    const ConductorModule& file = track.modules[state.module];
    ModuleState& module = state.modules[state.module];
    host.WritePort(kPortModule, static_cast<uint16_t>(file.bank << 8 | file.program));
    host.StartModule(ref, file);
    module.beats = 0;
    module.cycle = 0;
    module.phrase = 0xffff;
    module.steps = {};
    if (rules_.strict && file.phrases == 0 && file.rests == 0)
    {
        throw xsflib::FormatError("a module of the conductor has no phrases and no rests");
    }
    if (!module.tables)
    {
        FindLists(host, file, module);
    }

    uint8_t half = file.half_beat;
    if (const std::optional<uint32_t> followed = Followed(number))
    {
        const std::vector<ConductorModule>& modules = file_.tracks[*followed].modules;
        half = modules.empty() ? uint8_t{0} : modules[0].half_beat;
    }

    return StartWait(half, file.start_beats);
}

uint8_t Conductor::CountList(ConductorHost& host, uint32_t list, uint32_t entry_bytes, const char* what) const
{
    // The entries before the list's end, at most kMaxList. With ConductorRules::strict, a list of kMaxList entries has
    // no end.
    const uint32_t end = entry_bytes == 3 ? kPhraseEnd : kLengthEnd;
    uint32_t count = 0;
    while (count < kMaxList &&
           (entry_bytes == 3 ? host.Data24(list + 3 * count) : host.Data16(list + 2 * count)) != end)
    {
        count++;
    }
    if (rules_.strict && count == kMaxList)
    {
        throw xsflib::FormatError(what);
    }

    return static_cast<uint8_t>(count);
}

void Conductor::FindLists(ConductorHost& host, const ConductorModule& module, ModuleState& state) const
{
    // Module::setTableAddress (0x8033ad38): the module's lists, from the tables' entries of 3 bytes, and the entries
    // before each list's end.
    state.phrase_list = host.Data24(phrase_table_ + 3 * uint32_t{module.phrase_list});
    state.phrase_count = CountList(host, state.phrase_list, 3, "a list of phrases of the conductor has no end");
    state.length_list = host.Data24(length_table_ + 3 * uint32_t{module.length_list});
    state.length_count = CountList(host, state.length_list, 2, "a list of lengths of the conductor has no end");
    state.tables = true;
}

uint16_t Conductor::ModuleRequest(ConductorHost& host, uint32_t request)
{
    const std::optional<ConductorModuleRef> found = host.Module();
    if (!found || found->track >= tracks_.size() || found->module >= tracks_[found->track].modules.size())
    {
        return Fail("a track calls the conductor's module before the module starts");
    }

    const ConductorModuleRef ref = *found;
    const ConductorTrack& track = file_.tracks[ref.track];
    const ConductorModule& file = track.modules[ref.module];
    ModuleState& module = tracks_[ref.track].modules[ref.module];
    const uint8_t steps = module.cycle == 0 ? file.phrases : file.rests;
    switch (request)
    {
    case kRequestCycleLoop:
        {
            // Module::cycleLoop (0x8033aef4): 1 moves on to the next module once the module's beats have passed.
            // Otherwise the round takes its next step. 2 starts the other round, 3 starts a round of phrases and 0
            // takes another step.
            if (tracks_[ref.track].module + 1u < track.modules.size() && module.beats >= file.beats)
            {
                return 1;
            }
            uint8_t& step = module.steps[module.cycle];
            if (steps != 0)
            {
                step++;
                if (step > steps)
                {
                    step = 0;
                }
            }
            if (steps == 0 || step == 0)
            {
                module.cycle = static_cast<uint8_t>(module.cycle ^ 1);
                return 2;
            }
            return step == 1 && module.cycle == 0 ? 3 : 0;
        }

    case kRequestCycleTop:
        // CycleBase::cycleTop (0x8033b048): the round's lengths in order start again from the first.
        module.taken[module.cycle] = 0;
        return 0;

    case kRequestClearLength:
        module.length = 0xffff;
        return 0;

    case kRequestPlay:
        return Play(host, ref);

    default:
        // CycleBase::checkCloser (0x8033b214): 1 at the round of phrases' last step, once a module in order has taken
        // all its lengths. It lets the round's last phrase sound on.
        if (file.in_order == 1 && module.taken[module.cycle] != module.length_count)
        {
            return 0;
        }
        return module.steps[module.cycle] == steps && module.cycle == 0 ? 1 : 0;
    }
}

uint16_t Conductor::TakeLength(ConductorHost& host, const ConductorModuleRef& ref, bool in_order)
{
    // CycleBase::play: a length for port 8, the next of the module's list, or one at random, or the followed track's
    // last. No code of the game makes a melody arrangement (PSAutoBgm::MeloArr_RandomAvoid has no constructor). The
    // bit that would skip a phrase (OnCycle::avoidCheck, 0x8033ba98) therefore stays clear.
    ModuleState& module = tracks_[ref.track].modules[ref.module];
    uint16_t length = 0;
    if (in_order)
    {
        const uint8_t next = module.taken[module.cycle]++;
        const std::optional<Picks> copied = FollowedPicks(ref.track);
        length = copied ? copied->length : host.Data16(module.length_list + 2 * uint32_t{next});
    }
    else if (const std::optional<Picks> copied = FollowedPicks(ref.track))
    {
        length = copied->length;
    }
    else
    {
        const uint32_t index = host.Draw(module.length_count) & 0xffff;
        length = host.Data16(module.length_list + 2 * index);
    }
    module.length = length;
    host.WritePort(kPortLength, length);

    return length;
}

void Conductor::SetPhrase(ConductorHost& host, const ConductorModuleRef& ref)
{
    // OnCycle::setTip (0x8033b7c8): the phrase to play, at random, or the followed track's last. A list of one phrase
    // gives it. A phrase that the last two draws both gave is drawn again from the others. The phrase's offset goes to
    // ports 6 and 7, high half first.
    ModuleState& module = tracks_[ref.track].modules[ref.module];
    uint16_t phrase = 0;
    if (const std::optional<Picks> copied = FollowedPicks(ref.track))
    {
        phrase = copied->phrase;
    }
    else if (module.phrase_count > 1)
    {
        phrase = static_cast<uint16_t>(host.Draw(module.phrase_count));
        if (module.history_count == 2 && module.history[0] == module.history[1] && module.history[0] == phrase)
        {
            const uint16_t same = module.history[0];
            phrase = static_cast<uint16_t>(host.Draw(module.phrase_count - 1u));
            if (phrase >= same)
            {
                phrase++;
            }
        }
        module.history[0] = module.history_count == 2 ? module.history[1] : module.history[0];
        module.history[module.history_count == 0 ? 0 : 1] = phrase;
        module.history_count = static_cast<uint8_t>(std::min(module.history_count + 1, 2));
    }
    module.phrase = phrase;
    const uint32_t offset = host.Data24(module.phrase_list + 3 * uint32_t{phrase});
    host.WritePort(kPortPhrase, static_cast<uint16_t>(offset >> 16));
    host.WritePort(kPortPhrase + 1, static_cast<uint16_t>(offset & 0xffff));
}

uint16_t Conductor::Play(ConductorHost& host, const ConductorModuleRef& ref)
{
    // CycleBase::play (0x8033b058) and OnCycle::play (0x8033b468). A round of phrases answers 2 or 0, after it sets a
    // phrase and a length: the length first for a module in order. A round of rests answers 3 or 1, after it sets a
    // length. A round that takes its lengths in order answers 4 once it has taken them all.
    const ConductorModule& file = file_.tracks[ref.track].modules[ref.module];
    const ModuleState& module = tracks_[ref.track].modules[ref.module];
    const bool in_order = file.in_order == 1;
    if (in_order && module.taken[module.cycle] == module.length_count)
    {
        return 4;
    }
    if (module.cycle != 0)
    {
        TakeLength(host, ref, in_order);
        return in_order ? 3 : 1;
    }
    if (in_order)
    {
        TakeLength(host, ref, true);
        SetPhrase(host, ref);
        return 2;
    }
    SetPhrase(host, ref);
    TakeLength(host, ref, false);

    return 0;
}

} // namespace ntdlib::jaudio
