// N1 (12-09): T7TT's own netplay. The game's online battles end with its "abnormality detected" check as soon as a tag
// happens (test 11), so two friends play an OFFLINE Versus match on their own PCs instead and only the inputs travel,
// over Steam P2P (our channel 0x7455, the friend found through the Steam friend list: no lobby, no game server).
//
// Lockstep with input delay: every frame the game turns each fighter's raw input into its buttons in
// 0x140747F50 (rcx = fighter, edx = mode, r8d / r9d = raw input words); that call is detoured. This PC's own device is
// always read from the P1 call (each player uses the usual P1 controls); the host plays side 0, the guest side 1. A
// local input sampled at call k is used at call k + Delay on both PCs; the other side's input waits until it has
// arrived. Both PCs give every call the same values, so the same match is simulated twice (the game's own replays and
// rollback netcode work the same way). Every 60 calls both send a hash of the fighters' state: a difference is logged.
//
// [Netplay] On=1, Role=Auto|Host|Guest, Delay=3. Debug: Test=1 records the calls of a local match to T7Tag_np.bin,
// Test=2 plays that file back into the next match and compares the state hashes (determinism check on one PC; 12-09:
// 140 of 140 checks the same over two rounds).
//
// N2 (12-09, after the first try: "the select screen is a mess, the friend's keyboard did nothing"). Versus wants a
// controller per player (START; the keyboard's START is B and it can only be P1). Each PC now gets a virtual second
// pad (pad.cpp, XInput slot 3) and the mod drives everything that is not the player's own pick:
//   START  : P1 = this PC's keyboard / pad (B pressed for a keyboard-only PC), P2 = the virtual pad
//   select : the player picks on the P1 cursor with the usual TAG/SOLO flow; the picks travel (P_PICK); when both
//            are in, the virtual pad confirms P2 and the commit hooks (select.cpp) load host = P1, guest = P2
//   stage  : the host's random stage (top row), cursor driven by whichever side chooses (virtual pad or keyboard)
//   after  : rematch in 6 s, Esc / pad B = back to the character select, Enter / pad A = rematch now; the host decides
//            (P_MENU) and both PCs press the same item
// The roles: Auto (default) = a random number in HELLO decides, Host / Guest still work.
#include "common.h"
#include <vector>
#include <cstring>
#include <cstdio>
#include <cstddef>

