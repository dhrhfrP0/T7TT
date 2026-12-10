// Doll (11-23): TTT2 shows both team members at a tag (assault: the main finishes its move while the partner jumps
// in). Tekken 7's fight logic has room for 2 fighters only, so the outgoing member becomes a look-only "doll": the
// player struct is copied at the tag and the engine's own pose code keeps playing that copy's move on a spare
// motion block, shown by a second character actor. No hitboxes, no input, no game state: just the picture.
//
// Engine facts (measured 11-23, TekkenGame-Win64-Shipping.exe):
//   AnimNode_MotHead (every body part's anim graph) -> GetPlayer(PlayerNumber) 0x759120 (48-entry table; slots 2/3 =
//   empty TTT2 partner structs) -> 0x758890(player) = the player's motion block + 0x820 (bone matrices at +0x28).
//   Motion blocks are static objects fixed to player index 0/1 (0x791100 / 0x791090). A third block of the same
//   class (vtable 0x1428C9068) sits unused at 0x14350E940: its player index (+0x4520) is 2, which the block maps to
//   a hidden 7th player struct at 0x1434FEE70 (0x759140), and +0x5220 is the player the bone pass reads.
//   The battle frame ends with 0x6E0CA0: per block 0x7662D0(block, 0, 0xFF) evaluates the player's move animation
//   (move +0x10 anim, frame = player +0x1FC) into the bones, then 0x6E7020 / 0x724C90 finish them.
//   Move +0x68 = animation length in frames.
// Doll: hidden player = copy of the outgoing fighter, spare block linked to it (+ its attachment nodes copied from
// the fighter's own block), 0x758890 redirected for table slot 2 (the doll actor's PlayerNumber), slot 2 = the same
// copy (the node reads a few player fields too). Each frame the copy's move frame advances and the block is
// evaluated. At the end both structs get their original bytes back.
#include "common.h"
#include <cstring>
#include <cmath>
#include <algorithm>

