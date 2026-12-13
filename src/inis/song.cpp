// SPDX-License-Identifier: MIT

#include "ntdlib/inis/song.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/files.h"

#include "ntdlib/disc/cx.h"
#include "ntdlib/disc/error.h"
#include "ntdlib/inis/game.h"
#include "ntdlib/lzo1x.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sdat/decode.h"
#include "ntdlib/sdat/formats.h"

namespace ntdlib::inis
{

namespace
{

constexpr std::string_view kChartFolder = "data/seq/";
constexpr std::string_view kListFolder = "data/bgm/";
constexpr std::string_view kChartExtension = ".seq";
constexpr std::string_view kDemoStage = "demo";
constexpr std::string_view kTitleList = "title";
constexpr std::string_view kMenuLists = "menu_";

// A list that the game asks for after a stage, by the stage's name. The code of Osu! Tatakae! Ouendan 2's overlay 0
// contains the path "data/bgm/outro_%s".
constexpr std::string_view kOutroLists = "outro_";

// The charts decompress to less than 64 KiB.
constexpr std::size_t kMostChartBytes = std::size_t{1} << 20;

// The magic word of iNiS's container of a chart in LZO1X (kOzlHeaderBytes).
constexpr std::string_view kOzlMagic = "1OZL";

// After the byte that counts the sections: the section's word and byte, then the count of its records.
constexpr std::size_t kRecordCountAfterSections = 6;
constexpr std::size_t kRecordBytes = 8;
constexpr std::size_t kListHeaderBytes = 12;
constexpr int32_t kNoStream = -1;

// What a song requires of a stream, read once.
struct StreamFacts
{
    uint32_t samples = 0;
    uint16_t sample_rate = 0;
    uint8_t volume = 0; // the stream record's volume
    bool silent = false;
};

class StreamTable
{
public:
    explicit StreamTable(const sdat::Archive& archive) : archive_(archive)
    {
    }

    const StreamFacts& Of(uint32_t stream)
    {
        const auto known = facts_.find(stream);
        if (known != facts_.end())
        {
            return known->second;
        }

        const sdat::Stream strm = sdat::StreamOf(archive_, stream);
        StreamFacts facts{.samples = StreamSamples(archive_, stream),
                          .sample_rate = strm.sample_rate,
                          .volume = archive_.streams[stream]->volume,
                          .silent = !sdat::StreamAudible(archive_, stream)};

        return facts_.emplace(stream, facts).first->second;
    }

private:
    const sdat::Archive& archive_;
    std::map<uint32_t, StreamFacts> facts_;
};

// A chart's name: the stage, '_', the difficulty's letter and more letters for a few charts, such as "SS15A_ecoop".
// The demos' charts are "demo00" and so on.
struct ChartName
{
    std::string path;
    std::string name; // without ".seq_"
    std::string stage;
    std::string series;
    std::string number; // the stage after its series, such as "15A"
    char difficulty = 0;
    std::string extra; // the letters after the difficulty's
};

// The series of a stage: its name without the number and a letter after the number, such as "SS" of "SS15A".
std::string SeriesOf(const std::string& stage)
{
    const auto letter = [](char c)
    {
        return std::isalpha(static_cast<unsigned char>(c)) != 0;
    };
    const auto digit = [](char c)
    {
        return std::isdigit(static_cast<unsigned char>(c)) != 0;
    };

    std::size_t end = stage.size();
    while (end > 0 && letter(stage[end - 1]))
    {
        end--;
    }
    if (end == 0 || !digit(stage[end - 1]))
    {
        end = stage.size();
    }
    while (end > 0 && digit(stage[end - 1]))
    {
        end--;
    }

    return stage.substr(0, end);
}

ChartName NameOf(const std::string& path)
{
    ChartName chart{.path = path};
    const std::string file = xsflib::FileNameOf(path);
    chart.name = file.substr(0, file.find(kChartExtension));
    const std::size_t split = chart.name.rfind('_');
    if (chart.name.starts_with(kDemoStage) || split == std::string::npos)
    {
        chart.stage = chart.name;
        chart.series = chart.name.starts_with(kDemoStage) ? std::string(kDemoStage) : chart.name;
        return chart;
    }

    chart.stage = chart.name.substr(0, split);
    chart.series = SeriesOf(chart.stage);
    chart.number = chart.stage.substr(chart.series.size());
    const std::string suffix = chart.name.substr(split + 1);
    if (!suffix.empty())
    {
        chart.difficulty = suffix.front();
        chart.extra = suffix.substr(1);
    }

    return chart;
}

// The files of a folder of the image's file system whose names contain `part`, in the order of their paths.
std::vector<std::string> FilesIn(const ntr::Rom& rom, std::string_view folder, std::string_view part)
{
    std::vector<std::string> paths;
    for (const ntr::RomFile& file : rom.Files())
    {
        if (file.path.starts_with(folder) && file.path.find('/', folder.size()) == std::string::npos &&
            file.path.find(part, folder.size()) != std::string::npos)
        {
            paths.push_back(file.path);
        }
    }
    std::ranges::sort(paths);

    return paths;
}

std::span<const uint8_t> FileOf(const ntr::Rom& rom, const std::string& path)
{
    const ntr::RomFile* file = rom.Find(path);

    return rom.FileData(file->id);
}

// Throws xsflib::FormatError for a chain of `streams` streams that leaves no room in the list of `game` for the -1 that
// ends it. The player reads the list up to its -1.
void CheckRoom(const Game& game, std::size_t streams)
{
    if (streams >= game.list_entries)
    {
        throw xsflib::FormatError("a chain of " + std::to_string(streams) +
                                  " streams leaves no room for the -1 that ends the game's list of " +
                                  std::to_string(game.list_entries) + " entries");
    }
}

// A song of `chain` with the facts of its streams. Throws xsflib::FormatError as CheckRoom does.
Song SongOf(const Game& game, StreamTable& streams, std::vector<uint32_t> chain)
{
    CheckRoom(game, chain.size());

    Song song;
    for (const uint32_t stream : chain)
    {
        const StreamFacts& facts = streams.Of(stream);
        song.silent.push_back(facts.silent);
        song.volumes.push_back(game.entry_volume ? facts.volume : streams.Of(chain.front()).volume);
        song.samples += facts.samples;
    }

    if (!chain.empty())
    {
        song.sample_rate = streams.Of(chain.front()).sample_rate;
    }
    song.chain = std::move(chain);

    return song;
}

// What two charts share when they play the same song: the entries from the first that sounds to the last that sounds,
// silent ones between them included, and the record volume of the chain's first entry. A silent entry inside the chain
// plays as a gap. The first entry's volume sets the level of the whole chain, even when the entry is silent, except in
// a game whose chain step sets each entry's volume (Game::entry_volume). There each entry's stream gives its level, and
// the key has volume 0. A chain with no sound gives the empty key.
struct SongKey
{
    friend bool operator==(const SongKey&, const SongKey&) = default;

