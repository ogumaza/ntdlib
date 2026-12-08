// SPDX-License-Identifier: MIT

// Tests of the readers and writers of DSE's files (ntdlib/dse/formats.h). Each test builds a file by hand in the layout
// that formats.h describes. The reader has to find its parts, and the writer has to give the file back byte for byte.
// The bytes of the edited files were worked out by hand from the same layout. One builder makes each file in both byte
// orders. The big-endian file has to read as the little-endian one, and LittleEndian has to give the little-endian
// file.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/game_starts.h"
#include "ntdlib/dse/ticks.h"
#include "ntdlib/testing/dse_files.h"
#include "ntdlib/testing/dse_song_files.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace dse_files = ntdlib::testing::dse_files;
namespace dse_song_files = ntdlib::testing::dse_song_files;
namespace dse = ntdlib::dse;
using dse_files::AppendSequenceInfo;
using dse_files::BankChunk;
using dse_files::Builder;
using dse_files::Bytes;
using dse_files::HeaderStart;
using dse_files::Magic;
using dse_files::SequenceInfoBytes;
using dse_files::TrackChunk;
using ntdlib::dse::ByteOrder;

// A song with two tracks. Track 0 sets the tempo, plays a note with a length of one byte, pauses, ends, and holds two
// bytes after its end. Track 1 sets its volume, and its chunk's size leaves out its end. The end is in the padding.
Bytes SongFile(ByteOrder order = ByteOrder::kLittle)
{
    Builder b(order);
    HeaderStart(b, Magic("smdl", order).c_str(), 0x7901);
    b.U16(1).U16(0).Append({0x01, 0x00, 0x00, 0x00}).U32(0xFFFFFFFF).U32(0xFFFFFFFF);
    b.Text("song").U16(0).U16(0x0100).Append({0x10, 0xFF, 0x00, 0x00}).U32(0xFFFFFFB0);
    AppendSequenceInfo(b, 2, 2);

    TrackChunk(b, "trk ", 13).Append({0, 0, 0, 0, 0xA4, 0x78, 0x64, 0x60, 0x30, 0x80, 0x98, 0x8D, 0x92}).Fill(3, 0x98);
    TrackChunk(b, "trk ", 6).Append({1, 1, 0, 0, 0xE0, 0x7F}).Fill(2, 0x98);
    TrackChunk(b, "eoc ", 0);
    b.Put32(0x08, static_cast<uint32_t>(b.Size()));
    return b.Take();
}

void TestSong()
{
    const Bytes file = SongFile();
    const dse::Song song = dse::Song::Parse(file);
    XSFLIB_CHECK(song.info.TicksPerQuarter() == 48);
    XSFLIB_CHECK(song.info.TrackCount() == 2 && song.info.ChannelCount() == 2);
    XSFLIB_CHECK(song.tracks.size() == 2);
    if (song.tracks.size() != 2)
    {
        return;
    }

    const dse::Track& first = song.tracks[0];
    XSFLIB_CHECK(first.number == 0 && first.channel == 0);
    XSFLIB_CHECK(
        (first.events == std::vector<dse::Event>{{0xA4, {0x78}}, {0x64, {0x60, 0x30}}, {0x80, {}}, {0x98, {}}}));
    XSFLIB_CHECK((first.unread == Bytes{0x8D, 0x92}));
    XSFLIB_CHECK(!first.end_in_padding);

    const dse::Track& second = song.tracks[1];
    XSFLIB_CHECK(second.number == 1 && second.channel == 1);
    XSFLIB_CHECK((second.events == std::vector<dse::Event>{{0xE0, {0x7F}}, {0x98, {}}}));
    XSFLIB_CHECK(second.unread.empty() && second.end_in_padding);

    XSFLIB_CHECK(song.Write() == file);

    // Without its volume, track 1's end would fall on a multiple of 4. The size then counts the end: 5 bytes, padded
    // with 3.
    dse::Song edited = song;
    edited.tracks[1].events.erase(edited.tracks[1].events.begin());
    const Bytes written = edited.Write();
    XSFLIB_CHECK(xsflib::LoadLe32(written.data() + 0xA0 + 12) == 5);
    XSFLIB_CHECK((Bytes(written.begin() + 0xB0, written.begin() + 0xB8) == Bytes{1, 1, 0, 0, 0x98, 0x98, 0x98, 0x98}));
    XSFLIB_CHECK(xsflib::LoadLe32(written.data() + 0x08) == written.size());
    const dse::Song again = dse::Song::Parse(written);
    XSFLIB_CHECK(again.tracks.size() == 2 && !again.tracks[1].end_in_padding);
    XSFLIB_CHECK(again.tracks.size() == 2 && again.tracks[1].events == edited.tracks[1].events);
}

void TestEvents()
{
    // A note's length takes 0 to 3 bytes, by the top two bits of the byte after the code.
    XSFLIB_CHECK(dse::ArgumentBytes(0x7F, 0x00) == 1);
    XSFLIB_CHECK(dse::ArgumentBytes(0x01, 0xC0) == 4);
    XSFLIB_CHECK(dse::ArgumentBytes(0x8F, 0xFF) == 0);
    XSFLIB_CHECK(dse::ArgumentBytes(0x94, 0x00) == 3); // a wait of 24 bits
    XSFLIB_CHECK(dse::ArgumentBytes(0xAB, 0x00) == 1); // a byte that the driver skips
    XSFLIB_CHECK(dse::ArgumentBytes(0xC0, 0x00) == 0); // a flag without arguments
    XSFLIB_CHECK(dse::ArgumentBytes(0xCB, 0x00) == 2); // two bytes that the driver skips
    XSFLIB_CHECK(dse::ArgumentBytes(0xF0, 0x00) == 5); // an LFO's settings
    XSFLIB_CHECK(dse::ArgumentBytes(0xF8, 0x00) == 2);
    XSFLIB_CHECK(dse::ArgumentBytes(0x96, 0x00) == -1); // invalid
    XSFLIB_CHECK(dse::ArgumentBytes(0xFF, 0x00) == -1);

    // The bank selects: the whole id, its high byte and its low byte.
    XSFLIB_CHECK(dse::SelectsBank(0xA8) && dse::SelectsBank(0xA9) && dse::SelectsBank(0xAA));
    XSFLIB_CHECK(!dse::SelectsBank(0xA7) && !dse::SelectsBank(0xAB) && !dse::SelectsBank(0xAC));
    XSFLIB_CHECK(!dse::SelectsBank(0x1A8)); // a value past a byte
}

