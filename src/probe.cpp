// O2 step probe (12-05, [Debug] StepProbe=1): which game functions run once per fighter per simulated frame.
// Online play needs the tag logic inside the game's own simulation step (rollback re-runs those steps), not after the
// whole battle frame. Each candidate gets a counting detour: calls, last rcx/rdx, and calls with rcx = P1 / P2.
// The counts are logged every 120 battle frames from the frame callback. Read-only for the game state.
#include "common.h"

namespace {
uintptr_t Va(uintptr_t va) { return GameBase() + va - 0x140000000; }
struct Slot { volatile LONG64 calls; volatile uint64_t rcx, rdx, p1, p2; volatile LONG64 c1, c2; };
struct Cand { uintptr_t va; const char* name; uint8_t n; uint8_t pro[16]; };
const Cand kCands[] = {
    {0x140717750, "ExecuteExtraprop", 12, {0x40,0x55,0x41,0x56,0x48,0x8d,0xac,0x24,0x78,0xf9,0xff,0xff}},
    {0x1406e4490, "e4490", 15, {0x4c,0x8b,0xdc,0x55,0x49,0x8d,0x6b,0xe8,0x48,0x81,0xec,0x10,0x01,0x00,0x00}},
    {0x140721400, "21400", 13, {0x40,0x57,0x48,0x83,0xec,0x20,0x33,0xff,0x48,0x89,0x5c,0x24,0x30}},
    {0x140722b20, "22b20", 12, {0x48,0x8b,0xc4,0x88,0x50,0x10,0x55,0x53,0x48,0x8d,0x68,0xa1}},
    {0x140759a50, "59a50", 14, {0x48,0x8b,0xc4,0x53,0x55,0x56,0x57,0x48,0x81,0xec,0x08,0x01,0x00,0x00}},
    {0x140750d60, "50d60", 15, {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x20}},
};
constexpr int kN = sizeof(kCands) / sizeof(kCands[0]);
Slot* g_slots = nullptr;
bool g_ok[kN] = {};
struct Acc { LONG64 last = 0, lastC1 = 0, lastC2 = 0, sum = 0, s1 = 0, s2 = 0; LONG64 mx = 0, mn = -1; } g_acc[kN];
int g_frames = 0;
uint32_t g_lastGameFrame = 0, g_frameJumps = 0;

// 12-08: call order of 22b20 (rcx, rdx, r8, [rcx+0xA70] frame) + a marker from the frame callback, 256 entries
// 12-08b: + thread id; markers from the frame function (entry 0xFE / exit 0xFD) and the frame callback (0xCB)
struct SeqE { uint64_t rcx, rdx, frame, r8, tid, pad[3]; };   // 64 bytes (the stub indexes with shl 6)
struct SeqBuf { volatile LONG64 n; SeqE e[256]; };
SeqBuf* g_seq = nullptr;
bool g_seqDumped = false;
int g_fightFrames = 0;
LONG64 g_seqPrev = 0, g_seqPrev2 = 0;           // seq index at the last two frame callbacks
int g_oddDumps = 0;

void SeqLog(LONG64 from, LONG64 to, uintptr_t p1, uintptr_t p2) {
    for (LONG64 k = (std::max)(from, to - 60); k < to; ++k) {
        SeqE e = g_seq->e[k & 255];
        if (e.rcx == 0xCB) Log("probe:   CB  frame %u tid %llu", (uint32_t)e.frame, (unsigned long long)e.tid);
        else if (e.rcx == 0xFE || e.rcx == 0xFD)
            Log("probe:   %s frame %u flag %llX tid %llu", e.rcx == 0xFE ? "FN>" : "FN<", (uint32_t)e.frame, (unsigned long long)e.rdx, (unsigned long long)e.tid);
        else Log("probe:   22b20 %s rdx=%llX r8=%llX frame %u tid %llu", e.rcx == p1 ? "P1" : e.rcx == p2 ? "P2" : "other",
                 (unsigned long long)e.rdx, (unsigned long long)e.r8, (uint32_t)e.frame, (unsigned long long)e.tid);
    }
}

bool Detour(const Cand& c, Slot* s, SeqBuf* seq = nullptr) {
    auto at = (uint8_t*)Va(c.va);
    if (memcmp(at, c.pro, c.n) != 0) return false;
    auto st = (uint8_t*)VirtualAlloc(nullptr, 256, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!st) return false;
    uint8_t* p = st;
    auto put = [&](std::initializer_list<uint8_t> b) { for (uint8_t x : b) *p++ = x; };
    if (seq) {                                               // r10/r11 = volatile, not arguments
        put({0x49, 0xBA}); memcpy(p, &seq, 8); p += 8;       // mov r10, seq
        put({0x41, 0xBB, 1, 0, 0, 0});                       // mov r11d, 1
        put({0xF0, 0x4D, 0x0F, 0xC1, 0x1A});                 // lock xadd [r10], r11
        put({0x49, 0x81, 0xE3, 0xFF, 0, 0, 0});              // and r11, 255
        put({0x49, 0xC1, 0xE3, 0x06});                       // shl r11, 6
        put({0x4F, 0x8D, 0x5C, 0x1A, 0x08});                 // lea r11, [r10+r11+8]
        put({0x49, 0x89, 0x0B});                             // mov [r11], rcx
        put({0x49, 0x89, 0x53, 0x08});                       // mov [r11+8], rdx
        put({0x44, 0x8B, 0x91, 0x70, 0x0A, 0, 0});           // mov r10d, [rcx+0xA70]
        put({0x4D, 0x89, 0x53, 0x10});                       // mov [r11+16], r10
        put({0x4D, 0x89, 0x43, 0x18});                       // mov [r11+24], r8
        put({0x65, 0x44, 0x8B, 0x14, 0x25, 0x48, 0, 0, 0});  // mov r10d, gs:[0x48] (thread id)
        put({0x4D, 0x89, 0x53, 0x20});                       // mov [r11+32], r10
    }
    put({0x48, 0xB8}); memcpy(p, &s, 8); p += 8;              // mov rax, slot
    put({0xF0, 0x48, 0xFF, 0x00});                           // lock inc qword [rax]
    put({0x48, 0x89, 0x48, 0x08});                           // mov [rax+8], rcx
    put({0x48, 0x89, 0x50, 0x10});                           // mov [rax+16], rdx
    put({0x48, 0x3B, 0x48, 0x18, 0x75, 0x07});               // cmp rcx,[rax+24] ; jne L1
    put({0xF0, 0x48, 0xFF, 0x40, 0x28, 0xEB, 0x0B});         // lock inc [rax+40] ; jmp L3
    put({0x48, 0x3B, 0x48, 0x20, 0x75, 0x05});               // L1: cmp rcx,[rax+32] ; jne L3
    put({0xF0, 0x48, 0xFF, 0x40, 0x30});                     // lock inc [rax+48]
    memcpy(p, at, c.n); p += c.n;                            // L3: the original prologue (position independent)
    put({0xFF, 0x25, 0, 0, 0, 0});                           // jmp [rip] -> at + n
    uintptr_t cont = (uintptr_t)at + c.n; memcpy(p, &cont, 8); p += 8;
    uint8_t jmp[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};   // mov rax, stub ; jmp rax
    memcpy(jmp + 2, &st, 8);
    DWORD old;
    if (!VirtualProtect(at, 12, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, jmp, 12);
    VirtualProtect(at, 12, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 12);
    return true;
}
}  // namespace

void ProbeInstall() {
    g_slots = (Slot*)VirtualAlloc(nullptr, sizeof(Slot) * kN, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_slots) return;
    g_seq = (SeqBuf*)VirtualAlloc(nullptr, sizeof(SeqBuf), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (int i = 0; i < kN; ++i) {
        g_ok[i] = Detour(kCands[i], &g_slots[i], kCands[i].va == 0x140722b20 ? g_seq : nullptr);
        Log("probe: %s (exe+%llX) %s", kCands[i].name, (unsigned long long)(kCands[i].va - 0x140000000), g_ok[i] ? "counted" : "NOT hooked (bytes differ)");
    }
}

// frame function entry / exit (engine.cpp HkFrame): kind 0xFE / 0xFD
void ProbeMark(uint64_t kind, uint64_t flag) {
    if (!g_seq) return;
    uint32_t gf = 0; uintptr_t p1 = GamePlayer(0); if (p1) Rd(p1 + 0xA70, gf);
    LONG64 i = InterlockedIncrement64(&g_seq->n) - 1;
    g_seq->e[i & 255] = SeqE{kind, flag, gf, 0, GetCurrentThreadId(), {}};
}

// once per battle frame (frame callback, game thread)
void ProbeFrame() {
    if (!g_slots) return;
    uintptr_t p1 = GamePlayer(0), p2 = GamePlayer(1);
    uint32_t gf = 0; if (p1) Rd(p1 + 0xA70, gf);
    if (g_seq) {                                  // marker: the frame callback ran here
        LONG64 i = InterlockedIncrement64(&g_seq->n) - 1;
        g_seq->e[i & 255] = SeqE{0xCB, 0, gf, 0, GetCurrentThreadId(), {}};
        LONG64 n = g_seq->n;
        if (p1 && p2 && ++g_fightFrames == 600 && !g_seqDumped) {   // once, 10 s into the first fight
            g_seqDumped = true;
            Log("probe: 22b20 call order, last entries (CB = our frame callback, FN> / FN< = frame function; frame = [rcx+0xA70])");
            SeqLog(n - 40, n, p1, p2);
        }
        // online: a frame with other than 4 step calls (or a step on another thread) -> show the last two frames
        int steps = 0; bool otherTid = false; DWORD me = GetCurrentThreadId();
        for (LONG64 k = (std::max)(g_seqPrev, n - 255); k < n - 1; ++k) {
            const SeqE& e = g_seq->e[k & 255];
            if (e.rcx > 0xFFFF) { ++steps; if (e.tid != me) otherTid = true; }
        }
        if (GameIsOnline() && p1 && p2 && (steps != 4 || otherTid) && g_oddDumps < 25) {
            ++g_oddDumps;
            Log("probe: ODD frame %u: %d step calls since the last callback%s (dump %d/25)", gf, steps, otherTid ? ", some on ANOTHER thread" : "", g_oddDumps);
            SeqLog(g_seqPrev2, n, p1, p2);
        }
        g_seqPrev2 = g_seqPrev; g_seqPrev = n;
    }
    if (g_frames && gf != g_lastGameFrame + 1) ++g_frameJumps;
    g_lastGameFrame = gf;
    for (int i = 0; i < kN; ++i) {
        if (!g_ok[i]) continue;
        Slot& s = g_slots[i]; Acc& a = g_acc[i];
        s.p1 = p1; s.p2 = p2;
        LONG64 c = s.calls, d = c - a.last; a.last = c;
        LONG64 c1 = s.c1, c2 = s.c2;
        if (g_frames) { a.sum += d; a.s1 += c1 - a.lastC1; a.s2 += c2 - a.lastC2; a.mx = (std::max)(a.mx, d); a.mn = a.mn < 0 ? d : (std::min)(a.mn, d); }
        a.lastC1 = c1; a.lastC2 = c2;
    }
    const int every = GameIsOnline() ? 600 : 120;   // 12-08: online test = every 10 s, one block per window
    if (++g_frames % every != 1 || g_frames < every) return;
    Log("probe: %d frames%s, game frame %u (frame counter jumps %u)", every, GameIsOnline() ? " ONLINE" : "", gf, g_frameJumps);
    for (int i = 0; i < kN; ++i) {
        if (!g_ok[i]) continue;
        Acc& a = g_acc[i]; Slot& s = g_slots[i];
        uint32_t r0 = 0, r1 = 0; if (s.rdx) { Rd(s.rdx, r0); Rd(s.rdx + 4, r1); }
        Log("probe:   %-16s calls %lld (per frame %lld-%lld) rcx=P1 %lld rcx=P2 %lld | last rcx %s rdx->[%08X %08X]",
            kCands[i].name, a.sum, a.mn, a.mx, a.s1, a.s2,
            s.rcx == p1 ? "P1" : s.rcx == p2 ? "P2" : "other", r0, r1);
        a.sum = a.s1 = a.s2 = 0; a.mx = 0; a.mn = -1;
    }
}

// ---- 12-08 (online test 6) the rest of the rollback save for the sync dumps (see common.h)
static bool CopySeh(void* dst, uintptr_t src, size_t n) {
    __try { memcpy(dst, (const void*)src, n); } __except (1) { return false; }
    return true;
}
// test 8: instead of the motion blocks (their floats differ between machines even without a tag: not compared by the
// game) the whole rollback slot of the last saved frame. Ring object [0x1435037C0]: +8 -> pointer to the slot base,
// 8 slots of 0x1E710 bytes (0x140784810); slot +0x1E110 = the frame number the slot holds (globals copy, word 0).
size_t SyncExtra(uint8_t* out, size_t cap) {
    constexpr size_t kGlob = 0x2B0, kSlot = 0x1E710;
    if (cap < kGlob + 4 + kSlot) return 0;
    // 0x140248780 returns this static (the save copies 0x2B0 bytes of it to slot +0x1E110)
    if (!CopySeh(out, Va(0x1434CD4E0), kGlob)) return 0;
    uint32_t want = *(uint32_t*)out;                     // globals word 0 = frames this round; the slot saved last
    // ring objects next to each other ([0x1435037B0..D0], getters 0x140771000/10/20): log them once, use the first
    // whose slots hold the current round's frames
    static bool told = false;
    uint32_t* frame = (uint32_t*)(out + kGlob);
    *frame = 0xFFFFFFFF;
    for (uintptr_t at : {0x1435037C0ull, 0x1435037D0ull, 0x1435037B0ull, 0x1435037B8ull}) {
        uintptr_t obj = 0, pp = 0, base = 0;
        CopySeh(&obj, Va(at), 8);
        if (obj) CopySeh(&pp, obj + 8, 8);
        if (pp) CopySeh(&base, pp, 8);
        if (!told) {
            uint32_t fs[8]{}; int idx = -1;
            if (obj) CopySeh(&idx, obj + 0x14, 4);
            for (int i = 0; i < 8 && base; ++i) CopySeh(&fs[i], base + i * kSlot + 0x1E110, 4);
            Log("sync: ring [%llX] obj %p base %p idx %d frames %u %u %u %u %u %u %u %u (now %u)", (unsigned long long)at,
                (void*)obj, (void*)base, idx, fs[0], fs[1], fs[2], fs[3], fs[4], fs[5], fs[6], fs[7], want);
        }
        if (!base) continue;
        int best = -1; uint32_t bestF = 0;
        for (int i = 0; i < 8; ++i) {
            uint32_t f = 0;
            if (!CopySeh(&f, base + i * kSlot + 0x1E110, 4)) continue;
            if (f <= want && (best < 0 || f > bestF)) { best = i; bestF = f; }   // newest slot not ahead of now
        }
        if (best >= 0 && want - bestF < 8 && CopySeh(out + kGlob + 4, base + best * kSlot, kSlot)) {
            told = true; *frame = bestF; return kGlob + 4 + kSlot;
        }
    }
    told = true;
    memset(out + kGlob + 4, 0xEE, kSlot);
    return kGlob + 4 + kSlot;
}