namespace {
// ---------------------------------------------------------------- Steam (SDK 1.32: SteamFriends015, SteamNetworking005)
struct CSteamID { uint64_t id; CSteamID() : id(0) {} explicit CSteamID(uint64_t v) : id(v) {} };
#pragma pack(push, 8)
struct FriendGameInfo { uint64_t gameId; uint32_t ip; uint16_t port, queryPort; CSteamID lobby; };
#pragma pack(pop)
class ISteamFriends {
public:
    virtual const char* GetPersonaName() = 0;
    virtual void SetPersonaName(const char*) = 0;
    virtual int GetPersonaState() = 0;
    virtual int GetFriendCount(int flags) = 0;
    virtual CSteamID GetFriendByIndex(int i, int flags) = 0;
    virtual int GetFriendRelationship(CSteamID) = 0;
    virtual int GetFriendPersonaState(CSteamID) = 0;
    virtual const char* GetFriendPersonaName(CSteamID) = 0;
    virtual bool GetFriendGamePlayed(CSteamID, FriendGameInfo*) = 0;
};
class ISteamNetworking {
public:
    virtual bool SendP2PPacket(CSteamID to, const void* data, uint32_t size, int sendType, int channel) = 0;
    virtual bool IsP2PPacketAvailable(uint32_t* size, int channel) = 0;
    virtual bool ReadP2PPacket(void* dest, uint32_t cap, uint32_t* size, CSteamID* from, int channel) = 0;
    virtual bool AcceptP2PSessionWithUser(CSteamID from) = 0;
};
constexpr int kChannel = 0x7455;
constexpr uint32_t kMagic = 0x314E3754;         // 'T7N1'
constexpr uint32_t kProto = 2;
constexpr uint32_t kAppId = 389730;
ISteamFriends* g_fr = nullptr;
ISteamNetworking* g_nw = nullptr;

uintptr_t Va(uintptr_t va) { return GameBase() + va - 0x140000000; }

// ---------------------------------------------------------------- packets
enum : uint8_t { P_HELLO = 1, P_ACK = 2, P_READY = 3, P_INPUT = 4, P_HASH = 5, P_PICK = 6, P_MENU = 7 };
#pragma pack(push, 1)
struct Hdr { uint32_t magic; uint8_t type; };
struct Hello { Hdr h; uint32_t proto; char build[24]; uint8_t role; int32_t partner; uint8_t boss; uint8_t delay; uint64_t nonce; };
struct Ready { Hdr h; uint32_t battle; uint32_t name[2]; };
struct In { uint32_t dir, btn; };
struct InputPkt { Hdr h; uint32_t battle; uint32_t first; uint8_t n; In e[32]; };
struct HashPkt { Hdr h; uint32_t battle; uint32_t idx; uint32_t hash; };
struct PickPkt { Hdr h; uint8_t inSelect, done; int8_t main, partner; uint8_t mainBoss, partnerBoss, stageCol, stageRow; };
struct MenuPkt { Hdr h; uint8_t kind; uint8_t choice; uint32_t battle; };    // kind 1 = the guest's wish, 2 = the host's decision
#pragma pack(pop)

// ---------------------------------------------------------------- link (worker + receive thread)
SRWLOCK g_lock = SRWLOCK_INIT;
HANDLE g_evt = nullptr;                          // set when a packet arrived
uint64_t g_peer = 0;                             // the friend's Steam id (memory only, never logged)
bool g_paired = false;
int g_peerRole = -1, g_peerPartner = -1; bool g_peerBoss = false; char g_peerBuild[24] = {};
int g_role = 0;                                  // resolved: 0 host (P1), 1 guest (P2)
uint64_t g_nonce = 0;                            // Role=Auto: the lower random number hosts

// 12-09 N2 picks and menus
struct Pick { int main = -1, partner = -1; bool mb = false, pb = false; };
Pick g_peerPick; bool g_peerInSel = false, g_peerDone = false; ULONGLONG g_peerPickAt = 0; int g_peerStage[2] = {1, 0};
int g_menuWish = -1; uint32_t g_menuWishBattle = 0;            // host: the guest's wish
int g_menuDecision = -1; uint32_t g_menuDecisionBattle = 0;    // guest: the host's decision
char g_build[24] = {};
ULONGLONG g_lastHello = 0, g_lastScan = 0;
std::vector<uint64_t> g_cands;                   // friends in TEKKEN 7 right now

// the peer's READY (latest), consumed by a handshake
struct PeerReady { bool have = false; ULONGLONG at = 0; uint32_t battle = 0, name[2] = {}; } g_pr;

// ---------------------------------------------------------------- match state (game thread, inputs under g_lock)
struct Stream { std::vector<In> v; std::vector<uint8_t> has; };
enum Phase { PH_IDLE, PH_RUN, PH_OFF };
Phase g_phase = PH_IDLE;
uint32_t g_battle = 0, g_peerBattle = 0;
Stream g_st[2];                                  // per side: index = that side's call count
uint32_t g_calls[2] = {0, 0};
uint32_t g_produced = 0;                         // local stream entries made so far
In g_lastLocal = {0, 0};
ULONGLONG g_lastCallEnd = 0;
bool g_pending = false; int g_pendCalls = 0;     // a new match seen, waiting for steady calls
int g_delay = 3;
uint32_t g_hash[2][64] = {};                     // [0] own, [1] peer; slot = (idx / 60) % 64, value tagged by idx
uint32_t g_hashIdx[2][64] = {};
bool g_desyncTold = false;
ULONGLONG g_waitTotal = 0; uint32_t g_waits = 0;

// test mode
FILE* g_rec = nullptr;
std::vector<In> g_play[2]; std::vector<std::pair<uint32_t, uint32_t>> g_playHash; size_t g_playHashAt = 0;
bool g_playLoaded = false, g_testTold = false;

int LocalStreamSide() { return g_role; }
// [Netplay] Test=3 (12-09): one-PC rehearsal of the N2 menus. Paired with a pretend friend (host here) who picked
// Heihachi + Jin at once; the match itself runs on local inputs only (P2 = the idle virtual pad).
bool Rehearsal() { return g_cfg.netplayTest == 3; }

void SendRaw(const void* p, uint32_t n, int type) {
    if (g_nw && g_peer) g_nw->SendP2PPacket(CSteamID(g_peer), p, n, type, kChannel);
}
void SendHello(uint64_t to, uint8_t type) {
    Hello h{}; h.h = {kMagic, type}; h.proto = kProto; memcpy(h.build, g_build, sizeof h.build);
    h.role = (uint8_t)g_cfg.netplayRole; h.partner = g_cfg.onlinePartner; h.boss = g_cfg.onlinePartnerBoss; h.delay = (uint8_t)g_cfg.netplayDelay;
    h.nonce = g_nonce;
    g_nw->SendP2PPacket(CSteamID(to), &h, sizeof h, 2, kChannel);
}

void OnPacket(uint64_t from, const uint8_t* d, uint32_t n) {
    if (n < sizeof(Hdr) || ((const Hdr*)d)->magic != kMagic) return;
    uint8_t type = ((const Hdr*)d)->type;
    if (type == P_HELLO || type == P_ACK) {
        if (n < sizeof(Hello)) return;
        const Hello& h = *(const Hello*)d;
        if (h.proto != kProto) { static bool t = false; if (!t) { t = true; Log("netplay: a friend has another T7TT netplay version (%u): not paired", h.proto); } return; }
        // roles: 0 host, 1 guest, 2 auto (the lower random number hosts)
        int mine = g_cfg.netplayRole, theirs = h.role;
        int role = mine != 2 ? mine : theirs != 2 ? 1 - theirs : (g_nonce < h.nonce ? 0 : 1);
        int peerRole = theirs != 2 ? theirs : mine != 2 ? 1 - mine : (h.nonce < g_nonce ? 0 : 1);
        if (role == peerRole) {
            static bool t = false; if (!t) { t = true; Log("netplay: a friend is also %s: one must be Host, the other Guest", role ? "Guest" : "Host"); OverlayToast(L"넷플레이: 둘 다 같은 역할이에요 (둘 다 '자동'으로 두세요)", 5000); }
            return;
        }
        if (type == P_HELLO) SendHello(from, P_ACK);
        AcquireSRWLockExclusive(&g_lock);
        bool fresh = !g_paired || g_peer != from;
        g_peer = from; g_paired = true; g_peerRole = peerRole; g_role = role; g_peerPartner = h.partner; g_peerBoss = kBosses && h.boss != 0;
        memcpy(g_peerBuild, h.build, sizeof g_peerBuild); g_peerBuild[23] = 0;
        ReleaseSRWLockExclusive(&g_lock);
        if (fresh) {
            Log("netplay: paired with a friend (friend = %s, this PC = %s, build %s%s), delay %d", peerRole ? "guest" : "host",
                role ? "guest (P2)" : "host (P1)", g_peerBuild, strcmp(g_peerBuild, g_build) ? " DIFFERENT from this build" : " same build", h.delay);
            OverlayToast(role ? L"넷플레이 연결됨 - 나는 P2 (오프라인 → 대전으로 가세요)" : L"넷플레이 연결됨 - 나는 P1 (오프라인 → 대전으로 가세요)", 6000);
        }
        return;
    }
    if (from != g_peer) return;
    AcquireSRWLockExclusive(&g_lock);
    if (type == P_READY && n >= sizeof(Ready)) {
        const Ready& r = *(const Ready*)d;
        if (!g_pr.have || g_pr.battle != r.battle) { g_pr.have = true; g_pr.at = GetTickCount64(); g_pr.battle = r.battle; g_pr.name[0] = r.name[0]; g_pr.name[1] = r.name[1]; }
    } else if (type == P_INPUT && n >= offsetof(InputPkt, e)) {
        const InputPkt& p = *(const InputPkt*)d;
        int side = 1 - LocalStreamSide();
        if (g_phase == PH_RUN && p.battle == g_peerBattle && p.n <= 32 && n >= offsetof(InputPkt, e) + p.n * sizeof(In)) {
            Stream& s = g_st[side];
            uint32_t need = p.first + p.n;
            if (s.v.size() < need) { s.v.resize(need); s.has.resize(need, 0); }
            for (uint32_t i = 0; i < p.n; ++i) { s.v[p.first + i] = p.e[i]; s.has[p.first + i] = 1; }
        }
    } else if (type == P_PICK && n >= sizeof(PickPkt)) {
        const PickPkt& k = *(const PickPkt*)d;
        g_peerInSel = k.inSelect != 0; g_peerDone = k.done != 0; g_peerPickAt = GetTickCount64();
        g_peerPick.main = k.main; g_peerPick.partner = k.partner; g_peerPick.mb = kBosses && k.mainBoss != 0; g_peerPick.pb = kBosses && k.partnerBoss != 0;
        g_peerStage[0] = k.stageCol; g_peerStage[1] = k.stageRow;
    } else if (type == P_MENU && n >= sizeof(MenuPkt)) {
        const MenuPkt& m = *(const MenuPkt*)d;
        if (m.kind == 1 && g_role == 0) { g_menuWish = m.choice; g_menuWishBattle = m.battle; }
        if (m.kind == 2 && g_role == 1) { g_menuDecision = m.choice; g_menuDecisionBattle = m.battle; }
    } else if (type == P_HASH && n >= sizeof(HashPkt)) {
        const HashPkt& h = *(const HashPkt*)d;
        if (h.battle == g_peerBattle) { int k = (h.idx / 60) % 64; g_hash[1][k] = h.hash; g_hashIdx[1][k] = h.idx + 1; }
    }
    ReleaseSRWLockExclusive(&g_lock);
}

DWORD WINAPI RecvThread(void*) {
    static uint8_t buf[2048];
    for (;;) {
        uint32_t sz = 0; bool got = false;
        while (g_nw && g_nw->IsP2PPacketAvailable(&sz, kChannel)) {
            CSteamID from; uint32_t n = 0;
            if (!g_nw->ReadP2PPacket(buf, sizeof buf, &n, &from, kChannel)) break;
            OnPacket(from.id, buf, n < sizeof buf ? n : sizeof buf);
            got = true;
        }
        if (got) SetEvent(g_evt);
        Sleep(1);
    }
}

bool SteamUp() {
    if (g_nw && g_fr) return true;
    HMODULE sm = GetModuleHandleW(L"steam_api64.dll");
    if (!sm) return false;
    auto ff = (ISteamFriends*(*)())GetProcAddress(sm, "SteamFriends");
    auto fn = (ISteamNetworking*(*)())GetProcAddress(sm, "SteamNetworking");
    if (!ff || !fn) return false;
    g_fr = ff(); g_nw = fn();
    if (!g_fr || !g_nw) { g_fr = nullptr; g_nw = nullptr; return false; }
    g_evt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE t = CreateThread(nullptr, 0, RecvThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    Log("netplay: Steam ready, looking for a friend in TEKKEN 7 with T7TT netplay (role %s)", g_cfg.netplayRole == 2 ? "auto" : g_cfg.netplayRole ? "guest" : "host");
    return true;
}

// ---------------------------------------------------------------- state hash
uint32_t Fnv(uint32_t h, const void* p, size_t n) { auto b = (const uint8_t*)p; for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u; return h; }
uint32_t StateHash() {
    uint32_t h = 2166136261u;
    for (int s = 0; s < 2; ++s) {
        uintptr_t p = GamePlayer(s); if (!p) continue;
        uint32_t pos[3]{}; int32_t pct = 0, mt = 0; uint16_t mv = 0;
        Rd(p + 0xF4, pos); Rd(p + Off::HealthPct, pct); Rd(p + Off::MoveId, mv); Rd(p + Off::MoveTimer, mt);
        h = Fnv(h, pos, sizeof pos); h = Fnv(h, &pct, 4); h = Fnv(h, &mv, 2); h = Fnv(h, &mt, 4);
    }
    return h;
}
uint32_t NameHash(int side) {
    uintptr_t p = GamePlayer(side), mi = 0, nm = 0;
    if (!p || !Rd(p + Off::Motbin, mi) || !mi || !Rd(mi + Mi::Name, nm) || !nm) return 0;
    std::string s = ReadCStr(nm, 40);
    return Fnv(2166136261u, s.data(), s.size());
}

// ---------------------------------------------------------------- the detour
using FnDecode = uintptr_t(__fastcall*)(uintptr_t, int, uint32_t, uint32_t, uint64_t);
FnDecode g_orig = nullptr;

void NewBattle() {
    ++g_battle;
    AcquireSRWLockExclusive(&g_lock);
    for (auto& s : g_st) { s.v.clear(); s.has.clear(); }
    memset(g_hash, 0, sizeof g_hash); memset(g_hashIdx, 0, sizeof g_hashIdx);
    ReleaseSRWLockExclusive(&g_lock);
    g_calls[0] = g_calls[1] = 0; g_produced = 0; g_lastLocal = {0, 0}; g_desyncTold = false; g_waitTotal = 0; g_waits = 0;
    g_phase = PH_OFF;
}

void Produce(uint32_t upTo) {                    // local stream entries [g_produced, upTo] from the latest local input
    int side = LocalStreamSide();
    InputPkt p{}; p.h = {kMagic, P_INPUT}; p.battle = g_battle;
    AcquireSRWLockExclusive(&g_lock);
    Stream& s = g_st[side];
    while (g_produced <= upTo) {
        if (s.v.size() <= g_produced) { s.v.resize(g_produced + 1); s.has.resize(g_produced + 1, 0); }
        s.v[g_produced] = g_produced < (uint32_t)g_delay ? In{0, 0} : g_lastLocal;
        s.has[g_produced] = 1; ++g_produced;
    }
    uint32_t n = g_produced < 32 ? g_produced : 32;       // the last 32 entries every time (packet loss)
    p.first = g_produced - n; p.n = (uint8_t)n;
    for (uint32_t i = 0; i < n; ++i) p.e[i] = s.v[p.first + i];
    ReleaseSRWLockExclusive(&g_lock);
    SendRaw(&p, (uint32_t)(offsetof(InputPkt, e) + n * sizeof(In)), 0);
}

bool Handshake() {                               // first call of a match: both PCs agree, or this match is local
    Ready r{}; r.h = {kMagic, P_READY}; r.battle = g_battle; r.name[0] = NameHash(0); r.name[1] = NameHash(1);
    ULONGLONG t0 = GetTickCount64(), lastSend = 0;
    OverlayToast(L"넷플레이: 상대 기다리는 중...", 30000);
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now - lastSend > 150) { lastSend = now; SendRaw(&r, sizeof r, 2); }
        AcquireSRWLockShared(&g_lock);
        PeerReady pr = g_pr;
        ReleaseSRWLockShared(&g_lock);
        if (pr.have && now - pr.at < 60000) {
            // keep sending a little so the peer has ours too, then start
            for (int i = 0; i < 3; ++i) { SendRaw(&r, sizeof r, 2); Sleep(20); }
            AcquireSRWLockExclusive(&g_lock); g_pr.have = false; g_peerBattle = pr.battle; ReleaseSRWLockExclusive(&g_lock);
            if (pr.name[0] != r.name[0] || pr.name[1] != r.name[1]) {
                Log("netplay: the two PCs loaded different fighters (P1 %s, P2 %s): this match is not linked",
                    pr.name[0] == r.name[0] ? "same" : "DIFFERENT", pr.name[1] == r.name[1] ? "same" : "DIFFERENT");
                OverlayToast(L"넷플레이: 두 PC의 캐릭터가 달라요 (P1=호스트, P2=게스트 캐릭터로 맞춰 주세요)", 8000);
                return false;
            }
            Log("netplay: match %u linked (peer match %u), delay %d frames, waited %llu ms", g_battle, pr.battle, g_delay, now - t0);
            OverlayToast(L"넷플레이 시작", 1500);
            return true;
        }
        if (now - t0 > 30000) { Log("netplay: the friend did not start a match within 30 s: this match is not linked"); OverlayToast(L"넷플레이: 상대가 대전을 시작하지 않았어요", 5000); return false; }
        WaitForSingleObject(g_evt, 10);
    }
}