void TestSongRefusals()
{
    Bytes file = SongFile();
    file[0] = 'x';
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { dse::Song::Parse(file); }) == "not a DSE smdl file");

    // Track 1 sets its volume, then starts a wait of 16 bits in its last byte. Its 8 bytes are a multiple of 4. The
    // track therefore has no padding, and the wait's second byte is past the chunk.
    file = SongFile();
    Builder b;
    b.Append(Bytes(file.begin(), file.begin() + 0xA0));
    TrackChunk(b, "trk ", 8).Append({1, 1, 0, 0, 0xE0, 0x7F, 0x93, 0x10});
    TrackChunk(b, "eoc ", 0);
    const Bytes endless = b.Take();
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { dse::Song::Parse(endless); }) == "a track has no end");
}

// A track can fill its chunk without an end. Track 1 sets its volume twice in 8 bytes, a multiple of 4. The track
// therefore has no padding. The song reads, and comes back byte for byte.
void TestTrackFillsItsChunk()
{
    const Bytes file = SongFile();
    Builder b;
    b.Append(Bytes(file.begin(), file.begin() + 0xA0));
    TrackChunk(b, "trk ", 8).Append({1, 1, 0, 0, 0xE0, 0x7F, 0xE0, 0x7F});
    TrackChunk(b, "eoc ", 0);
    b.Put32(0x08, static_cast<uint32_t>(b.Size()));
    const Bytes filled = b.Take();
    const dse::Song song = dse::Song::Parse(filled);
    XSFLIB_CHECK(song.tracks.size() == 2);
    if (song.tracks.size() != 2)
    {
        return;
    }
    XSFLIB_CHECK((song.tracks[1].events == std::vector<dse::Event>{{0xE0, {0x7F}}, {0xE0, {0x7F}}}));
    XSFLIB_CHECK(song.tracks[1].unread.empty() && !song.tracks[1].end_in_padding);
    XSFLIB_CHECK(song.Write() == filled);
}

// A wave bank with three wave slots (wave 1 left out), two program slots (program 0 left out), one key group and 5
// bytes of samples. The kgrp and pcmd chunks are padded with other bytes than zeros. Split 0 plays wave 2 with a tuning
// of 0x0102, values whose two bytes differ. Split 1 contains 1 in each byte after its key range. Each wave is
// IMA-ADPCM at 22,050 Hz and loops.
Bytes WaveBankFile(ByteOrder order = ByteOrder::kLittle)
{
    Builder b(order);
    HeaderStart(b, Magic("swdl", order).c_str(), 0x7F00);
    b.Append({0x00, 0xAA, 0xAA, 0xAA}).Fill(8, 0).U32(0x10);
    b.U32(5).U16(0).U16(3).U16(2).Append({0x02, 0x02}).U32(16 + 0x80);

    BankChunk(b, "wavi", 16 + 0x80).U16(16).U16(0).U16(16 + 0x40).Fill(10, 0xAA);
    b.Append(dse_song_files::WaveEntry(0, 2, true, 22050, 0x00, 0xBE, 0x26B, 4, order));
    b.Append(dse_song_files::WaveEntry(2, 2, true, 22050, 0x20, 0xBE, 0x26B, 4, order));

    // Program 1: a header with the count of its splits in a byte, one LFO, the filler and two splits.
    BankChunk(b, "prgi", 16 + 0x20 + 0x10 + 0x60).U16(0).U16(16).Fill(12, 0);
    b.U16(1).Append({0x02, 0x00, 0x7F, 0x40, 0x00, 0x0F, 0x00, 0x02, 0x00, 0x01, 0xAA, 0x00, 0x00, 0x00});
    b.Append({0x01, 0x00, 0x01, 0x01}).U32(0x10).U16(0x20).U16(0).U16(0).Append({0x00, 0x00});
    b.Fill(16, 0xAA);
    for (uint8_t split = 0; split < 2; split++)
    {
        b.Append({0x00, split, 0x02, 0x00, static_cast<uint8_t>(split * 64), static_cast<uint8_t>(split * 64 + 63)});
        if (split == 0)
        {
            b.Fill(0x0C, 0).U16(2).U16(0x0102).Fill(0x1A, 0);
        }
        else
        {
            b.Fill(0x2A, split);
        }
    }

    BankChunk(b, "kgrp", 8).Append({0x00, 0x00, 0x08, 0x08, 0x00, 0x0F, 0x00, 0x00});
    b.Append({0x97, 0xCB, 0x40, 0x02, 0x00, 0x00, 0x00, 0x00});
    BankChunk(b, "pcmd", 5).Append({1, 2, 3, 4, 5}).Append({0x68, 0x00, 0x68, 0, 0, 0, 0, 0, 0, 0, 0});
    BankChunk(b, "eod ", 0);
    b.Put32(0x08, static_cast<uint32_t>(b.Size()));
    return b.Take();
}

