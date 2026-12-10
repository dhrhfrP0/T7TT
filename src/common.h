#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <string>

// ---- logging (T7Tag.log beside the dll) ----
void LogInit(HMODULE self);
void Log(const char* fmt, ...);

// ---- config (T7Tag.ini beside the dll) ----
enum class Mode { Solo, Tag };
enum class P2TagMode { Auto, Key, Off };
struct Config {
    Mode mode = Mode::Solo;
    bool focusFix = true;        // keep running when alt-tabbed
    bool noRageArts = true;      // remove Rage Arts (Rage Drives stay)
    // tag
    int  tagKey = VK_SPACE;      // P1 tag key (virtual key)
    int  p2TagKey = 'P';         // P2 tag key when P2Tag=Key
    bool tagGameInput = false;   // [Tag] TagInput=Game (O2, 12-05): tag = the game's own Rage Art button (player +0x1A5C bit 0x2000)
    P2TagMode p2Tag = P2TagMode::Auto;
    bool tagInJump = true;       // play Co_ChgInJmpBalS on a neutral tag
    std::string assaultEffects;  // "id:value,id:value" rows for T7Tag_Assault (empty = blob defaults)
    std::string returnEffects;   // rows for T7Tag_Return (point takes control back)
    int assaultBufferMs = 700;   // tag pressed during your own attack: assault fires the moment it screws (within this)
    int returnIdleMs = 700;      // after the screwed opponent lands: partner standing idle this long -> the point comes back
    int comboTagFrames = 20;     // tag combo entry: frames before the partner can act (TTT2 ~0.45 s to the first attack)
    int rawTagFrames = 60;       // raw / standing tag entry: fixed-pose frames (TTT2: buttons 0.75 s, guard 1.0-1.2 s)
    int rawTagButtonFrames = 45; // ... an attack button may cut it from here (TTT2: button moves before guard)
    int  padTest = 0;            // [Debug] PadTest=N: the test rig's virtual controller in XInput slot N-1
    bool onlineTest = false;     // [Online] Test=1 (O3, net.cpp): T7TT link + rollback log online, the tag stays off
    bool onlineTag = false;      // [Online] Tag=1 (12-08): tag online when both players have the same T7TT and data
    int  onlinePartner = -1;     // [Online] Partner=<character id> chosen in the launcher (-1 = solo online)
    bool onlinePartnerBoss = false; // [Online] PartnerBoss=1: the partner's boss version
    // [Online] Look (12-08 test 9): 0 = online the tag changes no looks (model, HUD icon, sound / effect managers,
    // assault sound): finds out whether the disconnects come from the look side or the fight side
    bool onlineLook = false;
    // [Netplay] (N1, 12-09, netplay.cpp): own lockstep netplay of an offline Versus match over Steam P2P
    bool netplay = false;        // On=1
    int  netplayRole = 2;        // Role=Host (0, plays P1) | Guest (1, plays P2) | Auto (2, decided when paired)
    int  netplayDelay = 3;       // Delay: input delay in frames
    int  netplayTest = 0;        // Test=1 record a local match's inputs, 2 play them back and compare (one PC)
    int  onlineRaKey = 'O';      // [Online] RaKey: the keyboard key of the game's Rage Art button (the tag key presses it online)
    bool stepProbe = false;      // [Debug] StepProbe: count calls of game step functions (O2, probe.cpp)
    bool doll = true;            // (11-23) the outgoing member stays on screen and finishes its move (look only)
    int dollMinFrames = 10, dollMaxFrames = 90;
    int soloTakenPct = 82, tagTakenPct = 112;
    int tagComboPct = 140, assaultPct = 180;   // 12-10 damage of the hits after a tag combo / an assault, until the combo ends
    bool damageLog = false;                 // [Debug] DamageLog=1: every damage record in the log
    bool cameraHold = true;                 // 12-10 the camera ignores a member running in (TTT2: camera stays)
    int comboEntryBack = -1200, comboExitFrames = 10, downExitFrames = 20;   // 12-10 TTT2 tag combo / floor tag run-in & exit   // 1-vs-2 balance (TTT2), damage taken in %, only tag team vs solo
    bool dollHits = false, dollHitsAny = false, rawExitTurn = true;       // 12-09 research: the doll's attack hits for real (second pass of the game's hit phase)
    // 12-09 TTT2 raw / neutral tag (user: "the partner just appears, no delay = as strong as an assault"): the outgoing
    // member turns and runs off (doll), the incoming one runs in from behind with the game's own change-in run
    // (Co_ChgInStd_7CS, 45 frames, ~4000 units: started RawEntryBack further back, held at the tag spot) - TTT2 video:
    // press -> partner in place ~0.5 s, buttons ~0.75 s. RawEntryMove= (empty) = the old standing entry on the spot.
    char rawEntryMove[40] = "";
    int rawEntryBack = 0;
    char rawExitMove[40] = "";   // 12-09 the outgoing doll's run-off move ("" = back dash)
    int rawExitFrames = 24, rawExitSpeed = 0;        // ... started this many units behind the tag spot (away from the opponent)
    int crashHealthPct = 40;     // tag crash: the partner counts as raging when the active one is this low
    int crashKey = 'I';          // tag crash = tag + this key while down (TTT2: TAG + 2 = right punch)
    bool partnerCustom = true;   // PartnerCostume=Custom: the player's customized costume for the partner (else default)
    int partnerCostumeSlot = 0;  // PartnerCostumeSlot: which saved customization slot
    bool modelEquip = false;     // ModelEquip=1: swap the look with the game's EquipCharacterItemSet (experimental)
    bool assaultReturnMove = false; // AssaultReturn=Move: main back after the partner's one move (TTT2); Landing: at the floor
    std::string assaultSound;    // Wwise events posted at the assault ('+' = several), [Effects] AssaultSound
    std::string returnSound;     // ... when the main comes back
    std::string soundTest;       // debug: F10 posts the next event of this comma list
    std::string slotOps, slotWatch, slotBp;   // debug slot lab (slotlab.cpp): F12 ops on the player structures, watched slots
    int assaultWindowMs = 500;   // a tag assault is possible only this long after the screw lands on the opponent
    bool wallScrew = false;      // (11-22: off by default) screws also work near a wall (once per combo, like everywhere else)
    // TTT2-style HUD drawn over the game's health bars (fractions of the game window)
    // the game's P1 health bar is a parallelogram: top edge hudX0..hudX1 at hudY, bottom edge shifted by hudSlant,
    // height hudH (fractions of the 16:9 game window, measured on 720p frames). P2 mirrors it.
    // measured 11-21 on the user's game (2560x1440, current HUD: teal/orange bar); the 720p video HUD was older
    double hudY = 0.0840, hudH = 0.0319, hudX0 = 0.1273, hudX1 = 0.4281, hudSlant = 0.0148;
    // the bar with its copper frame (P1 side): top-left, top-right, bottom-right, bottom-left (x, y fractions)
    double hudFrame[8] = {0.1156, 0.0781, 0.4297, 0.0781, 0.4539, 0.1215, 0.1348, 0.1215};
    double hudBackH = 0.6;       // TTT2 layout: the partner's bar = the same bar, this share of the height, right above
    double hudBackShift = 0.006; // ... and shifted outward by this fraction of the width
    double hudPortX = 0.064, hudPortY = 0.031, hudPortW = 0.053, hudPortH = 0.132;   // the game's portrait (P1 side)
    int  maxHealth = 175;         // T7 health (all characters), only used to convert RecoverPerSec
    int  redPercent = 40;        // share of damage that is recoverable
    double recoverPerSec = 4.0;  // red life recovered per second while waiting
    bool overlay = true;
    bool modelSwap = true;
    bool overlayInCapture = false;
    std::string wallTest;        // debug: "move1,move2" -> F9: move1 on a jumping opponent, move2 once it hits the wall // debug: let screenshots see the overlay (the bar grab then must not overlap it)       // the partner's look too (engine calls on the game thread, see model.cpp)
};
extern Config g_cfg;
void ConfigLoad(HMODULE self);
std::wstring ModuleDir(HMODULE self);
extern HMODULE g_selfModule;