In WaitRemote(int side, uint32_t idx) {
    ULONGLONG t0 = 0, lastResend = 0; bool toast = false;
    for (;;) {
        AcquireSRWLockShared(&g_lock);
        Stream& s = g_st[side];
        bool ok = idx < s.has.size() && s.has[idx];
        In v = ok ? s.v[idx] : In{0, 0};
        ReleaseSRWLockShared(&g_lock);
        if (ok) { if (t0) { g_waitTotal += GetTickCount64() - t0; ++g_waits; } return v; }
        ULONGLONG now = GetTickCount64();
        if (!t0) t0 = now;
        if (now - lastResend > 50) { lastResend = now; if (g_produced) Produce(g_produced - 1); }   // our last inputs again
        if (!toast && now - t0 > 1000) { toast = true; OverlayToast(L"넷플레이: 상대 입력 기다리는 중...", 3000); }
        if (now - t0 > 15000) {
            Log("netplay: no input from the friend for 15 s (side %d call %u): the link of this match ends here", side + 1, idx);
            OverlayToast(L"넷플레이 끊김: 상대 응답 없음", 6000);
            g_phase = PH_OFF;
            return {0, 0};
        }
        WaitForSingleObject(g_evt, 2);
    }
}

void CheckHash(uint32_t idx) {                   // every 60 calls of side 0
    uint32_t h = StateHash();
    HashPkt p{}; p.h = {kMagic, P_HASH}; p.battle = g_battle; p.idx = idx; p.hash = h;
    SendRaw(&p, sizeof p, 2);
    AcquireSRWLockExclusive(&g_lock);
    int k = (idx / 60) % 64; g_hash[0][k] = h; g_hashIdx[0][k] = idx + 1;
    // compare every slot both sides have for the same call
    for (int i = 0; i < 64 && !g_desyncTold; ++i)
        if (g_hashIdx[0][i] && g_hashIdx[0][i] == g_hashIdx[1][i] && g_hash[0][i] != g_hash[1][i]) {
            g_desyncTold = true;
            Log("netplay: DESYNC: the fight state differs from the friend's at call %u (%08X vs %08X)", g_hashIdx[0][i] - 1, g_hash[0][i], g_hash[1][i]);
        }
    ReleaseSRWLockExclusive(&g_lock);
    if (g_desyncTold) { static uint32_t toldBattle = 0; if (toldBattle != g_battle) { toldBattle = g_battle; OverlayToast(L"넷플레이: 두 화면이 어긋났어요 (로그 확인)", 5000); } }
    if (idx && idx % 600 == 0) {
        Log("netplay: call %u, waited for the friend %u times, %llu ms in all", idx, g_waits, g_waitTotal);
    }
}