void TestWaveBank()
{
    const Bytes file = WaveBankFile();
    const dse::WaveBank bank = dse::WaveBank::Parse(file);
    XSFLIB_CHECK(bank.waves.size() == 3);
    XSFLIB_CHECK(bank.waves.size() == 3 && bank.waves[0] && !bank.waves[1] && bank.waves[2]);
    if (bank.waves.size() == 3 && bank.waves[2])
    {
        const dse::WaveInfo& wave = *bank.waves[2];
        XSFLIB_CHECK(wave.Id() == 2 && wave.Format() == 0x200 && wave.Loops());
        XSFLIB_CHECK(wave.SampleRate() == 22050 && wave.SamplePosition() == 0x20);
        XSFLIB_CHECK(wave.LoopStart() == 0xBE && wave.LoopLength() == 0x26B);
    }

    XSFLIB_CHECK(bank.instruments.has_value());
    if (!bank.instruments || bank.instruments->programs.size() != 2 || !bank.instruments->programs[1])
    {
        XSFLIB_CHECK(false);
        return;
    }
    const dse::Instruments& instruments = *bank.instruments;
    XSFLIB_CHECK(!instruments.programs[0]);
    const dse::Program& program = *instruments.programs[1];
    XSFLIB_CHECK(program.Id() == 1 && program.lfos.size() == 1 && program.splits.size() == 2);
    XSFLIB_CHECK(program.splits.size() == 2 && program.splits[1][1] == 1 && program.splits[1][5] == 127);
    XSFLIB_CHECK(instruments.key_groups.size() == 1);
    XSFLIB_CHECK((instruments.after_key_groups == Bytes{0x97, 0xCB, 0x40, 0x02, 0x00, 0x00, 0x00, 0x00}));
    XSFLIB_CHECK((bank.samples == Bytes{1, 2, 3, 4, 5}));
    XSFLIB_CHECK(bank.after_samples.size() == 11 && bank.after_samples[0] == 0x68);

    XSFLIB_CHECK(bank.Write() == file);

    // A header that gives 0 for the size of the samples and kNoWaviSize for the wavi chunk's keeps both, as some games'
    // banks do.
    Bytes kept_sizes = file;
    xsflib::StoreLe32(kept_sizes.data() + 0x40, 0);
    xsflib::StoreLe32(kept_sizes.data() + 0x4C, dse::WaveBank::kNoWaviSize);
    XSFLIB_CHECK(dse::WaveBank::Parse(kept_sizes).Write() == kept_sizes);

    // A third split: the program's header counts it, and the prgi chunk grows by 0x30. The kgrp chunk then starts 0x30
    // bytes later.
    dse::WaveBank edited = bank;
    edited.instruments->programs[1]->splits.push_back(edited.instruments->programs[1]->splits[0]);
    const Bytes written = edited.Write();
    XSFLIB_CHECK(written.size() == file.size() + 0x30);
    XSFLIB_CHECK(xsflib::LoadLe32(written.data() + 0xF0 + 12) == 0xA0 + 0x30);
    XSFLIB_CHECK(xsflib::LoadLe16(written.data() + 0x100 + 0x10 + 2) == 3);
    XSFLIB_CHECK(xsflib::LoadLe32(written.data() + 0x40) == 5);
    XSFLIB_CHECK(xsflib::LoadLe32(written.data() + 0x08) == written.size());

    // The headers then hold the new counts and sizes. The other parts read back as they were edited.
    const dse::WaveBank reread = dse::WaveBank::Parse(written);
    XSFLIB_CHECK(reread.Write() == written);
    XSFLIB_CHECK(reread.waves == edited.waves && reread.samples == edited.samples);
    XSFLIB_CHECK(reread.instruments && reread.instruments->programs.size() == 2 && reread.instruments->programs[1] &&
                 reread.instruments->programs[1]->splits == edited.instruments->programs[1]->splits);
}

void TestWaveBankRefusals()
{
    // Wave 2's entry gives the number 1.
    Bytes file = WaveBankFile();
    file[0x60 + 0x50 + 2] = 1;
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { dse::WaveBank::Parse(file); }) == "a wave's slot isn't its number");

    file = WaveBankFile();
    file[0x60 + 2] = 0xFF;
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { dse::WaveBank::Parse(file); }) ==
                 "a table names an entry outside its chunk");
}

// A bank of sound effects with three slots: slot 0 left out, slot 1 with one track and slot 2 with none. Its mcrl
// table has four slots, the third left out. Its bnkl table has two, the first left out.
Bytes SoundEffectsFile(ByteOrder order = ByteOrder::kLittle)
{
    Builder b(order);
    HeaderStart(b, Magic("sedl", order).c_str(), 0x0024);
    b.U16(3).Append({0x01, 0x00, 0x00, 0x01, 0x00, 0x00}).Fill(8, 0xFF);

    const uint32_t second = 16 + 0x30 + 16 + 8 + 16;
    BankChunk(b, "seq ", second + 0x30 + 16).U16(0).U16(16).U16(static_cast<uint16_t>(second)).Fill(10, 0);
    AppendSequenceInfo(b, 1, 1);
    TrackChunk(b, "trk ", 5).Append({0, 0, 0, 0, 0x98}).Fill(3, 0x98);
    TrackChunk(b, "eoc ", 0);
    AppendSequenceInfo(b, 0, 0);
    TrackChunk(b, "eoc ", 0).Fill(8, 0);

    // The mcrl chunk's records keep their bytes in both byte orders. A bnkl chunk's record keeps the count of its ids.
    BankChunk(b, "mcrl", 16).U16(8).U16(10).U16(0).U16(12).Append({0, 0, 0, 0, 1, 0, 0x45, 0x64});
    BankChunk(b, "bnkl", 10).U16(0).U16(4).Le16(1).U16(0).U16(0x6445).Fill(6, 0);
    BankChunk(b, "eod ", 0);
    b.Put32(0x08, static_cast<uint32_t>(b.Size()));
    return b.Take();
}