// ---- safe memory access (SEH guarded) ----
bool SafeRead(uintptr_t addr, void* out, size_t size);
bool SafeWrite(uintptr_t addr, const void* in, size_t size);
template <class T> inline bool Rd(uintptr_t a, T& v) { return SafeRead(a, &v, sizeof(T)); }
template <class T> inline bool Wr(uintptr_t a, const T& v) { return SafeWrite(a, &v, sizeof(T)); }
std::string ReadCStr(uintptr_t addr, size_t max = 64);

// ---- game ----
uintptr_t GameBase();
bool GameIsOnline();                 // also true while T7TT netplay is paired (netplay.cpp): the online rules apply
void NetplayInstall(); void NetplayTick(); bool NetplayPaired(); int NetplayLocalSide();
bool NetplayTeam(int side, int& partner, bool& boss); bool NetplaySameBuild();                 // in a Steam lobby: all moveset changes must be off
uintptr_t GamePlayer(int side);      // 0 = P1, 1 = P2; 0 if not in a match

// Player structure offsets (latest Steam build). Sources: TKMovesets game_addresses.ini, TekkenBot memory_address.ini.
namespace Off {
constexpr uintptr_t CurMove   = 0x220;   // Move* playing now
constexpr uintptr_t Frame     = 0xA70;   // u32 game frame counter of the battle (12-05: +1 per battle frame, in the rollback ring)
constexpr uintptr_t MoveTimer = 0x1D4;   // frame of the current move (99999 ends it)
constexpr uintptr_t MoveId    = 0x350;   // u16 current move id
constexpr uintptr_t SimpleState = 0x428; // i32 game's own state (12-09 measured): 3 standing, 1 standing hit stun, 14 airborne/juggled, 12/13 down face up/down
constexpr uintptr_t LastHit   = 0x360;   // i32 damage of the last hit taken (not the total; verified 11-20)
constexpr uintptr_t HealthEnc = 0x14E8;  // u32 health, encrypted by the game: copied as-is, never computed
constexpr uintptr_t HealthPct = 0x1508;  // i32 health percent 0..100 (verified 11-20: 100 -> 85 after 26 of 175)
constexpr uintptr_t Rage      = 0x99C;   // rage flag                                 [TekkenBot, unverified]
constexpr uintptr_t Buttons   = 0x1A5C;  // u32 buttons held this frame, the game's own synced input: 1=0x200 2=0x400 3=0x800 4=0x1000 RA=0x2000 (12-05)
constexpr uintptr_t NextMove  = 0xDA0;   // Move* to play next
constexpr uintptr_t CamMota   = 0x14A0;  // 2 MOTA pointers (throw cameras)
constexpr uintptr_t Motbin    = 0x1520;  // 5 moveset pointers
}
// MovesetInfo
namespace Mi {
constexpr uintptr_t Init = 0x2, Name = 0x8, CurAliases = 0x98, Table = 0x150, Motas = 0x280;
constexpr int T_Requirement = 1, T_StartProp = 10, T_EndProp = 11, T_Move = 12;
constexpr uintptr_t MoveStride = 0xB0;
}