// Test=1 / Test=2 (one PC)
void TestCall(int side, uint32_t idx, uint32_t& dir, uint32_t& btn) {
    if (g_cfg.netplayTest == 1) {
        if (!g_rec) {
            std::wstring path = ModuleDir(g_selfModule) + L"T7Tag_np.bin";
            g_rec = _wfopen(path.c_str(), L"wb");
            Log("netplay test: recording this match's inputs to T7Tag_np.bin %s", g_rec ? "" : "FAILED");
        }
        if (!g_rec) return;
        uint32_t r[4] = {(uint32_t)side, idx, dir, btn};
        fwrite(r, sizeof r, 1, g_rec);
        if (side == 0 && idx % 60 == 0) { uint32_t hh[4] = {9, idx, StateHash(), 0}; fwrite(hh, sizeof hh, 1, g_rec); fflush(g_rec); }
        return;
    }
    if (!g_playLoaded) {
        g_playLoaded = true;
        std::wstring path = ModuleDir(g_selfModule) + L"T7Tag_np.bin";
        FILE* f = _wfopen(path.c_str(), L"rb");
        uint32_t r[4];
        while (f && fread(r, sizeof r, 1, f) == 1) {
            if (r[0] == 9) { g_playHash.push_back({r[1], r[2]}); continue; }
            if (r[0] > 1) continue;
            auto& v = g_play[r[0]]; if (v.size() <= r[1]) v.resize(r[1] + 1); v[r[1]] = {r[2], r[3]};
        }
        if (f) fclose(f);
        Log("netplay test: playing back %zu / %zu calls and %zu hashes from T7Tag_np.bin", g_play[0].size(), g_play[1].size(), g_playHash.size());
    }
    if (idx < g_play[side].size()) { dir = g_play[side][idx].dir; btn = g_play[side][idx].btn; }
    else if (!g_testTold) { g_testTold = true; Log("netplay test: playback ended at side %d call %u", side + 1, idx); }
    if (side == 0 && idx % 60 == 0) {
        uint32_t h = StateHash();
        while (g_playHashAt < g_playHash.size() && g_playHash[g_playHashAt].first < idx) ++g_playHashAt;
        if (g_playHashAt < g_playHash.size() && g_playHash[g_playHashAt].first == idx) {
            bool same = g_playHash[g_playHashAt].second == h;
            static int bad = 0, good = 0;
            same ? ++good : ++bad;
            if (!same && bad <= 5) Log("netplay test: call %u state DIFFERS from the recording (%08X vs %08X)", idx, h, g_playHash[g_playHashAt].second);
            if ((good + bad) % 10 == 0) Log("netplay test: %d checks same, %d different (call %u)", good, bad, idx);
        }
    }
}