void TestSoundEffects()
{
    const Bytes file = SoundEffectsFile();
    const dse::SoundEffects effects = dse::SoundEffects::Parse(file);
    XSFLIB_CHECK(effects.sequences.size() == 3);
    if (effects.sequences.size() != 3 || !effects.sequences[1] || !effects.sequences[2])
    {
        XSFLIB_CHECK(false);
        return;
    }
    XSFLIB_CHECK(!effects.sequences[0]);
    XSFLIB_CHECK(effects.sequences[1]->tracks.size() == 1 && effects.sequences[2]->tracks.empty());
    XSFLIB_CHECK(effects.sequences[1]->info.TrackCount() == 1);

    XSFLIB_CHECK((effects.macros.slots.size() == 4 && effects.macros.slots[0] == Bytes{0, 0} &&
                  effects.macros.slots[1] == Bytes{0, 0} && !effects.macros.slots[2] &&
                  effects.macros.slots[3] == Bytes{1, 0, 0x45, 0x64}));
    XSFLIB_CHECK((effects.bank_lists.slots.size() == 2 && !effects.bank_lists.slots[0] &&
                  effects.bank_lists.slots[1] == Bytes{1, 0, 0, 0, 0x45, 0x64}));

    XSFLIB_CHECK(effects.Write() == file);

    // A fourth slot with a copy of the first sound effect: the table then holds 8 bytes, padded to 16 as before.
    dse::SoundEffects edited = effects;
    edited.sequences.push_back(edited.sequences[1]);
    const Bytes written = edited.Write();
    XSFLIB_CHECK(xsflib::LoadLe16(written.data() + 0x30) == 4);
    XSFLIB_CHECK(xsflib::LoadLe16(written.data() + 0x50 + 6) == 16 + 0x30 + 16 + 8 + 16 + 0x30 + 16);

    // The header then holds the new count and size. The other parts read back as they were edited.
    const dse::SoundEffects reread = dse::SoundEffects::Parse(written);
    XSFLIB_CHECK(reread.Write() == written);
    XSFLIB_CHECK(reread.sequences == edited.sequences && reread.macros == edited.macros &&
                 reread.bank_lists == edited.bank_lists);
}

// A bank of sound effects of the second layout: the header, the table of offsets from the file's start at 0x40, then
// each sequence's settings, its tracks and an eoc chunk, with no chunk around them and no mcrl, bnkl or eod.
Bytes SecondLayoutEffectsFile(ByteOrder order = ByteOrder::kLittle)
{
    Builder b(order);
    HeaderStart(b, Magic("sedl", order).c_str(), 0x0024);
    b.U16(2).Append({0x01, 0x00, 0x00, 0x00, 0x00, 0x00}).Fill(8, 0xFF);
    b.U16(0).U16(0x50).Fill(12, 0);
    AppendSequenceInfo(b, 1, 1);
    TrackChunk(b, "trk ", 5).Append({0, 0, 0, 0, 0x98}).Fill(3, 0x98);
    TrackChunk(b, "eoc ", 0);
    b.Put32(0x08, static_cast<uint32_t>(b.Size()));
    return b.Take();
}

// The reader recognises the second layout and says that it doesn't read it, with sound effects or with only empty
// slots. A bank of the first layout without its seq chunk is an error of another kind.
void TestSoundEffectsSecondLayout()
{
    const Bytes file = SecondLayoutEffectsFile();
    XSFLIB_CHECK(ErrorOf<dse::UnsupportedLayout>([&] { dse::SoundEffects::Parse(file); }) ==
                 "the layout without a seq chunk isn't supported");
    Bytes empty(file.begin(), file.begin() + 0x50);
    xsflib::StoreLe16(empty.data() + 0x30, 1);
    xsflib::StoreLe16(empty.data() + 0x40, 0);
    xsflib::StoreLe32(empty.data() + 0x08, 0x50);
    XSFLIB_CHECK(!ErrorOf<dse::UnsupportedLayout>([&] { dse::SoundEffects::Parse(empty); }).empty());

    Bytes broken = SoundEffectsFile();
    std::ranges::copy(std::string_view("xxxx"), broken.begin() + 0x40);
    bool unsupported = false;
    std::string message;
    try
    {
        dse::SoundEffects::Parse(broken);
    }
    catch (const dse::UnsupportedLayout&)
    {
        unsupported = true;
    }
    catch (const xsflib::FormatError& e)
    {
        message = e.what();
    }
    XSFLIB_CHECK(!unsupported && message == "the file has no seq  chunk where one belongs");
}

// Each file in big-endian form: LittleEndian gives the little-endian file, and the reader reads it as that file with
// the big-endian byte order. Only the song is a big-endian song (IsBigEndianSong). The writer writes the little-endian
// file. A wave bank's waves are then DSP ADPCM.
void TestBigEndianFiles()
{
    const Bytes song_little = SongFile();
    const Bytes song_big = SongFile(ByteOrder::kBig);
    XSFLIB_CHECK(dse::IsBigEndian(song_big) && !dse::IsBigEndian(song_little));
    XSFLIB_CHECK(dse::LittleEndian(song_big) == song_little);
    const dse::Song song = dse::Song::Parse(song_big);
    XSFLIB_CHECK(song.byte_order == ByteOrder::kBig && dse::Song::Parse(song_little).byte_order == ByteOrder::kLittle);
    dse::Song song_as_little = song;
    song_as_little.byte_order = ByteOrder::kLittle;
    XSFLIB_CHECK(song_as_little == dse::Song::Parse(song_little));
    XSFLIB_CHECK(song.Write() == song_little);

    const Bytes bank_little = WaveBankFile();
    const Bytes bank_big = WaveBankFile(ByteOrder::kBig);
    XSFLIB_CHECK(dse::IsBigEndianSong(song_big) && !dse::IsBigEndianSong(song_little) &&
                 !dse::IsBigEndianSong(bank_big));
    XSFLIB_CHECK(dse::LittleEndian(bank_big) == bank_little);
    const dse::WaveBank bank = dse::WaveBank::Parse(bank_big);
    XSFLIB_CHECK(bank.byte_order == ByteOrder::kBig && bank.wave_coding == dse::WaveCoding::kDspAdpcm);
    const dse::WaveBank little_bank = dse::WaveBank::Parse(bank_little);
    XSFLIB_CHECK(little_bank.byte_order == ByteOrder::kLittle && little_bank.wave_coding == dse::WaveCoding::kNitro);
    dse::WaveBank bank_as_little = bank;
    bank_as_little.byte_order = ByteOrder::kLittle;
    bank_as_little.wave_coding = dse::WaveCoding::kNitro;
    XSFLIB_CHECK(bank_as_little == little_bank);
    XSFLIB_CHECK(bank.Write() == bank_little);

    const Bytes effects_little = SoundEffectsFile();
    const Bytes effects_big = SoundEffectsFile(ByteOrder::kBig);
    XSFLIB_CHECK(dse::LittleEndian(effects_big) == effects_little);
    const dse::SoundEffects effects = dse::SoundEffects::Parse(effects_big);
    XSFLIB_CHECK(effects.byte_order == ByteOrder::kBig && effects.BankIds(1) == std::vector<uint16_t>{0x6445});
    dse::SoundEffects effects_as_little = effects;
    effects_as_little.byte_order = ByteOrder::kLittle;
    XSFLIB_CHECK(effects_as_little == dse::SoundEffects::Parse(effects_little));
    XSFLIB_CHECK(effects.Write() == effects_little);

    // A bank of the second layout is laid out too, and the reader refuses it as it refuses the little-endian one.
    const Bytes second_big = SecondLayoutEffectsFile(ByteOrder::kBig);
    XSFLIB_CHECK(dse::LittleEndian(second_big) == SecondLayoutEffectsFile());
    XSFLIB_CHECK(ErrorOf<dse::UnsupportedLayout>([&] { dse::SoundEffects::Parse(second_big); }) ==
                 "the layout without a seq chunk isn't supported");
}

