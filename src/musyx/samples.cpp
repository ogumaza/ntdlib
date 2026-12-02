// SPDX-License-Identifier: MIT

#include "ntdlib/musyx/samples.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/wave/adpcm.h"
#include "ntdlib/wave/encode.h"
#include "ntdlib/wave/pcm.h"

namespace ntdlib::musyx
{
namespace
{

// A directory entry's size, and the ID that ends the directory.
constexpr std::size_t kEntrySize = 32;
constexpr uint16_t kEndOfDirectory = 0xffff;

// The size of a DSP-ADPCM sample's settings, from the coefficients' count to the end of the coefficients.
constexpr std::size_t kAdpcmInfoSize = 40;

// The GameCube's DSP decodes DSP-ADPCM in its accelerator.
constexpr wave::DspAdpcmSum kSum = wave::DspAdpcmSum::kAccelerator;

} // namespace

std::vector<SampleInfo> ReadSampleDirectory(std::span<const uint8_t> file)
{
    const xsflib::Reader r(file, true);
    std::vector<SampleInfo> samples;
    for (std::size_t at = 0; r.U16(at) != kEndOfDirectory; at += kEntrySize)
    {
        // An entry holds the ID, the offset in the samples file, the key in the top byte of the rate's word, the format
        // in the top byte of the length's word, the loop, and the offset of the DSP-ADPCM settings.
        r.Sub(at, kEntrySize);
        SampleInfo& info = samples.emplace_back();
        info.id = r.U16(at);
        info.offset = r.U32(at + 4);
        info.key = r.U8(at + 12);
        info.rate = r.U32(at + 12) & 0xffffff;
        const uint8_t format = r.U8(at + 16);
        if (format > static_cast<uint8_t>(SampleFormat::kPcm8))
        {
            throw xsflib::FormatError("sample directory has a sample of unknown format " + std::to_string(format));
        }

        info.format = static_cast<SampleFormat>(format);
        info.length = r.U32(at + 16) & 0xffffff;
        info.loop_start = r.U32(at + 20);
        info.loop_length = r.U32(at + 24);
        if (info.format != SampleFormat::kAdpcm && info.format != SampleFormat::kAdpcmPlus)
        {
            continue;
        }

        // The settings start with the coefficients' count, then the first frame's and the loop's predictor and scale,
        // the loop's history and the coefficients.
        const uint32_t settings = r.U32(at + 28);
        r.Sub(settings, kAdpcmInfoSize);
        AdpcmInfo& adpcm = info.adpcm.emplace();
        adpcm.pred_scale = r.U8(settings + 2);
        adpcm.loop_pred_scale = r.U8(settings + 3);
        adpcm.loop_hist2 = r.S16(settings + 4);
        adpcm.loop_hist1 = r.S16(settings + 6);
        for (std::size_t c = 0; c < adpcm.coefficients.size(); c++)
        {
            adpcm.coefficients[c] = r.S16(settings + 8 + 2 * c);
        }
    }

    return samples;
}

std::size_t SampleDataSize(const SampleInfo& info)
{
    switch (info.format)
    {
    case SampleFormat::kAdpcm:
    case SampleFormat::kAdpcmPlus:
        return wave::DspAdpcmBytes(info.length);
    case SampleFormat::kPcm16:
        return std::size_t{info.length} * 2;
    case SampleFormat::kPcm8:
        break;
    }

    return info.length;
}

DecodedSample DecodeSample(const SampleInfo& info, std::span<const uint8_t> samples)
{
    const std::size_t size = SampleDataSize(info);
    if (info.offset > samples.size() || size > samples.size() - info.offset)
    {
        throw xsflib::FormatError("sample " + std::to_string(info.id) + " runs past the end of the samples file");
    }

    // A sample that loops plays to its loop end, and one that doesn't to its last sample.
    DecodedSample out;
    const std::span<const uint8_t> data = samples.subspan(info.offset, size);
    out.loop = info.loop_length != 0 && info.loop_start < info.length;
    out.loop_start = out.loop ? info.loop_start : 0;
    out.loop_end = out.loop ? std::min(info.length, info.loop_start + info.loop_length) : 0;
    const uint32_t length = out.loop ? out.loop_end : info.length;
    switch (info.format)
    {
    case SampleFormat::kAdpcm:
    case SampleFormat::kAdpcmPlus:
        if (!info.adpcm)
        {
            throw xsflib::FormatError("sample " + std::to_string(info.id) + " has no DSP-ADPCM settings");
        }

        out.pcm = wave::DecodeDspAdpcm(data, length, info.adpcm->coefficients, 0, 0, kSum);
        break;

    case SampleFormat::kPcm16:
        out.pcm = wave::DecodePcm16(data, length, true);
        break;

    case SampleFormat::kPcm8:
        out.pcm = wave::DecodePcm8(data, length);
        break;
    }

    if (!out.loop || !info.adpcm)
    {
        return out;
    }

    // Each repeat of a DSP-ADPCM loop decodes from the loop's settings. Where that differs from the first pass, keep
    // the first pass and loop on a repeat.
    const AdpcmInfo& adpcm = *info.adpcm;
    const uint32_t loop_length = out.loop_end - out.loop_start;
    out.loop_start = wave::AddDspAdpcmRepeat(out.pcm, data, out.loop_start, adpcm.coefficients,
                                             {adpcm.loop_pred_scale, adpcm.loop_hist1, adpcm.loop_hist2}, kSum);
    out.loop_end = out.loop_start + loop_length;

    return out;
}

} // namespace ntdlib::musyx
