// SPDX-License-Identifier: MIT

// TGC files (see tgc.h).

#include "ntdlib/disc/tgc.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/bytes.h"

#include "disc/file_table.h"
#include "ntdlib/disc/error.h"
#include "ntdlib/disc/header.h"
#include "ntdlib/disc/image.h"
#include "ntdlib/disc/source.h"

namespace ntdlib::disc
{
namespace
{

// The TGC header's fields, big-endian words. The offsets count from the start of the TGC file.
constexpr uint32_t kTgcMagic = 0xAE0F38A2;
constexpr size_t kTgcHeaderSize = 0x08;  // the header's size: the game's disc header follows it
constexpr size_t kTgcFstOffset = 0x10;   // the file system table
constexpr size_t kTgcFstSize = 0x14;     // the table's size
constexpr size_t kTgcDolOffset = 0x1C;   // main.dol
constexpr size_t kTgcFilesOffset = 0x24; // the first byte of the files
constexpr size_t kTgcFilesOnDisc = 0x34; // the offset that the table gives that byte: its place on the first disc
constexpr size_t kTgcFieldsEnd = 0x38;

constexpr char kDamaged[] = "the TGC file is damaged";

// `data` lies at `at` in an image. Copies the part of it that a read of `size` bytes at `offset` covers into `out`.
void Overlay(std::span<const uint8_t> data, uint64_t at, uint64_t offset, uint8_t* out, size_t size)
{
    const uint64_t from = std::max(at, offset);
    const uint64_t to = std::min(at + data.size(), offset + size);
    if (from < to)
    {
        std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(from - at), static_cast<size_t>(to - from),
                    out + (from - offset));
    }
}

// A TGC file as a disc image: byte N of the image is byte N + the header's size of the file. The words of the disc
// header that place main.dol and the file system table, and each file's offset in the table, give places in the image.
class TgcImage : public Image
{
public:
    explicit TgcImage(std::unique_ptr<Source> source) : source_(std::move(source))
    {
        const uint64_t size = source_->Size();
        uint8_t header[kTgcFieldsEnd] = {};
        source_->ReadPadded(0, header, sizeof(header));
        start_ = xsflib::LoadBe32(header + kTgcHeaderSize);
        const uint64_t fst_offset = xsflib::LoadBe32(header + kTgcFstOffset);
        const uint64_t fst_size = xsflib::LoadBe32(header + kTgcFstSize);
        const uint64_t dol_offset = xsflib::LoadBe32(header + kTgcDolOffset);
        const uint64_t files_offset = xsflib::LoadBe32(header + kTgcFilesOffset);
        if (start_ < kTgcFieldsEnd || start_ + kHeaderSize > size || fst_offset < start_ ||
            fst_offset + fst_size > size || fst_size > detail::kMaxFileSize || dol_offset < start_ ||
            dol_offset > size || files_offset < start_ || files_offset > size)
        {
            throw Error(kDamaged);
        }

        // The disc header's words: main.dol's offset, the table's offset and the table's size.
        xsflib::StoreBe32(places_, static_cast<uint32_t>(dol_offset - start_));
        xsflib::StoreBe32(places_ + 4, static_cast<uint32_t>(fst_offset - start_));
        xsflib::StoreBe32(places_ + 8, static_cast<uint32_t>(fst_size));

        fst_at_ = fst_offset - start_;
        fst_ = source_->Read(fst_offset, static_cast<size_t>(fst_size));
        MoveFiles(xsflib::LoadBe32(header + kTgcFilesOnDisc), files_offset - start_);
    }

    std::string Format() const override
    {
        return "TGC";
    }

    std::optional<uint64_t> StoredSize() const override
    {
        return source_->Size() - start_;
    }

    void Read(uint64_t offset, uint8_t* out, size_t size) override
    {
        source_->ReadPadded(offset + start_, out, size);
        Overlay(places_, kHeaderDolOffset, offset, out, size);
        Overlay(fst_, fst_at_, offset, out, size);
    }

private:
    // Rewrites each file's offset in the table: a file at `on_disc` or later on the first disc lies that far past
    // `in_image` in the image. A table whose count of entries runs past its end stays as it is: the table's reader
    // reports it. An empty file may have any offset.
    void MoveFiles(uint64_t on_disc, uint64_t in_image)
    {
        constexpr size_t kEntry = 12;
        if (fst_.size() < kEntry)
        {
            return;
        }

        const uint64_t entries = xsflib::LoadBe32(fst_.data() + 8);
        if (entries * kEntry > fst_.size())
        {
            return;
        }

        for (uint64_t i = 1; i < entries; ++i)
        {
            uint8_t* entry = fst_.data() + i * kEntry;
            const uint64_t offset = xsflib::LoadBe32(entry + 4);
            const uint32_t file_size = xsflib::LoadBe32(entry + 8);
            if (entry[0] != 0 || file_size == 0)
            {
                continue;
            }
            if (offset < on_disc || offset - on_disc + in_image + file_size > source_->Size() - start_)
            {
                throw Error(kDamaged);
            }

            xsflib::StoreBe32(entry + 4, static_cast<uint32_t>(offset - on_disc + in_image));
        }
    }

    std::unique_ptr<Source> source_;
    uint64_t start_ = 0; // the TGC header's size
    uint8_t places_[12] = {};
    uint64_t fst_at_ = 0;
    std::vector<uint8_t> fst_;
};

} // namespace

bool IsTgc(std::span<const uint8_t> header)
{
    return header.size() >= 4 && xsflib::LoadBe32(header.data()) == kTgcMagic;
}

std::unique_ptr<Image> OpenTgc(std::unique_ptr<Source> source)
{
    return std::make_unique<TgcImage>(std::move(source));
}

} // namespace ntdlib::disc
