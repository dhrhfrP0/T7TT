// O3 (12-06): online link between two T7TT players over Steam P2P (the game's own Steam session, own channel).
// Step 1 = diagnostics only ([Online] Test=1): the tag stays off online. In an online lobby both machines send a
// HELLO (mod build, data stamp, data CRC, which side this PC plays) and answer with an ACK; the log shows whether the
// link works, whether both have the same data, and the local side. The battle start (NetManager::GetSyncBattleStart)
// waits up to 10 s for the link so both machines know the outcome before the first frame.
// Steam interfaces are called through their vtables (same order as the Steamworks SDK; TKMovesets does the same:
// github.com/Kiloutre/TKMovesets, GPL-3.0, MovesetLoader_t7_Networking.cpp).
#include "common.h"
#include <vector>
#include <algorithm>
#include <intrin.h>

namespace {
struct CSteamID { uint64_t id; CSteamID() : id(0) {} explicit CSteamID(uint64_t v) : id(v) {} };
class ISteamUser { public: virtual int32_t GetHSteamUser() = 0; virtual bool BLoggedOn() = 0; virtual CSteamID GetSteamID() = 0; };
class ISteamMatchmaking {   // ISteamMatchmaking009: GetNumLobbyMembers = 17, GetLobbyMemberByIndex = 18
public:
    virtual void m00() = 0; virtual void m01() = 0; virtual void m02() = 0; virtual void m03() = 0; virtual void m04() = 0;
    virtual void m05() = 0; virtual void m06() = 0; virtual void m07() = 0; virtual void m08() = 0; virtual void m09() = 0;
    virtual void m10() = 0; virtual void m11() = 0; virtual void m12() = 0; virtual void m13() = 0; virtual void m14() = 0;
    virtual void m15() = 0; virtual void m16() = 0;
    virtual int GetNumLobbyMembers(CSteamID lobby) = 0;
    virtual CSteamID GetLobbyMemberByIndex(CSteamID lobby, int i) = 0;
};
class ISteamNetworking {
public:
    virtual bool SendP2PPacket(CSteamID to, const void* data, uint32_t size, int sendType, int channel) = 0;
    virtual bool IsP2PPacketAvailable(uint32_t* size, int channel) = 0;
    virtual bool ReadP2PPacket(void* dest, uint32_t cap, uint32_t* size, CSteamID* from, int channel) = 0;
    virtual bool AcceptP2PSessionWithUser(CSteamID from) = 0;
};
constexpr int kChannel = 0x7454;            // ours ("Tt"); TKMovesets and the game use others
constexpr int kReliable = 2;                // k_EP2PSendReliable
constexpr uintptr_t kLobbyId = 0x34CEEF8, kPidPtr = 0x34D55A0;

#pragma pack(push, 1)
struct Pkt {
    char magic[4];                          // "T7TT"
    uint16_t proto;                         // 1
    uint8_t type;                           // 1 = HELLO, 2 = ACK (the HELLO echoed back)
    uint8_t side;                           // the side the sender plays (0 = P1, 1 = P2, 255 = unknown)
    char build[24];                         // __DATE__ __TIME__ of the DLL
    char stamp[8];                          // T7Tag_partners\version.txt
    uint32_t dataCrc;                       // CRC32 of common.bin + every .t7p (file order by name)
    uint32_t seq;
    // proto 2 (12-08): the team for the online tag
    uint8_t tagOn;                          // [Online] Tag=1
    int8_t partner;                         // character id of the launcher's partner (-1 = solo)
    uint8_t partnerBoss;
    uint8_t pad;
};
constexpr uint16_t kProto = 2;
#pragma pack(pop)

ISteamUser* g_user = nullptr;
ISteamMatchmaking* g_mm = nullptr;
ISteamNetworking* g_netw = nullptr;
uint32_t g_dataCrc = 0;
volatile bool g_crcReady = false;
char g_stamp[8] = {};
struct Link { uint64_t lobby = 0, peer = 0; bool gotHello = false, gotAck = false, sameData = false, sameBuild = false; uint32_t seq = 0;
              ULONGLONG lastSend = 0, since = 0, lastScan = 0; int peerSide = 255; bool reported = false;
              bool peerTagOn = false; int peerPartner = -1; bool peerBoss = false; } g_link;
char g_build[24] = {};

uintptr_t Va(uintptr_t va) { return GameBase() + va - 0x140000000; }

uint32_t Crc32(uint32_t crc, const uint8_t* p, size_t n) {
    static uint32_t t[256]; static bool init = false;
    if (!init) { for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; } init = true; }
    crc = ~crc;
    while (n--) crc = t[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

DWORD WINAPI CrcThread(LPVOID) {
    std::wstring dir = ModuleDir(g_selfModule) + L"T7Tag_partners\\";
    std::vector<std::wstring> files{L"common.bin"};
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*.t7p").c_str(), &fd);
    std::vector<std::wstring> t7p;
    if (h != INVALID_HANDLE_VALUE) { do t7p.push_back(fd.cFileName); while (FindNextFileW(h, &fd)); FindClose(h); }
    std::sort(t7p.begin(), t7p.end());
    files.insert(files.end(), t7p.begin(), t7p.end());
    uint32_t crc = 0; std::vector<uint8_t> buf(1 << 20);
    for (auto& f : files) {
        HANDLE fh = CreateFileW((dir + f).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (fh == INVALID_HANDLE_VALUE) continue;
        DWORD got = 0;
        while (ReadFile(fh, buf.data(), (DWORD)buf.size(), &got, nullptr) && got) crc = Crc32(crc, buf.data(), got);
        CloseHandle(fh);
    }
    HANDLE vf = CreateFileW((dir + L"version.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (vf != INVALID_HANDLE_VALUE) { DWORD got = 0; ReadFile(vf, g_stamp, sizeof(g_stamp) - 1, &got, nullptr); CloseHandle(vf); }
    for (char& c : g_stamp) if (c == '\r' || c == '\n') c = 0;
    g_dataCrc = crc; g_crcReady = true;
    Log("net: data CRC %08X over %zu files, stamp %s", crc, files.size(), g_stamp);
    return 0;
}

// ---------------------------------------------------------------- 12-08 test 10: the game's own P2P packets
// Tests 5-9: both machines' whole rollback slot stayed the same up to the disconnect, so the game must compare something
// else. The game's packets (all channels but ours) go to T7Tag_net.bin while an online tag match runs: record 'T7NP',
// ms tick, dir (0 sent / 1 received), send type, channel, game frame, size, then up to 512 bytes. LeaveLobby logs the
// call stack (exe offsets) so the code that ends the session can be found. ISteamNetworking: 0 Send, 2 Read;
// ISteamMatchmaking: 15 LeaveLobby.
using FnSend = bool(__fastcall*)(void*, uint64_t, const void*, uint32_t, int, int);
using FnRead = bool(__fastcall*)(void*, void*, uint32_t, uint32_t*, uint64_t*, int);
using FnLeave = void(__fastcall*)(void*, uint64_t);
FnSend g_origSend = nullptr; FnRead g_origRead = nullptr; FnLeave g_origLeave = nullptr;
SRWLOCK g_capLock = SRWLOCK_INIT;
FILE* g_capFile = nullptr; long long g_capBytes = 0; bool g_capTried = false;
volatile LONG g_capCount[2] = {0, 0};
constexpr int kChannelOurs = 0x7454;

bool CaptureOn() { return g_cfg.onlineTag && GameIsOnline(); }
uint32_t CapFrame() { uintptr_t p = GamePlayer(0); uint32_t gf = 0; if (p) Rd(p + Off::Frame, gf); return gf; }
void CapStack(const char* what) {
    void* fr[24]{}; USHORT n = RtlCaptureStackBackTrace(1, 24, fr, nullptr);
    uintptr_t exe = (uintptr_t)GetModuleHandleW(nullptr);
    char buf[24 * 20] = {}; size_t at = 0;
    for (USHORT i = 0; i < n && at + 20 < sizeof buf; ++i) {
        uintptr_t a = (uintptr_t)fr[i];
        HMODULE m = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)a, &m);
        if ((uintptr_t)m == exe) at += snprintf(buf + at, sizeof buf - at, " exe+%llX", (unsigned long long)(a - exe));
        else at += snprintf(buf + at, sizeof buf - at, " %c%llX", m == g_selfModule ? 'D' : '?', (unsigned long long)(a - (uintptr_t)m));
    }
    Log("net: %s from%s", what, buf);
}
void CapWrite(int dir, int type, int channel, const void* data, uint32_t size) {
    if (channel == kChannelOurs || !CaptureOn()) return;
    LONG c = InterlockedIncrement(&g_capCount[dir]);
    if (c <= 3) { char w[64]; snprintf(w, sizeof w, "first game packet %s (channel %d, %u bytes)", dir ? "read" : "sent", channel, size); CapStack(w); }
    AcquireSRWLockExclusive(&g_capLock);
    if (!g_capTried) {
        g_capTried = true;
        std::wstring dirp = ModuleDir(g_selfModule), path = dirp + L"T7Tag_net.bin";
        g_capFile = _wfopen(path.c_str(), L"wb");
        Log("net: game packets to T7Tag_net.bin %s", g_capFile ? "open" : "FAILED");
    }
    if (g_capFile && g_capBytes < 40ll * 1024 * 1024) {
        uint32_t n = size < 512 ? size : 512;
        uint32_t hdr[6] = {0x504E3754u, (uint32_t)GetTickCount(), (uint32_t)(dir | (type << 8) | (channel << 16)), CapFrame(), size, n};
        fwrite(hdr, sizeof hdr, 1, g_capFile);
        if (data && n) fwrite(data, n, 1, g_capFile);
        g_capBytes += sizeof hdr + n;
        if ((c & 63) == 0) fflush(g_capFile);
    }
    ReleaseSRWLockExclusive(&g_capLock);
}
bool __fastcall HkSend(void* self, uint64_t to, const void* data, uint32_t size, int type, int channel) {
    CapWrite(0, type, channel, data, size);
    return g_origSend(self, to, data, size, type, channel);
}
bool __fastcall HkRead(void* self, void* dest, uint32_t cap, uint32_t* size, uint64_t* from, int channel) {
    bool ok = g_origRead(self, dest, cap, size, from, channel);
    if (ok && size) CapWrite(1, 0, channel, dest, *size < cap ? *size : cap);
    return ok;
}
void __fastcall HkLeave(void* self, uint64_t lobby) {
    if (g_capFile) { AcquireSRWLockExclusive(&g_capLock); fflush(g_capFile); ReleaseSRWLockExclusive(&g_capLock); }
    Log("net: LeaveLobby called at game frame %u (packets sent %ld, read %ld)", CapFrame(), g_capCount[0], g_capCount[1]);
    CapStack("LeaveLobby");
    g_origLeave(self, lobby);
}
bool PatchSlot(void* obj, int idx, void* hook, void** orig) {
    void** vt = *(void***)obj;
    DWORD old = 0;
    if (!VirtualProtect(&vt[idx], 8, PAGE_EXECUTE_READWRITE, &old)) return false;
    *orig = vt[idx]; vt[idx] = hook;
    VirtualProtect(&vt[idx], 8, old, &old);
    return true;
}
void NetCaptureInstall(void* netw, void* mm) {
    static bool done = false;
    if (done || !g_cfg.onlineTag) return;
    done = true;
    bool a = PatchSlot(netw, 0, (void*)&HkSend, (void**)&g_origSend);
    bool b = PatchSlot(netw, 2, (void*)&HkRead, (void**)&g_origRead);
    bool c = PatchSlot(mm, 15, (void*)&HkLeave, (void**)&g_origLeave);
    Log("net: packet capture hooks send %d read %d leave %d", a, b, c);
}

// ---------------------------------------------------------------- 12-08 test 11: the game's own debug log
// The retail exe keeps its debug print calls (684 of them: "NetVS::SetError", "### ErrorOccuredShouldBattleEnd",
// "NetInterCS::ChangenBattleStat [%s]->[%s]", ...) but the print function 0x140556170 is an empty stub. With the tag
// online on, the stub jumps to GameLog, which writes the text to T7Tag_game.log (game frame + ms tick per line, repeats
// folded). The battle error setter 0x1403812E0 (rcx = net manager, edx = error code; pushes the code to [rcx+0x760])
// is detoured too: every code goes to T7Tag.log with the caller's stack, so the reason the session ends is named.
SRWLOCK g_glLock = SRWLOCK_INIT;
FILE* g_glFile = nullptr; long long g_glBytes = 0; bool g_glTried = false;
const char* g_glLast = nullptr; uint32_t g_glRepeat = 0;
int FormatSeh(char* out, size_t cap, const char* fmt, va_list ap) {
    __try { return _vsnprintf_s(out, cap, _TRUNCATE, fmt, ap); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return snprintf(out, cap, "(format fault) %.200s", fmt); }
}
void __cdecl GameLog(const char* fmt, ...) {
    if (!fmt) return;
    char text[1024];
    va_list ap; va_start(ap, fmt);
    int n = FormatSeh(text, sizeof text, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strnlen(text, sizeof text - 1);
    while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r')) text[--n] = 0;
    uint32_t gf = CapFrame(), tick = (uint32_t)GetTickCount();
    AcquireSRWLockExclusive(&g_glLock);
    if (!g_glTried) {
        g_glTried = true;
        std::wstring path = ModuleDir(g_selfModule) + L"T7Tag_game.log";
        g_glFile = _wfopen(path.c_str(), L"wb");
    }
    if (g_glFile && g_glBytes < 30ll * 1024 * 1024) {
        if (fmt == g_glLast) ++g_glRepeat;
        else {
            if (g_glRepeat) g_glBytes += fprintf(g_glFile, "    (same line %u more times)\n", g_glRepeat);
            g_glRepeat = 0; g_glLast = fmt;
            g_glBytes += fprintf(g_glFile, "%10u gf%6u %s %s\n", tick, gf, GameIsOnline() ? "on " : "off", text);
            fflush(g_glFile);
        }
    }
    ReleaseSRWLockExclusive(&g_glLock);
}
using FnSetErr = uintptr_t(__fastcall*)(uintptr_t, int);
FnSetErr g_origSetErr = nullptr;
uintptr_t __fastcall HkSetErr(uintptr_t self, int code) {
    uintptr_t exe = (uintptr_t)GetModuleHandleW(nullptr), ra = (uintptr_t)_ReturnAddress();
    Log("net: GAME ERROR code 0x%X (%d) set by exe+%llX at game frame %u, online %d", code, code,
        (unsigned long long)(ra - exe), CapFrame(), (int)GameIsOnline());
    GameLog("<T7TT> battle error code 0x%X from exe+%llX", code, (unsigned long long)(ra - exe));
    CapStack("game error");
    return g_origSetErr(self, code);
}
void* TrampDetour(uintptr_t at, const uint8_t* expect, size_t n, void* to) {   // same as costume.cpp Detour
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
void GameLogInstall() {
    // 0x140556170: mov [rsp+10],rdx; mov [rsp+18],r8; mov [rsp+20],r9; ret  (16 bytes, all replaced by a jump)
    static const uint8_t stub[16] = {0x48, 0x89, 0x54, 0x24, 0x10, 0x4C, 0x89, 0x44, 0x24, 0x18, 0x4C, 0x89, 0x4C, 0x24, 0x20, 0xC3};
    bool a = TrampDetour(Va(0x140556170), stub, sizeof stub, (void*)&GameLog) != nullptr;
    // 0x1403812E0: mov [rsp+18],rbx; mov [rsp+20],rbp; mov [rsp+10],edx  (14 bytes)
    static const uint8_t se[14] = {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C, 0x24, 0x20, 0x89, 0x54, 0x24, 0x10};
    g_origSetErr = (FnSetErr)TrampDetour(Va(0x1403812E0), se, sizeof se, (void*)&HkSetErr);
    Log("net: game debug log %s, battle error hook %s", a ? "on (T7Tag_game.log)" : "NOT on (bytes differ)",
        g_origSetErr ? "on" : "NOT on (bytes differ)");
}

bool SteamReady() {
    if (g_netw) return true;
    HMODULE sm = GetModuleHandleW(L"steam_api64.dll");
    if (!sm) return false;
    auto fu = (ISteamUser*(*)())GetProcAddress(sm, "SteamUser");
    auto fm = (ISteamMatchmaking*(*)())GetProcAddress(sm, "SteamMatchmaking");
    auto fn = (ISteamNetworking*(*)())GetProcAddress(sm, "SteamNetworking");
    if (!fu || !fm || !fn) { static bool once = false; if (!once) { once = true; Log("net: steam_api64 accessors missing"); } return false; }
    g_user = fu(); g_mm = fm(); g_netw = fn();
    Log("net: Steam interfaces %s", g_user && g_mm && g_netw ? "ready" : "NOT available");
    if (g_netw && g_mm) NetCaptureInstall(g_netw, g_mm);
    return g_netw != nullptr;
}

// this PC's side online: TKMovesets t7_pid_addr = [[[base+0x34D55A0]]] + 0x78, 0 = P1
int LocalSideNow() {
    uintptr_t a = 0, b = 0, c = 0; uint32_t pid = 0;
    if (!Rd(GameBase() + kPidPtr, a) || !a || !Rd(a, b) || !b || !Rd(b, c) || !c || !Rd(c + 0x78, pid)) return 255;
    return pid <= 1 ? (int)pid : 255;
}

void Send(uint8_t type) {
    Pkt p{}; memcpy(p.magic, "T7TT", 4); p.proto = kProto; p.type = type; p.side = (uint8_t)LocalSideNow();
    memcpy(p.build, g_build, sizeof(p.build));
    p.tagOn = g_cfg.onlineTag; p.partner = (int8_t)g_cfg.onlinePartner; p.partnerBoss = g_cfg.onlinePartnerBoss;
    memcpy(p.stamp, g_stamp, sizeof(p.stamp)); p.dataCrc = g_dataCrc; p.seq = ++g_link.seq;
    bool ok = g_netw->SendP2PPacket(CSteamID(g_link.peer), &p, sizeof(p), kReliable, kChannel);
    if (!ok && g_link.seq <= 3) Log("net: send %s failed", type == 1 ? "HELLO" : "ACK");
}

using FnSync = uint64_t(__fastcall*)(uint64_t);
FnSync g_origSync = nullptr;
ULONGLONG g_syncWaitFrom = 0;
uint64_t __fastcall HkSync(uint64_t a1) {
    uint64_t r = g_origSync(a1);
    if (r != 1 || !(g_cfg.onlineTest || g_cfg.onlineTag) || !GameIsOnline()) { g_syncWaitFrom = 0; return r; }
    bool done = g_link.gotHello && g_link.gotAck;
    if (done) {
        static ULONGLONG lastLog = 0; ULONGLONG t = GetTickCount64();
        if (g_syncWaitFrom || t - lastLog > 5000) {
            int me = LocalSideNow();
            Log("net: battle start with the link, this PC side %d | online tag %s | this PC partner %d%s, peer partner %d%s", me,
                NetTagReady() ? "ON" : !g_cfg.onlineTag ? "off (not on here)" : !g_link.peerTagOn ? "off (not on for the other player)" :
                !g_link.sameData ? "off (different data)" : !g_link.sameBuild ? "off (different T7TT build)" : "off",
                g_cfg.onlinePartner, g_cfg.onlinePartnerBoss ? " boss" : "", g_link.peerPartner, g_link.peerBoss ? " boss" : "");
        }
        lastLog = t;
        g_syncWaitFrom = 0; return 1;
    }
    ULONGLONG now = GetTickCount64();
    if (!g_syncWaitFrom) { g_syncWaitFrom = now; Log("net: battle start held for the T7TT link (this PC side %d)", LocalSideNow()); }
    if (now - g_syncWaitFrom < 10000) return 0;
    Log("net: battle start: no T7TT link after 10 s (hello %d ack %d), starting without it", g_link.gotHello, g_link.gotAck);
    g_syncWaitFrom = 0;
    return 1;
}

bool HookSync() {
    static const uint8_t pro[13] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x8B, 0x49, 0x28};
    auto at = (uint8_t*)Va(0x14037B780);
    if (memcmp(at, pro, sizeof(pro)) != 0) return false;
    auto tr = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return false;
    memcpy(tr, at, 13);
    uint8_t back[14] = {0xFF, 0x25, 0, 0, 0, 0};
    uintptr_t cont = (uintptr_t)at + 13; memcpy(back + 6, &cont, 8);
    memcpy(tr + 13, back, 14);
    g_origSync = (FnSync)tr;
    uint8_t jmp[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
    void* target = (void*)HkSync; memcpy(jmp + 2, &target, 8);
    DWORD old;
    if (!VirtualProtect(at, 12, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, jmp, 12);
    VirtualProtect(at, 12, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 12);
    return true;
}
}  // namespace

void NetInstall() {
    snprintf(g_build, sizeof(g_build), "%s %s", __DATE__, __TIME__);
    if (!g_cfg.onlineTest && !g_cfg.onlineTag) return;
    HANDLE t = CreateThread(nullptr, 0, CrcThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    Log("net: battle start hook %s", HookSync() ? "installed" : "NOT installed (bytes differ)");
    // 12-09: off again. Test 11 showed the game's anti-cheat ends the match ("abnormality detected in your gameplay"),
    // and its log carries Steam ids and names; online tag is paused, so this probe stays off.
    (void)&GameLogInstall;
}

// worker thread, every ~8 ms
void NetTick() {
    if ((!g_cfg.onlineTest && !g_cfg.onlineTag) || !g_crcReady) return;
    uint64_t lobby = 0; Rd(GameBase() + kLobbyId, lobby);
    if (!lobby) { if (g_link.lobby) Log("net: left the lobby"); g_link = Link{}; return; }
    if (!SteamReady()) return;
    ULONGLONG now = GetTickCount64();
    if (lobby != g_link.lobby) { g_link = Link{}; g_link.lobby = lobby; g_link.since = now; }
    // 12-08 test 1: the room maker is alone in the lobby at first -> look again every second until the other one is in
    // (the first build looked once, so the host never answered the guest's HELLO)
    if (!g_link.peer && now - g_link.lastScan >= 1000) {
        bool firstScan = g_link.lastScan == 0;
        g_link.lastScan = now;
        CSteamID me = g_user->GetSteamID();
        int n = g_mm->GetNumLobbyMembers(CSteamID(lobby));
        for (int i = 0; i < n; ++i) { CSteamID m = g_mm->GetLobbyMemberByIndex(CSteamID(lobby), i); if (m.id && m.id != me.id) { g_link.peer = m.id; break; } }
        if (g_link.peer) {
            g_netw->AcceptP2PSessionWithUser(CSteamID(g_link.peer));   // take the other one's packets on our channel
            g_link.since = now;
            Log("net: lobby with %d members, peer found, this PC plays side %d", n, LocalSideNow());
        } else if (firstScan) {
            Log("net: lobby with %d members, waiting for the other player", n);
        }
    }
    if (!g_link.peer) return;
    // read everything on our channel
    uint32_t size = 0;
    while (g_netw->IsP2PPacketAvailable(&size, kChannel)) {
        Pkt p{}; CSteamID from; uint32_t got = 0;
        if (!g_netw->ReadP2PPacket(&p, sizeof(p), &got, &from, kChannel)) break;
        if (got != sizeof(p) || memcmp(p.magic, "T7TT", 4) || p.proto != kProto || from.id != g_link.peer) {
            static int bad = 0;
            if (from.id == g_link.peer && ++bad <= 3) Log("net: packet from the peer ignored (size %u, proto %u): other T7TT version", got, got >= 6 ? p.proto : 0);
            continue;
        }
        if (p.type == 1) {
            if (!g_link.gotHello) {
                char pb[25] = {}, ps[9] = {}; memcpy(pb, p.build, 24); memcpy(ps, p.stamp, 8);
                g_link.sameData = p.dataCrc == g_dataCrc && !memcmp(p.stamp, g_stamp, 8);
                g_link.sameBuild = !memcmp(p.build, g_build, sizeof(g_build));
                g_link.peerSide = p.side;
                g_link.peerTagOn = p.tagOn != 0; g_link.peerPartner = p.partner; g_link.peerBoss = kBosses && p.partnerBoss != 0;
                Log("net: peer team: online tag %d, partner %d%s; same build %d", p.tagOn, p.partner, p.partnerBoss ? " (boss)" : "", g_link.sameBuild);
                Log("net: HELLO from the peer: build %s, data %s %08X (%s), peer plays side %d, this PC side %d", pb, ps, p.dataCrc,
                    g_link.sameData ? "same data" : "DIFFERENT data", p.side, LocalSideNow());
            }
            g_link.gotHello = true;
            Send(2);
        } else if (p.type == 2 && !g_link.gotAck) {
            g_link.gotAck = true;
            Log("net: ACK from the peer after %llu ms (P2P link works)", now - g_link.since);
        }
    }
    if (!g_link.gotAck && now - g_link.lastSend > 500) { g_link.lastSend = now; Send(1); }
    if (!g_link.reported && now - g_link.since > 20000 && !(g_link.gotHello && g_link.gotAck)) {
        g_link.reported = true;
        Log("net: no full link after 20 s (hello %d ack %d): the other side may not have T7TT or [Online] Test=1", g_link.gotHello, g_link.gotAck);
    }
}

// 12-08 online tag: both players have T7TT with [Online] Tag=1, the same build and the same data, and the link is up
bool NetTagReady() {
    if (NetplayPaired()) return NetplaySameBuild();
    return GameIsOnline() && g_cfg.onlineTag && g_link.peer && g_link.gotHello && g_link.gotAck && g_link.sameData &&
           g_link.sameBuild && g_link.peerTagOn;
}
int NetLocalSide() { if (NetplayPaired()) return NetplayLocalSide(); int s = LocalSideNow(); return s <= 1 ? s : -1; }
bool NetTeam(int side, int& partner, bool& boss) {
    if (NetplayPaired()) return NetplayTeam(side, partner, boss);
    int me = NetLocalSide();
    if (!NetTagReady() || me < 0) return false;
    if (side == me) { partner = g_cfg.onlinePartner; boss = g_cfg.onlinePartnerBoss; }
    else { partner = g_link.peerPartner; boss = g_link.peerBoss; }
    return true;
}