uintptr_t __fastcall HkDecode(uintptr_t pl, int mode, uint32_t dir, uint32_t btn, uint64_t a5) {
    int side = pl && pl == GamePlayer(0) ? 0 : pl && pl == GamePlayer(1) ? 1 : -1;
    if (side < 0) return g_orig(pl, mode, dir, btn, a5);
    ULONGLONG now = GetTickCount64();
    if (g_lastCallEnd && now - g_lastCallEnd > 300 && now - g_lastCallEnd <= 5000)
        Log("netplay: %llu ms without fighter input (side %d call %u)", now - g_lastCallEnd, side + 1, g_calls[side]);
    bool linkable = NetplayPaired() && (!g_cfg.netplayTest || Rehearsal());
    if (now - g_lastCallEnd > 5000) {            // results / select / loading in between: a new match
        if (g_lastCallEnd) Log("netplay: new match after %llu ms without fighter input (the last one had %u / %u calls)", now - g_lastCallEnd, g_calls[0], g_calls[1]);
        if (linkable) { g_pending = true; g_pendCalls = 0; }
        else {
            NewBattle();
            if (g_cfg.netplayTest) { if (g_rec) { fclose(g_rec); g_rec = nullptr; } g_playLoaded = false; g_testTold = false; g_playHashAt = 0; }
        }
    }
    // 12-09: coming back from the character select the game makes ONE call per fighter while loading, then nothing for
    // ~9 s. A PC that loads differently may not, so a match starts at the first steady run of calls (6 in a row, less
    // than 200 ms apart); until then both fighters get no input (the same on both PCs).
    if (g_pending) {
        g_pendCalls = g_lastCallEnd && now - g_lastCallEnd < 200 ? g_pendCalls + 1 : 0;
        if (g_pendCalls < 6) {
            uintptr_t r = g_orig(pl, mode, 0, 0, a5);
            g_lastCallEnd = GetTickCount64();
            return r;
        }
        g_pending = false;
        NewBattle();
        if (Rehearsal()) Log("netplay rehearsal: match %u starts (no friend: local inputs only)", g_battle);
        else g_phase = Handshake() ? PH_RUN : PH_OFF;
        now = GetTickCount64();
    }
    uint32_t idx = g_calls[side]++;
    if (g_cfg.netplayTest && !Rehearsal()) { TestCall(side, idx, dir, btn); }
    else if (g_phase == PH_RUN) {
        int me = LocalStreamSide();
        if (side == 0) { g_lastLocal = {dir, btn}; if (idx % 60 == 0) CheckHash(idx); Produce(g_calls[0] - 1 + g_delay); }
        In v;
        if (side == me) {
            if (idx >= g_produced) Produce(idx);
            AcquireSRWLockShared(&g_lock); v = g_st[me].v[idx]; ReleaseSRWLockShared(&g_lock);
        } else v = WaitRemote(side, idx);
        dir = v.dir; btn = v.btn;
    }
    uintptr_t r = g_orig(pl, mode, dir, btn, a5);
    g_lastCallEnd = GetTickCount64();
    return r;
}