// ---- features ----
void FocusInstall();                 // IAT hooks + window subclass (call once window exists or from thread)
void FocusTick();                    // find & subclass the game window when it appears
HWND GameWindow();                   // the subclassed game window (or null)
bool GameWindowInFront();            // real foreground check (not the faked one)
bool InputBlocked();                 // focus fix on and another window really in front: game input must read as idle
void DInputHook(void* directInput8); // filter DirectInput devices created from this interface
void InputSynthPress(int vk);         // keyboard: the game sees this key released for one poll, then pressed (3 polls)
void NoRageTick();                   // patch / restore Rage Art entry cancels
void NoRageRestoreAll();
void NoRagePatchMoveset(uintptr_t info);

enum PickPhase { PH_NONE, PH_MODE, PH_MAIN, PH_PARTNER, PH_SOLO, PH_DONE };   // TTT2 pick steps (select.cpp)
// tag
void TagInit();                      // index the tag movesets
void TagTick();                      // call every few ms
struct OverlaySide {
    bool show = false;               // in a fight with a partner
    char activeName[40]{}, waitingName[40]{};
    int activePct = 100, activeRed = 0;    // health percent, recoverable (red) percent
    int waitingPct = 100, waitingRed = 0;
    bool assault = false;                  // the partner is in on an assault (both bars flash)
    // every fighting side (tag or not): for the bar grab check and the portrait cache
    bool fighting = false;
    int curPct = 100;                      // live health percent of whoever is in control
    int modelId = -1;                      // character the game loaded (its portrait is on the HUD)
    int activeId = -1;                     // character in control (tag sides)
    bool hudIcon = false;                  // the game's own HUD portrait shows activeId (no drawn portrait needed)
    // character select
    bool select = false, armed = false, tagMode = false, picking = false, needMove = false;
    int phase = 0;                         // PickPhase
    int curCol = -1, curRow = -1, mainCol = -1, mainRow = -1;   // grid cells for the MAIN / PARTNER labels
    char firstName[40]{}, hoverName[40]{}, partnerName[40]{};
};
void TagOverlaySnapshot(OverlaySide out[2]);
// model swap (model.cpp / engine.cpp)
namespace ue { bool InstallHook(); bool InstallFrameHook(void (*cb)()); bool FrameHookReady();
               void FrameStats(long long& calls, long long& flag0, long long& other);
               bool InstallSimHook(); bool SimHookReady(); void DumpObjects(const char* sub, int max); }