    uint8_t volume = 0;
    std::vector<uint32_t> entries;
};

SongKey KeyOf(const Game& game, const Song& song, StreamTable& streams)
{
    const auto first = std::ranges::find(song.silent, false);
    if (first == song.silent.end())
    {
        return {};
    }

    const auto last = std::ranges::find(song.silent.rbegin(), song.silent.rend(), false).base();
    const auto begin = song.chain.begin() + (first - song.silent.begin());
    const auto end = song.chain.begin() + (last - song.silent.begin());

    const uint8_t volume = game.entry_volume ? 0 : streams.Of(song.chain.front()).volume;

    return {volume, std::vector<uint32_t>(begin, end)};
}

// A stage's song and the variants that follow it.
struct StageSongs
{
    Song song;
    std::vector<Song> variants;
    std::vector<Song> outros;
};

class SongSet
{
public:
    SongSet(const Game& game, StreamTable& streams) : game_(game), streams_(streams)
    {
    }

    // Adds the stage of `chart` with its song, or `chart` to the song that plays the same chain. The variants of a
    // stage that joins another song then follow that song's stage.
    void AddStage(const ChartName& chart, std::vector<uint32_t> chain)
    {
        Song song = SongOf(game_, streams_, std::move(chain));
        if (const Found same = Find(KeyOf(game_, song, streams_)); same.song)
        {
            same.song->same.push_back(chart.path);
            if (same.stage)
            {
                joined_[chart.stage] = same.stage->song.label;
            }
            return;
        }

        song.label = chart.stage;
        song.file = chart.path;
        song.series = chart.series;
        stages_.push_back({std::move(song), {}, {}});
    }

    // Adds `chart` to the song that plays the same chain, or as a variant after the stage `stage`.
    void AddChart(const ChartName& chart, std::vector<uint32_t> chain, const std::string& stage)
    {
        Song song = SongOf(game_, streams_, std::move(chain));
        if (const Found same = Find(KeyOf(game_, song, streams_)); same.song)
        {
            same.song->same.push_back(chart.path);
            return;
        }

        song.label = chart.name;
        song.file = chart.path;
        song.kind = SongKind::kVariant;
        song.series = chart.series;
        StageSongs* stage_songs = SongsOfStage(stage);
        if (!stage_songs)
        {
            loose_.push_back(std::move(song));
            return;
        }

        song.stage = stage_songs->song.label;
        stage_songs->variants.push_back(std::move(song));
    }

