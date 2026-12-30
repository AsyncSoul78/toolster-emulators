// ARM9 -> WebAssembly recompiler for the browser build. GPL-3.0-or-later.
//
// A block is a straight run of instructions from an address the game jumped to. It becomes one wasm function
// (left) -> left, where left = processor cycles until the end of the time slice. Registers and flags live in wasm locals.
// Memory: a table of pages (RT/WT) gives a direct pointer for main RAM and TCM; everything else goes to the usual handlers.
// Instructions the translator does not know end the block, and the interpreter executes them.
// Timings are those of the interpreter; with Exact on, results are the same bit for bit (see the test script).
#include <emscripten.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "NDS.h"
#include "ARM.h"
#include "ARMInterpreter.h"
#include "WasmJit.h"

namespace melonDS::WasmJit
{

bool Enabled = true, Exact = false, NoIdle = false;
u32 SkipT = 0, SkipA = 0;      // test mode: classes of instructions left to the interpreter
u8 CodeMain[0x400000 >> 6];
u8 CodeITCM[0x8000 >> 6];

static NDS* nds;

// What a block leaves for the dispatcher.
static struct { s32 left; u32 stop; u32 dyn; u32 addr; u32 dc; u32 idle; } G;
enum { STOP_EVENT = 1, STOP_REDO = 2 };
enum { DYN_NONE, DYN_JUMP, DYN_JUMP_CDI };

// ---------------------------------------------------------------- pages
struct Page { u32 ptr; u8 t[4]; };          // ptr + address = host address, 0 = no direct access; t = cycles 8/16, 32, next 32
static Page RT[1 << 20], WT[1 << 20];
static std::vector<u32> filledR, filledW;
static u8 pageHasCode[(0x400000 + 0x8000) >> 12];

void FlushData()
{
    for (u32 p : filledR) RT[p] = {};
    for (u32 p : filledW) WT[p] = {};
    filledR.clear();
    filledW.clear();
}

static u32 plain(u32 page, bool write, bool& tcm)
{
    ARMv5& cpu = nds->ARM9;
    u32 addr = page << 12;
    if (!(cpu.PU_Map[page] & (write ? 2 : 1))) return 0;
    tcm = true;
    if (addr < cpu.ITCMSize)
    {
        if (write && pageHasCode[1024 + ((addr & 0x7FFF) >> 12)]) return 0;
        return (u32)&cpu.ITCM[addr & 0x7FFF] - addr;
    }
    if ((addr & cpu.DTCMMask) == cpu.DTCMBase) return (u32)&cpu.DTCM[addr & (DTCMPhysicalSize - 1)] - addr;
    tcm = false;
    if ((addr >> 24) == 2)
    {
        if (write && pageHasCode[(addr & 0x3FFFFF) >> 12]) return 0;
        return (u32)&nds->MainRAM[addr & nds->MainRAMMask] - addr;
    }
    return 0;
}

static void fill(u32 addr, bool write)
{
    if ((addr >> 24) > 2 && (addr & nds->ARM9.DTCMMask) != nds->ARM9.DTCMBase) return;
    u32 page = addr >> 12;
    Page& e = write ? WT[page] : RT[page];
    if (e.ptr) return;
    bool tcm;
    u32 p = plain(page, write, tcm);
    if (!p) return;
    u8* t = nds->ARM9.MemTimings[page];
    e.ptr = p;
    e.t[0] = tcm ? 1 : t[1];
    e.t[1] = tcm ? 1 : t[2];
    e.t[2] = tcm ? 1 : t[3];
    (write ? filledW : filledR).push_back(page);
}

static void dropWrite(u32 region, u32 page)     // compiled code appeared here: writes must be seen
{
    std::vector<u32> keep;
    for (u32 p : filledW)
    {
        u32 a = p << 12;
        bool hit = region == 0 ? (a >> 24) == 2 && ((a & 0x3FFFFF) >> 12) == page : (a < nds->ARM9.ITCMSize && ((a & 0x7FFF) >> 12) == page);
        if (hit) WT[p] = {}; else keep.push_back(p);
    }
    filledW.swap(keep);
}

// ---------------------------------------------------------------- handlers for everything that is not plain memory
enum { K8, K16, K32, K32S };

static u64 slowAt;
static inline void before(ARMv5& cpu, s32 left)
{
    nds->ARM9Timestamp = nds->ARM9Target - (s64)left;
    slowAt = nds->ARM9Timestamp;
    cpu.Cycles = 0;
    cpu.DataCycles = 0;
}
static inline void after(ARMv5& cpu, bool more)
{
    G.dc = cpu.DataCycles;
    G.left = (s32)(s64)(nds->ARM9Target - nds->ARM9Timestamp);
    u32 s = (cpu.Halted || cpu.IRQ) ? STOP_EVENT : 0;
    G.stop = more ? (G.stop | s) : s;
}

extern "C" EMSCRIPTEN_KEEPALIVE u32 jit_r(u32 addr, s32 left, u32 kind)
{
    ARMv5& cpu = nds->ARM9;
    if (kind != K32S && !(cpu.PU_Map[addr >> 12] & 1)) { G.stop = STOP_REDO; return 0; }
    before(cpu, left);
    u32 v = 0;
    switch (kind)
    {
    case K8: cpu.ARMv5::DataRead8(addr, &v); break;
    case K16: cpu.ARMv5::DataRead16(addr, &v); break;
    case K32: cpu.ARMv5::DataRead32(addr, &v); break;
    default: cpu.ARMv5::DataRead32S(addr, &v); break;
    }
    after(cpu, kind == K32S);
    fill(addr, false);
    return v;
}

extern "C" EMSCRIPTEN_KEEPALIVE void jit_w(u32 addr, u32 v, s32 left, u32 kind)
{
    ARMv5& cpu = nds->ARM9;
    if (kind != K32S && !(cpu.PU_Map[addr >> 12] & 2)) { G.stop = STOP_REDO; return; }
    before(cpu, left);
    if (kind >= K32 && addr - 0x04000320 < 0x384 && !(nds->ConsoleType == 1))
    {
        // The geometry engine: thousands of commands per frame.
        if (kind != K32 || !(addr & 3))
        {
            cpu.DataCycles = cpu.MemTimings[addr >> 12][kind];
            nds->GPU.GPU3D.Write32(addr & ~3, v);
            after(cpu, kind == K32S);
            return;
        }
    }
    switch (kind)
    {
    case K8: cpu.ARMv5::DataWrite8(addr, v); break;
    case K16: cpu.ARMv5::DataWrite16(addr, v); break;
    case K32: cpu.ARMv5::DataWrite32(addr, v); break;
    default: cpu.ARMv5::DataWrite32S(addr, v); break;
    }
    after(cpu, kind == K32S);
    fill(addr, true);
}

EM_JS(int, jit_install, (const u8* p, int n, int need), {
    try {
    if (wasmTable.length < need) wasmTable.grow(need - wasmTable.length);
    new WebAssembly.Instance(new WebAssembly.Module(HEAPU8.slice(p, p + n)), { e: { m: wasmMemory, t: wasmTable, r: wasmExports["jit_r"], w: wasmExports["jit_w"] } });
    return 1; } catch (e) { console.warn(e); return 0; }
});
EM_JS(int, jit_table, (), { return wasmTable.length; });
// Can one block hand over to the next without returning? (Chrome 112, Firefox 121, Safari 18.2; the others go through the dispatcher.)
EM_JS(int, jit_tail, (), { return WebAssembly.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 4, 1, 96, 0, 0, 3, 2, 1, 0, 10, 6, 1, 4, 0, 18, 0, 11])) ? 1 : 0; });
static int tail = -1;
EM_JS(void, jit_drop, (int i), { wasmTable.set(i, null); });

// ---------------------------------------------------------------- blocks
typedef s32 (*BlockFn)(s32);
struct Block { u32 pc; bool thumb; u32 fn; u32 from, to; int region; bool dead; };