void NetInstall();                   // [Online] Test / Tag (net.cpp)
void NetTick();
bool NetTagReady();                  // online, both players have the same T7TT + data and want the tag (12-08)
bool NetTeam(int side, int& partner, bool& boss);  // online team of that side (local = launcher, other = peer)
int NetLocalSide();                  // the side this PC plays online (0 / 1, -1 = unknown)
void ProbeInstall();                 // [Debug] StepProbe (probe.cpp)
void ProbeFrame();
// 12-08 (online test 6): the rest of what the game's rollback save (0x140783A70) copies besides the player structs:
// the battle globals (0x2B0 bytes) and each fighter's motion block (+0xC40, 0x3880 bytes). Game thread only.
// Writes up to cap bytes into out, returns the byte count (0 = not available).
size_t SyncExtra(uint8_t* out, size_t cap);
void ProbeMark(uint64_t kind, uint64_t flag);   // frame function entry 0xFE / exit 0xFD (no-op without the probe)
void TagFrame();                     // game thread, once per battle frame (frame hook): the fight logic
bool ModelAvailable();
void ModelPrepare(int side, int mainId, int partnerId, int oppId);   // match setup: the partner's costume meshes
void ModelShow(int side, int member);                     // 0 = main's look, 1 = partner's
void ModelHudIcon(int side, int charId);                   // the game's HUD portrait of this side -> that character
bool ModelHudIconShows(int side, int charId);              // the HUD portrait was switched to charId
void ModelHudIconRestore(int side, int charId);            // new match: the game's own portrait back if we changed it
void ModelForget(int side);
void ModelSpawnDouble(int side, int playerNumber = -1);   // research: a look-only second character actor
extern uintptr_t g_doubleActor;
bool ModelDoll(int side, int member, bool show);   // the look-only second actor of that side, dressed as that member
bool DollBegin(int side, int member, int frames, uintptr_t idleMove = 0, uintptr_t startMove = 0);
void DollHitHook();
void DollThenRun(uintptr_t move, int frames);   // after the doll's move: turn and run off in `move` for `frames`
void* GameDetour(uintptr_t at, const uint8_t* expect, size_t n, void* to);   // doll.cpp: jump at `at` to `to`, returns the original (or null)   // 12-09 doll.cpp: research switch [Tag] DollHits=1
void DollRunAway(float speed);   // 12-09 doll.cpp: the doll turns its back to the opponent and runs off (units per frame)  // doll.cpp: the outgoing member keeps playing its move (-1 = rest of it); idleMove: then stands until DollEnd
uintptr_t DollSource();                            // the running doll's player copy (0 if none)
int DollSide();
void DollTick();                                   // every battle frame (game thread)
void DollEnd();
bool DollActive();
void ModelWarmup();
void PeTraceStart(int ms);
void RecorderFrame(int active, bool assault, bool doll);   // recorder.cpp: black box, F8
// controllers (pad.cpp)
bool PadTagDown(int side);
int PadAttack(int side);                           // attack button held as 'U' 'I' 'J' 'K', 0 = none
unsigned short PadButtons(int side);
void PadSynthPress(int side, int vk);
void PadConfig(const char* tagName);
bool PickPadKey(int vk);                           // select.cpp: one new press; true = hide it from the game
// 12-09 N2 virtual second controller (XInput slot 3, netplay only) and the netplay menu driver
bool VPadOn(); bool VPadSlot(DWORD user); bool VPadIdle(); void VPadTap(unsigned short mask); bool PadRealConnected();
void NetplayPadSeen(unsigned short down);          // netplay.cpp: new presses of this PC's real controllers
bool NetplayBlockInput();                          // netplay menus driven by the mod: this PC's keys / pads stay out
int NetplayCommitMain(int side);                   // character the netplay commit gives this side (-1 = not netplay)
int SelectClaimed();                               // Versus: players that pressed START (0-2), -1 = no select screen
bool SelectVs();                                   // this select session is Versus (both cursors from the start)
bool TagInFight();                                 // tag.cpp
bool TagSide(int side);
void CostumeInstall();                             // costume.cpp
void CostumePick(int s, bool partner, int id, int pos, uintptr_t sel);   // select screen (the list position)
void CostumeClear(int s);
int CostumeLoads(int side);                        // how often the game has loaded that side's fighter
uintptr_t CostumeSet(int side, int partnerId);      // the partner's finished costume set (0 = none)
void OverlayStart();