    // Adds the list `outro`, named kOutroLists and a stage, after that stage's variants. Returns false, and adds
    // nothing, when no stage has the name.
    bool AddOutro(const Song& outro)
    {
        StageSongs* stage_songs = SongsOfStage(outro.label.substr(kOutroLists.size()));
        if (!stage_songs)
        {
            return false;
        }

        stage_songs->outros.push_back(outro);
        return true;
    }

    // The songs in their order, with `first` before them and `last` after.
    std::vector<Song> Songs(std::vector<Song> first, std::vector<Song> last) const
    {
        std::vector<Song> songs = std::move(first);
        for (const StageSongs& stage : stages_)
        {
            songs.push_back(stage.song);
            songs.insert(songs.end(), stage.variants.begin(), stage.variants.end());
            songs.insert(songs.end(), stage.outros.begin(), stage.outros.end());
        }
        songs.insert(songs.end(), loose_.begin(), loose_.end());
        songs.insert(songs.end(), std::make_move_iterator(last.begin()), std::make_move_iterator(last.end()));

        return songs;
    }

private:
    // The songs of the stage `stage`, or of the stage that it joined (AddStage), or null for no stage of the name.
    StageSongs* SongsOfStage(const std::string& stage)
    {
        const auto joined = joined_.find(stage);
        const std::string& owner = joined == joined_.end() ? stage : joined->second;
        const auto found = std::ranges::find(stages_, owner, [](const StageSongs& s) { return s.song.label; });

        return found == stages_.end() ? nullptr : &*found;
    }

    // A song and the stage whose songs contain it, null for a variant of no stage.
    struct Found
    {
        StageSongs* stage = nullptr;
        Song* song = nullptr;
    };

    // The song whose key is `key`, or none.
    Found Find(const SongKey& key)
    {
        for (StageSongs& stage : stages_)
        {
            if (KeyOf(game_, stage.song, streams_) == key)
            {
                return {&stage, &stage.song};
            }
            for (Song& variant : stage.variants)
            {
                if (KeyOf(game_, variant, streams_) == key)
                {
                    return {&stage, &variant};
                }
            }
        }

        const auto loose =
            std::ranges::find_if(loose_, [&](const Song& song) { return KeyOf(game_, song, streams_) == key; });

        return {nullptr, loose == loose_.end() ? nullptr : &*loose};
    }