// State of an entry point: < HOT - how many times it was entered; then one of these; >= FN - number of the function in the table.
enum : u32 { HOT = 24, QUEUED = 0xFFFE, INTERP = 0xFFFF, FN = 0x10000 };
struct EntryPage { u32 thumb[2048]; u32 arm[1024]; };
static EntryPage* mainPages[4096];      // the whole 0x02xxxxxx, mirrors have their own entries
static EntryPage* itcmPages[3][8];     // the three places games address the ITCM at: 0, 0x01000000, 0x01FF8000
static EntryPage* biosPage;
static std::vector<Block*> blocks;
static std::unordered_map<u32, std::vector<Block*>> byChunk;     // region << 28 | 64-byte chunk
static std::unordered_map<u32, u8> churn;
static std::vector<u32> queue;          // pc | thumb
static std::vector<u32> freeFn;
static u32 nextFn, stat[8];
#ifdef WASMJIT_STATS
static std::unordered_map<u32, u32> hist; static u32 loops_, cold_; static std::unordered_map<u32, u32> where_;
extern "C" EMSCRIPTEN_KEEPALIVE void jit_hist() { std::vector<std::pair<u32, u32>> v(hist.begin(), hist.end()); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; }); printf("dispatcher %u, cold instructions %u\n", loops_, cold_); for (size_t i = 0; i < v.size() && i < 24; i++) printf("%c %08X %u\n", v[i].first >> 31 && (v[i].first >> 16) == 0x8000 ? 'T' : 'A', v[i].first & 0x7FFFFFFF, v[i].second); for (auto& w : where_) if (w.second > 3000) printf("cold page %05X: %u\n", w.first, w.second); where_.clear(); hist.clear(); loops_ = cold_ = 0; }
#endif

static u32* entry(u32 pc, bool thumb)
{
    EntryPage** pp;
    if ((pc >> 24) == 2) pp = &mainPages[(pc >> 12) & 0xFFF];
    else if (pc < nds->ARM9.ITCMSize && pc < 0x02000000)
    {
        u32 base = pc >> 15;
        int n = base == 0 ? 0 : base == 0x01000000 >> 15 ? 1 : base == 0x01FF8000 >> 15 ? 2 : -1;
        pp = n < 0 ? nullptr : &itcmPages[n][(pc & 0x7FFF) >> 12];
    }
    else if (pc >= 0xFFFF0000 && pc < 0xFFFF1000) pp = &biosPage;
    else pp = nullptr;
    if (!pp) return nullptr;
    if (!*pp) *pp = (EntryPage*)calloc(1, sizeof(EntryPage));
    return thumb ? &(*pp)->thumb[(pc & 0xFFF) >> 1] : &(*pp)->arm[(pc & 0xFFF) >> 2];
}

static void drop(Block* b)
{
    if (b->dead) return;
    b->dead = true;
    stat[2]++;
    jit_drop(b->fn);
    freeFn.push_back(b->fn);
    u32* e = entry(b->pc, b->thumb);
    // Code that is rewritten again and again (loaders, unpackers) is not worth compiling.
    if (e) *e = ++churn[b->pc] > 6 ? INTERP : 0;
}

static void clearAll()
{
    for (Block* b : blocks) { if (!b->dead) { jit_drop(b->fn); freeFn.push_back(b->fn); } delete b; }
    blocks.clear();
    byChunk.clear();
    queue.clear();
    // The pages stay where they are: compiled code keeps addresses inside them.
    for (auto* p : mainPages) { if (p) memset(p, 0, sizeof(*p)); }
    for (auto& set : itcmPages) { for (auto* p : set) { if (p) memset(p, 0, sizeof(*p)); } }
    if (biosPage) memset(biosPage, 0, sizeof(*biosPage));
    memset(CodeMain, 0, sizeof(CodeMain));
    memset(CodeITCM, 0, sizeof(CodeITCM));
    memset(pageHasCode, 0, sizeof(pageHasCode));
    FlushData();
}

void Reset(NDS* n)
{
    nds = n;
    churn.clear();
    clearAll();
    memset(&G, 0, sizeof(G));
}

static void invalidate(int region, u32 chunk)
{
    auto it = byChunk.find((u32)region << 28 | chunk);
    if (it != byChunk.end())
    {
        for (Block* b : it->second) drop(b);
        byChunk.erase(it);
    }
    (region ? CodeITCM : CodeMain)[chunk] = 0;
    // Nothing compiled is left in this page: writes may be direct again.
    u8* map = region ? CodeITCM : CodeMain;
    u32 first = chunk & ~63;
    for (u32 i = first; i < first + 64; i++) { if (map[i]) return; }
    pageHasCode[(region ? 1024 : 0) + (chunk >> 6)] = 0;
}
void InvalidateMain(u32 offset) { invalidate(0, offset >> 6); }
void InvalidateITCM(u32 offset) { invalidate(1, offset >> 6); }

struct CodePage { u32 page; u8 t; };
static std::vector<CodePage> codePages;     // timings compiled blocks rely on
static u32 codeITCMSize;
void TimingsChanged()
{
    if (!nds) return;
    FlushData();
    bool same = codeITCMSize == nds->ARM9.ITCMSize;
    for (auto& c : codePages) { if (nds->ARM9.MemTimings[c.page][0] != c.t) { same = false; break; } }
    if (!same)
    {
        clearAll();
        codePages.clear();
        stat[3]++;
    }
}
static void relyOn(u32 page)
{
    for (auto& c : codePages) { if (c.page == page) return; }
    codePages.push_back({ page, nds->ARM9.MemTimings[page][0] });
}

// ---------------------------------------------------------------- wasm writer
struct Out
{
    std::vector<u8> b;
    void u8_(u8 v) { b.push_back(v); }
    void u(u32 v) { do { u8 c = v & 0x7F; v >>= 7; b.push_back(c | (v ? 0x80 : 0)); } while (v); }
    void s(s32 v) { for (;;) { u8 c = v & 0x7F; v >>= 7; if ((v == 0 && !(c & 0x40)) || (v == -1 && (c & 0x40))) { b.push_back(c); return; } b.push_back(c | 0x80); } }
    void str(const char* t) { u(strlen(t)); while (*t) b.push_back(*t++); }
    void vec(const Out& o) { u(o.b.size()); b.insert(b.end(), o.b.begin(), o.b.end()); }
};
enum : u8
{
    BLOCK = 0x02, LOOP = 0x03, IF = 0x04, ELSE = 0x05, END = 0x0B, BR = 0x0C, BR_IF = 0x0D, CALL = 0x10, SELECT = 0x1B, GET = 0x20, SET = 0x21, TEE = 0x22,
    LD32 = 0x28, LD8S = 0x2C, LD8U = 0x2D, LD16S = 0x2E, LD16U = 0x2F, ST32 = 0x36, ST8 = 0x3A, ST16 = 0x3B, I32 = 0x41, I64 = 0x42,
    EQZ = 0x45, EQ = 0x46, NE = 0x47, LTS = 0x48, LTU = 0x49, GTS = 0x4A, GTU = 0x4B, LES = 0x4C, GES = 0x4E, GEU = 0x4F, CLZ = 0x67, ADD = 0x6A, SUB = 0x6B, MUL = 0x6C,
    AND = 0x71, OR = 0x72, XOR = 0x73, SHL = 0x74, SHRS = 0x75, SHRU = 0x76, ROTR = 0x78, ADD64 = 0x7C, MUL64 = 0x7E, OR64 = 0x84, SHL64 = 0x86, SHRS64 = 0x87, SHRU64 = 0x88,
    WRAP = 0xA7, EXTS = 0xAC, EXTU = 0xAD, EXT8 = 0xC0, EXT16 = 0xC1
};
// locals: 0 left, 1-15 R0-R14, then
enum { L_LEFT = 0, L_N = 16, L_Z, L_C, L_V, L_A, L_B, L_R, L_ADR, L_VAL, L_DC, L_E, L_P, L_PC, L_STOP, L_T, L_S, L_NEXT, L_PREV, L_COUNT32 = L_PREV + 12, L_64 = L_COUNT32, L_64B };

struct Maker
{
    ARMv5& cpu;
    Out o;
    u32 start;              // address of the first instruction
    bool thumb, ok = true, ended = false, loops = false, hasStore = false, selfJump = false;
    u32 pc = 0, r15 = 0, in = 0;
    u32 used = 0, wrote = 0;    // registers
    bool flags = false;
    int depth = 0;          // open wasm blocks inside the loop
    s32 pend = 0;           // cycles counted at compile time and not yet taken from left
    s32 numC = 0;           // cycles of the instruction fetch
    u32 region9;            // RegionCodeCycles
    bool scan;              // first pass: only find out what is used

    Maker(u32 pc_, bool t) : cpu(nds->ARM9), start(pc_), thumb(t) { region9 = cpu.MemTimings[pc_ >> 12][0]; }

    void op(u8 c) { o.u8_(c); }
    void c(s32 v) { op(I32); o.s(v); }
    void get(u32 l) { op(GET); o.u(l); }
    void set(u32 l) { op(SET); o.u(l); }
    void tee(u32 l) { op(TEE); o.u(l); }
    void mem(u8 code, u32 offset) { op(code); o.u(0); o.u(offset); }
    void loadG(void* p) { c(0); mem(LD32, (u32)p); }
    void iff() { op(IF); op(0x40); depth++; }
    void els() { op(ELSE); }
    void end() { op(END); depth--; }

