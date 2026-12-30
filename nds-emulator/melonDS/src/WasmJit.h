// ARM9 -> WebAssembly recompiler for the browser build. GPL-3.0-or-later.
// Hot pieces of game code are translated into small wasm functions; everything rare stays with the interpreter.
#ifndef WASMJIT_H
#define WASMJIT_H

#include "types.h"

namespace melonDS
{
class NDS;

namespace WasmJit
{
extern bool Enabled;        // use compiled code
extern bool Exact;          // test mode: stop on the same instruction as the interpreter would
extern bool NoIdle;         // test mode: do not skip idle loops

extern u32 SkipT, SkipA;      // test mode: classes of instructions left to the interpreter

extern u8 CodeMain[0x400000 >> 6];      // 1 = compiled code was made from these 64 bytes
extern u8 CodeITCM[0x8000 >> 6];

void Reset(NDS* nds);                   // forget everything: new game, loaded state
void FlushData();                       // memory map or its timings have changed
void TimingsChanged();                  // the same, and compiled code may be affected
void InvalidateMain(u32 offset);
void InvalidateITCM(u32 offset);
void Compile(double budget_ms);         // between frames: build what became hot
void Stats(u32* out);

inline void WriteMain(u32 addr) { u32 a = addr & 0x3FFFFF; if (CodeMain[a >> 6]) InvalidateMain(a); }
inline void WriteITCM(u32 addr) { u32 a = addr & 0x7FFF; if (CodeITCM[a >> 6]) InvalidateITCM(a); }
}
}
#endif