void* Detour(uintptr_t at, const uint8_t* expect, size_t n, void* to) {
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

// ---------------------------------------------------------------- N2 menu driver (worker thread, 12-09)
// Game objects (measured 12-09, read only): [0x1434D65C0] select screen (+8 = players that pressed START in Versus),
// [0x1434D6918] stage select (+0x160 non-zero while it takes input, +0x178 column, +0x17C row, 11 x 3 cells, (0,0) =
// random), [0x1434D68E0] the menu after a Versus match (+0x28 cursor: 0 rematch .. 3 character select, 4 main menu).
constexpr WORD kA = 0x1000, kB = 0x2000, kStart = 0x10, kUp = 1, kDown = 2, kLeft = 4, kRight = 8;
volatile bool g_block = false;
volatile LONG g_padDown = 0;                     // latched new presses of real pads (menu wishes)
Pick g_localPick, g_commit[2]; bool g_localDone = false; volatile bool g_commitOn = false;
int g_myStage[2] = {1, 0};
bool g_ctxVs = false;                            // the last select screen was a netplay Versus one
ULONGLONG g_lastPickSend = 0, g_lastStart = 0, g_lastConfirm = 0, g_lastB = 0;
bool g_toldWaitPick = false, g_toldClaim = false;
// stage / after-match automation
struct Nav { int dev = 0; int tries = 0; int lastPos = -1; int still = 0; int confirms = 0; ULONGLONG at = 0, start = 0; bool done = false; };
Nav g_stageNav, g_resNav;
uint32_t g_resBattle = 0; ULONGLONG g_resOpenAt = 0; int g_resChoice = -1; bool g_resTold = false;

uintptr_t Obj(uintptr_t va) { uintptr_t o = 0; Rd(Va(va), o); return o; }

Pick LocalPickNow() {
    Pick p;
    if (g_sel.armed[0] && g_sel.firstId[0] >= 0) {
        p.main = g_sel.firstId[0];
        p.partner = g_sel.partnerId[0] != p.main ? g_sel.partnerId[0] : -1;
        p.pb = p.partner >= 0 && g_sel.partnerBoss[0];
    } else p.main = g_sel.pickedId[0];
    p.mb = p.main >= 0 && g_sel.mainBoss[0] == p.main;
    return p;
}

void SendPick(bool inSel) {
    PickPkt k{}; k.h = {kMagic, P_PICK}; k.inSelect = inSel; k.done = g_localDone;
    k.main = (int8_t)g_localPick.main; k.partner = (int8_t)g_localPick.partner; k.mainBoss = g_localPick.mb; k.partnerBoss = g_localPick.pb;
    k.stageCol = (uint8_t)g_myStage[0]; k.stageRow = (uint8_t)g_myStage[1];
    SendRaw(&k, sizeof k, 2);
}

// one step toward a menu cell. dev: 0 = not known yet, 1 = the virtual pad chooses (P2), 2 = the keyboard (P1)
// returns true when the cursor is on the target (then the caller confirms)
bool NavStep(Nav& n, int pos, int target, bool horizontal, int curRow = 0, int wantRow = 0) {
    ULONGLONG now = GetTickCount64();
    if (pos == target && curRow == wantRow) return true;
    if (now - n.at < 300 || !VPadIdle()) return false;
    if (n.lastPos == pos * 16 + curRow && n.tries) {          // three presses without a move: the other side chooses
        if (++n.still >= 3) { n.dev = n.dev == 2 ? 1 : 2; n.still = 0; Log("netplay: menu chooser = %s", n.dev == 2 ? "this PC's P1 (keyboard presses)" : "P2 (virtual pad)"); }
    } else { n.still = 0; if (n.tries && !n.dev) n.dev = 1; }
    n.lastPos = pos * 16 + curRow; n.at = now; ++n.tries;
    bool kb = n.dev == 2;
    WORD m; int vk;
    if (curRow != wantRow) { bool up = curRow > wantRow; m = up ? kUp : kDown; vk = up ? 'W' : 'S'; }
    else if (horizontal) { bool l = pos > target; m = l ? kLeft : kRight; vk = l ? 'A' : 'D'; }
    else { bool up = pos > target; m = up ? kUp : kDown; vk = up ? 'W' : 'S'; }
    if (kb) InputSynthPress(vk); else VPadTap(m);
    return false;
}
void NavConfirm(Nav& n) { if (n.dev == 2) InputSynthPress(VK_RETURN); else VPadTap(kA); }

bool KeyEdge(int vk, bool& was) { bool d = GameWindowInFront() && (GetAsyncKeyState(vk) & 0x8000); bool e = d && !was; was = d; return e; }

void MenuTick() {
    ULONGLONG now = GetTickCount64();
    bool paired = NetplayPaired();
    uintptr_t sel = Obj(0x1434D65C0), stg = Obj(0x1434D6918), res = Obj(0x1434D68E0);
    bool inSel = sel && g_sel.open;
    if (Rehearsal()) { g_peerInSel = inSel; g_peerDone = true; g_peerPickAt = now; g_peerPick.main = 8; g_peerPick.partner = 6; }
    static bool wasSel = false;
    if (inSel && !wasSel) {                                     // a new select session
        g_commitOn = false; g_localDone = false; g_localPick = Pick{}; g_toldWaitPick = false; g_toldClaim = false;
        g_stageNav = Nav{}; g_ctxVs = paired && SelectVs();
        if (g_role == 0) { g_myStage[0] = 1 + (int)((GetTickCount64() ^ (uint64_t)__rdtsc()) % 10); g_myStage[1] = 0; }
    }
    wasSel = inSel;
    if (!paired) {
        g_block = false;
        static ULONGLONG told = 0;
        if (g_cfg.netplay && inSel && SelectVs() && SelectClaimed() == 1 && now - told > 8000) {
            told = now; OverlayToast(L"넷플레이: 친구와 아직 연결 안 됨 (둘 다 T7TT 넷플레이 켜고 철권 실행)", 5000);
        }
        return;
    }
    if (inSel) g_ctxVs = g_ctxVs || SelectVs();
    // ---- select screen
    if (inSel && SelectVs()) {
        g_block = false;
        int claimed = SelectClaimed();
        if (claimed == 0) {
            if (!g_toldClaim) { g_toldClaim = true; OverlayToast(L"넷플레이: 키보드 B 또는 패드 START로 시작하세요", 6000); }
            if (!PadRealConnected() && GameWindowInFront() && now - g_lastB > 1500) {
                g_lastB = now; InputSynthPress('B'); Log("netplay: P1 START for this PC's keyboard (B)");
            }
        } else if (claimed == 1) {
            static int n = 0;
            if (now - g_lastStart > 700 && VPadIdle()) { g_lastStart = now; VPadTap(kStart); if (n++ < 3) Log("netplay: P2 START by the virtual pad"); }
        } else if (claimed == 2) {
            bool done = g_sel.phase[0] == PH_DONE;
            if (done && !g_commitOn) { g_localPick = LocalPickNow(); }
            if (done != g_localDone) {
                g_localDone = done;
                if (done) Log("netplay: my pick %d + %d%s%s", g_localPick.main, g_localPick.partner, g_localPick.mb ? " (main boss)" : "", g_localPick.pb ? " (partner boss)" : "");
                else if (g_commitOn) { g_commitOn = false; Log("netplay: my pick taken back"); }
            }
            bool peerOk = g_peerInSel && g_peerDone && now - g_peerPickAt < 2000 && g_peerPick.main >= 0;
            if (done && !peerOk && !g_toldWaitPick) { g_toldWaitPick = true; OverlayToast(L"넷플레이: 친구가 고르는 중...", 4000); }
            if (done && peerOk && !g_commitOn) {
                g_commit[g_role] = g_localPick; g_commit[1 - g_role] = g_peerPick; g_commitOn = true; g_lastConfirm = 0;
                Log("netplay: picks agreed: P1 %d + %d, P2 %d + %d", g_commit[0].main, g_commit[0].partner, g_commit[1].main, g_commit[1].partner);
            }
            if (g_commitOn && g_sel.pickedId[1] < 0 && now - g_lastConfirm > 1500 && VPadIdle()) {
                g_lastConfirm = now; VPadTap(kA); Log("netplay: P2 confirmed by the virtual pad");
            }
        }
    }
    if (now - g_lastPickSend > 250) { g_lastPickSend = now; SendPick(inSel); }
    // ---- stage select (once per select session)
    uintptr_t stgOn = 0;
    if (stg) Rd(stg + 0x160, stgOn);
    bool stage = g_ctxVs && stg && stgOn && !inSel && !TagInFight();
    if (stage && !g_stageNav.done) {
        g_block = true;
        if (!g_stageNav.start) { g_stageNav.start = now; Log("netplay: stage select, target cell %d,%d", g_role == 0 ? g_myStage[0] : g_peerStage[0], g_role == 0 ? g_myStage[1] : g_peerStage[1]); }
        int col = 0, row = 0; Rd(stg + 0x178, col); Rd(stg + 0x17C, row);
        if (now - g_stageNav.start < 700) return;                  // the screen's own fade-in takes no input
        int tc = g_role == 0 ? g_myStage[0] : g_peerStage[0], tr = g_role == 0 ? g_myStage[1] : g_peerStage[1];
        // one confirm, then 1.5 s to see it taken (a press too many could skip an intro on one PC only)
        if (NavStep(g_stageNav, col, tc, true, row, tr) && now - g_stageNav.at > 1500 && VPadIdle()) {
            if (g_stageNav.confirms++ >= 1) g_stageNav.dev = g_stageNav.dev == 2 ? 1 : 2;   // not taken: the other device
            if (g_stageNav.dev == 0) g_stageNav.dev = 1;
            NavConfirm(g_stageNav); g_stageNav.at = now;
            static ULONGLONG lastLog = 0; if (now - lastLog > 1000) { lastLog = now; Log("netplay: stage %d,%d confirm (%s)", col, row, g_stageNav.dev == 2 ? "keyboard" : "virtual pad"); }
        }
        if (now - g_stageNav.start > 15000) {
            g_stageNav.done = true; g_block = false;
            Log("netplay: stage select not finished by the mod in 15 s: left to the players");
            OverlayToast(L"넷플레이: 스테이지를 직접 고르세요 (두 PC 같은 것으로)", 6000);
        }
    } else if (!stage && g_stageNav.start && !g_stageNav.done) { g_stageNav.done = true; g_block = false; }
    // ---- the menu after a match
    int cur = -1; if (res) Rd(res + 0x28, cur);
    bool resOn = g_ctxVs && res && !inSel && cur >= 0 && cur <= 4 && !TagInFight();
    if (resOn) {
        uint32_t b = g_role == 0 ? g_battle : g_peerBattle;
        if (g_resBattle != b || !g_resOpenAt) {
            g_resBattle = b; g_resOpenAt = now; g_resChoice = -1; g_resNav = Nav{}; g_resTold = false; g_padDown = 0;
            OverlayToast(L"넷플레이: 6초 뒤 재대결 · Esc(패드 B) = 캐릭터 다시 고르기 · Enter(패드 A) = 바로 재대결", 6000);
            Log("netplay: after-match menu (match %u)", b);
        }
        g_block = !g_resNav.done;
        if (!g_resNav.done) {
            static bool wEsc = false, wEnt = false;
            LONG pd = InterlockedExchange(&g_padDown, 0);
            int wish = KeyEdge(VK_ESCAPE, wEsc) || (pd & kB) ? 3 : KeyEdge(VK_RETURN, wEnt) || (pd & kA) ? 0 : -1;
            if (g_role == 0) {
                if (g_resChoice < 0) {
                    if (wish >= 0) g_resChoice = wish;
                    else if (g_menuWish >= 0 && g_menuWishBattle == b) g_resChoice = g_menuWish;
                    else if (now - g_resOpenAt > 6000) g_resChoice = 0;
                    if (g_resChoice >= 0) Log("netplay: after the match: %s", g_resChoice ? "character select" : "rematch");
                }
                if (g_resChoice >= 0) { MenuPkt m{}; m.h = {kMagic, P_MENU}; m.kind = 2; m.choice = (uint8_t)g_resChoice; m.battle = b; SendRaw(&m, sizeof m, 2); }
            } else {
                if (wish >= 0) { MenuPkt m{}; m.h = {kMagic, P_MENU}; m.kind = 1; m.choice = (uint8_t)wish; m.battle = b; SendRaw(&m, sizeof m, 2); }
                if (g_resChoice < 0 && g_menuDecision >= 0 && g_menuDecisionBattle == b) {
                    g_resChoice = g_menuDecision; Log("netplay: after the match (the host's choice): %s", g_resChoice ? "character select" : "rematch");
                }
            }
            // every item but the rematch asks "are you sure?" with NO selected: confirm, LEFT = YES, confirm
            static int dlg = 0;                               // 0 menu, 1 the item confirmed (dialog?), 2 YES chosen
            if (g_resNav.confirms == 0) dlg = 0;
            if (g_resChoice >= 0 && dlg == 1 && now - g_resNav.at > 1000 && VPadIdle()) {   // the dialog's fade-in
                if (g_resNav.dev == 2) InputSynthPress('A'); else VPadTap(kLeft);
                dlg = 2; g_resNav.at = now;
            } else if (g_resChoice >= 0 && dlg == 2 && now - g_resNav.at > 500 && VPadIdle()) {
                NavConfirm(g_resNav); dlg = 3; g_resNav.at = now; Log("netplay: after-match dialog: YES");
            } else if (g_resChoice >= 0 && dlg == 3 && now - g_resNav.at > 2000) {
                dlg = 0;                                      // still here: NO was taken or no dialog came, again
            } else if (g_resChoice >= 0 && (dlg == 0 || (dlg == 1 && g_resChoice == 0)) && now - g_resOpenAt > 700 &&
                       NavStep(g_resNav, cur, g_resChoice, false) && now - g_resNav.at > 1500 && VPadIdle()) {
                if (g_resNav.confirms++ >= 1 && g_resChoice == 0) g_resNav.dev = g_resNav.dev == 2 ? 1 : 2;
                if (g_resNav.dev == 0) g_resNav.dev = 1;
                NavConfirm(g_resNav); g_resNav.at = now; dlg = g_resChoice ? 1 : 0;
                Log("netplay: after-match item %d confirm (%s)", cur, g_resNav.dev == 2 ? "keyboard" : "virtual pad");
                if (g_resNav.confirms >= 6) g_resNav.done = true;
            }
            if (now - g_resOpenAt > 25000 && !g_resTold) {
                g_resTold = true; g_resNav.done = true; g_block = false;
                Log("netplay: the after-match menu was not finished by the mod in 25 s: left to the players");
                OverlayToast(L"넷플레이: 메뉴를 직접 고르세요 (두 PC 같은 것으로)", 6000);
            }
        }
    } else {
        if (g_resOpenAt && !g_resNav.done) { g_resNav.done = true; }
        g_resOpenAt = 0;
        if (!stage) g_block = false;
    }
}
}  // namespace