    void reg(u32 r) { if (r == 15) c(r15); else { used |= 1 << r; get(1 + r); } }
    void setReg(u32 r) { used |= 1 << r; wrote |= 1 << r; set(1 + r); }

    s32 fetchCycles(u32 addr, bool branch, u32 region)
    {
        if (addr < cpu.ITCMSize) return 1;
        if (region == 0xFF) return (branch || !(addr & 0x1F)) ? 3 : 1;
        return region;
    }
    static bool codeAt(u32 addr, u32& v)
    {
        ARMv5& cpu = nds->ARM9;
        addr &= ~3;
        if (addr < cpu.ITCMSize) { v = *(u32*)&cpu.ITCM[addr & 0x7FFF]; return true; }
        if ((addr >> 24) == 2) { v = *(u32*)&nds->MainRAM[addr & nds->MainRAMMask]; return true; }
        if (addr >= 0xFFFF0000 && addr < 0xFFFF1000) { v = *(u32*)&nds->GetARM9BIOS()[addr & 0xFFF]; return true; }
        return false;
    }

    // ---- leaving the block. The registers are stored in one place, at the end of the function.
    void takePend() { if (pend) { get(L_LEFT); c(pend); op(SUB); set(L_LEFT); } }
    void leave(u32 to, s32 extra = 0, bool chain = false)      // to: address of the next instruction, the same mode; chain: nothing to look at in between
    {
        if (tail > 0) { c(chain ? (u32)entry(to, thumb) : 0); set(L_NEXT); }
        s32 all = pend + extra;
        if (all) { get(L_LEFT); c(all); op(SUB); set(L_LEFT); }
        c(to + (thumb ? 2 : 4));
        set(L_PC);
        op(BR); o.u(depth + (loops ? 1 : 0));
    }
    void leaveJump(u32 kind)                // the address is in L_VAL; the dispatcher does the rest
    {
        takePend();
        if (tail > 0) { c(0); set(L_NEXT); }
        c(0); get(L_VAL); mem(ST32, (u32)&G.addr);
        c(0); c(kind); mem(ST32, (u32)&G.dyn);
        if (kind == DYN_JUMP_CDI) { c(0); get(L_DC); mem(ST32, (u32)&G.dc); }
        c(r15);
        set(L_PC);
        op(BR); o.u(depth + (loops ? 1 : 0));
    }
    // Cycles and conditions of a jump to a known address of the same mode.
    bool target(u32 to, s32& cyc)
    {
        if ((to >> 24) != (r15 >> 24)) return false;
        if (!(cpu.PU_PrivMap[to >> 12] & 4) || !(cpu.PU_UserMap[to >> 12] & 4)) return false;
        u32 rg = cpu.MemTimings[to >> 12][0];
        if (rg != region9) return false;
        if (thumb) cyc = (to & 2) ? fetchCycles(to - 2, true, rg) + fetchCycles(to + 2, false, rg) : fetchCycles(to, true, rg);
        else cyc = fetchCycles(to, true, rg) + fetchCycles(to + 4, false, rg);
        return true;
    }
    void jump(u32 to, bool link = false, s32 back = 0)
    {
        s32 cyc;
        if (!target(to, cyc)) { c(thumb ? to | 1 : to); set(L_VAL); leaveJump(DYN_JUMP); return; }
        bool idle = !link && back < 0 && back >= -40 && !NoIdle;
        if (to == start && !link)
        {
            selfJump = true;
            if (loops)
            {
                get(L_LEFT); c(pend + cyc); op(SUB); set(L_LEFT);
                if (idle && !hasStoreAll)
                {
                    // Nothing was stored and nothing has changed since the previous round: the game is waiting.
                    int n = 0;
                    c(0);
                    for (int r = 0; r < 15 && n < 8; r++) { if (wroteAll & (1 << r)) { get(1 + r); get(L_PREV + n); op(XOR); op(OR); n++; } }
                    if (flagsAll) { for (int f = 0; f < 4; f++) { get(L_N + f); get(L_PREV + 8 + f); op(XOR); op(OR); } }
                    op(EQZ);
                    iff();
                    get(L_LEFT); c(0); get(L_LEFT); c(0); op(LTS); op(SELECT); set(L_LEFT);
                    end();
                }
                get(L_LEFT); c(0); op(GTS);
                op(BR_IF); o.u(depth);
                s32 p = pend;
                pend = 0;
                leave(to);
                pend = p;
                return;
            }
        }
        else if (idle) { c(0); c(r15); mem(ST32, (u32)&G.idle); }
        leave(to, cyc, !idle || to == start);
    }

    // ---- flags. N: bit 31 of L_N. Z: L_Z is zero. C: 0 or 1. V: bit 31 of L_V.
    void nz() { flags = true; tee(L_N); set(L_Z); }          // value on the stack
    void cond(u32 cc)
    {
        flags = true;
        switch (cc)
        {
        case 0: get(L_Z); op(EQZ); break;
        case 1: get(L_Z); c(0); op(NE); break;
        case 2: get(L_C); break;
        case 3: get(L_C); op(EQZ); break;
        case 4: get(L_N); c(0); op(LTS); break;
        case 5: get(L_N); c(0); op(GES); break;
        case 6: get(L_V); c(0); op(LTS); break;
        case 7: get(L_V); c(0); op(GES); break;
        case 8: get(L_Z); c(0); op(NE); get(L_C); op(AND); break;
        case 9: get(L_Z); op(EQZ); get(L_C); op(EQZ); op(OR); break;
        case 10: get(L_N); get(L_V); op(XOR); c(0); op(GES); break;
        case 11: get(L_N); get(L_V); op(XOR); c(0); op(LTS); break;
        case 12: get(L_Z); c(0); op(NE); get(L_N); get(L_V); op(XOR); c(0); op(GES); op(AND); break;
        case 13: get(L_Z); op(EQZ); get(L_N); get(L_V); op(XOR); c(0); op(LTS); op(OR); break;
        default: ok = false;
        }
    }
    void addFlags(u32 b)    // L_A + local b = L_R, no carry in
    {
        get(L_R); nz();
        get(L_R); get(L_A); op(LTU); set(L_C);
        get(L_A); get(L_R); op(XOR); get(b); get(L_R); op(XOR); op(AND); set(L_V);
    }
    void subFlags()         // L_A - L_B = L_R
    {
        get(L_R); nz();
        get(L_A); get(L_B); op(GEU); set(L_C);
        get(L_A); get(L_B); op(XOR); get(L_A); get(L_R); op(XOR); op(AND); set(L_V);
    }
    // The arithmetic of both instruction sets: L_A op L_B -> L_R. kind as in ARM data processing (2 SUB 3 RSB 4 ADD 5 ADC 6 SBC 7 RSC).
    void arith(u32 kind, bool s)
    {
        if (kind == 3 || kind == 7) { get(L_A); set(L_T); get(L_B); set(L_A); get(L_T); set(L_B); kind = kind == 3 ? 2 : 6; }
        switch (kind)
        {
        case 2: get(L_A); get(L_B); op(SUB); set(L_R); if (s) subFlags(); break;
        case 4: get(L_A); get(L_B); op(ADD); set(L_R); if (s) addFlags(L_B); break;
        default:
            flags = true;
            if (kind == 6) { get(L_B); c(-1); op(XOR); set(L_B); }
            get(L_A); get(L_B); op(ADD); get(L_C); op(ADD); set(L_R);
            if (s)
            {
                get(L_A); op(EXTU); get(L_B); op(EXTU); op(ADD64); get(L_C); op(EXTU); op(ADD64); op(I64); o.s(32); op(SHRU64); op(WRAP); set(L_C);
                get(L_R); nz();
                get(L_A); get(L_R); op(XOR); get(L_B); get(L_R); op(XOR); op(AND); set(L_V);
            }
        }
    }
    // L_B shifted by a constant. type 0 LSL 1 LSR 2 ASR 3 ROR; the number as in the instruction.
    void shiftImm(u32 type, u32 n, bool s)
    {
        if (s) flags = true;
        if (type == 0)
        {
            if (!n) return;
            if (s) { get(L_B); c(32 - n); op(SHRU); c(1); op(AND); set(L_C); }
            get(L_B); c(n); op(SHL); set(L_B);
        }
        else if (type == 3 && !n)
        {
            flags = true;
            get(L_B); c(1); op(AND); set(L_T);
            get(L_B); c(1); op(SHRU); get(L_C); c(31); op(SHL); op(OR); set(L_B);
            if (s) { get(L_T); set(L_C); }
        }
        else
        {
            if (s) { get(L_B); c(n ? n - 1 : 31); op(SHRU); c(1); op(AND); set(L_C); }
            if (type == 1) { if (n) { get(L_B); c(n); op(SHRU); } else c(0); }
            else if (type == 2) { get(L_B); c(n ? n : 31); op(SHRS); }
            else { get(L_B); c(n); op(ROTR); }
            set(L_B);
        }
    }
    // L_B shifted by L_S (0-255).
    void shiftReg(u32 type, bool s)
    {
        if (s)
        {
            flags = true;
            get(L_S); iff();
            if (type == 3) { get(L_B); get(L_S); c(1); op(SUB); op(SHRU); c(1); op(AND); set(L_C); }
            else
            {
                // bit that falls out last: for LSL bit 32 - s, else bit s - 1; past the end 0, for ASR the sign
                get(L_S); c(32); op(GTU); iff();
                if (type == 2) { get(L_B); c(31); op(SHRU); } else c(0);
                set(L_C);
                els();
                get(L_B);
                if (type == 0) { c(32); get(L_S); op(SUB); } else { get(L_S); c(1); op(SUB); }
                op(SHRU); c(1); op(AND); set(L_C);
                end();
            }
            end();
        }
        if (type == 3) { get(L_B); get(L_S); op(ROTR); set(L_B); return; }
        if (type == 2) { get(L_B); get(L_S); c(31); get(L_S); c(31); op(LTU); op(SELECT); op(SHRS); set(L_B); return; }
        get(L_B); get(L_S); op(type == 0 ? SHL : SHRU); c(0); get(L_S); c(32); op(LTU); op(SELECT); set(L_B);
    }

