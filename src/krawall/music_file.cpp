// SPDX-License-Identifier: MIT

#include "ntdlib/krawall/music_file.h"

#include <cstdint>
#include <utility>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/unpack.h"

namespace ntdlib::krawall
{

bool ReadMusicFile(xsflib::MappedBytes image, uint32_t file, MusicFile& music)
{
    const uint32_t samples = image.U8(file);
    const uint32_t packed = (file + 1 + samples + 3) & ~3u;
    const uint32_t size = image.U8(packed) | (image.U8(packed + 1) << 8) | (image.U8(packed + 2) << 16);
    if (!image.Contains(file, packed + 4 - file) || size < kModifiedPatterns + kModuleDataCounts ||
        size > kMaxModuleData)
    {
        return false;
    }

    std::vector<uint8_t> data;
    if (!Unpack(image, packed, data) || data.size() != size)
    {
        return false;
    }

    const uint32_t instruments = data[size - 2];
    const uint32_t patterns = data[size - 1];
    const uint32_t tail = 4 * patterns + kModifiedPatterns + kModuleDataCounts + kInstrumentSize * instruments;
    if (tail > size)
    {
        return false;
    }

    const uint32_t module = size - tail;
    for (uint32_t p = 0; p < patterns; p++)
    {
        if (xsflib::LoadLe32(&data[module + kModifiedPatterns + 4 * p]) >= module)
        {
            return false;
        }
    }

    music.file = file;
    music.samples = samples;
    music.data = std::move(data);
    music.module = module;

    return true;
}

void PlaceModule(MusicFile& music, uint32_t base)
{
    uint8_t* data = music.data.data();
    const uint32_t size = uint32_t(music.data.size());
    const uint32_t patterns = data[size - 1];
    for (uint32_t p = 0; p < patterns; p++)
    {
        uint8_t* entry = data + music.module + kModifiedPatterns + 4 * p;
        xsflib::StoreLe32(entry, base + xsflib::LoadLe32(entry));
    }

    xsflib::StoreLe32(data + music.module + kModuleInstruments,
                      base + size - kModuleDataCounts - kInstrumentSize * data[size - 2]);
}

} // namespace ntdlib::krawall