namespace {
constexpr uintptr_t kSpareBlock = 0x14350E940, kHidden = 0x1434FEE70, kSpareVt = 0x1428C9068;
constexpr uintptr_t kBlockA[2] = {0x1435037E0, 0x143509090};
constexpr uintptr_t kMotionOf = 0x140758890, kBlockIdxA = 0x140791100, kBlockIdxB = 0x140791090;
constexpr uintptr_t kEval = 0x1407662D0, kApply = 0x1406E7020, kPost = 0x140724C90;
constexpr uintptr_t kSetSkeleton = 0x140785960;   // (block, skeleton +0xC20, hierarchy +0xC28, swing +0xC30): match load
constexpr size_t kPlayer = 0x3670;

using FnIdx = uintptr_t(__fastcall*)(int);
using FnEval = void(__fastcall*)(uintptr_t block, uint8_t a, int b);
using FnApply = void(__fastcall*)(uintptr_t bones, uintptr_t src, int n);
using FnPost = void(__fastcall*)(uintptr_t ctl, uintptr_t bones);
using FnSkel = void(__fastcall*)(uintptr_t block, uintptr_t skel, uintptr_t hier, uintptr_t swing);

uintptr_t Va(uintptr_t va) { return GameBase() + va - 0x140000000; }

volatile uintptr_t g_slot2 = 0;           // table slot 2: the doll actor's player; lookups always go to the spare block
uintptr_t g_spare = 0;
int g_side = -1, g_member = -1, g_left = 0, g_frame = 0;
bool g_hold = false;
uintptr_t g_thenMove = 0; int g_thenFrames = 0;   // 12-10: after this move, turn and run off in g_thenMove (TTT2 exits)
float g_vel[2] = {0, 0}, g_runPos[2] = {0, 0}, g_runAngle = 0;   // 12-09 run-away: per frame step, position, facing
bool g_run = false;
int g_holdAfter = 0;                       // frames of the move left before the doll switches to standing                       // assault: after its move the doll stands (idle move, looped) until DollEnd
uintptr_t g_idleMove = 0;                  // that idle move (move struct in the leaving member's moveset)
uint8_t g_saveSlot2[kPlayer], g_saveHidden[kPlayer];
uintptr_t g_saveLink = 0;
bool g_saved = false;

volatile int g_idleSide = 0;              // whose own block slot 2 shows while no doll runs (never the stale spare)

uintptr_t __fastcall HkMotion(uintptr_t p) {
    // 11-23 crash (stage reload, exe+0x249DC7A in MotHead): a doll actor still evaluating slot 2 read the spare block,
    // whose skeleton came from the unloaded match. The spare is only used while a doll plays.
    if (p && p == g_slot2) return (g_left > 0 ? g_spare : ((FnIdx)Va(kBlockIdxA))(g_idleSide)) + 0x820;
    if (*(int*)(p + 0x151C) == 0) return ((FnIdx)Va(kBlockIdxA))(*(int*)(p + 4)) + 0x820;
    uintptr_t o = *(uintptr_t*)(p + 0x1550);
    return ((FnIdx)Va(kBlockIdxB))(*(int*)(o + 4)) + 0x820;
}

bool HookMotion() {
    static int state = 0;                  // 0 not tried, 1 hooked, -1 failed
    if (state) return state > 0;
    state = -1;
    uintptr_t at = Va(kMotionOf);
    static const uint8_t expect[] = {0x48, 0x83, 0xEC, 0x28, 0x83, 0xB9, 0x1C, 0x15, 0x00, 0x00, 0x00};
    if (memcmp((void*)at, expect, sizeof(expect))) { Log("doll: motion lookup has unexpected bytes, doll off"); return false; }
    g_spare = Va(kSpareBlock);
    g_slot2 = GamePlayer(2);
    uint8_t code[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};   // mov rax, imm64 ; jmp rax
    void* t = (void*)&HkMotion; memcpy(code + 2, &t, 8);
    DWORD old;
    if (!VirtualProtect((void*)at, 12, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)at, code, 12);
    VirtualProtect((void*)at, 12, old, &old); FlushInstructionCache(GetCurrentProcess(), (void*)at, 12);
    state = 1;
    Log("doll: motion lookup redirected for slot 2 (spare block %p)", (void*)g_spare);
    return true;
}

int BoneCount(uintptr_t block) {
    uintptr_t sk = 0, data = 0; int n = -1;
    if (Rd(block + 0x820 + 0x3D8, sk) && sk && Rd(sk, data) && data) Rd(data + 8, n);
    return n;
}

void Restore() {
    if (!g_saved) return;
    uintptr_t hidden = Va(kHidden);
    memcpy((void*)g_slot2, g_saveSlot2, kPlayer);
    memcpy((void*)hidden, g_saveHidden, kPlayer);
    *(uintptr_t*)(g_spare + 0x5220) = g_saveLink;
    g_saved = false;
}
}  // namespace

