// SPDX-License-Identifier: MIT

// The items that the decoders of drivers' commands keep as data: bytes that no command reaches, and the sequences that
// a decoder can't read safely.

#pragma once

#include <cstdint>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/commands/sequence.h"

namespace ntdlib::commands
{

// A kData item of `bytes`.
inline Command DataItem(std::span<const uint8_t> bytes)
{
    Command item;
    item.kind = Kind::kData;
    item.bytes.assign(bytes.begin(), bytes.end());

    return item;
}

// Appends `data` to `items` as kData items, split at offset 0 and at each of `splits`. Each split has to be inside
// `data`. Returns the item at each split.
inline std::map<uint32_t, uint32_t> AppendDataItems(std::span<const uint8_t> data, std::set<uint32_t> splits,
                                                    std::vector<Command>& items)
{
    splits.insert(0);
    std::map<uint32_t, uint32_t> at;
    for (auto it = splits.begin(); it != splits.end(); ++it)
    {
        const auto next = std::next(it);
        const uint32_t end = next == splits.end() ? uint32_t(data.size()) : *next;
        at[*it] = uint32_t(items.size());
        items.push_back(DataItem(data.subspan(*it, end - *it)));
    }

    return at;
}

// Keeps a sequence whose commands can't be read safely as data, split at the tracks' starts, and says why. `Decoded`
// is a decoder's result, with the fields `sequence`, `entries`, `opaque` and `reason`.
template <typename Decoded>
Decoded OpaqueSequence(std::span<const uint8_t> data, std::span<const uint32_t> starts, std::string reason)
{
    Decoded decoded;
    decoded.opaque = true;
    decoded.reason = std::move(reason);

    const std::map<uint32_t, uint32_t> items =
        AppendDataItems(data, {starts.begin(), starts.end()}, decoded.sequence.items);
    for (const uint32_t start : starts)
    {
        decoded.entries.push_back(items.at(start));
    }

    return decoded;
}

} // namespace ntdlib::commands
