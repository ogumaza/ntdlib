// SPDX-License-Identifier: MIT

// The decoding of the DS's waves and streams to 16-bit PCM. The DS's sound channels decode them the same way. GBATEK
// describes the channels' formats: signed 8-bit PCM, 16-bit PCM and IMA-ADPCM. A channel plays an 8-bit sample as the
// high byte of a 16-bit sample. A block of IMA-ADPCM starts with a word of the decoder's state. ntr::AdpcmStep decodes
// each nibble.

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "ntdlib/sdat/formats.h"
#include "ntdlib/wave/adpcm.h"

namespace ntdlib::sdat
{

// Decodes up to `samples` samples of a block of IMA-ADPCM that starts with its state's word, the low nibble of each
// byte first. `step` decodes each nibble: by default the DS's step (ntr::AdpcmStep).
std::vector<int16_t> DecodeAdpcm(std::span<const uint8_t> data, uint32_t samples);
std::vector<int16_t> DecodeAdpcm(std::span<const uint8_t> data, uint32_t samples, wave::ImaAdpcmStep step);

// Decodes the samples that a sound channel plays from `words` words of `data` in `encoding`: 4 a word of 8-bit PCM, 2
// of 16-bit PCM, and for IMA-ADPCM the state's word, then 8 a word.
std::vector<int16_t> DecodeWords(std::span<const uint8_t> data, uint32_t words, WaveEncoding encoding);

// Decodes a wave's samples, from its start to the end of its loop. Throws xsflib::FormatError for an unknown encoding
// or for data shorter than the loop's end.
std::vector<int16_t> DecodeWave(const Wave& wave);

// Decodes a stream's channel, from its start to its last sample. `step` decodes each nibble of IMA-ADPCM: by default
// the DS's step, as a channel plays a block. The SDK's stream player decodes IMA-ADPCM in software into the PCM16
// buffers that its channels play, with IMA's step (wave::ImaAdpcmNext). That step clamps a step down to -0x8000, where
// the DS clamps to -0x7FFF, and the samples after such a step differ by 1 until a block's start or a step up clamps.
std::vector<int16_t> DecodeStream(const Stream& stream, uint32_t channel);
std::vector<int16_t> DecodeStream(const Stream& stream, uint32_t channel, wave::ImaAdpcmStep step);

// Whether the stream `index` of `archive` makes a sound: its record's volume is above 0, and a sample of one of its
// channels (DecodeStream) is louder than -72 dB (xsflib::rip::Audible). False for an index without a record, and for a
// file that the archive doesn't have or that doesn't read as a stream.
bool StreamAudible(const Archive& archive, uint32_t index);

} // namespace ntdlib::sdat