    // ---- memory. The address is in L_ADR; cycles of the data go to L_DC.
    void slowLeft() { get(L_LEFT); if (pend) { c(pend); op(SUB); } }
    void slowDone(bool more)
    {
        loadG(&G.left); if (pend) { c(pend); op(ADD); } set(L_LEFT);
        if (more) get(L_DC);
        loadG(&G.dc);
        if (more) op(ADD);
        set(L_DC);
        loadG(&G.stop); tee(L_STOP);
        if (!more)
        {
            // no right to touch this memory: the interpreter repeats the instruction and raises the exception
            c(STOP_REDO); op(EQ); iff(); leave(pc); end();
        }
        else { set(L_T); }
    }
    void page(Page* table) { get(L_ADR); c(12); op(SHRU); c(3); op(SHL); tee(L_E); mem(LD32, (u32)table); tee(L_P); }
    void read(u32 kind, u8 load)            // -> L_VAL
    {
        page(RT);
        iff();
        get(L_P); get(L_ADR);
        if (kind == K16) { c(~1); op(AND); } else if (kind == K32) { c(~3); op(AND); }
        op(ADD); mem(load, 0); set(L_VAL);
        get(L_E); mem(LD8U, (u32)RT + 4 + (kind == K32 ? 1 : 0)); set(L_DC);
        els();
        get(L_ADR); slowLeft(); c(kind); op(CALL); o.u(0);
        if (load == LD8S) op(EXT8); else if (load == LD16S) op(EXT16);
        set(L_VAL);
        slowDone(false);
        end();
        mayStop = true;
    }
    void write(u32 kind)                    // <- L_VAL
    {
        hasStore = true;
        page(WT);
        iff();
        get(L_P); get(L_ADR);
        if (kind == K16) { c(~1); op(AND); } else if (kind == K32) { c(~3); op(AND); }
        op(ADD); get(L_VAL); mem(kind == K8 ? ST8 : kind == K16 ? ST16 : ST32, 0);
        get(L_E); mem(LD8U, (u32)WT + 4 + (kind == K32 ? 1 : 0)); set(L_DC);
        els();
        get(L_ADR); get(L_VAL); slowLeft(); c(kind); op(CALL); o.u(1);
        slowDone(false);
        end();
        mayStop = true;
    }
    // Several words in a row from L_ADR. The base register is not changed here. vals: registers in order.
    void many(bool load, u32 list)
    {
        int n = __builtin_popcount(list), i = 0;
        if (!load) hasStore = true;
        Page* table = load ? RT : WT;
        // all of them in one page?
        get(L_ADR); get(L_ADR); c((n - 1) * 4); op(ADD); op(XOR); c(12); op(SHRU); op(EQZ);
        page(table); c(0); op(NE); op(AND);
        iff();
        get(L_P); get(L_ADR); c(~3); op(AND); op(ADD); set(L_P);
        for (int r = 0; r < 16; r++)
        {
            if (!(list & (1 << r))) continue;
            get(L_P);
            if (load) { mem(LD32, i * 4); if (r == 15) set(L_VAL); else setReg(r); }
            else { reg(r); mem(ST32, i * 4); }
            i++;
        }
        get(L_E); mem(LD8U, (u32)table + 5);
        if (n > 1) { get(L_E); mem(LD8U, (u32)table + 6); if (n > 2) { c(n - 1); op(MUL); } op(ADD); }
        set(L_DC);
        els();
        i = 0;
        for (int r = 0; r < 16; r++)
        {
            if (!(list & (1 << r))) continue;
            get(L_ADR); if (i) { c(i * 4); op(ADD); }
            if (!load) reg(r);
            slowLeft(); c(i ? K32S : K32); op(CALL); o.u(load ? 0 : 1);
            if (load) { set(L_T); slowDoneKeep(i > 0); get(L_T); if (r == 15) set(L_VAL); else setReg(r); }
            else slowDone(i > 0);
            i++;
        }
        end();
        mayStop = true;
    }
    void slowDoneKeep(bool more)        // the same as slowDone, but L_T survives
    {
        loadG(&G.left); if (pend) { c(pend); op(ADD); } set(L_LEFT);
        if (more) get(L_DC);
        loadG(&G.dc);
        if (more) op(ADD);
        set(L_DC);
        loadG(&G.stop); set(L_STOP);
        if (!more) { get(L_STOP); c(STOP_REDO); op(EQ); iff(); leave(pc); end(); }
    }
    bool mayStop = false;
    void dataCycles()                   // AddCycles_CD / CDI
    {
        // max(numC + numD - 6, max(numC, numD))
        get(L_LEFT);
        if (numC <= 1) get(L_DC);
        else { get(L_DC); c(numC); get(L_DC); c(numC); op(GTS); op(SELECT); }
        if (numC > 6)
        {
            set(L_T);
            get(L_DC); c(numC - 6); op(ADD); get(L_T); get(L_DC); c(numC - 6); op(ADD); get(L_T); op(GTS); op(SELECT);
        }
        op(SUB); set(L_LEFT);
    }
    // An interrupt or a halt after touching a device: the block ends right after this instruction.
    void stopCheck()
    {
        if (!mayStop) return;
        mayStop = false;
        get(L_STOP); iff(); leave(pc + (thumb ? 2 : 4)); end();
    }

    u32 wroteAll = 0;
    bool hasStoreAll = false, flagsAll = false;