// 12-09 the doll hits (TTT2 assault: both team members' attacks connect), offline only.
namespace {
// 12-09 (2): measured with the hardware watch - a jab's hit is FOUND in 0x6E0D80 (battle step, before the moves
// update): for table entries 0/1 it calls 0x6DA680(attacker, attacker+0x1548), which writes a hit record into the
// defender (+0x11E0, two records of 0x70: +0x00 attacker, +0x54 damage, +0x64 flags bit 1 = used). The hit phase
// 0x713DE0 only APPLIES the records (0x70F750). So the doll's hit = one more 0x6DA680(doll copy, opponent) after the
// game's own loop; the record names the copy as attacker and the game's own code applies it the same frame.
using FnLoop = void(__fastcall*)();
using FnDetect = void(__fastcall*)(uintptr_t attacker, uintptr_t defender);
FnLoop g_origLoop = nullptr;
int g_passes = 0;
std::string MoveNameOf(uintptr_t p) { uintptr_t m = 0, n = 0; if (Rd(p + Off::CurMove, m) && m && Rd(m, n) && n) return ReadCStr(n, 40); return ""; }
bool g_dollHitDone = false;               // the doll's current attack connected (one hit per active window)
uintptr_t g_dollHitMove = 0;
int g_dollFresh = 0;                       // 1 = a new doll continues the fighter's own move: keep the game's "already
                                           // hit" list (+0x2F0) copied with it (an attack that hit must not hit twice);
                                           // 2 = a new doll starts a move of its own (raw tag exit): clear the list
int RecordsBy(uintptr_t def, uintptr_t att) {
    int n = 0;
    for (int i = 0; i < 2; ++i) { uintptr_t a = 0; uint32_t fl = 0; Rd(def + 0x11E0 + i * 0x70, a); Rd(def + 0x11E0 + i * 0x70 + 0x64, fl); if ((fl & 1) && a == att) ++n; }
    return n;
}
using FnBonePos = void(__fastcall*)(float* out, int bone, uintptr_t skel, uintptr_t motion, uintptr_t player);
using FnBoneWorld = void(__fastcall*)(uintptr_t player, int bone, float* out);
using FnEnc = uint32_t(__fastcall*)(uint32_t v, uintptr_t key);
using FnMotionOf = uintptr_t(__fastcall*)(uintptr_t player);
// What the game's move start (0x74AFE0 -> 0x74C43D / 0x74E446) and hitbox pass (0x7242C0, every frame) give a fighter,
// done for the doll's copy: +0x328 = encrypted attack level (move +0x1C, 64-bit key at +0x330), +0x264 = move +0x18,
// +0x463 = hitbox count (move +0x9C / +0x9E bones), +0x788 low byte = boxes in use, +0xE50 + 0x30 i = box i's world
// position from bone move[0x9C + 2i] (0x73A730 + 0x72BB50 with the doll's pose; the moving copy is the hidden struct).
bool DollArm(uintptr_t hid, uintptr_t s2, uintptr_t real, uintptr_t mv, int fr, float* where) {
    int a0 = 0, a1 = 0; Rd(mv + 0xA0, a0); Rd(mv + 0xA4, a1);
    if (a0 <= 0 || fr < a0 || fr > a1) return false;
    uint8_t hb[4] = {}; for (int i = 0; i < 4; ++i) Rd(mv + 0x9C + i, hb[i]);
    int cnt = hb[2] ? 2 : hb[0] ? 1 : 0;
    uint16_t lvl = 0; Rd(mv + 0x1C, lvl);
    uint32_t st = 0; Rd(mv + 0x18, st);
    uintptr_t key = 0; Rd(s2 + 0x330, key);       // a 64-bit key value (0 is fine), the same one decrypts it
    if (!cnt) return false;
    *(uint32_t*)(s2 + 0x328) = ((FnEnc)Va(0x1402D0EA0))(lvl, key);
    *(uint32_t*)(s2 + 0x264) = st; *(uint32_t*)(s2 + 0x26C) = st;
    *(uint8_t*)(s2 + 0x463) = (uint8_t)cnt;
    *(uint32_t*)(s2 + 0x788) = (uint32_t)cnt;
    *(uintptr_t*)(s2 + Off::CurMove) = mv; *(int*)(s2 + Off::MoveTimer) = fr;
    uintptr_t motion = ((FnMotionOf)Va(kMotionOf))(s2);
    for (int i = 0; i < cnt; ++i) {
        if (hb[2 * i + 1]) continue;
        alignas(16) float out[4] = {};
        ((FnBonePos)Va(0x14073A730))(out, hb[2 * i], hid + 0x1580, motion, hid);
        ((FnBoneWorld)Va(0x14072BB50))(hid, hb[2 * i], out);
        memcpy((void*)(s2 + 0xE50 + 0x30 * i), out, 16);
        memcpy((void*)(s2 + 0xE70 + 0x30 * i), out, 16);
        if (i == 0) memcpy(where, out, 12);
    }
    return true;
}
void __fastcall HkLoop() {
    g_origLoop();
    if (!g_cfg.dollHits || g_left <= 0 || g_side < 0 || !g_slot2 || GameIsOnline() || NetplayPaired()) return;   // netplay: not tested with two PCs yet
    uintptr_t* tbl = (uintptr_t*)Va(0x1434E9970);
    uintptr_t real = tbl[g_side], opp = tbl[1 - g_side], hid = Va(kHidden);
    { uintptr_t m = 0; Rd(hid + Off::CurMove, m);
      if (g_dollFresh == 1) { g_dollHitMove = m; g_dollHitDone = false; }
      else if (g_dollFresh == 2) g_dollHitMove = 0;
      if (m != g_dollHitMove) g_dollHitDone = false; }
    g_dollFresh = 0;
    if (g_dollHitDone) return;
    if (!real || !opp) return;
    int st = 0; Rd(opp + Off::SimpleState, st);
    if (st != 14 && !g_cfg.dollHitsAny) return;
    uintptr_t mv = 0; int fr = 0; Rd(hid + Off::CurMove, mv); Rd(hid + Off::MoveTimer, fr);
    if (!mv) return;
    if (mv != g_dollHitMove) {                            // a new attack: nobody hit by it yet
        g_dollHitMove = mv;
        for (int i = 0; i < 3; ++i) *(uintptr_t*)(g_slot2 + 0x2F0 + 8 * i) = 0;
    }
    float at[3] = {};
    if (!DollArm(hid, g_slot2, real, mv, fr, at)) { *(uint32_t*)(g_slot2 + 0x788) = 0; return; }
    *(uintptr_t*)(g_slot2 + 0x1548) = opp;
    int before = RecordsBy(opp, g_slot2);
    ((FnDetect)Va(0x1406DA680))(g_slot2, opp);
    int after = RecordsBy(opp, g_slot2);
    ++g_passes;
    float op[3] = {}; Rd(opp + 0xF4, op[0]); Rd(opp + 0xF8, op[1]); Rd(opp + 0xFC, op[2]);
    if (after > before) {
        uint32_t dmg = 0; for (int i = 0; i < 2; ++i) { uintptr_t a = 0; Rd(opp + 0x11E0 + i * 0x70, a); if (a == g_slot2) Rd(opp + 0x11E0 + i * 0x70 + 0x54, dmg); }
        Log("doll: P%d doll HIT the opponent (%s f%d, damage %u, pass %d)", g_side + 1, MoveNameOf(hid).c_str(), fr, dmg, g_passes);
        g_dollHitDone = true;
    } else if (int a1 = 0; Rd(mv + 0xA4, a1) && fr == a1)
        Log("doll: P%d doll missed: hit test %d (%s f%d) box (%.0f %.0f %.0f) opponent %s st=%d at (%.0f %.0f %.0f)", g_side + 1, g_passes,
            MoveNameOf(hid).c_str(), fr, at[0], at[1], at[2], MoveNameOf(opp).c_str(), st, op[0], op[1], op[2]);
}
void* DetourHere(uintptr_t at, const uint8_t* expect, size_t n, void* to) {
    if (n < 12 || memcmp((void*)at, expect, n)) return nullptr;
    auto t = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return nullptr;
    memcpy(t, expect, n);
    uint8_t j[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t back = at + n;
    memcpy(j + 6, &back, 8); memcpy(t + n, j, 14);
    uint8_t code[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
    memcpy(code + 2, &to, 8);
    DWORD old;
    if (!VirtualProtect((void*)at, 12, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    memcpy((void*)at, code, 12);
    VirtualProtect((void*)at, 12, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, 12);
    return t;
}
}  // namespace

void* GameDetour(uintptr_t at, const uint8_t* expect, size_t n, void* to) { return DetourHere(at, expect, n, to); }

void DollHitHook() {
    static bool tried = false;
    if (tried || !g_cfg.dollHits) return;
    tried = true;
    static const uint8_t pro[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20};
    g_origLoop = (FnLoop)DetourHere(Va(0x1406E0D80), pro, sizeof pro, (void*)&HkLoop);
    Log("doll: hit test hook %s", g_origLoop ? "installed" : "NOT installed (unexpected code)");
}


bool DollActive() { return g_left > 0; }

void DollEnd() {
    if (g_side < 0) return;
    int side = g_side, member = g_member;
    g_left = 0; g_side = -1; g_member = -1; g_hold = false; g_idleMove = 0; g_thenMove = 0; g_vel[0] = g_vel[1] = 0; g_run = false;
    Restore();
    ModelDoll(side, member, false);
}

uintptr_t DollSource() { return g_left > 0 ? Va(kHidden) : 0; }   // the doll's player copy (its position) while it runs
int DollSide() { return g_left > 0 ? g_side : -1; }

// Game thread, before the tag changes anything: the outgoing member keeps playing its move as a doll.
// idleMove != 0: after the move the doll stands in that move (looped) until DollEnd (TTT2 assault: the point
// character stays on screen while the partner attacks).
bool DollBegin(int side, int member, int frames, uintptr_t idleMove, uintptr_t startMove) {
    if (!g_cfg.doll || side < 0 || side > 1) return false;
    // 12-08 (online test 4 ended in a desync disconnect): the doll writes the hidden 7th player struct and the spare
    // motion block, which the game's rollback does not restore. Online the outgoing member just vanishes.
    if (GameIsOnline()) return false;
    if (g_side >= 0) DollEnd();
    uintptr_t p = GamePlayer(side), hidden = Va(kHidden), spare = Va(kSpareBlock), own = Va(kBlockA[side]);
    uintptr_t vt = 0; Rd(spare, vt);
    if (!p || vt != Va(kSpareVt)) { Log("doll: no spare motion block (vtable %p)", (void*)vt); return false; }
    // the spare block keeps whatever skeleton it got at boot (Heihachi's): give it the fighter's, the way the match
    // load does for the fighters' own blocks (0x785960)
    uintptr_t skel = 0, hier = 0, swing = 0, cur = 0;
    Rd(own + 0xC20, skel); Rd(own + 0xC28, hier); Rd(own + 0xC30, swing); Rd(spare + 0xC20, cur);
    if (skel && cur != skel) {
        ((FnSkel)Va(kSetSkeleton))(spare, skel, hier, swing);
        Log("doll: spare block gets P%d's skeleton (%d bones)", side + 1, BoneCount(spare));
    }
    int bs = BoneCount(spare), bo = BoneCount(own);
    if (bs <= 0 || bs != bo) { Log("doll: spare block skeleton (%d bones) is not P%d's (%d bones): no doll", bs, side + 1, bo); return false; }
    if (!HookMotion()) return false;
    DollHitHook();
    uintptr_t slot2 = g_slot2;
    if (!slot2) return false;
    // length: what is left of the move (move +0x68 = animation frames), at least a few frames
    uintptr_t mv = 0; Rd(p + Off::CurMove, mv);
    int len = 0, now = 0; if (mv) Rd(mv + 0x68, len); Rd(p + Off::MoveTimer, now);
    if (startMove) { mv = startMove; now = 0; len = 0; Rd(mv + 0x68, len); if (frames < 0) frames = len; }
    uintptr_t np0 = 0; if (mv) Rd(mv, np0);
    if (!idleMove && !startMove && frames < 0 && ReadCStr(np0, 40).find("sKAM") != std::string::npos) return false;   // just standing: no doll
    if (frames < 0) frames = len > now ? len - now : 0;
    frames = (std::min)((std::max)(frames, g_cfg.dollMinFrames), g_cfg.dollMaxFrames);
    if (!ModelDoll(side, member, true)) { Log("doll: no doll actor"); return false; }

    memcpy(g_saveSlot2, (void*)slot2, kPlayer); memcpy(g_saveHidden, (void*)hidden, kPlayer);
    g_saveLink = *(uintptr_t*)(spare + 0x5220); g_saved = true;
    // the copies keep their own first bytes (index / flags) so the game still sees inactive slots; slot 2's index
    // points at the fighter so lookups that bypass the hook never meet -1 (0x791100 writes to address 0 on that)
    memcpy((void*)(hidden + 0x10), (void*)(p + 0x10), kPlayer - 0x10);
    memcpy((void*)(slot2 + 0x10), (void*)(p + 0x10), kPlayer - 0x10);
    *(int*)(slot2 + 4) = side;
    *(int*)(slot2 + 0xD4) = *(int*)(g_saveSlot2 + 0xD4);
    *(int*)(hidden + 0x151C) = 0; *(int*)(slot2 + 0x151C) = 0;
    *(uintptr_t*)(spare + 0x5220) = hidden;
    if (startMove)                                           // a different move from its first frame (raw tag: back dash out)
        for (uintptr_t q : {hidden, slot2}) {
            *(uintptr_t*)(q + 0x218) = startMove; *(uintptr_t*)(q + Off::CurMove) = startMove;
            for (uintptr_t o : {0x1D4, 0x1D8, 0x1DC, 0x1E0, 0x1E4, 0x1E8, 0x1F0, 0x1F4}) *(int*)(q + o) = 0;
            for (uintptr_t o : {0x1F8, 0x1FC, 0x200}) *(float*)(q + o) = 0.0f;
        }
    // the spare block's attachment nodes (+0x5460..+0x58B0) were never set up: the fighter's block part, moved over
    uintptr_t buf0 = 0, buf = 0; Rd(own + 0x848, buf0); Rd(spare + 0x848, buf);
    if (buf0 && buf) {
        memcpy((void*)(spare + 0x5460), (void*)(own + 0x5460), 0x58B0 - 0x5460);
        for (uintptr_t o = 0x5460; o + 8 <= 0x58B0; o += 8) {
            uintptr_t v = *(uintptr_t*)(spare + o);
            if (v >= buf0 && v < buf0 + 0x20000) *(uintptr_t*)(spare + o) = buf + (v - buf0);
            else if (v >= own && v < own + 0x58B0) *(uintptr_t*)(spare + o) = spare + (v - own);
        }
    }
    g_side = side; g_member = member; g_frame = 0; g_idleSide = side;
    g_hold = idleMove != 0; g_idleMove = idleMove;
    g_left = g_hold ? 0x7FFFFFFF : frames;
    g_holdAfter = frames;
    uintptr_t np = 0; if (mv) Rd(mv, np);
    Log("doll: P%d member %d leaves as a doll: %s frame %d/%d, %d frames%s", side + 1, member, np ? ReadCStr(np, 40).c_str() : "?",
        now, len, frames, g_hold ? ", then stands until the return" : "");
    g_dollFresh = startMove ? 2 : 1;
    DollTick();                                   // this frame's pose already (the actor shows it right away)
    return true;
}

// 12-09 TTT2 raw tag: the outgoing member turns its back to the opponent and runs off. The engine's pose pass turns
// the copy back toward the opponent every frame (measured: +0x100 flipped, back on the next frame), so after it the
// facing (+0x100, radians; matrices +0x130 / +0x170: row 0 = (cos, 0, -sin), row 2 = (sin, 0, cos), translation in
// row 3) and the position are written again: facing + pi, moving `speed` units per frame along it.
void DollThenRun(uintptr_t move, int frames) { if (g_left > 0 && move) { g_thenMove = move; g_thenFrames = frames; } }

void DollRunAway(float speed) {
    if (g_left <= 0 || g_side < 0) return;
    uintptr_t h = Va(kHidden);
    // the pose pass builds the facing from the 16-bit angles +0x1BE / +0x1C0 (65536 = a full turn; measured 12-09:
    // equal to +0x100 in those units on both fighters): half a turn on them, the run's own root motion then carries
    // the doll away. speed > 0: the position is also driven at that speed (and the facing rewritten every frame).
    for (uintptr_t q : {h, g_slot2}) {
        for (uintptr_t o : {0xEE, 0x1BE, 0x1C0, 0xD98}) *(uint16_t*)(q + o) = (uint16_t)(*(uint16_t*)(q + o) + 0x8000);   // 0xEE / 0xD98: the same angle (move start?)
        float a = *(float*)(q + 0x100) + 3.14159265f; if (a > 3.14159265f) a -= 6.2831853f; *(float*)(q + 0x100) = a;
    }
    g_runAngle = *(float*)(h + 0x100);
    g_runPos[0] = *(float*)(h + 0xF4); g_runPos[1] = *(float*)(h + 0xFC);
    g_vel[0] = speed * sinf(g_runAngle); g_vel[1] = speed * cosf(g_runAngle);
    g_run = speed > 0;
    Log("doll: P%d turns around and runs off (%s)", g_side + 1, g_run ? "driven" : "root motion");
}

void RunAwayPose() {
    g_runPos[0] += g_vel[0]; g_runPos[1] += g_vel[1];
    float c = cosf(g_runAngle), sn = sinf(g_runAngle);
    for (uintptr_t q : {Va(kHidden), g_slot2}) {
        *(float*)(q + 0x100) = g_runAngle;
        for (uintptr_t o : {0xE0, 0xF4, 0x160, 0x1A0}) { *(float*)(q + o) = g_runPos[0]; *(float*)(q + o + 8) = g_runPos[1]; }
        for (uintptr_t m : {0x130, 0x170}) {
            *(float*)(q + m) = c; *(float*)(q + m + 4) = 0; *(float*)(q + m + 8) = -sn;
            *(float*)(q + m + 0x20) = sn; *(float*)(q + m + 0x24) = 0; *(float*)(q + m + 0x28) = c;
        }
    }
}

// Game thread, every battle frame after the game's own pose pass.
void DollTick() {
    if (g_left <= 0 || g_side < 0) return;
    uintptr_t hidden = Va(kHidden), slot2 = g_slot2;
    // hold: the move is over -> the idle move from its first frame, looped (+0x218 = the move whose animation plays)
    bool restart = false;
    if (g_hold && g_frame == g_holdAfter && g_idleMove) restart = true;
    if (g_hold && g_frame > g_holdAfter && g_idleMove) {
        int len = 0, now = 0; Rd(g_idleMove + 0x68, len); Rd(hidden + Off::MoveTimer, now);
        if (len > 2 && now >= len - 1) restart = true;
    }
    for (uintptr_t q : {hidden, slot2}) {
        if (restart) {
            *(uintptr_t*)(q + 0x218) = g_idleMove; *(uintptr_t*)(q + Off::CurMove) = g_idleMove;
            for (uintptr_t o : {0x1D4, 0x1D8, 0x1DC, 0x1E0, 0x1E4, 0x1E8, 0x1F0, 0x1F4}) *(int*)(q + o) = 0;
            for (uintptr_t o : {0x1F8, 0x1FC, 0x200}) *(float*)(q + o) = 0.0f;
        }
        for (uintptr_t o : {0x1D4, 0x1D8, 0x1DC, 0x1E0, 0x1E4, 0x1E8, 0x1F0, 0x1F4}) *(int*)(q + o) += 1;
        for (uintptr_t o : {0x1F8, 0x1FC, 0x200}) *(float*)(q + o) += 1.0f;
    }
    ((FnEval)Va(kEval))(g_spare, 0, 0xFF);
    if (g_run) RunAwayPose();
    uintptr_t bones = 0; Rd(g_spare + 0x820 + 0x28, bones);
    if (bones) {
        ((FnApply)Va(kApply))(bones, hidden + 0x130, 0x16);
        ((FnPost)Va(kPost))(g_spare + 0x4AC0, bones);
    }
    ++g_frame;
    if (g_hold && g_frame > 60 * 12) { Log("doll: P%d held too long, ended", g_side + 1); DollEnd(); return; }
    if (!g_hold && --g_left <= 0) {
        if (g_thenMove) {                         // 12-10 TTT2: the leaving member finishes (launcher / getting up), then runs off
            uintptr_t m = g_thenMove; g_thenMove = 0;
            for (uintptr_t q : {hidden, slot2}) {
                *(uintptr_t*)(q + 0x218) = m; *(uintptr_t*)(q + Off::CurMove) = m;
                for (uintptr_t o : {0x1D4, 0x1D8, 0x1DC, 0x1E0, 0x1E4, 0x1E8, 0x1F0, 0x1F4}) *(int*)(q + o) = 0;
                for (uintptr_t o : {0x1F8, 0x1FC, 0x200}) *(float*)(q + o) = 0.0f;
            }
            g_left = g_thenFrames;
            DollRunAway(0);
            return;
        }
        Log("doll: P%d done after %d frames", g_side + 1, g_frame); DollEnd();
    }
}
