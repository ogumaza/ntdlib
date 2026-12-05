// SPDX-License-Identifier: MIT

// The refusal of a file by a replace of its bytes or a change of a group's members, in the sound archives of every
// console (sar, rsar and sdat). The kind of the refusal comes with the message, which names the file.

#pragma once

#include "xsflib/kind_error.h"

namespace ntdlib::sar
{

// Why a replace or a change of a group's members refuses a file.
enum class FileRefusal
{
    kSharedBytes,        // another file of the archive names the same bytes, which would change too
    kNotAPiece,          // a copy of the file is mixed in with other data: no piece holds it alone
    kNoFile,             // the archive holds no file of that ID
    kNoGroup,            // no group of the archive holds a copy of the file
    kNoGroupForWaves,    // no group of the archive holds a copy of the file's wave data
    kLinkOutsideArchive, // a group's link names a file that the archive's FILE block doesn't hold
};

// The std::invalid_argument of a refused file. A caller tells the refusals apart by Kind(), never by the message.
using RefusedFile = xsflib::KindError<FileRefusal>;

} // namespace ntdlib::sar