    // ---------------------------------------------------------------- one Thumb instruction; false - unknown
    void aluT(u32 rd, u32 kind, bool store = true)      // L_A, L_B are ready
    {
        arith(kind, true);
        if (store) { get(L_R); setReg(rd); }
        pend += numC;
    }
    bool thumbOne()
    {
        u32 rd = in & 7, rs = (in >> 3) & 7, rn = (in >> 6) & 7, r8 = (in >> 8) & 7, imm8 = in & 0xFF, k;
        switch (in >> 11)
        {
        case 0: case 1: case 2:
            reg(rs); set(L_B);
            shiftImm(in >> 11, (in >> 6) & 31, true);
            get(L_B); setReg(rd); get(L_B); nz();
            pend += numC;
            return true;
        case 3:
            reg(rs); set(L_A);
            if (in & (1 << 10)) c(rn); else reg(rn);
            set(L_B);
            aluT(rd, (in & (1 << 9)) ? 2 : 4);
            return true;
        case 4:
            c(imm8); setReg(r8); c(imm8); nz();
            pend += numC;
            return true;
        case 5: reg(r8); set(L_A); c(imm8); set(L_B); aluT(0, 2, false); return true;
        case 6: reg(r8); set(L_A); c(imm8); set(L_B); aluT(r8, 4); return true;
        case 7: reg(r8); set(L_A); c(imm8); set(L_B); aluT(r8, 2); return true;
        case 8:
            if (in & (1 << 10)) return hireg();
            k = (in >> 6) & 15;
            switch (k)
            {
            case 0: case 1: case 8: case 12: case 14: case 15:
                if (k != 15) reg(rd);
                reg(rs);
                if (k >= 14) { c(-1); op(XOR); }
                if (k == 1) op(XOR); else if (k == 12) op(OR); else if (k != 15) op(AND);
                tee(L_R); nz();
                if (k != 8) { get(L_R); setReg(rd); }
                pend += numC;
                return true;
            case 2: case 3: case 4: case 7:
                reg(rd); set(L_B); reg(rs); c(0xFF); op(AND); set(L_S);
                shiftReg(k == 7 ? 3 : k - 2, true);
                get(L_B); setReg(rd); get(L_B); nz();
                pend += numC + 1;
                return true;
            case 5: case 6: reg(rd); set(L_A); reg(rs); set(L_B); aluT(rd, k); return true;
            case 9: c(0); set(L_A); reg(rs); set(L_B); aluT(rd, 2); return true;
            case 10: reg(rd); set(L_A); reg(rs); set(L_B); aluT(0, 2, false); return true;
            case 11: reg(rd); set(L_A); reg(rs); set(L_B); aluT(0, 4, false); return true;
            case 13: reg(rd); reg(rs); op(MUL); tee(L_R); nz(); get(L_R); setReg(rd); pend += numC + 3; return true;
            }
            return false;
        case 9:
            c((r15 & ~2) + (imm8 << 2)); set(L_ADR); read(K32, LD32); get(L_VAL); setReg(r8); dataCycles();
            return true;
        case 10: case 11:
            reg(rs); reg(rn); op(ADD); set(L_ADR);
            switch ((in >> 9) & 7)
            {
            case 0: return storeOne(rd, K32);
            case 1: return storeOne(rd, K16);
            case 2: return storeOne(rd, K8);
            case 3: return loadOne(rd, K8, LD8S);
            case 4: return loadOne(rd, K32, LD32);
            case 5: return loadOne(rd, K16, LD16U);
            case 6: return loadOne(rd, K8, LD8U);
            default: return loadOne(rd, K16, LD16S);
            }
        case 12: offs(rs, ((in >> 6) & 31) << 2); return storeOne(rd, K32);
        case 13: offs(rs, ((in >> 6) & 31) << 2); return loadOne(rd, K32, LD32);
        case 14: offs(rs, (in >> 6) & 31); return storeOne(rd, K8);
        case 15: offs(rs, (in >> 6) & 31); return loadOne(rd, K8, LD8U);
        case 16: offs(rs, ((in >> 6) & 31) << 1); return storeOne(rd, K16);
        case 17: offs(rs, ((in >> 6) & 31) << 1); return loadOne(rd, K16, LD16U);
        case 18: offs(13, imm8 << 2); return storeOne(r8, K32);
        case 19: offs(13, imm8 << 2); read(K32, LD32); get(L_VAL); setReg(r8); dataCycles(); return true;
        case 20: c((r15 & ~2) + (imm8 << 2)); setReg(r8); pend += numC; return true;
        case 21: reg(13); c(imm8 << 2); op(ADD); setReg(r8); pend += numC; return true;
        case 22: case 23:
            if ((in & 0xFF00) == 0xB000)
            {
                reg(13); c((in & 0x80) ? -(s32)((in & 0x7F) << 2) : (in & 0x7F) << 2); op(ADD); setReg(13);
                pend += numC;
                return true;
            }
            if ((in & 0x0600) == 0x0400)
            {
                bool load = in & 0x0800;
                u32 list = imm8 | ((in & 0x100) ? (load ? 1 << 15 : 1 << 14) : 0);
                int n = __builtin_popcount(list);
                if (!n) return false;
                reg(13);
                if (!load) { c(n * 4); op(SUB); }
                set(L_ADR);
                many(load, list);
                get(L_ADR); if (load) { c(n * 4); op(ADD); }
                setReg(13);
                if (list & (1 << 15)) { leaveJump(DYN_JUMP_CDI); ended = true; return true; }
                dataCycles();
                return true;
            }
            return false;
        case 24: case 25:
            if (!imm8) return false;
            {
                bool load = (in >> 11) == 25;
                reg(r8); set(L_ADR);
                many(load, imm8);
                if (!load || !(imm8 & (1 << r8))) { get(L_ADR); c(__builtin_popcount(imm8) * 4); op(ADD); setReg(r8); }
                dataCycles();
            }
            return true;
        case 26: case 27:
            k = (in >> 8) & 15;
            if (k >= 14) return false;
            {
                s32 off = (s32)(in << 24) >> 23;
                cond(k); iff(); jump(r15 + off, false, off); end();
                pend += numC;
            }
            return true;
        case 28:
            {
                s32 off = (s32)((in & 0x7FF) << 21) >> 20;
                jump(r15 + off, false, off);
                ended = true;
            }
            return true;
        case 30:
            {
                u32 next;
                if (!codeAt(pc + 2, next)) return false;
                next = ((pc + 2) & 2) ? next >> 16 : next & 0xFFFF;
                u32 lr = r15 + ((s32)((in & 0x7FF) << 21) >> 9);
                if ((next >> 11) != 31 && (next >> 11) != 29) { c(lr); setReg(14); pend += numC; return true; }
                if ((next >> 11) == 29 && (next & 1)) return false;
                if (Exact)      // the slice may end between the two halves
                {
                    c(lr); setReg(14); pend += numC;
                    return true;
                }
                pend += numC;
                pc += 2; r15 += 2; count++;
                u32 to = lr + ((next & 0x7FF) << 1);
                c((r15 - 2) | 1); setReg(14);
                if ((next >> 11) == 31) jump(to, true); else { c(to & ~1); set(L_VAL); leaveJump(DYN_JUMP); }
                ended = true;
            }
            return true;
        case 29: case 31:
            if ((in >> 11) == 29 && (in & 1)) return false;
            reg(14); c((in & 0x7FF) << 1); op(ADD);
            if ((in >> 11) == 31) { c(1); op(OR); } else { c(~1); op(AND); }
            set(L_VAL);
            c((r15 - 2) | 1); setReg(14);
            leaveJump(DYN_JUMP);
            ended = true;
            return true;
        }
        return false;
    }
    bool hireg()
    {
        u32 rd = (in & 7) | ((in >> 4) & 8), rs = (in >> 3) & 15;
        if (in == 0x46E4) return false;
        switch ((in >> 8) & 3)
        {
        case 0:
            reg(rd); reg(rs); op(ADD);
            break;
        case 1: reg(rd); set(L_A); reg(rs); set(L_B); aluT(0, 2, false); return true;
        case 2: reg(rs); break;
        case 3:
            reg(rs); set(L_VAL);
            if (in & 0x80) { c(r15 - 1); setReg(14); }
            leaveJump(DYN_JUMP);
            ended = true;
            return true;
        }
        pend += numC;
        if (rd == 15) { c(1); op(OR); set(L_VAL); leaveJump(DYN_JUMP); ended = true; } else setReg(rd);
        return true;
    }
    void offs(u32 r, u32 off) { reg(r); if (off) { c(off); op(ADD); } set(L_ADR); }
    bool storeOne(u32 r, u32 kind) { reg(r); set(L_VAL); write(kind); dataCycles(); return true; }
    bool loadOne(u32 r, u32 kind, u8 load)
    {
        read(kind, load);
        get(L_VAL);
        if (kind == K32) { get(L_ADR); c(3); op(SHL); op(ROTR); }       // the shift counts modulo 32
        setReg(r);
        dataCycles();
        return true;
    }

    // ---------------------------------------------------------------- one ARM instruction
    bool armOne()
    {
        u32 cc = in >> 28;
        if (cc == 15) return false;
        if (cc == 14) return armBody();
        // both ways: executed and skipped
        s32 p = pend;
        cond(cc);
        iff();
        bool r = armBody();
        if (!r) return false;
        if (!ended)
        {
            s32 d = pend - p;
            if (d != numC) { get(L_LEFT); c(d - numC); op(SUB); set(L_LEFT); }
            stopCheckAt(p + numC);
        }
        end();
        ended = false;
        pend = p + numC;
        return true;
    }
    void stopCheckAt(s32 p) { s32 keep = pend; pend = p; stopCheck(); pend = keep; }