void NetplayPadSeen(unsigned short down) { if (down) InterlockedOr(&g_padDown, down); }
bool NetplayBlockInput() { return g_block && NetplayPaired(); }
int NetplayCommitMain(int side) {
    if (!g_commitOn || !NetplayPaired() || side < 0 || side > 1) return -1;
    const Pick& p = g_commit[side];
    if (p.main < 0 || p.main > 60) return -1;
    // the tag code (match setup) reads the teams from the select state, the same way as offline
    g_sel.armed[side] = p.partner >= 0; g_sel.firstId[side] = p.main; g_sel.partnerId[side] = p.partner;
    g_sel.mainBoss[side] = p.mb ? p.main : -1; g_sel.partnerBoss[side] = p.pb;
    return p.main;
}

void NetplayInstall() {
    if (!g_cfg.netplay && !g_cfg.netplayTest) return;
    g_nonce = ((uint64_t)__rdtsc() * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)GetCurrentProcessId() << 32) ^ GetTickCount64();
    g_role = g_cfg.netplayRole == 1 ? 1 : 0;
    snprintf(g_build, sizeof g_build, "%s %s", __DATE__, __TIME__);
    if (Rehearsal()) { g_role = 0; memcpy(g_peerBuild, g_build, sizeof g_peerBuild); }
    g_delay = g_cfg.netplayDelay < 0 ? 0 : g_cfg.netplayDelay > 10 ? 10 : g_cfg.netplayDelay;
    // 0x140747F50: mov [rsp+8],rbx; mov [rsp+18],r8d; mov [rsp+10],edx (14 bytes)
    static const uint8_t ex[14] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x44, 0x89, 0x44, 0x24, 0x18, 0x89, 0x54, 0x24, 0x10};
    g_orig = (FnDecode)Detour(Va(0x140747F50), ex, sizeof ex, (void*)&HkDecode);
    Log("netplay: fighter input hook %s (%s, delay %d)", g_orig ? "installed" : "NOT installed (bytes differ)",
        Rehearsal() ? "REHEARSAL: a pretend friend picks Heihachi + Jin" : g_cfg.netplayTest ? (g_cfg.netplayTest == 1 ? "TEST record" : "TEST playback") : g_cfg.netplayRole == 2 ? "auto role" : g_cfg.netplayRole ? "guest" : "host", g_delay);
}

