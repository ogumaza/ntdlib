// SPDX-License-Identifier: MIT

// The lists of the channel managers that Luigi's Mansion (USA) keeps while its BabyBattle sequence starts, event by
// event. Each line is an event, in the order in which the game runs them. "-" stands for
// nothing. A track's manager has the track's number.
//
//   I  the set-up of a track's manager: the track, its parent and the number of channels
//   N  a note start: the track, its channel, and the channel that the start stopped
//   O  a note-off that moves a channel to the releasing list
//   G  a tick's return of a free channel: the track, and the channel that its parent gets
//   E  the end of a channel, and where it goes: "global", or "free" for its manager's free list
//   L  a manager's lists at the end of a DSP frame, where they changed: the track, the number of channels, the number
//      of them from the global manager, and the channels of the free, playing, releasing and waiting lists
//   F  the end of a DSP frame
//
// The global manager starts with 256 channels, and the sequence of the sound effects took 24 of them before the events.

#pragma once

#include <string_view>

namespace jac_lists_log
{

constexpr std::string_view kEvents = R"(
I 0 - 24
I 1 0 0
I 2 0 0
I 3 0 0
I 4 0 0
I 5 0 0
I 6 0 0
I 7 0 0
I 8 0 0
I 9 0 0
I 10 0 0
I 11 0 0
I 12 0 0
I 13 0 0
I 14 0 0
N 2 208 -
N 5 209 -
N 7 210 -
N 9 211 -
N 9 212 -
N 10 213 -
N 13 214 -
L 0 17 0 215,216,217,218,219,220,221,222,223,224,225,226,227,228,229,230,231 - - -
L 2 1 0 - 208 - -
L 5 1 0 - 209 - -
L 7 1 0 - 210 - -
L 9 2 0 - 211,212 - -
L 10 1 0 - 213 - -
L 13 1 0 - 214 - -
F
N 5 215 -
N 8 216 -
L 0 15 0 217,218,219,220,221,222,223,224,225,226,227,228,229,230,231 - - -
L 5 2 0 - 209,215 - -
L 8 1 0 - 216 - -
F
N 1 217 -
L 0 14 0 218,219,220,221,222,223,224,225,226,227,228,229,230,231 - - -
L 1 1 0 - 217 - -
F
N 1 218 -
L 0 13 0 219,220,221,222,223,224,225,226,227,228,229,230,231 - - -
L 1 2 0 - 217,218 - -
F
N 11 219 -
L 0 12 0 220,221,222,223,224,225,226,227,228,229,230,231 - - -
L 11 1 0 - 219 - -
F
N 1 220 -
L 0 11 0 221,222,223,224,225,226,227,228,229,230,231 - - -
L 1 3 0 - 217,218,220 - -
F
O 214
L 13 1 0 - - 214 -
F
O 209
N 10 221 -
L 0 10 0 222,223,224,225,226,227,228,229,230,231 - - -
L 5 2 0 - 215 209 -
L 10 2 0 - 213,221 - -
F
O 215
L 5 2 0 - - 209,215 -
F
E 214 free
G 13 214
L 0 11 0 214,222,223,224,225,226,227,228,229,230,231 - - -
L 13 0 0 - - - -
F
E 209 free
G 5 209
O 210
L 0 12 0 209,214,222,223,224,225,226,227,228,229,230,231 - - -
L 5 1 0 - - 215 -
L 7 1 0 - - 210 -
F
E 215 free
G 5 215
L 0 13 0 215,209,214,222,223,224,225,226,227,228,229,230,231 - - -
L 5 0 0 - - - -
F
O 216
N 11 215 -
L 0 12 0 209,214,222,223,224,225,226,227,228,229,230,231 - - -
L 8 1 0 - - 216 -
L 11 2 0 - 219,215 - -
F
O 211
O 212
L 9 2 0 - - 211,212 -
F
N 7 209 -
N 9 214 -
N 9 222 -
N 13 223 -
L 0 8 0 224,225,226,227,228,229,230,231 - - -
L 7 2 0 - 209 210 -
L 9 4 0 - 214,222 211,212 -
L 13 1 0 - 223 - -
F
N 8 224 -
L 0 7 0 225,226,227,228,229,230,231 - - -
L 8 2 0 - 224 216 -
F
O 209
L 7 2 0 - - 210,209 -
F
O 223
L 13 1 0 - - 223 -
F
O 224
L 8 2 0 - - 216,224 -
F
E 223 free
G 13 223
L 0 8 0 223,225,226,227,228,229,230,231 - - -
L 13 0 0 - - - -
F
O 213
L 10 2 0 - 221 213 -
F
O 222
O 214
L 9 4 0 - - 211,212,222,214 -
F
N 5 223 -
N 7 225 -
N 13 226 -
L 0 5 0 227,228,229,230,231 - - -
L 5 1 0 - 223 - -
L 7 3 0 - 225 210,209 -
L 13 1 0 - 226 - -
F
N 8 227 -
L 0 4 0 228,229,230,231 - - -
L 8 3 0 - 227 216,224 -
F
N 3 228 -
N 4 229 -
O 219
L 0 2 0 230,231 - - -
L 3 1 0 - 228 - -
L 4 1 0 - 229 - -
L 11 2 0 - 215 219 -
F
E 219 free
G 11 219
L 0 3 0 219,230,231 - - -
L 11 1 0 - 215 - -
F
O 226
L 13 1 0 - - 226 -
F
O 223
L 5 1 0 - - 223 -
F
E 226 free
G 13 226
L 0 4 0 226,219,230,231 - - -
L 13 0 0 - - - -
F
E 223 free
G 5 223
O 225
L 0 5 0 223,226,219,230,231 - - -
L 5 0 0 - - - -
L 7 3 0 - - 210,209,225 -
F
O 227
L 8 3 0 - - 216,224,227 -
F
N 7 223 -
N 9 226 -
N 9 219 -
N 13 230 -
L 0 1 0 231 - - -
L 7 4 0 - 223 210,209,225 -
L 9 6 0 - 226,219 211,212,222,214 -
L 13 1 0 - 230 - -
F
N 8 231 -
L 0 0 0 - - - -
L 8 4 0 - 231 216,224,227 -
F
O 228
O 229
L 3 1 0 - - 228 -
L 4 1 0 - - 229 -
F
O 223
L 7 4 0 - - 210,209,225,223 -
F
O 230
L 13 1 0 - - 230 -
F
O 231
L 8 4 0 - - 216,224,227,231 -
F
E 230 free
G 13 230
L 0 1 0 230 - - -
L 13 0 0 - - - -
F
E 210 free
G 7 210
L 0 2 0 210,230 - - -
L 7 3 0 - - 209,225,223 -
F
O 226
O 219
L 9 6 0 - - 211,212,222,214,226,219 -
F
N 7 210 -
N 9 230 -
N 9 207 211
N 13 206 -
L 0 0 0 - - - -
L 7 4 0 - 210 209,225,223 -
L 9 8 1 - 230,207 212,222,214,226,219 211
L 13 1 1 - 206 - -
F
E 211 global
L 9 7 0 - 230,207 212,222,214,226,219 -
F
E 216 free
G 8 216
L 0 1 0 216 - - -
L 8 3 0 - - 224,227,231 -
F
N 8 216 -
L 0 0 0 - - - -
L 8 4 0 - 216 224,227,231 -
F
O 206
L 13 1 1 - - 206 -
F
E 209 free
G 7 209
L 0 1 0 209 - - -
L 7 3 0 - 210 225,223 -
F
O 210
L 7 3 0 - - 225,223,210 -
F
E 206 global
L 13 0 0 - - - -
F
O 216
L 8 4 0 - - 224,227,231,216 -
F
E 224 free
G 8 224
L 0 2 0 224,209 - - -
L 8 3 0 - - 227,231,216 -
F
O 207
O 230
L 9 7 0 - - 212,222,214,226,219,207,230 -
F
N 7 224 -
N 13 209 -
L 0 0 0 - - - -
L 7 4 0 - 224 225,223,210 -
L 13 1 0 - 209 - -
F
N 8 206 227
L 8 4 1 - 206 231,216 227
F
N 3 211 228
N 4 205 229
L 3 2 1 - 211 - 228
L 4 2 1 - 205 - 229
F
E 227 global
L 8 3 0 - 206 231,216 -
F
E 228 global
E 229 global
L 3 1 0 - 211 - -
L 4 1 0 - 205 - -
F
O 209
L 13 1 0 - - 209 -
F
O 224
L 7 4 0 - - 225,223,210,224 -
F
E 209 free
G 13 209
L 0 1 0 209 - - -
L 13 0 0 - - - -
F
O 206
L 8 3 0 - - 231,216,206 -
F
E 225 free
G 7 225
L 0 2 0 225,209 - - -
L 7 3 0 - - 223,210,224 -
F
N 3 225 -
N 4 209 -
L 0 0 0 - - - -
L 3 2 0 - 211,225 - -
L 4 2 0 - 205,209 - -
F
N 7 229 223
N 9 228 212
N 9 227 222
N 10 204 213
N 13 203 -
L 7 4 1 - 229 210,224 223
L 9 9 2 - 228,227 214,226,219,207,230 222,212
L 10 3 1 - 221,204 - 213
L 13 1 1 - 203 - -
F
E 212 global
E 213 global
E 222 global
O 221
L 9 7 0 - 228,227 214,226,219,207,230 -
L 10 2 0 - 204 221 -
F
N 8 222 231
L 8 4 1 - 222 216,206 231
F
E 223 global
L 7 3 0 - 229 210,224 -
F
O 211
O 205
L 3 2 0 - 225 211 -
L 4 2 0 - 209 205 -
F
E 231 global
L 8 3 0 - 222 216,206 -
F
O 229
L 7 3 0 - - 210,224,229 -
F
N 11 231 215
L 11 2 1 - 231 - 215
F
E 215 global
L 11 1 0 - 231 - -
F
E 215 free
F
O 222
O 203
L 8 3 0 - - 216,206,222 -
L 13 1 1 - - 203 -
F
E 203 global
L 13 0 0 - - - -
F
)";

} // namespace jac_lists_log