    bool armBody()
    {
        u32 rn = (in >> 16) & 15, rd = (in >> 12) & 15, rs = (in >> 8) & 15, rm = in & 15;
        switch ((in >> 25) & 7)
        {
        case 0:
            if ((in & 0x90) == 0x90) return armExtra(rn, rd, rs, rm);
            if ((in & 0x01900000) == 0x01000000) return armMisc(rn, rd, rs, rm);
            return armData(rn, rd, rs, rm);
        case 1:
            if ((in & 0x01900000) == 0x01000000) return false;
            return armData(rn, rd, rs, rm);
        case 3:
            if (in & 0x10) return false;
            [[fallthrough]];
        case 2: return armWord(rn, rd, rm);
        case 4: return armMany(rn);
        case 5:
            {
                s32 off = (s32)(in << 8) >> 6;
                bool link = in & (1 << 24);
                if (link) { c(r15 - 4); setReg(14); }
                jump(r15 + off, link, off);
                ended = true;
            }
            return true;
        }
        return false;
    }
    bool armData(u32 rn, u32 rd, u32 rs, u32 rm)
    {
        u32 k = (in >> 21) & 15;
        bool s = in & (1 << 20), test = (k & 12) == 8, logic = k < 2 || k == 8 || k == 9 || k >= 12;
        if (rd == 15 && s && !test) return false;
        if (in == 0xE1A0C00C) return false;                     // debug message
        if ((in & 0x0FF000F0) == 0x003000A0) return false;      // the interpreter has its own reading of this one
        s32 extra = 0;
        if (in & (1 << 25))
        {
            u32 rot = (in >> 7) & 0x1E, v = in & 0xFF;
            v = rot ? (v >> rot) | (v << (32 - rot)) : v;
            c(v); set(L_B);
            if (s && logic && rot) { flags = true; c(v >> 31); set(L_C); }
        }
        else if (in & 0x10)
        {
            if (rm == 15) c(r15 + 4); else reg(rm);
            set(L_B);
            reg(rs); c(0xFF); op(AND); set(L_S);
            shiftReg((in >> 5) & 3, s && logic);
            extra = 1;
        }
        else
        {
            reg(rm); set(L_B);
            shiftImm((in >> 5) & 3, (in >> 7) & 31, s && logic);
        }
        if (logic)
        {
            if (k != 13 && k != 15) reg(rn);
            get(L_B);
            if (k >= 14) { c(-1); op(XOR); }
            if (k == 0 || k == 8 || k == 14) op(AND); else if (k == 1 || k == 9) op(XOR); else if (k == 12) op(OR);
            set(L_R);
            if (s) { get(L_R); nz(); }
        }
        else { reg(rn); set(L_A); arith(k == 10 ? 2 : k == 11 ? 4 : k, s); }
        pend += numC + extra;
        if (test) return true;
        get(L_R);
        if (rd == 15) { c(~1); op(AND); set(L_VAL); leaveJump(DYN_JUMP); ended = true; } else setReg(rd);
        return true;
    }
    void half(u32 r, bool top) { reg(r); if (top) { c(16); op(SHRS); } else op(EXT16); }
    void addQ()     // L_A + L_B -> L_R, overflow sets Q
    {
        get(L_A); get(L_B); op(ADD); set(L_R);
        c(0); c(0); mem(LD32, (u32)&cpu.CPSR);
        get(L_A); get(L_R); op(XOR); get(L_B); get(L_R); op(XOR); op(AND); c(31); op(SHRU); c(27); op(SHL); op(OR);
        mem(ST32, (u32)&cpu.CPSR);
    }
    bool armMisc(u32 rn, u32 rd, u32 rs, u32 rm)
    {
        u32 k = (in >> 21) & 3;
        if ((in & 0x0FFFFFF0) == 0x012FFF10 || (in & 0x0FFFFFF0) == 0x012FFF30)
        {
            reg(rm); set(L_VAL);
            if (in & 0x20) { c(r15 - 4); setReg(14); }
            leaveJump(DYN_JUMP);
            ended = true;
            return true;
        }
        if ((in & 0x0FF000F0) == 0x01600010)
        {
            if (rd == 15 || rm == 15) return false;
            reg(rm); op(CLZ); setReg(rd);
            pend += numC;
            return true;
        }
        if ((in & 0x90) != 0x80 || rn == 15 || rd == 15 || rs == 15 || rm == 15) return false;
        // signed 16-bit multiplications; here rn is the destination
        if (k == 1)
        {
            reg(rm); op(EXTS); half(rs, in & 0x40); op(EXTS); op(MUL64); op(I64); o.s(16); op(SHRS64); op(WRAP);
            if (in & 0x20) { setReg(rn); }
            else { set(L_A); reg(rd); set(L_B); addQ(); get(L_R); setReg(rn); }
            pend += numC;
            return true;
        }
        half(rm, in & 0x20); half(rs, in & 0x40); op(MUL);
        if (k == 3) { setReg(rn); pend += numC; return true; }
        if (k == 0) { set(L_A); reg(rd); set(L_B); addQ(); get(L_R); setReg(rn); pend += numC; return true; }
        op(EXTS); pair(rn, rd); op(ADD64); unpair(rn, rd);
        pend += numC + 1;
        return true;
    }
    void pair(u32 hi, u32 lo) { reg(hi); op(EXTU); op(I64); o.s(32); op(SHL64); reg(lo); op(EXTU); op(OR64); }
    void unpair(u32 hi, u32 lo)
    {
        op(TEE); o.u(L_64); op(WRAP); setReg(lo);
        op(GET); o.u(L_64); op(I64); o.s(32); op(SHRU64); op(WRAP); setReg(hi);
    }
    bool armExtra(u32 rn, u32 rd, u32 rs, u32 rm)
    {
        u32 sh = (in >> 5) & 3;
        bool s = in & (1 << 20);
        if (!sh)
        {
            if (in & (1 << 24)) return false;       // SWP
            u32 k = (in >> 21) & 7;
            if (rn == 15 || rs == 15 || rm == 15) return false;
            if (k < 2)
            {
                reg(rm); reg(rs); op(MUL);
                if (k == 1) { reg(rd); op(ADD); }
                set(L_R);
                get(L_R); setReg(rn);
                if (s) { get(L_R); nz(); }
            }
            else if (k >= 4)
            {
                if (rd == 15 || rd == rn) return false;
                u8 ext = k >= 6 ? EXTS : EXTU;
                reg(rm); op(ext); reg(rs); op(ext); op(MUL64);
                if (k & 1) { pair(rn, rd); op(ADD64); }
                unpair(rn, rd);
                if (s) { flags = true; reg(rn); set(L_N); reg(rn); reg(rd); op(OR); set(L_Z); }
            }
            else return false;
            pend += numC + (s ? 3 : 1);
            return true;
        }
        bool pre = in & (1 << 24), up = in & (1 << 23), wb = !pre || (in & (1 << 21));
        bool dbl = !s && sh >= 2;
        if (rd == 15 || (rn == 15 && wb)) return false;
        if (dbl && ((rd & 1) || rd == 14 || (wb && (rn == rd || rn == rd + 1)))) return false;
        if (!s && wb && rn == rd && !dbl && !pre) { /* the old value is stored, then the base moves: the order below */ }
        // L_A: the new base
        reg(rn);
        if (in & (1 << 22)) { u32 off = (in & 15) | ((in >> 4) & 0xF0); c(up ? off : -(s32)off); op(ADD); }
        else { if (rm == 15) return false; reg(rm); op(up ? ADD : SUB); }
        set(L_A);
        if (pre) get(L_A); else reg(rn);
        set(L_ADR);
        if (dbl)
        {
            u32 list = 3 << rd;
            many(sh == 2, list);
            if (wb) { get(L_A); setReg(rn); }
        }
        else if (s)
        {
            read(sh == 2 ? K8 : K16, sh == 1 ? LD16U : sh == 2 ? LD8S : LD16S);
            if (wb) { get(L_A); setReg(rn); }
            get(L_VAL); setReg(rd);
        }
        else
        {
            reg(rd); set(L_VAL); write(K16);
            if (wb) { get(L_A); setReg(rn); }
        }
        dataCycles();
        return true;
    }
    bool armWord(u32 rn, u32 rd, u32 rm)
    {
        bool pre = in & (1 << 24), up = in & (1 << 23), byte = in & (1 << 22), wb = !pre || (in & (1 << 21)), load = in & (1 << 20);
        if (rn == 15 && wb) return false;
        if (rd == 15 && byte) return false;
        if (in & (1 << 25))
        {
            if (rm == 15) return false;
            reg(rm); set(L_B);
            shiftImm((in >> 5) & 3, (in >> 7) & 31, false);
            reg(rn); get(L_B); op(up ? ADD : SUB);
        }
        else { reg(rn); s32 off = in & 0xFFF; if (off) { c(up ? off : -off); op(ADD); } }
        set(L_A);
        if (pre) get(L_A); else reg(rn);
        set(L_ADR);
        if (load)
        {
            read(byte ? K8 : K32, byte ? LD8U : LD32);
            if (!byte) { get(L_VAL); get(L_ADR); c(3); op(SHL); op(ROTR); set(L_VAL); }
            if (wb) { get(L_A); setReg(rn); }
            dataCycles();
            if (rd == 15) { leaveJump(DYN_JUMP); ended = true; return true; }
            get(L_VAL); setReg(rd);
            return true;
        }
        if (rd == 15) c(r15 + 4); else reg(rd);
        set(L_VAL);
        write(byte ? K8 : K32);
        if (wb) { get(L_A); setReg(rn); }
        dataCycles();
        return true;
    }
    bool armMany(u32 rn)
    {
        u32 list = in & 0xFFFF;
        bool pre = in & (1 << 24), up = in & (1 << 23), wb = in & (1 << 21), load = in & (1 << 20);
        if ((in & (1 << 22)) || !list || rn == 15) return false;
        s32 size = __builtin_popcount(list) * 4;
        reg(rn); set(L_S);                                      // the old base
        get(L_S); c(up ? size : -size); op(ADD); set(L_A);      // the new one
        if (up) get(L_S); else get(L_A);
        if (pre == up) { c(4); op(ADD); }
        set(L_ADR);
        many(load, list);
        if (wb)
        {
            bool inList = list & (1 << rn);
            if (!load || !inList || !(list & ~(1 << rn)) || (list & ~((2 << rn) - 1))) { get(L_A); setReg(rn); }
        }
        if (list & (1 << 15) && load) { leaveJump(DYN_JUMP_CDI); ended = true; return true; }
        dataCycles();
        return true;
    }