// character select (select.cpp): first pick + partner through the game's own select screen
struct SelectState {
    volatile int phase[2] = {PH_NONE, PH_NONE};  // TTT2 pick steps per side (select.cpp)
    volatile bool open = false;               // the game's select screen is up (a cursor exists)
    volatile bool active = false;             // ... and takes input (no dialog): only then keys may be hidden
    volatile int mainCol[2] = {-1, -1}, mainRow[2] = {-1, -1};   // grid cell of the main pick (for its label)
    volatile bool tagMode[2] = {true, false}; // TTT2: TAG or SOLO chosen first on the select screen
    volatile bool armed[2] = {false, false};  // TAG and the main (first pick) is chosen
    volatile int firstId[2] = {-1, -1};
    volatile int partnerId[2] = {-1, -1};
    volatile int hoverId[2] = {-1, -1};      // last id seen by the hooks for this side
    volatile ULONGLONG hoverAt[2] = {0, 0};   // last cursor move on this side in this select session (0 = none yet)
    volatile bool visited[2] = {false, false};// the select screen was used since the last match setup
    volatile bool done = false;               // the game committed the picks (setB): no more swallowing
    volatile int mainSlot[2] = {-1, -1};      // 11-23 costume slots from the game's list (0-3 Default 1-4, then custom)
    volatile int partnerSlot[2] = {-1, -1};
    volatile bool slotDone[2] = {false, false};
    volatile int mainTotal[2] = {0, 0}, partnerTotal[2] = {0, 0};   // list sizes (custom = the last 10)
    volatile int bossHover[2] = {-1, -1};     // 11-26 boss version switched on (O / pad Y) for this character id
    volatile int mainBoss[2] = {-1, -1};      // character id of the main / solo pick played as its boss version
    volatile bool partnerBoss[2] = {false, false};
    volatile int pickedId[2] = {-1, -1};      // 12-09 the id the game confirmed for the side's last pick (solo / partner)
};
// 11-26 boss versions (story moves, versus damage): character id -> its .t7p key and shown name, nullptr = none
constexpr int kBossKey = 1000;
// 12-09 user: "보스 캐릭터, 스토리 캐릭터 전부 없애자" - boss versions off (O key goes to the game, boss flags stay 0)
constexpr bool kBosses = false;
const wchar_t* BossName(int charId);
uintptr_t BossSet(int charId);
void ModelBossSolo(int side, int mainId);  // model.cpp: a solo boss main's extra parts (wings / hair)       // model.cpp: the boss version's story costume set (game thread)
extern SelectState g_sel;
bool SelectInstall();                // patch the select/load character setters
int SelectCursorId(int side);        // hovered character id at the select screen (-1 if unknown)
int SelectHover(int side);           // the select screen's cursor character (255 = none), read from the game
bool SelectCell(int side, int& col, int& row);   // the cursor's grid cell (col 0..18, row 1 top .. 3 bottom)
void OverlayToast(const wchar_t* text, int ms);          // a short message on the game screen (overlay)
void SlotLabTick();                  // debug: player-slot experiments (slotlab.cpp)
void BattleSound(int side, const std::string& names);   // Wwise events ('+' list) on that player's actor, game thread
void UiSound(const char* wwiseEvent);           // play a game UI sound (Wwise event by name), game thread
uintptr_t PlayerFromList(int side);  // the game's own player list (GetPlayerFromID)
const char* CharName(int id);        // Korean display name by character id (null if unknown)
// TTT2 pick flow: in TAG mode the first confirm press picks the main and never reaches the game; the second one
// is the game's normal confirm (= partner). Every input path calls this for each key the game would see as down.
bool PickFilterKey(int vk);          // true = hide this key from the game
void SelectTick2();                  // select-screen logic (tag thread)
void SelectReset();                  // a fight ended: next select screen starts fresh
void SelectPause();                  // a fight is running: no key is ever hidden
int PickSide();                      // side currently picking (-1 none)
void PickConfirmed(int side, int id); // the game's confirm (setA hook)
