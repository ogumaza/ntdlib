// SPDX-License-Identifier: MIT

// Checks the conductor of Pikmin 2's cave music: the reader of its files, and its answers to a track's requests on a
// made-up sequence with a host that records what the conductor writes. The file's layout and the answers follow the
// comments of jaudio/conductor.h, with the game's addresses that they cite.

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/jaudio/conductor.h"

namespace
{

using ntdlib::jaudio::Conductor;
using ntdlib::jaudio::ConductorFile;
using ntdlib::jaudio::ConductorHost;
using ntdlib::jaudio::ConductorModule;
using ntdlib::jaudio::ConductorModuleRef;
using ntdlib::jaudio::ConductorRules;
using ntdlib::jaudio::ConductorTrack;
using xsflib::testing::Check;

// A conductor file of one track with one module, written by hand at the offsets of the file's layout: 3 bytes of the
// conductor's values and 17 after them, then 3 bytes before the track, its 14 bytes of values (the count of modules
// first) and 3 after them, then each module's 19 bytes of values and 21 after them.
std::vector<uint8_t> OneModuleFile(bool big_endian)
{
    std::vector<uint8_t> bytes(20 + 3 + 14 + 3 + 19 + 21, 0);
    const auto u16 = [&](std::size_t at, uint16_t value)
    {
        bytes[at + (big_endian ? 0 : 1)] = static_cast<uint8_t>(value >> 8);
        bytes[at + (big_endian ? 1 : 0)] = static_cast<uint8_t>(value);
    };
    bytes[0] = 60;  // the poll
    bytes[1] = 110; // the tempo
    bytes[2] = 1;   // one track

    const std::size_t track = 23;
    bytes[track] = 1; // one module
    u16(track + 1, 2);
    bytes[track + 3] = 1;
    for (std::size_t c = 0; c < 4; c++)
    {
        bytes[track + 4 + c] = static_cast<uint8_t>("Lead"[c]);
    }
    bytes[track + 12] = 16;
    bytes[track + 13] = 82;

    const std::size_t module = track + 17;
    u16(module, 4);
    u16(module + 2, static_cast<uint16_t>(-3));
    bytes[module + 5] = 1;
    bytes[module + 6] = 0x12;
    bytes[module + 7] = 0x34;
    u16(module + 8, 5);
    u16(module + 10, 6);
    bytes[module + 12] = 7;
    bytes[module + 13] = 8;
    u16(module + 14, static_cast<uint16_t>(-12));
    bytes[module + 16] = 100;
    bytes[module + 17] = 30;
    bytes[module + 18] = 1;

    return bytes;
}

void TestRead()
{
    for (const bool big_endian : {true, false})
    {
        const ConductorFile file = ntdlib::jaudio::ReadConductor(OneModuleFile(big_endian), big_endian);
        Check(file.poll == 60 && file.tempo == 110 && file.tracks.size() == 1, "the conductor's values");
        const ConductorTrack& track = file.tracks[0];
        Check(track.name == "Lead" && track.start_beats == 2 && track.half_beat == 1 && track.follows == 16 &&
                  track.send == 82 && track.modules.size() == 1,
              "the track's values");
        const ConductorModule expected{.start_beats = 4,
                                       .beats = -3,
                                       .in_order = 1,
                                       .bank = 0x12,
                                       .program = 0x34,
                                       .phrase_list = 5,
                                       .length_list = 6,
                                       .phrases = 7,
                                       .rests = 8,
                                       .transpose = -12,
                                       .volume = 100,
                                       .pan = 30,
                                       .half_beat = 1};
        Check(track.modules[0] == expected, big_endian ? "a big-endian module" : "a little-endian module");
    }

    std::vector<uint8_t> short_file = OneModuleFile(true);
    short_file.resize(30);
    Check(xsflib::testing::Throws([&] { ntdlib::jaudio::ReadConductor(short_file, true); }),
          "a file that ends inside a track's name throws");
    Check(ntdlib::jaudio::ConductorLevel(127) == 1.0f && ntdlib::jaudio::ConductorLevel(200) == 1.0f &&
              ntdlib::jaudio::ConductorLevel(0) == 0.0f,
          "a level of 127ths is at most 1");
}

// The sequence of the requests: the table of lists of phrases at 0x10 and of lengths at 0x20, each of one entry. The
// list of phrases at 0x30 has three offsets, and the list of lengths at 0x40 has two lengths.
constexpr uint32_t kPhraseTable = 0x10;
constexpr uint32_t kLengthTable = 0x20;
constexpr std::array<uint32_t, 3> kPhrases = {0x000100, 0x000200, 0x000300};
constexpr std::array<uint16_t, 2> kLengths = {480, 240};

std::vector<uint8_t> Sequence()
{
    std::vector<uint8_t> data(0x50, 0);
    const auto u24 = [&](uint32_t at, uint32_t value)
    {
        data[at] = static_cast<uint8_t>(value >> 16);
        data[at + 1] = static_cast<uint8_t>(value >> 8);
        data[at + 2] = static_cast<uint8_t>(value);
    };
    u24(kPhraseTable, 0x30);
    u24(kLengthTable, 0x40);
    for (std::size_t i = 0; i < kPhrases.size(); i++)
    {
        u24(0x30 + 3 * static_cast<uint32_t>(i), kPhrases[i]);
    }
    u24(0x30 + 3 * kPhrases.size(), 0xffffff);
    for (std::size_t i = 0; i < kLengths.size(); i++)
    {
        data[0x40 + 2 * i] = static_cast<uint8_t>(kLengths[i] >> 8);
        data[0x40 + 2 * i + 1] = static_cast<uint8_t>(kLengths[i]);
    }
    data[0x44] = 0xff;
    data[0x45] = 0xff;

    return data;
}

// A track that makes requests: its ports, the module that it keeps, and draws that the test sets.
class Host final : public ConductorHost
{
public:
    explicit Host(int number) : number(number), data(Sequence())
    {
        ports[2] = kPhraseTable >> 16;
        ports[3] = kPhraseTable & 0xffff;
        ports[4] = kLengthTable >> 16;
        ports[5] = kLengthTable & 0xffff;
    }