// LittleEndian refuses a little-endian file, a big-endian file whose chunks run past its end, and one whose fields
// overlap: the second layout's slot 0 points 1 byte into slot 1's settings.
void TestLittleEndianRefusals()
{
    const Bytes little = SongFile();
    Bytes cut = WaveBankFile(ByteOrder::kBig);
    cut.resize(0x100);
    Bytes overlapping = SecondLayoutEffectsFile(ByteOrder::kBig);
    xsflib::StoreBe16(&overlapping[0x40], 0x51);

    const std::string not_big = ErrorOf<xsflib::FormatError>([&] { dse::LittleEndian(little); });
    const std::string cut_layout = ErrorOf<xsflib::FormatError>([&] { dse::LittleEndian(cut); });
    const std::string cut_parse = ErrorOf<xsflib::FormatError>([&] { dse::WaveBank::Parse(cut); });
    const std::string overlap = ErrorOf<xsflib::FormatError>([&] { dse::LittleEndian(overlapping); });

    XSFLIB_CHECK(not_big == "not a big-endian DSE file");
    XSFLIB_CHECK(cut_layout.starts_with("read out of bounds at offset ") && cut_parse == cut_layout);
    XSFLIB_CHECK(overlap == "structures that overlap");
}

// A field that two structures share is laid out once: both slots of the second layout point to the same settings.
void TestLittleEndianSharedField()
{
    Bytes big = SecondLayoutEffectsFile(ByteOrder::kBig);
    xsflib::StoreBe16(&big[0x40], 0x50);
    Bytes little = SecondLayoutEffectsFile();
    xsflib::StoreLe16(&little[0x40], 0x50);

    const Bytes laid_out = dse::LittleEndian(big);

    XSFLIB_CHECK(laid_out == little);
}

// The ticks of the profiled games: Professor Layton and the Last Specter's main game runs the tick of 16.715 ms, its
// London Life 10 ms. Another path of a listed game has no tick, and an unlisted game has none either. The Wii's titles
// on the revolution build run a tick of 3,003 us.
void TestTicks()
{
    const dse::GameTick main = dse::TickOf("BLFE", "lt4_main_en.fa/snd/BG_004.cse/");
    const dse::GameTick london = dse::TickOf("BLFE", "ll/common/ll_common.darc/");
    const dse::GameTick other = dse::TickOf("BLFE", "lt4/wav/");
    const dse::GameTick sky = dse::TickOf("C2SP", "SOUND/BGM/");
    const dse::GameTick unknown = dse::TickOf("AMHE", "BGM/");
    XSFLIB_CHECK(main.listed && main.tick_microseconds == dse::Driver::kSlowTickMicroseconds);
    XSFLIB_CHECK(london.listed && london.tick_microseconds == dse::Driver::kTickMicroseconds);
    XSFLIB_CHECK(other.listed && !other.tick_microseconds);
    XSFLIB_CHECK(sky.listed && sky.tick_microseconds == dse::Driver::kTickMicroseconds);
    XSFLIB_CHECK(!unknown.listed && !unknown.tick_microseconds);
    for (const char* code : {"WC8J", "WPAJ", "WPHJ", "WPFJ"})
    {
        const dse::GameTick wii = dse::TickOf(code, "sound/bgm/");
        XSFLIB_CHECK(wii.listed && wii.tick_microseconds == dse::Driver::kRevolutionTickMicroseconds);
    }
}

// Ni no Kuni's stream player holds voices 10 to 15 in every region. Explorers of Sky holds none.
void TestHeldVoicesOf()
{
    XSFLIB_CHECK(dse::HeldVoicesOf("B2KJ") == 0xFC00);
    XSFLIB_CHECK(dse::HeldVoicesOf("B2KE") == 0xFC00);
    XSFLIB_CHECK(dse::HeldVoicesOf("C2SE") == 0);
}

// Nine Hours, Nine Persons, Nine Doors gives its driver voices 0 to 13. Other games give it all 16.
void TestVoiceCountOf()
{
    XSFLIB_CHECK(dse::VoiceCountOf("BSKE") == 14);
    XSFLIB_CHECK(dse::VoiceCountOf("C2SE") == dse::Driver::kVoices);
    XSFLIB_CHECK(dse::VoiceCountOf("B2KJ") == dse::Driver::kVoices);
}

