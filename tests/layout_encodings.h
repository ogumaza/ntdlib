// SPDX-License-Identifier: MIT

// What the tests of sar/layout.h and rsar/layout.h share for the joins with encoded sequences. Encodings encodes every
// sequence of a layout. CheckedJoin, CheckedReplaceFile and CheckedFileCopies call Join, ReplaceFile and FileCopies
// with the sequences, and check that the same call with their encodings gives the same result or throws the same
// exception. The rules of the calls are a flavor (sar/layout.h) or a build of the Wii's NW4R SND (rsar/layout.h).

#pragma once

#include <exception>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/commands/sequence.h"
#include "ntdlib/rsar/layout.h"
#include "ntdlib/sar/layout.h"
#include "ntdlib/sound_build.h"

namespace layout_encodings
{

// Whether `Rules` are the rules of sar/layout.h. Otherwise they are those of rsar/layout.h.
template <typename Rules>
constexpr bool kSar = std::is_same_v<Rules, ntdlib::sar::Flavor>;

// The encodings of a layout's sequences by `rules`, and the pointers that the joins take. Throws as EncodeSequence
// does. The pointers point into `encoded`: a copy would leave them pointing into the original.
class Encodings
{
public:
    template <typename Rules>
    Encodings(const Rules& rules, std::span<const ntdlib::commands::Sequence> sequences)
    {
        for (const ntdlib::commands::Sequence& sequence : sequences)
        {
            if constexpr (kSar<Rules>)
            {
                encoded_.push_back(ntdlib::sar::EncodeSequence(rules, sequence));
            }
            else
            {
                encoded_.push_back(ntdlib::rsar::EncodeSequence(rules, sequence));
            }
        }
        for (const ntdlib::sar::EncodedSequence& encoded : encoded_)
        {
            given_.push_back(&encoded);
        }
    }

    Encodings(const Encodings&) = delete;
    Encodings& operator=(const Encodings&) = delete;

    const std::vector<const ntdlib::sar::EncodedSequence*>& Given() const
    {
        return given_;
    }

private:
    std::vector<ntdlib::sar::EncodedSequence> encoded_;
    std::vector<const ntdlib::sar::EncodedSequence*> given_;
};

// What a call gave: its result, or the type and the message of its exception.
template <typename Result>
struct Outcome
{
    std::optional<Result> result;
    std::string error;
};

template <typename Call, typename Sequences>
auto OutcomeOf(const Call& call, Sequences sequences)
{
    Outcome<decltype(call(sequences))> outcome;
    try
    {
        outcome.result = call(sequences);
    }
    catch (const std::exception& error)
    {
        outcome.error = std::string(typeid(error).name()) + ": " + error.what();
    }

    return outcome;
}

// The result of `call` with `sequences`, after a check that `call` with their encodings by `rules` gives the same
// result or throws the same exception. Where a sequence can't be encoded, `call` takes only the sequences. An exception
// of `call` goes on to the caller.
template <typename Rules, typename Call>
auto Checked(const Rules& rules, std::span<const ntdlib::commands::Sequence> sequences, const Call& call)
{
    std::optional<Encodings> encodings;
    try
    {
        encodings.emplace(rules, sequences);
    }
    catch (const std::invalid_argument&)
    {
        return call(sequences);
    }

    const auto with_sequences = OutcomeOf(call, sequences);
    const auto with_encodings = OutcomeOf(call, ntdlib::sar::EncodedSequences(encodings->Given()));
    XSFLIB_CHECK(with_encodings.result == with_sequences.result && with_encodings.error == with_sequences.error);

    return call(sequences);
}

template <typename Rules, typename... Args>
auto CheckedJoin(const Rules& rules, std::span<const ntdlib::commands::Sequence> sequences, const Args&... args)
{
    return Checked(rules, sequences,
                   [&](auto given)
                   {
                       if constexpr (kSar<Rules>)
                       {
                           return ntdlib::sar::Join(rules, given, args...);
                       }
                       else
                       {
                           return ntdlib::rsar::Join(rules, given, args...);
                       }
                   });
}

template <typename Rules, typename... Args>
auto CheckedReplaceFile(const Rules& rules, std::span<const ntdlib::commands::Sequence> sequences, const Args&... args)
{
    return Checked(rules, sequences,
                   [&](auto given)
                   {
                       if constexpr (kSar<Rules>)
                       {
                           return ntdlib::sar::ReplaceFile(rules, given, args...);
                       }
                       else
                       {
                           return ntdlib::rsar::ReplaceFile(rules, given, args...);
                       }
                   });
}

template <typename Rules, typename... Args>
auto CheckedFileCopies(const Rules& rules, std::span<const ntdlib::commands::Sequence> sequences, const Args&... args)
{
    return Checked(rules, sequences,
                   [&](auto given)
                   {
                       if constexpr (kSar<Rules>)
                       {
                           return ntdlib::sar::FileCopies(rules, given, args...);
                       }
                       else
                       {
                           return ntdlib::rsar::FileCopies(rules, given, args...);
                       }
                   });
}

} // namespace layout_encodings