    // Big-endian reads. A read past the data gives 0xff bytes.
    uint16_t Data16(uint32_t offset) const override
    {
        return static_cast<uint16_t>(Byte(offset) << 8 | Byte(offset + 1));
    }

    uint32_t Data24(uint32_t offset) const override
    {
        return uint32_t{Byte(offset)} << 16 | uint32_t{Byte(offset + 1)} << 8 | Byte(offset + 2);
    }

    uint16_t ReadPort(uint32_t port) const override
    {
        return ports[port];
    }

    void WritePort(uint32_t port, uint16_t value) override
    {
        ports[port] = value;
    }

    int TrackNumber() const override
    {
        return number;
    }

    std::optional<ConductorModuleRef> Module() const override
    {
        return module;
    }

    void SetTempo(uint8_t value) override
    {
        tempo = value;
    }

    void StartModule(const ConductorModuleRef& ref, const ConductorModule& started) override
    {
        module = ref;
        transpose = started.transpose;
    }

    uint32_t Draw(uint32_t n) override
    {
        drawn_from.push_back(n);
        if (draws.empty())
        {
            return 0;
        }
        const uint32_t drawn = draws.front();
        draws.pop_front();
        return drawn;
    }

    uint8_t Byte(uint32_t offset) const
    {
        return offset < data.size() ? data[offset] : uint8_t{0xff};
    }

    // The offset of the phrase at ports 6 and 7.
    uint32_t Phrase() const
    {
        return uint32_t{ports[6]} << 16 | ports[7];
    }