// The levels at which the games start their songs. In Explorers of Sky (North America), bgm0086 starts at 180 first,
// with a state at full level, bgm0089 starts at 200 alone, and bgm0084 has no row: its levels below full are of one
// scene each. A song without a row, another region and a sound effect's bank start at full level. Explorers of Time and
// of Darkness share their rows, without Sky's second state of bgm0086. Fuurai no Shiren DS 2 starts LOW_TONE at 220
// first and BOOM2 at full level first. Professor Layton and the Diabolical Box starts every song at full level. DSE's
// start takes the volume level × 127 >> 8: 200 gives 99, 180 gives 89, 240 gives 119, 235 gives 116, 220 gives 109 and
// 256 gives the default 127. Nine Hours, Nine Persons, Nine Doors starts M04_BGM_D_04 at 134 first (the script's 80 ×
// the BGM level 107 / 128 gives 66), with states at 144 and 152, M24_BGM_D_09 at 109 (54) alone, and the sequence of
// M17_BGM_E_11, which no script starts, at full level.
void TestSongStates()
{
    const std::vector<dse::SongState> one = {dse::SongState{}};
    const dse::StartParameters defaults;

    const std::vector<dse::SongState> peace = dse::SongStatesOf("C2SE", "SOUND/BGM/bgm0086.smd");
    const std::vector<dse::SongState> intro = dse::SongStatesOf("C2SE", "SOUND/BGM/bgm0089.smd");
    const std::vector<dse::SongState> waterfall = dse::SongStatesOf("C2SE", "SOUND/BGM/bgm0125.smd");
    const std::vector<dse::SongState> restored = dse::SongStatesOf("C2SE", "SOUND/BGM/bgm0084.smd");
    const std::vector<dse::SongState> plain = dse::SongStatesOf("C2SE", "SOUND/BGM/bgm0001.smd");
    const std::vector<dse::SongState> europe = dse::SongStatesOf("C2SP", "SOUND/BGM/bgm0086.smd");
    const std::vector<dse::SongState> effects = dse::SongStatesOf("C2SE", "SOUND/SYSTEM/se_sys.sed");
    const std::vector<dse::SongState> time = dse::SongStatesOf("YFTE", "SOUND/BGM/bgm0086.smd");
    const std::vector<dse::SongState> darkness = dse::SongStatesOf("YFYE", "SOUND/BGM/bgm0086.smd");
    const std::vector<dse::SongState> time_waves = dse::SongStatesOf("YFTE", "SOUND/BGM/bgm0181.smd");
    const std::vector<dse::SongState> half_code = dse::SongStatesOf("YFT", "SOUND/BGM/bgm0086.smd");
    const std::vector<dse::SongState> two_codes = dse::SongStatesOf("YFTE YFYE", "SOUND/BGM/bgm0086.smd");
    const std::vector<dse::SongState> low_tone = dse::SongStatesOf("YWFJ", "mid/SND_BGM_M_LOW_TONE.SMD");
    const std::vector<dse::SongState> boom = dse::SongStatesOf("YWFJ", "mid/SND_BGM_M_BOOM2.SMD");
    const std::vector<dse::SongState> castle = dse::SongStatesOf("YWFJ", "mid/SND_BGM_M_CASTLE.SMD");
    const std::vector<dse::SongState> long_ateka = dse::SongStatesOf("YWFJ", "mid/SND_BGM_M_ATEKA2_L.SMD");
    const std::vector<dse::SongState> ougon = dse::SongStatesOf("YWFJ", "mid/SND_BGM_M_OUGON.SMD");
    const std::vector<dse::SongState> layton = dse::SongStatesOf("YLTE", "data_lt2/sound/BG_012.SMD");
    const std::vector<dse::SongState> arc = dse::SongStatesOf("ANIE", "data/Snd.iear/04TITLE.SMD");
    const std::vector<dse::SongState> arc_other_game = dse::SongStatesOf("YL2E", "data/Snd.iear/04TITLE.SMD");
    const std::vector<dse::SongState> arc_below = dse::SongStatesOf("ANIE", "data/Snd.iear/sub/04TITLE.SMD");
    const std::vector<dse::SongState> arc_beside = dse::SongStatesOf("ANIE", "data/Snd.iear2/04TITLE.SMD");
    const std::vector<dse::SongState> doors = dse::SongStatesOf("BSKE", "sound/m04_bgm_d_04.bgm/M04_BGM_D_04.smd");
    const std::vector<dse::SongState> ship = dse::SongStatesOf("BSKE", "sound/m24_bgm_d_09.bgm/M24_BGM_D_09.smd");
    const std::vector<dse::SongState> unused = dse::SongStatesOf("BSKE", "sound/m17_bgm_e_11.bgm/M17_BGM_E_11.smd");

    const dse::StartParameters full = dse::StartOf(dse::SongState{});
    const dse::StartParameters lower = dse::StartOf(intro.front());
    const dse::StartParameters peace_start = dse::StartOf(peace.front());
    const dse::StartParameters castle_start = dse::StartOf(castle.front());
    const dse::StartParameters ateka_start = dse::StartOf(long_ateka.front());
    const dse::StartParameters boom_start = dse::StartOf(boom.back());
    const dse::StartParameters arc_start = dse::StartOf(arc.front());

    XSFLIB_CHECK((peace == std::vector<dse::SongState>{{"", 180}, {"_LEVEL256", dse::kFullLevel}}));
    XSFLIB_CHECK((intro == std::vector<dse::SongState>{{"", 200}}));
    XSFLIB_CHECK((waterfall == std::vector<dse::SongState>{{"", dse::kFullLevel}, {"_LEVEL190", 190}}));
    XSFLIB_CHECK(restored == one && plain == one && europe == one && effects == one);
    XSFLIB_CHECK((time == std::vector<dse::SongState>{{"", 180}}) && darkness == time);
    XSFLIB_CHECK(time_waves == one && half_code == one && two_codes == one);
    XSFLIB_CHECK((low_tone == std::vector<dse::SongState>{{"", 220}, {"_LEVEL256", dse::kFullLevel}}));
    XSFLIB_CHECK((boom == std::vector<dse::SongState>{{"", dse::kFullLevel}, {"_LEVEL220", 220}}));
    XSFLIB_CHECK((castle == std::vector<dse::SongState>{{"", 240}}) && ougon == one && layton == one);
    XSFLIB_CHECK(full.flags == defaults.flags && full.volume == 127 && full.volume_ms == 0 &&
                 full.tempo == defaults.tempo && full.pan == defaults.pan);
    XSFLIB_CHECK(lower.flags == defaults.flags && lower.volume == 99 && lower.volume_ms == 0);
    XSFLIB_CHECK(peace_start.volume == 89 && castle_start.volume == 119 && ateka_start.volume == 116 &&
                 boom_start.volume == 109);
    // A folder's row: every song directly in data/Snd.iear, in Luminous Arc alone, at the game's volume of 100.
    XSFLIB_CHECK((arc == std::vector<dse::SongState>{{"", 202}}) && arc_start.volume == 100);
    XSFLIB_CHECK(arc_other_game == one && arc_below == one && arc_beside == one);
    XSFLIB_CHECK((doors == std::vector<dse::SongState>{{"", 134}, {"_LEVEL144", 144}, {"_LEVEL152", 152}}));
    XSFLIB_CHECK(dse::StartOf(doors.front()).volume == 66 && dse::StartOf(doors.back()).volume == 75);
    XSFLIB_CHECK((ship == std::vector<dse::SongState>{{"", 109}}) && dse::StartOf(ship.front()).volume == 54);
    XSFLIB_CHECK(unused == one);
}