    static int armClass(u32 in)
    {
        u32 k = (in >> 25) & 7;
        if ((in >> 28) != 14 && k != 5) return 15;
        if (k == 0) return (in & 0x90) == 0x90 ? ((in >> 5) & 3 ? 1 : 2) : (in & 0x01900000) == 0x01000000 ? 3 : (in & 0x10) ? 4 : 5;
        if (k == 4) return (in & (1 << 20)) ? ((in >> 15) & 1 ? 8 : 9) : 10;
        if (k == 5) return (in >> 28) != 14 ? 11 : 12;
        if (k == 2 || k == 3) return (in & (1 << 20)) ? 13 : 14;
        return 0;
    }
    // ---------------------------------------------------------------- the whole block
    int count = 0;
    u32 endPc = 0;
    void body()
    {
        ended = false;
        pend = 0;
        depth = 0;
        count = 0;
        const int limit = 96;
        for (pc = start; ok; )
        {
            u32 word, step = thumb ? 2 : 4;
            r15 = pc + (thumb ? 4 : 8);
            if (count >= limit || (pc >> 24) != (start >> 24) || (pc < 0x02000000 && (pc & 0x7FFF) < (start & 0x7FFF)) || !codeAt(pc, word) || !codeAt(r15, word)) { leave(pc, 0, true); break; }
            codeAt(pc, word);
            in = thumb ? (pc & 2 ? word >> 16 : word & 0xFFFF) : word;
            numC = (r15 & 2) ? 0 : fetchCycles(r15, false, region9);
            size_t mark = o.b.size();
            u32 u0 = used, w0 = wrote;
            s32 p0 = pend;
            int d0 = depth;
            bool f0 = flags, st0 = hasStore;
            if ((thumb ? SkipT >> (in >> 11) & 1 : SkipA >> armClass(in) & 1) || !(thumb ? thumbOne() : armOne()))
            {
                o.b.resize(mark);
                used = u0; wrote = w0; pend = p0; depth = d0; flags = f0; hasStore = st0; mayStop = false; ended = false;
                if (!count) { ok = false; return; }
                leave(pc);
                break;
            }
            count++;
            if (ended) { pc += step; break; }
            stopCheck();
            pc += step;
            if (Exact) { get(L_LEFT); c(pend); op(LES); iff(); leave(pc); end(); }
        }
        endPc = pc;
    }

    // Two passes: the first finds the registers, the second writes the code.
    bool make(Out& fn)
    {
        body();
        if (!ok) return false;
        u32 useAll = used | wrote;
        wroteAll = wrote;
        hasStoreAll = hasStore;
        flagsAll = flags;
        loops = selfJump;
        if (__builtin_popcount(wroteAll) > 8) hasStoreAll = true;       // too much to compare
        o.b.clear();
        o.u(2); o.u(L_COUNT32 - 1); op(0x7F); o.u(2); op(0x7E);         // locals
        for (int r = 0; r < 15; r++) { if (useAll & (1 << r)) { c(0); mem(LD32, (u32)&cpu.R[r]); set(1 + r); } }
        if (flagsAll)
        {
            c(0); mem(LD32, (u32)&cpu.CPSR); tee(L_N);
            c(30); op(SHRU); c(1); op(AND); c(1); op(XOR); set(L_Z);
            get(L_N); c(29); op(SHRU); c(1); op(AND); set(L_C);
            get(L_N); c(3); op(SHL); set(L_V);
        }
        op(BLOCK); op(0x40);
        if (loops)
        {
            op(LOOP); op(0x40);
            if (!hasStoreAll && !NoIdle)
            {
                int n = 0;
                for (int r = 0; r < 15; r++) { if (wroteAll & (1 << r)) { get(1 + r); set(L_PREV + n++); } }
                if (flagsAll) { for (int f = 0; f < 4; f++) { get(L_N + f); set(L_PREV + 8 + f); } }
            }
        }
        body();
        if (loops) op(END);
        op(END);
        for (int r = 0; r < 15; r++) { if (wroteAll & (1 << r)) { c(0); get(1 + r); mem(ST32, (u32)&cpu.R[r]); } }
        if (flagsAll)
        {
            c(0);
            c(0); mem(LD32, (u32)&cpu.CPSR); c(0x0FFFFFFF); op(AND);
            get(L_N); c(0x80000000); op(AND); op(OR);
            get(L_Z); op(EQZ); c(30); op(SHL); op(OR);
            get(L_C); c(29); op(SHL); op(OR);
            get(L_V); c(3); op(SHRU); c(1 << 28); op(AND); op(OR);
            mem(ST32, (u32)&cpu.CPSR);
        }
        c(0); get(L_PC); mem(ST32, (u32)&cpu.R[15]);
        if (tail > 0)
        {
            get(L_NEXT); c(0); op(NE); get(L_LEFT); c(0); op(GTS); op(AND);
            op(IF); op(0x40);
            get(L_NEXT); mem(LD32, 0); tee(L_NEXT); c(FN - 1); op(GTU);
            op(IF); op(0x40);
            get(L_LEFT); get(L_NEXT); c(FN); op(SUB); op(0x13); o.u(0); o.u(0);      // return_call_indirect
            op(END); op(END);
        }
        get(L_LEFT);
        op(END);
        fn = o;
        return ok;
    }
};

// ---------------------------------------------------------------- compiling a batch
void Stats(u32* out) { stat[0] = blocks.size(); memcpy(out, stat, sizeof(stat)); }