    int number;
    std::vector<uint8_t> data;
    std::array<uint16_t, 16> ports{};
    std::optional<ConductorModuleRef> module;
    int tempo = 0;
    int transpose = 0;
    std::deque<uint32_t> draws;
    std::vector<uint32_t> drawn_from;
};

ConductorFile TwoTracks(uint8_t in_order)
{
    ConductorFile file;
    file.poll = 60;
    file.tempo = 120;
    ConductorTrack lead;
    lead.start_beats = 2;
    lead.half_beat = 1;
    lead.modules.push_back(
        {.start_beats = 1, .beats = 2, .in_order = in_order, .bank = 1, .program = 2, .phrases = 2, .rests = 1});
    lead.modules.push_back({.beats = 4, .phrases = 1, .rests = 0});
    ConductorTrack second = lead;
    second.follows = 0;
    second.half_beat = 0;
    file.tracks = {lead, second};

    return file;
}

void TestStarts()
{
    Conductor conductor(TwoTracks(0));
    Host host(0);
    Check(conductor.Request(host, 0x300) == uint16_t{2} && host.tempo == 120,
          "the conductor's start gives the tempo and opens its two tracks");
    Check(conductor.Request(host, 0x600) == uint16_t{2 * 120 + 60}, "a track waits for its start, half a beat later");
    Check(conductor.Request(host, 0x800) == uint16_t{120} && host.ports[3] == 0x0102 && host.module &&
              host.module->track == 0 && host.module->module == 0,
          "the first module's start sets port 3 and the module, and waits for the module's beat");
    Check(conductor.CurrentModule(0) == 0u && !conductor.CurrentModule(1), "each track's current module");
    Check(!conductor.Request(host, 0x2e00), "the conductor doesn't answer other requests");
    Check(Conductor::TakesRequest(0xd00) && !Conductor::TakesRequest(0x2e00), "the requests that it takes");
}

void TestRounds()
{
    // A module of 2 steps of phrases and 1 step of rests.
    Conductor conductor(TwoTracks(0));
    Host host(0);
    conductor.Request(host, 0x300);
    conductor.Request(host, 0x600);
    conductor.Request(host, 0x800);
    Check(conductor.Request(host, 0x900) == uint16_t{3}, "the round of phrases' first step");
    Check(conductor.Request(host, 0xd00) == uint16_t{0}, "not the round's last step");
    Check(conductor.Request(host, 0x900) == uint16_t{0}, "the round of phrases' second step");
    Check(conductor.Request(host, 0xd00) == uint16_t{1}, "the round's last step lets its phrase sound on");

    host.draws = {2, 1};
    Check(conductor.Request(host, 0xc00) == uint16_t{0} && host.Phrase() == kPhrases[2] && host.ports[8] == kLengths[1],
          "a step of phrases draws a phrase, then a length");
    Check((host.drawn_from == std::vector<uint32_t>{3, 2}), "the draws are from the 3 phrases and the 2 lengths");

    Check(conductor.Request(host, 0x900) == uint16_t{2}, "the round of rests follows");
    host.draws = {0};
    Check(conductor.Request(host, 0xc00) == uint16_t{1} && host.ports[8] == kLengths[0],
          "a step of rests draws a length");
    Check(conductor.Request(host, 0x900) == uint16_t{0}, "the round of rests' only step");
    Check(conductor.Request(host, 0x900) == uint16_t{2}, "the round of phrases comes back");

    // After the module's 2 beats, the track moves on to its next module.
    conductor.CountBeat();
    conductor.CountBeat();
    Check(conductor.Request(host, 0x900) == uint16_t{1}, "the module's beats have passed");
    Check(!conductor.Done(), "a track short of its last module isn't done");
    conductor.Request(host, 0x800);
    Check(conductor.CurrentModule(0) == 1u, "the next module");
    for (int i = 0; i < 4; i++)
    {
        conductor.CountBeat();
    }
    Check(!conductor.Done(), "the second track hasn't started");
}

void TestRedraw()
{
    // A phrase that the last two draws both gave is drawn again from the other two.
    Conductor conductor(TwoTracks(0));
    Host host(0);
    conductor.Request(host, 0x300);
    conductor.Request(host, 0x800);
    host.draws = {1, 0, 1, 0, 1, 1, 0};
    conductor.Request(host, 0xc00);
    conductor.Request(host, 0xc00);
    Check(host.Phrase() == kPhrases[1], "the second draw of phrase 1");
    conductor.Request(host, 0xc00);
    Check(host.Phrase() == kPhrases[2], "the third is drawn again, and the second of the others is phrase 2");
    Check((host.drawn_from == std::vector<uint32_t>{3, 2, 3, 2, 3, 2, 2}), "the draw again is from 2 phrases");
}

void TestInOrder()
{
    // A module in order takes its 2 lengths once each, the length before the phrase, then answers 4.
    Conductor conductor(TwoTracks(1));
    Host host(0);
    conductor.Request(host, 0x300);
    conductor.Request(host, 0x800);
    host.draws = {0, 0};
    Check(conductor.Request(host, 0xc00) == uint16_t{2} && host.ports[8] == kLengths[0], "the first length");
    Check(conductor.Request(host, 0xc00) == uint16_t{2} && host.ports[8] == kLengths[1], "the second length");
    Check(conductor.Request(host, 0xc00) == uint16_t{4}, "the lengths are all taken");
    Check((host.drawn_from == std::vector<uint32_t>{3, 3}), "only the phrases are drawn");
    conductor.Request(host, 0xa00);
    Check(conductor.Request(host, 0xc00) == uint16_t{2} && host.ports[8] == kLengths[0],
          "the round's top takes the lengths again from the first");
}

void TestFollows()
{
    for (const uint16_t unset : {uint16_t{0}, uint16_t{0xffff}})
    {
        Conductor conductor(TwoTracks(0), ConductorRules{.unset = unset});
        Host lead(0);
        Host second(1);
        conductor.Request(lead, 0x300);
        Check(conductor.Request(second, 0x600) == uint16_t{2 * 120 + 60},
              "a track takes the followed track's half beat");
        conductor.Request(second, 0x800);
        conductor.Request(second, 0xc00);
        Check(second.ports[8] == unset && conductor.Unmodelled() == 2 && second.drawn_from.empty(),
              "a copy from a track without a module gives the unset value, and counts");

        conductor.Request(lead, 0x800);
        lead.draws = {2, 1};
        conductor.Request(lead, 0xc00);
        conductor.Request(second, 0xc00);
        Check(second.Phrase() == kPhrases[2] && second.ports[8] == kLengths[1] && second.drawn_from.empty(),
              "a track copies the followed track's phrase and length");
    }
}

void TestFaults()
{
    Conductor lenient(TwoTracks(0));
    Host stray(5);
    lenient.Request(stray, 0x300);
    Check(lenient.Request(stray, 0x600) == uint16_t{0} && lenient.Unmodelled() == 1,
          "a track that the conductor has no track for counts");
    Check(lenient.Request(stray, 0x900) == uint16_t{0} && lenient.Unmodelled() == 2,
          "a request to a module before one has started counts");

    Conductor strict(TwoTracks(0), ConductorRules{.strict = true});
    strict.Request(stray, 0x300);
    Check(xsflib::testing::ErrorOf([&] { strict.Request(stray, 0x600); }) ==
              "a track that the conductor doesn't list calls it",
          "a strict conductor throws for a track that it has no track for");

    ConductorFile later = TwoTracks(0);
    later.tracks[0].follows = 1;
    Conductor follows(later, ConductorRules{.strict = true});
    Host lead(0);
    Check(xsflib::testing::ErrorOf([&] { follows.Request(lead, 0x600); }) ==
              "a track of the conductor follows a later track",
          "a strict conductor throws for a track that follows a later one");
}

} // namespace

int main()
{
    TestRead();
    TestStarts();
    TestRounds();
    TestRedraw();
    TestInOrder();
    TestFollows();
    TestFaults();

    return xsflib::testing::Summary("jaudio_conductor");
}