// Every song that the games start below full level or in several states, with its states. The levels are the starts in
// the games' scripts, counted once for each scene. Explorers of Darkness gives each of Time's rows. Songs that the rule
// leaves out have one state at full level: Explorers of Sky's bgm0100 (128 in 10 of 57 scenes) and bgm0114 (one scene
// at each level below full), Time's bgm0084 (one scene at each level), and Darkness's bgm0182 and bgm0189. Only Sky's
// scripts start those two below full level. Luminous Arc's row covers every song of its folder, with the level that
// gives the game's volume of 100.
void TestEveryRow()
{
    struct Expected
    {
        std::string_view game_code;
        std::string_view path;
        std::vector<dse::SongState> states;
    };
    const std::vector<dse::SongState> one = {dse::SongState{}};
    const std::vector<Expected> rows = {
        {"C2SE", "SOUND/BGM/bgm0086.smd", {{"", 180}, {"_LEVEL256", 256}}},
        {"C2SE", "SOUND/BGM/bgm0087.smd", {{"", 200}}},
        {"C2SE", "SOUND/BGM/bgm0089.smd", {{"", 200}}},
        {"C2SE", "SOUND/BGM/bgm0102.smd", {{"", 180}}},
        {"C2SE", "SOUND/BGM/bgm0121.smd", {{"", 192}}},
        {"C2SE", "SOUND/BGM/bgm0125.smd", {{"", 256}, {"_LEVEL190", 190}}},
        {"C2SE", "SOUND/BGM/bgm0127.smd", {{"", 128}}},
        {"C2SE", "SOUND/BGM/bgm0181.smd", {{"", 256}, {"_LEVEL190", 190}}},
        {"C2SE", "SOUND/BGM/bgm0182.smd", {{"", 190}}},
        {"C2SE", "SOUND/BGM/bgm0189.smd", {{"", 190}}},
        {"YFTE", "SOUND/BGM/bgm0086.smd", {{"", 180}}},
        {"YFTE", "SOUND/BGM/bgm0087.smd", {{"", 200}}},
        {"YFTE", "SOUND/BGM/bgm0089.smd", {{"", 200}}},
        {"YFTE", "SOUND/BGM/bgm0102.smd", {{"", 180}}},
        {"YFTE", "SOUND/BGM/bgm0121.smd", {{"", 192}}},
        {"YFTE", "SOUND/BGM/bgm0125.smd", {{"", 256}, {"_LEVEL190", 190}}},
        {"YFTE", "SOUND/BGM/bgm0127.smd", {{"", 128}}},
        {"YWFJ", "mid/SND_BGM_M_ATEKA2.SMD", {{"", 240}}},
        {"YWFJ", "mid/SND_BGM_M_ATEKA2_L.SMD", {{"", 235}}},
        {"YWFJ", "mid/SND_BGM_M_ATEKA2_S.SMD", {{"", 240}}},
        {"YWFJ", "mid/SND_BGM_M_BOOM2.SMD", {{"", 256}, {"_LEVEL220", 220}}},
        {"YWFJ", "mid/SND_BGM_M_CASTLE.SMD", {{"", 240}}},
        {"YWFJ", "mid/SND_BGM_M_CASTLE_S.SMD", {{"", 240}}},
        {"YWFJ", "mid/SND_BGM_M_G_BOSS.SMD", {{"", 256}, {"_LEVEL240", 240}}},
        {"YWFJ", "mid/SND_BGM_M_LOW_TONE.SMD", {{"", 220}, {"_LEVEL256", 256}}},
        {"YWFJ", "mid/SND_BGM_M_OPENING_CASTLE.SMD", {{"", 240}}},
        {"ANIE", "data/Snd.iear/04TITLE.SMD", {{"", 202}}},
    };

    for (const Expected& row : rows)
    {
        XSFLIB_CHECK(dse::SongStatesOf(row.game_code, row.path) == row.states);
        if (row.game_code == "YFTE")
        {
            XSFLIB_CHECK(dse::SongStatesOf("YFYE", row.path) == row.states);
        }
    }

    XSFLIB_CHECK(dse::SongStatesOf("C2SE", "SOUND/BGM/bgm0100.smd") == one);
    XSFLIB_CHECK(dse::SongStatesOf("C2SE", "SOUND/BGM/bgm0114.smd") == one);
    XSFLIB_CHECK(dse::SongStatesOf("YFTE", "SOUND/BGM/bgm0084.smd") == one);
    XSFLIB_CHECK(dse::SongStatesOf("YFYE", "SOUND/BGM/bgm0182.smd") == one);
    XSFLIB_CHECK(dse::SongStatesOf("YFYE", "SOUND/BGM/bgm0189.smd") == one);
}

// Each setter of a sequence's settings writes its value where SequenceInfoBytes holds it, and leaves the other bytes.
void TestSequenceInfoSetters()
{
    const Bytes original = SequenceInfoBytes(2, 3);
    dse::SequenceInfo info;
    std::ranges::copy(original, info.bytes.begin());

    info.SetTicksPerQuarter(0x1E0);
    info.SetTrackCount(17);
    info.SetChannelCount(16);

    XSFLIB_CHECK(info.TicksPerQuarter() == 0x1E0 && info.TrackCount() == 17 && info.ChannelCount() == 16);
    Bytes expected = original;
    expected[2] = 0xE0;
    expected[3] = 0x01;
    expected[6] = 17;
    expected[7] = 16;
    XSFLIB_CHECK(Bytes(info.bytes.begin(), info.bytes.end()) == expected);
}