void Compile(double budget)
{
    if (queue.empty()) return;
    double t0 = emscripten_get_now();
    if (!nextFn) { nextFn = jit_table(); tail = jit_tail(); }
    codeITCMSize = nds->ARM9.ITCMSize;
    size_t at = 0;
    while (at < queue.size() && (budget <= 0 || emscripten_get_now() - t0 < budget))
    {
        struct Made { Block* b; Out code; };
        std::vector<Made> made;
        for (; at < queue.size() && made.size() < 24; at++)
        {
            u32 pc = queue[at] & ~1;
            bool thumb = queue[at] & 1;
            u32* e = entry(pc, thumb);
            if (!e || *e != QUEUED) continue;
            Maker m(pc, thumb);
            Out code;
            if (!m.make(code)) { *e = INTERP; continue; }
            Block* b = new Block { pc, thumb, 0, pc, m.endPc, -1, false };
            if ((pc >> 24) == 2) { b->region = 0; b->from = pc & 0x3FFFFF; }
            else if (pc < 0x02000000) { b->region = 1; b->from = pc & 0x7FFF; }
            b->to = b->from + (m.endPc - pc);
            relyOn(pc >> 12);
            made.push_back({ b, std::move(code) });
        }
        if (made.empty()) continue;

        Out w;
        for (u8 v : { 0, 0x61, 0x73, 0x6D, 1, 0, 0, 0 }) w.u8_(v);
        Out t;                                                      // types: block, read, write
        t.u(3);
        for (u8 v : { 0x60, 1, 0x7F, 1, 0x7F, 0x60, 3, 0x7F, 0x7F, 0x7F, 1, 0x7F, 0x60, 4, 0x7F, 0x7F, 0x7F, 0x7F, 0 }) t.u8_(v);
        w.u8_(1); w.vec(t);
        Out im;
        im.u(4);
        im.str("e"); im.str("m"); im.u8_(2); im.u8_(0); im.u(0);
        im.str("e"); im.str("t"); im.u8_(1); im.u8_(0x70); im.u8_(0); im.u(0);
        im.str("e"); im.str("r"); im.u8_(0); im.u(1);
        im.str("e"); im.str("w"); im.u8_(0); im.u(2);
        w.u8_(2); w.vec(im);
        Out f;
        f.u(made.size());
        for (size_t i = 0; i < made.size(); i++) f.u(0);
        w.u8_(3); w.vec(f);
        Out el;
        el.u(made.size());
        for (size_t i = 0; i < made.size(); i++)
        {
            u32 fn;
            if (freeFn.empty()) fn = nextFn++; else { fn = freeFn.back(); freeFn.pop_back(); }
            made[i].b->fn = fn;
            el.u(0); el.u8_(I32); el.s(fn); el.u8_(END); el.u(1); el.u(2 + i);
        }
        w.u8_(9); w.vec(el);
        Out cd;
        cd.u(made.size());
        for (auto& m : made) cd.vec(m.code);
        w.u8_(10); w.vec(cd);
        if (!jit_install(w.b.data(), w.b.size(), nextFn))
        {
            // The browser refuses to compile (out of memory?): the interpreter goes on alone.
            for (auto& m : made) delete m.b;
            Enabled = false;
            clearAll();
            return;
        }
        stat[1]++;
        stat[4] += w.b.size();

        for (auto& m : made)
        {
            Block* b = m.b;
            blocks.push_back(b);
            *entry(b->pc, b->thumb) = FN + b->fn;
            if (b->region < 0) continue;
            u8* map = b->region ? CodeITCM : CodeMain;
            for (u32 ch = b->from >> 6; ch <= (b->to - 1) >> 6; ch++)
            {
                byChunk[(u32)b->region << 28 | ch].push_back(b);
                map[ch] = 1;
                u32 pg = (b->region ? 1024 : 0) + (ch >> 6);
                if (!pageHasCode[pg]) { pageHasCode[pg] = 1; dropWrite(b->region, ch >> 6); }
            }
        }
    }
    queue.erase(queue.begin(), queue.begin() + at);
    stat[5] += (u32)((emscripten_get_now() - t0) * 1000);
    if (blocks.size() > 24000) clearAll();
}

} // namespace WasmJit

namespace melonDS
{
using namespace WasmJit;

__attribute__((noinline)) void ARMv5::ExecuteWasm()
{
    if (Halted)
    {
        if (Halted == 2) Halted = 0;
        else if (NDS.HaltInterrupted(0))
        {
            Halted = 0;
            if (NDS.IME[0] & 0x1) TriggerIRQ();
        }
        else { NDS.ARM9Timestamp = NDS.ARM9Target; return; }
    }

    bool stale = false;     // R15 is right, the two fetched instructions are not
    while (NDS.ARM9Timestamp < NDS.ARM9Target)
    {
        bool thumb = CPSR & 0x20;
        u32 pc = R[15] - (thumb ? 2 : 4);
#ifdef WASMJIT_STATS
        loops_++;
#endif
        if (!NDS.IsRunningGame()) NDS.MonitorARM9Jump(pc);
        u32* e = entry(pc, thumb);
        u32 st = e ? *e : INTERP;
        // An interrupt that came between the slices is taken after one instruction, not after a whole block.
        bool one = IRQ && !(CPSR & 0x80);
        if (one) { }
        else if (st >= FN)
        {
            s32 left = ((BlockFn)(st - FN))((s32)(NDS.ARM9Target - NDS.ARM9Timestamp) - Cycles);
            NDS.ARM9Timestamp = NDS.ARM9Target - (s64)left;
            stale = true;
            Cycles = 0;
            if (G.dyn)
            {
                u32 kind = G.dyn;
                G.dyn = 0;
                u32 to = G.addr, rg = MemTimings[to >> 12][0];
                if ((PU_Map[to >> 12] & 0x04) && NDS.IsRunningGame())
                {
                    // JumpTo without fetching the instructions: compiled code does not need them.
                    auto cyc = [&](u32 a, bool branch) -> s32 { return a < ITCMSize ? 1 : rg == 0xFF ? (branch || !(a & 0x1F)) ? 3 : 1 : rg; };
                    RegionCodeCycles = rg;
                    if (to & 1)
                    {
                        to &= ~1;
                        R[15] = to + 2;
                        CPSR |= 0x20;
                        if (to & 2) { Cycles += cyc(to - 2, true); CodeCycles = cyc(to + 2, false); Cycles += CodeCycles; }
                        else { CodeCycles = cyc(to, true); Cycles += CodeCycles; }
                    }
                    else
                    {
                        to &= ~3;
                        R[15] = to + 4;
                        CPSR &= ~0x20;
                        CodeCycles = cyc(to + 4, false);
                        Cycles += cyc(to, true) + CodeCycles;
                    }
                }
                else { ARMv5::JumpTo(G.addr); stale = false; }
                if (kind == DYN_JUMP_CDI) { DataCycles = G.dc; ARMv5::AddCycles_CDI(); }
            }
            if (G.idle)
            {
                u32 keep = R[15];
                R[15] = G.idle;
                G.idle = 0;
                CheckIdle(-4);
                R[15] = keep;
                if (IdleLoop)
                {
                    IdleLoop = 0;
                    if (!Halted && !IRQ) { NDS.ARM9Timestamp = std::max(NDS.ARM9Timestamp + Cycles, NDS.ARM9Target); Cycles = 0; break; }
                }
            }
            if (Halted)
            {
                Cycles += (s32)(NDS.ARM9Timestamp - slowAt);
                NDS.ARM9Timestamp = slowAt;
                if (Halted == 1 && NDS.ARM9Timestamp < NDS.ARM9Target) NDS.ARM9Timestamp = NDS.ARM9Target;
                break;
            }
            if (IRQ && !(CPSR & 0x80)) { TriggerIRQ(); stale = false; }
            NDS.ARM9Timestamp += Cycles;
            Cycles = 0;
            if (G.stop != STOP_REDO) continue;
            G.stop = 0;
            one = true;
            if (NDS.ARM9Timestamp >= NDS.ARM9Target) break;
            thumb = CPSR & 0x20;
        }
        else if (st == INTERP) one = e != nullptr;
        else if (st < HOT) { if (++*e == HOT) { *e = QUEUED; queue.push_back(pc | (thumb ? 1 : 0)); } }

        // The interpreter: until the next jump, or a single instruction the translator does not know.
        if (stale) { FillPipeline(); stale = false; }
        bool halt = false;
#ifdef WASMJIT_STATS
        if (!one) where_[pc >> 12]++;
#endif
        for (;;)
        {
            u32 next;
            if (CPSR & 0x20)
            {
                R[15] += 2;
                next = R[15];
                CurInstr = NextInstr[0];
                NextInstr[0] = NextInstr[1];
                if (R[15] & 0x2) { NextInstr[1] >>= 16; CodeCycles = 0; }
                else NextInstr[1] = CodeRead32(R[15], false);
                ARMInterpreter::THUMBInstrTable[(CurInstr >> 6) & 0x3FF](this);
            }
            else
            {
                R[15] += 4;
                next = R[15];
                CurInstr = NextInstr[0];
                NextInstr[0] = NextInstr[1];
                NextInstr[1] = CodeRead32(R[15], false);
                if (CheckCondition(CurInstr >> 28)) ARMInterpreter::ARMInstrTable[((CurInstr >> 4) & 0xF) | ((CurInstr >> 16) & 0xFF0)](this);
                else if ((CurInstr & 0xFE000000) == 0xFA000000) ARMInterpreter::A_BLX_IMM(this);
                else ARMv5::AddCycles_C();
            }
            if (IdleLoop)
            {
                IdleLoop = 0;
                if (!NoIdle && !Halted && !IRQ)
                {
                    NDS.ARM9Timestamp = std::max(NDS.ARM9Timestamp + Cycles, NDS.ARM9Target);
                    Cycles = 0;
                    halt = true;
                    break;
                }
            }
            if (Halted)
            {
                if (Halted == 1 && NDS.ARM9Timestamp < NDS.ARM9Target) NDS.ARM9Timestamp = NDS.ARM9Target;
                halt = true;
                break;
            }
            if (IRQ) TriggerIRQ();
            NDS.ARM9Timestamp += Cycles;
            Cycles = 0;
#ifdef WASMJIT_STATS
            if (one) hist[thumb ? 0x80000000 | (CurInstr & 0xFFC0) : CurInstr & 0x7FF000F0]++; else cold_++;
#endif
            if (one || R[15] != next || NDS.ARM9Timestamp >= NDS.ARM9Target) break;
        }
        if (halt) break;
    }
    if (stale) FillPipeline();
    if (Halted == 2) Halted = 0;
}

}