    const Game& game_;
    StreamTable& streams_;
    std::vector<StageSongs> stages_;
    std::vector<Song> loose_;
    std::map<std::string, std::string> joined_; // a stage that joined another stage's song, and that stage
};

// The index of `series` in `names`, or nothing.
std::optional<std::size_t> IndexOf(const std::array<std::string_view, 2>& names, const std::string& series)
{
    for (std::size_t i = 0; i < names.size(); i++)
    {
        if (!names[i].empty() && names[i] == series)
        {
            return i;
        }
    }

    return std::nullopt;
}

// The stage whose song a chart's variant follows: its stage for a chart of a stage that a player plays alone, the stage
// of the same number for a stage for two players, or none.
std::string StageOf(const Game& game, const ChartName& chart)
{
    if (IndexOf(game.stages, chart.series))
    {
        return chart.stage;
    }
    if (const std::optional<std::size_t> pair = IndexOf(game.pair_stages, chart.series))
    {
        return std::string(game.stages[*pair]) + chart.number;
    }

    return {};
}

// The songs of the lists: those before the stages (the title and the menus), the other lists and the previews.
struct ListSongs
{
    std::vector<Song> first;
    std::vector<Song> others;
    std::vector<Song> previews;
};

ListSongs ListsOf(const ntr::Rom& rom, const Game& game, const sdat::Archive& archive, StreamTable& streams)
{
    ListSongs lists;
    std::vector<Song> menus;
    for (const std::string& path : FilesIn(rom, kListFolder, ""))
    {
        const BgmList list = ReadBgmList(FileOf(rom, path));
        Song song = SongOf(game, streams, list.streams);
        song.label = xsflib::FileNameOf(path);
        song.file = path;
        song.kind = IndexOf(game.stages, SeriesOf(song.label)) ? SongKind::kPreview : SongKind::kList;
        if (song.kind == SongKind::kList)
        {
            song.loop_start = ListLoopStart(archive, list);
        }

        if (song.kind == SongKind::kPreview)
        {
            lists.previews.push_back(std::move(song));
        }
        else if (song.label == kTitleList)
        {
            lists.first.insert(lists.first.begin(), std::move(song));
        }
        else if (song.label.starts_with(kMenuLists))
        {
            menus.push_back(std::move(song));
        }
        else
        {
            lists.others.push_back(std::move(song));
        }
    }
    lists.first.insert(lists.first.end(), std::make_move_iterator(menus.begin()), std::make_move_iterator(menus.end()));

    return lists;
}

} // namespace

bool IsOzl(std::span<const uint8_t> file)
{
    return file.size() >= kOzlMagic.size() && xsflib::Reader(file).Magic(0, kOzlMagic.data());
}

bool IsSequenceChart(const Game& game, const std::string& path)
{
    return !game.sequence_chart.empty() && path.starts_with(kChartFolder) &&
           path.find(kChartExtension, kChartFolder.size()) != std::string::npos &&
           NameOf(path).name == game.sequence_chart;
}

std::vector<uint8_t> DecompressChart(std::span<const uint8_t> file)
{
    if (IsOzl(file))
    {
        if (file.size() < kOzlHeaderBytes)
        {
            throw xsflib::FormatError("the 1OZL header runs past the data");
        }

        const xsflib::Reader header(file);
        const uint32_t size = header.U32(4);
        const uint32_t stream = header.U32(8);
        if (size > kMostChartBytes)
        {
            throw xsflib::FormatError("the 1OZL data's size " + std::to_string(size) + " is over " +
                                      std::to_string(kMostChartBytes) + " bytes");
        }
        if (stream > file.size() - kOzlHeaderBytes)
        {
            throw xsflib::FormatError("the 1OZL stream runs past the data");
        }

        return DecompressLzo1x(file.subspan(kOzlHeaderBytes, stream), size);
    }
    if (!disc::IsCx(file))
    {
        return {file.begin(), file.end()};
    }

    try
    {
        return disc::DecompressCx(file, kMostChartBytes);
    }
    catch (const disc::Error& e)
    {
        throw xsflib::FormatError(std::string("the chart doesn't decompress: ") + e.what());
    }
}

Chart ReadChart(const Game& game, std::span<const uint8_t> file)
{
    const std::vector<uint8_t> bytes = DecompressChart(file);
    const xsflib::Reader reader(bytes);
    Chart chart{.version = reader.U32(0)};
    if (chart.version != game.chart_version)
    {
        throw xsflib::FormatError("chart version " + std::to_string(chart.version) + ", not " +
                                  std::to_string(game.chart_version));
    }

    const uint8_t sections = reader.U8(game.chart_sections);
    if (sections != 1)
    {
        throw xsflib::FormatError("the chart has " + std::to_string(sections) + " sections, not 1");
    }

    const std::size_t count_at = game.chart_sections + kRecordCountAfterSections;
    const uint32_t count = reader.U32(count_at);
    const std::size_t records_at = count_at + 4;
    if (count > (bytes.size() - records_at) / kRecordBytes)
    {
        throw xsflib::FormatError("the chart's " + std::to_string(count) + " records run past its end");
    }

    chart.records.reserve(count);
    for (std::size_t i = 0; i < count; i++)
    {
        const std::size_t at = records_at + i * kRecordBytes;
        chart.records.push_back({reader.U32(at), reader.S32(at + 4)});
    }

    return chart;
}

std::vector<uint32_t> ChainOf(const Chart& chart)
{
    std::vector<uint32_t> chain;
    for (const ChartRecord& record : chart.records)
    {
        if (record.stream != kNoStream)
        {
            chain.push_back(static_cast<uint32_t>(record.stream));
        }
    }

    return chain;
}

BgmList ReadBgmList(std::span<const uint8_t> file)
{
    const xsflib::Reader reader(file);
    BgmList list{.start_ms = reader.U32(0), .length_ms = reader.U32(4)};
    const uint32_t count = reader.U32(8);
    if (count > (file.size() - kListHeaderBytes) / 4)
    {
        throw xsflib::FormatError("the list's " + std::to_string(count) + " streams run past its end");
    }

    list.streams.reserve(count);
    for (std::size_t i = 0; i < count; i++)
    {
        list.streams.push_back(reader.U32(kListHeaderBytes + i * 4));
    }

    return list;
}

std::vector<uint8_t> WriteBgmList(const BgmList& list)
{
    std::vector<uint8_t> file;
    xsflib::AppendLe32(file, list.start_ms);
    xsflib::AppendLe32(file, list.length_ms);
    xsflib::AppendLe32(file, static_cast<uint32_t>(list.streams.size()));
    for (const uint32_t stream : list.streams)
    {
        xsflib::AppendLe32(file, stream);
    }

    return file;
}

uint32_t StreamSamples(const sdat::Archive& archive, uint32_t stream)
{
    const sdat::Stream strm = sdat::StreamOf(archive, stream);

    return (strm.blocks - 1) * strm.block_samples + strm.last_block_samples;
}

std::optional<uint64_t> ListLoopStart(const sdat::Archive& archive, const BgmList& list)
{
    if (list.length_ms != kUntilStopped || list.streams.empty())
    {
        return std::nullopt;
    }

    const sdat::Stream last = sdat::StreamOf(archive, list.streams.back());
    if (!last.loop)
    {
        return std::nullopt;
    }

    uint64_t before = 0;
    for (std::size_t entry = 0; entry + 1 < list.streams.size(); entry++)
    {
        before += StreamSamples(archive, list.streams[entry]);
    }

    return before + last.loop_start;
}

std::vector<Song> SongsOf(const ntr::Rom& rom, const Game& game)
{
    const ntr::RomFile* archive_file = rom.Find(kSoundArchivePath);
    if (!archive_file)
    {
        throw xsflib::FormatError(std::string("the image has no ") + kSoundArchivePath);
    }

    const sdat::Archive archive = sdat::Archive::Parse(rom.FileData(archive_file->id));
    StreamTable streams(archive);

    // Each chart's name and chain.
    std::vector<ChartName> charts;
    std::map<std::string, std::vector<uint32_t>> chains;
    for (const std::string& path : FilesIn(rom, kChartFolder, kChartExtension))
    {
        if (IsSequenceChart(game, path))
        {
            continue;
        }

        chains[path] = ChainOf(ReadChart(game, FileOf(rom, path)));
        charts.push_back(NameOf(path));
    }

    // The stages that a player plays alone, in their first difficulty, and their other difficulties.
    SongSet songs(game, streams);
    std::set<std::string> stages;
    std::set<std::string> placed;
    for (const std::string_view series : game.stages)
    {
        std::vector<const ChartName*> plain;
        for (const ChartName& chart : charts)
        {
            if (!series.empty() && chart.series == series && chart.extra.empty() &&
                game.difficulties.find(chart.difficulty) != std::string_view::npos)
            {
                plain.push_back(&chart);
            }
        }

        const auto order = [&](const ChartName* a, const ChartName* b)
        {
            return a->stage != b->stage ? a->stage < b->stage
                                        : game.difficulties.find(a->difficulty) < game.difficulties.find(b->difficulty);
        };
        std::ranges::sort(plain, order);

        for (const ChartName* chart : plain)
        {
            if (stages.insert(chart->stage).second)
            {
                songs.AddStage(*chart, chains[chart->path]);
            }
            else
            {
                songs.AddChart(*chart, chains[chart->path], chart->stage);
            }
            placed.insert(chart->path);
        }
    }

    // The other charts.
    for (const ChartName& chart : charts)
    {
        if (!placed.contains(chart.path))
        {
            songs.AddChart(chart, chains[chart.path], StageOf(game, chart));
        }
    }

    ListSongs lists = ListsOf(rom, game, archive, streams);
    std::vector<Song> last;
    for (Song& list : lists.others)
    {
        if (!list.label.starts_with(kOutroLists) || !songs.AddOutro(list))
        {
            last.push_back(std::move(list));
        }
    }
    last.insert(last.end(), std::make_move_iterator(lists.previews.begin()),
                std::make_move_iterator(lists.previews.end()));

    return songs.Songs(std::move(lists.first), std::move(last));
}

std::vector<Song> SongsOf(const ntr::Rom& rom)
{
    const Game* game = GameOf(rom);

    return game ? SongsOf(rom, *game) : std::vector<Song>{};
}

BgmList ListOf(const ntr::Rom& rom, const Game& game, const Song& song)
{
    if (song.kind == SongKind::kList || song.kind == SongKind::kPreview)
    {
        const ntr::RomFile* file = rom.Find(song.file);
        if (!file)
        {
            throw xsflib::FormatError("the image has no " + song.file);
        }

        return ReadBgmList(rom.FileData(file->id));
    }

    CheckRoom(game, song.chain.size());

    return {.start_ms = 0, .length_ms = kUntilStopped, .streams = song.chain};
}

} // namespace ntdlib::inis
