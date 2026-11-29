// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/krawall/ntr.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/sf2/soundfont.h"
#include "xsflib/binary.h"

#include "ntdlib/krawall/commands.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/ntr.h"
#include "ntdlib/krawall/player.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/frame.h"
#include "ntdlib/sequence_export/krawall/convert.h"
#include "ntdlib/sequence_export/krawall/performance.h"
#include "ntdlib/sequence_export/krawall/soundfont.h"
#include "ntdlib/sequence_export/steps/channel_writer.h"

namespace ntdlib::sequence_export::krawall
{

namespace kn = ntdlib::krawall;

std::optional<NtrPieces> FindNtrPieces(const ntdlib::ntr::Rom& rom, std::vector<std::string>& warnings)
{
    const std::optional<kn::NtrGame> game = kn::FindNtrGame(rom);
    if (!game)
    {
        return std::nullopt;
    }

    NtrPieces pieces;
    pieces.game = *game;
    try
    {
        pieces.layout = kn::DefaultNtrLayout(rom, *game);
    }
    catch (const xsflib::FormatError& e)
    {
        warnings.push_back(std::string("Krawall's music isn't converted: ") + e.what());
        return std::nullopt;
    }

    pieces.files = kn::FindNtrMusicFiles(rom);

    return pieces;
}

NtrConversion ConvertNtrPiece(const ntdlib::ntr::Rom& rom, const NtrPieces& pieces, std::size_t index, int loops,
                              const std::string& program)
{
    // The bytes that the player reads, and the model that plays them.
    const kn::NtrMusicFile& file = pieces.files.at(index);
    const kn::NtrImage image = kn::BuildNtrImage(rom, pieces.game, rom.FileData(file.id), pieces.layout);
    const MakePlayer make_player = [&image](const kn::ModuleSong& piece) -> std::unique_ptr<kn::Player>
    {
        return std::make_unique<kn::NtrPlayer>(image.View(), image.info, piece);
    };
    const kn::ModuleSong& song = image.info.songs.front();
    const ConvertOptions options{.loops = loops};

    // The MIDI file, and the instruments that its notes play.
    const ntdlib::ntr::RomHeader& header = rom.Header();
    const PieceText text{file.name,
                         header.title + " (" + header.game_code + ") " + file.path + ", converted by " + program};
    InstrumentSet instruments;
    ConvertedPiece piece = ConvertPiece(make_player, image.View(), image.info, song, options, instruments, &text);
    if (!piece.played)
    {
        throw xsflib::FormatError(piece.warnings.empty() ? "the model can't play the module" : piece.warnings.front());
    }

    if (piece.silent)
    {
        throw NotConverted("plays no note");
    }

    NtrConversion c;
    static_cast<Performance&>(c.performance) =
        PerformPiece(make_player, image.View(), image.info, song, kn::SequenceOfSong(image.info, 0), options);
    c.performance.presets = instruments.Samples();
    c.midi = std::move(piece.midi);
    c.channels = std::min(piece.tracks, int(ntdlib::sequence_export::steps::kMelodicChannels));
    seqlib::sf2::SoundFont sf = instruments.Build(image.View(), image.info);
    WriteSoundFont(c, sf, file.name, "Converted by " + program + " from " + file.path + ".", program);
    c.warnings = std::move(piece.warnings);

    return c;
}

} // namespace ntdlib::sequence_export::krawall