// worker thread: find the friend (friends playing TEKKEN 7 get a HELLO every second until one answers)
void NetplayTick() {
    if (Rehearsal() && g_orig) { MenuTick(); return; }
    if (!g_cfg.netplay || g_cfg.netplayTest || !g_orig || !SteamUp()) return;
    ULONGLONG now = GetTickCount64();
    if (now - g_lastScan > 5000) {
        g_lastScan = now;
        std::vector<uint64_t> c;
        int n = g_fr->GetFriendCount(4);
        for (int i = 0; i < n && i < 500; ++i) {
            CSteamID f = g_fr->GetFriendByIndex(i, 4);
            FriendGameInfo gi{};
            if (f.id && g_fr->GetFriendGamePlayed(f, &gi) && (gi.gameId & 0xFFFFFF) == kAppId) c.push_back(f.id);
        }
        static size_t told = (size_t)-1;
        if (c.size() != told) { told = c.size(); Log("netplay: %zu friend(s) in TEKKEN 7 now", c.size()); }
        AcquireSRWLockExclusive(&g_lock); g_cands = c; ReleaseSRWLockExclusive(&g_lock);
    }
    MenuTick();
    if (now - g_lastHello > 1000) {
        g_lastHello = now;
        AcquireSRWLockShared(&g_lock);
        std::vector<uint64_t> c = g_cands; uint64_t peer = g_peer; bool paired = g_paired;
        ReleaseSRWLockShared(&g_lock);
        if (paired) SendHello(peer, P_HELLO);                // keep-alive (and the partner choice)
        else for (uint64_t id : c) SendHello(id, P_HELLO);
    }
}

// never inside the game's own online lobby: there the game's rules (and its abnormal-play check) stay untouched
bool InGameLobby() { uint64_t l = 0; return !Rd(GameBase() + 0x34CEEF8, l) || l != 0; }
bool NetplayPaired() { return ((g_cfg.netplay && !g_cfg.netplayTest && g_paired) || Rehearsal()) && !InGameLobby(); }
int NetplayLocalSide() { return LocalStreamSide(); }
bool NetplayTeam(int side, int& partner, bool& boss) {
    if (!NetplayPaired()) return false;
    if (side == LocalStreamSide()) { partner = g_cfg.onlinePartner; boss = g_cfg.onlinePartnerBoss; }
    else { AcquireSRWLockShared(&g_lock); partner = g_peerPartner; boss = g_peerBoss; ReleaseSRWLockShared(&g_lock); }
    return true;
}
bool NetplaySameBuild() { return NetplayPaired() && !strcmp(g_peerBuild, g_build); }
