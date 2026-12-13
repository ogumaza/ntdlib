// SPDX-License-Identifier: MIT

// The conductor of Pikmin 2's cave music (PSAutoBgm), and its files (.cnd, in AudioRes/Conductor.arc). The child tracks
// of a cave's piece ask the game's code for their phrases through requests (seqCpuSync). A conductor file gives each
// child track a list of modules. A module sets the track's bank and program, volume, pan and transpose. It names two
// lists in the sequence's data: the offsets of phrases, for ports 6 and 7, and lengths, for port 8. A module plays two
// kinds of round, each with a count of steps: a round of phrases (OnCycle) and a round of rests (OffCycle). The round
// of phrases draws a phrase at random. Either round draws a length at random, or takes the lengths in their order.
// After a count of beats, the track moves on to its next module. The game draws from one generator for all its sound
// code (PSSystem::oRandom). The music's timebase is 120 ticks a beat. Addresses are in main.dol of the GameCube's USA
// release.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ntdlib::jaudio
{

// A module of a conductor's track: the phrases that the track plays for a while, and how. JADUtility's parameters give
// the fields, in the order in which PSAutoBgm::Module's constructor (0x80339e5c) lists them. The byte at +4 is a value
// that the game's code never reads.
struct ConductorModule
{
    uint16_t start_beats = 0; // the beats before the module starts
    int16_t beats = 0;        // the beats that it plays before the track's next module, if the track has one
    uint8_t in_order = 0;     // 1 if it takes its lengths in the order of its list, once each
    uint8_t bank = 0;         // the bank and the program that its tracks play, for port 3
    uint8_t program = 0;
    uint16_t phrase_list = 0; // its entry in the sequence's table of lists of phrases
    uint16_t length_list = 0; // its entry in the sequence's table of lists of lengths
    uint8_t phrases = 0;      // the steps of each round of phrases (PSAutoBgm::OnCycle)
    uint8_t rests = 0;        // the steps of each round of rests (PSAutoBgm::OffCycle)
    int16_t transpose = 0;    // in semitones: the low byte becomes the track's transpose
    uint8_t volume = 0;       // in 127ths
    uint8_t pan = 0;          // in 127ths
    uint8_t half_beat = 0;    // 1 if the module starts 60 ticks later

    bool operator==(const ConductorModule&) const = default;
};

// A track of a conductor. It drives the child of the piece's first track with its number (PSAutoBgm::Track's
// constructor, 0x803394f8).
struct ConductorTrack
{
    std::string name;
    uint16_t start_beats = 0; // the beats before the track starts
    uint8_t half_beat = 0;    // 1 if the track starts 60 ticks later
    uint8_t follows = 16;     // the track whose picks it copies, or 16 for none
    uint8_t send = 0;         // its effect send, in 127ths (PSAutoBgm::AutoBgm::startSeq, 0x8033c058)
    std::vector<ConductorModule> modules;

    bool operator==(const ConductorTrack&) const = default;
};

// A conductor file (PSAutoBgm::Conductor, set up at 0x8033d470).
struct ConductorFile
{
    uint8_t poll = 0;  // the ticks between the root track's requests for a beat
    uint8_t tempo = 0; // the root track's tempo
    std::vector<ConductorTrack> tracks;

    bool operator==(const ConductorFile&) const = default;
};

// Reads a conductor file. JADUtility serializes the conductor's tree into it. Each object has bytes before its values,
// its values in their list's order, bytes after them, then its children. Each value is a byte or a 16-bit value, and a
// name is 8 bytes. The files of the GameCube release are big-endian (`big_endian`). The files of the Switch release are
// little-endian, with the same layout. Throws xsflib::FormatError if the file is too short for the tracks and modules
// that it lists.
ConductorFile ReadConductor(std::span<const uint8_t> bytes, bool big_endian);

// A level of 127ths, such as a module's volume or a track's send, from 0 to 1. A value over 127 gives 1.
float ConductorLevel(uint8_t value);

// The module of a conductor's track: the track's number and the module's.
struct ConductorModuleRef
{
    uint32_t track = 0;
    uint32_t module = 0;
};

// The side of the track that makes a request to the conductor: the sequence's data, its ports, the module that it
// plays and the game's random draw. The caller makes one for each request.
class ConductorHost
{
public:
    // Big-endian values of 16 and 24 bits in the sequence's data.
    virtual uint16_t Data16(uint32_t offset) const = 0;
    virtual uint32_t Data24(uint32_t offset) const = 0;

    // The track's ports (JASTrackPort).
    virtual uint16_t ReadPort(uint32_t port) const = 0;
    virtual void WritePort(uint32_t port, uint16_t value) = 0;

    // The number of the conductor's track that drives the track: its slot among its parent's children. A number that
    // is negative or past the conductor's tracks names no track.
    virtual int TrackNumber() const = 0;

    // The module that the track's last start of a module started (PSSystem::setObject), or nothing.
    virtual std::optional<ConductorModuleRef> Module() const = 0;

    // The conductor's start gives the track the conductor's tempo.
    virtual void SetTempo(uint8_t tempo) = 0;

    // A module's start: the track takes the module's volume and pan at once (ConductorLevel) and its transpose, and
    // keeps the module for its later requests (Module).
    virtual void StartModule(const ConductorModuleRef& ref, const ConductorModule& module) = 0;

    // The game's random draw from 0 to `n` - 1 (0x8033b13c): `n` times a number from 0 to 1, in single precision.
    virtual uint32_t Draw(uint32_t n) = 0;

protected:
    ~ConductorHost() = default;
};

// The parts of the model that the game's code leaves open.
struct ConductorRules
{
    // The length of a module before its first, and the phrase and the length that a track copies from a followed track
    // that hasn't started a module. The game reads whatever its memory holds there.
    uint16_t unset = 0;

    // Whether a fault in the file or the sequence throws xsflib::FormatError: a request from a track that the conductor
    // has no track for, a track that follows a later track, a module with no phrases and no rests, a list without an
    // end, and a request to a module before the track has started one. Otherwise the model answers 0 where the game's
    // code would fail, and counts the request (Unmodelled).
    bool strict = false;
};

// The conductor's objects as a piece plays (PSAutoBgm::Conductor, Track and Module, with each module's two rounds).
// PSGame::seqCpuSync (0x803372e0) passes requests 0x300, 0x600 and 0x800 to the conductor
// (Conductor::seqCpuSync_AutoBgm, 0x803392e8), and 0x900 to 0xd00 to the module that the requesting track's last
// request 0x800 started.
class Conductor
{
public:
    explicit Conductor(ConductorFile file, ConductorRules rules = {});

    const ConductorFile& File() const
    {
        return file_;
    }

    // Whether `request` is one of the requests that the conductor answers.
    static bool TakesRequest(uint32_t request);

    // The conductor's answer to `request` from the track of `host`, or nothing for a request that it doesn't answer.
    std::optional<uint16_t> Request(ConductorHost& host, uint32_t request);

    // The module that track `number` plays, or nothing before its first module.
    std::optional<uint32_t> CurrentModule(uint32_t number) const;

    // The count at every other beat of the root track (AutoBgmSeqTrackRoot::beatUpdate, 0x8033d374): each track's
    // module counts a beat.
    void CountBeat();

    // Whether each track has played its last module for the module's beats. The conductor then draws the last modules'
    // phrases at random without end.
    bool Done() const;

    // The requests on which the game's code fails, without ConductorRules::strict.
    uint32_t Unmodelled() const
    {
        return unmodelled_;
    }

private:
    static constexpr uint8_t kNoModule = 0xff;

    // What the game keeps for a module (PSAutoBgm::Module and its two rounds). Offsets are the fields' in the module.
    struct ModuleState
    {
        bool tables = false;               // the lists below are set (+0x2c1)
        uint32_t phrase_list = 0;          // the module's list of phrases' offsets, 3 bytes each (+0x2a8)
        uint8_t phrase_count = 0;          // (+0x2ac)
        uint32_t length_list = 0;          // its list of lengths, 2 bytes each (+0x2b0)
        uint8_t length_count = 0;          // (+0x2b4)
        uint16_t beats = 0;                // the beats since the module started (+0x2a4)
        uint8_t cycle = 0;                 // 0 in the round of phrases, 1 in the round of rests (+0x2c0)
        std::array<uint8_t, 2> steps{};    // each round's step (+0x8 of each round)
        std::array<uint8_t, 2> taken{};    // the lengths that each round has taken in order (+0x3c of each round)
        uint16_t length = 0;               // the last length (+0x2b6)
        uint16_t phrase = 0xffff;          // the last phrase (+0x2c2)
        std::array<uint16_t, 2> history{}; // the round of phrases' last two phrases drawn at random, the older first
        uint8_t history_count = 0;
    };

    // What it keeps for a track (PSAutoBgm::Track): the module that plays, or kNoModule before the first (+0x99).
    struct TrackState
    {
        uint8_t module = kNoModule;
        std::vector<ModuleState> modules;
    };

    uint16_t Start(ConductorHost& host);
    uint16_t TrackRequest(ConductorHost& host, uint32_t request);
    uint16_t NextModule(ConductorHost& host, uint32_t number);
    void FindLists(ConductorHost& host, const ConductorModule& module, ModuleState& state) const;
    uint8_t CountList(ConductorHost& host, uint32_t list, uint32_t entry_bytes, const char* what) const;
    uint16_t ModuleRequest(ConductorHost& host, uint32_t request);
    uint16_t Play(ConductorHost& host, const ConductorModuleRef& ref);
    uint16_t TakeLength(ConductorHost& host, const ConductorModuleRef& ref, bool in_order);
    void SetPhrase(ConductorHost& host, const ConductorModuleRef& ref);

    // The track that track `number` follows, or nothing.
    std::optional<uint32_t> Followed(uint32_t number) const;

    // The phrase and the length that track `number` copies from the track that it follows, or nothing if it follows
    // none. A followed track that hasn't started a module gives ConductorRules::unset for both, and the copy counts as
    // unmodelled.
    struct Picks
    {
        uint16_t phrase = 0;
        uint16_t length = 0;
    };
    std::optional<Picks> FollowedPicks(uint32_t number);

    // Answers 0 for a request on which the game's code fails, or throws `message` with ConductorRules::strict.
    uint16_t Fail(const char* message);

    ConductorFile file_;
    ConductorRules rules_;
    std::vector<TrackState> tracks_;
    uint32_t phrase_table_ = 0; // the sequence's tables of the lists of phrases and of lengths: offsets in its data
    uint32_t length_table_ = 0;
    uint32_t unmodelled_ = 0;
};

} // namespace ntdlib::jaudio