// Each setter of a wave's parameters writes its value where WaveEntry puts it, and leaves the other bytes.
void TestWaveInfoSetters()
{
    const Bytes entry = dse_song_files::WaveEntry(2, 2, true, 22050, 0x20, 0xBE, 0x26B, 4);
    dse::WaveInfo wave;
    std::ranges::copy(entry, wave.bytes.begin());

    wave.SetId(7);
    wave.SetFormat(0x100);
    wave.SetLoops(false);
    wave.SetSampleRate(32000);
    wave.SetSamplePosition(0x1234);
    wave.SetLoopStart(3);
    wave.SetLoopLength(0x40);

    XSFLIB_CHECK(wave.Id() == 7 && wave.Format() == 0x100 && !wave.Loops());
    XSFLIB_CHECK(wave.SampleRate() == 32000 && wave.SamplePosition() == 0x1234);
    XSFLIB_CHECK(wave.LoopStart() == 3 && wave.LoopLength() == 0x40);
    Bytes expected = entry;
    xsflib::StoreLe16(&expected[0x02], 7);
    xsflib::StoreLe16(&expected[0x12], 0x100);
    expected[0x15] = 0;
    xsflib::StoreLe32(&expected[0x20], 32000);
    xsflib::StoreLe32(&expected[0x24], 0x1234);
    xsflib::StoreLe32(&expected[0x28], 3);
    xsflib::StoreLe32(&expected[0x2C], 0x40);
    XSFLIB_CHECK(Bytes(wave.bytes.begin(), wave.bytes.end()) == expected);

    wave.SetLoops(true);
    XSFLIB_CHECK(wave.Loops() && wave.bytes[0x15] == 1);
}

// A split's view reads each value where the driver reads it: the index at 1, the bend range at 2, the key range at 4
// and 5, the velocity range at 8 and 9, the wave at 0x12, the tuning at 0x14, the coarse tuning at 0x17, the volume,
// the pan and the key group from 0x18, and the envelope's 16 bytes from 0x20. Split 1 of WaveBankFile's program 1
// holds 1 in each byte after the key range.
void TestSplitView()
{
    const dse::WaveBank bank = dse::WaveBank::Parse(WaveBankFile());
    if (!bank.instruments || bank.instruments->programs.size() != 2 || !bank.instruments->programs[1] ||
        bank.instruments->programs[1]->splits.size() != 2)
    {
        XSFLIB_CHECK(false);
        return;
    }
    const std::array<uint8_t, 0x30>& held = bank.instruments->programs[1]->splits[1];

    const dse::SplitView split(held);

    XSFLIB_CHECK(split.Index() == 1 && split.BendRange() == 2);
    XSFLIB_CHECK(split.LowKey() == 64 && split.HighKey() == 127);
    XSFLIB_CHECK(split.LowVelocity() == 1 && split.HighVelocity() == 1);
    XSFLIB_CHECK(split.Wave() == 0x0101 && split.Tuning() == 0x0101 && split.RootKey() == 1);
    XSFLIB_CHECK(split.CoarseTuning() == 1 && split.Volume() == 1 && split.Pan() == 1 && split.KeyGroup() == 1);
    XSFLIB_CHECK(split.Envelope().data() == held.data() + 0x20);
    XSFLIB_CHECK(split.EnvelopeMultiplier() == 1 && split.AttackBegin() == 1 && split.AttackTime() == 1);
    XSFLIB_CHECK(split.DecayTime() == 1 && split.SustainLevel() == 1 && split.HoldTime() == 1);
    XSFLIB_CHECK(split.SustainTime() == 1 && split.ReleaseTime() == 1);
}

// The setters of a split's view write the ranges and their copies 2 bytes on, and the values of more than one byte
// little-endian. The other bytes stay.
void TestSplitViewSetters()
{
    std::array<uint8_t, 0x30> bytes = {};
    bytes.fill(0xAA);
    const dse::MutableSplitView split(bytes);

    split.SetKeys(10, 20);
    split.SetVelocities(30, 40);
    split.SetWave(0x0203);
    split.SetTuning(-2);
    split.SetCoarseTuning(-5);

    XSFLIB_CHECK(split.LowKey() == 10 && split.HighKey() == 20);
    XSFLIB_CHECK(split.LowVelocity() == 30 && split.HighVelocity() == 40);
    XSFLIB_CHECK(split.Wave() == 0x0203 && split.Tuning() == -2 && split.CoarseTuning() == -5);
    std::array<uint8_t, 0x30> expected = {};
    expected.fill(0xAA);
    expected[0x04] = 10;
    expected[0x05] = 20;
    expected[0x06] = 10;
    expected[0x07] = 20;
    expected[0x08] = 30;
    expected[0x09] = 40;
    expected[0x0A] = 30;
    expected[0x0B] = 40;
    expected[0x12] = 0x03;
    expected[0x13] = 0x02;
    expected[0x14] = 0xFE;
    expected[0x15] = 0xFF;
    expected[0x17] = 0xFB;
    XSFLIB_CHECK(bytes == expected);
}

} // namespace

int main()
{
    TestSong();
    TestEvents();
    TestSongRefusals();
    TestTrackFillsItsChunk();
    TestWaveBank();
    TestWaveBankRefusals();
    TestSoundEffects();
    TestSoundEffectsSecondLayout();
    TestBigEndianFiles();
    TestLittleEndianRefusals();
    TestLittleEndianSharedField();
    TestTicks();
    TestHeldVoicesOf();
    TestVoiceCountOf();
    TestSongStates();
    TestEveryRow();
    TestSequenceInfoSetters();
    TestWaveInfoSetters();
    TestSplitView();
    TestSplitViewSetters();

    return xsflib::testing::Summary("DSE files");
}
