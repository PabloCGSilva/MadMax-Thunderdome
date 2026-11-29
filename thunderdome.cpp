// Thunderdome -- runtime part of the Thunderdome mod for Mad Max (2015, PC).
//
// The mod itself is data (dropzone files: the arena, its waves, the crowd, the
// Tenderloin finale, the map icon and the fast-travel point). Two things the
// data cannot do are done here; until this plugin existed they lived in the
// diagnostic ThunderdomeProbe, so this is exactly what the tests ran with
// (3, the War Crier, also came from a probe test):
//
//  1. Character resources for the gate waves. The arena's gate enemies are
//     Roadkill defenders and gimps; the game only loads a faction's resource
//     sets where that faction lives, so in The Big Nothing their spawns waited
//     forever and the wave never finished. At the first arena spawner update of
//     a session (CArenaSpawner::UpdatePostSim) the two sets are requested with
//     CSpawnedEntityHandler::LoadResourceSets and held for the session.
//  2. The fast-travel point. A save stores every fast-travel point's state, so
//     a save made while the arena's point was off would turn it off again.
//     After every CMissionManager::Load the arena's point (0x37601FEE) is
//     switched on with CMissionManager::SetRestartPointEnable.
//  3. The War Crier buff. The arena holds a camp War Crier (CPerimeterWarcryerObject
//     'td_warcryer'): with enemies and the player in its shape it fills its meter and
//     the game sets "camp_bell_buff_active" on the player (enemies buffed). The arena's
//     location counts as a completed camp, so the object switched itself off on its
//     first update (probe test 2026-11-02). Before each of its updates the location
//     index is set to 0xFFFF (the completed-camp check is skipped), the object is kept
//     active, and the flag CPerimeterHandlerSystem::Activate needs, which InActivate
//     clears, is set again so it can come back after the cage empties.
//  4. The War Crier's strength. The enemies' difficulty comes from the location level
//     on the player's blackboard ("current_location_difficulty", 1 in the arena): the
//     level picks a range (1: 0.0-0.4, 7 and up: max 0.85-1.0) and the buff adds 0.3 to
//     its maximum, so in the arena the buff only reached 0.7. While the arena War Crier
//     is active with its meter full, the level is set to 10 (buffed difficulty 1.0); the
//     game's value goes back when the War Crier switches off (cage empty, or the arena
//     unloads). The game's script writes the level again every ~11 s (test 2026-11-03):
//     while raised, those writes of the same level to the player's blackboard store 10
//     instead. Any other write (another level: fast travel out of the cage; another
//     blackboard) is kept and ends the raise until the War Crier switches off.
//  5. Fighters only. The arena counts every living non-player CCharacter inside its shape
//     trigger as an enemy of the current wave; the guards and civilians standing around the
//     cage (not hostile to the player) were counted too, so wave 1 never spawned anyone.
//     Characters that are not hostile to the player are left out of that count.
//
// Depends on MinHook only; every game address is found at startup by byte
// signature (generated from the GOG 2015-12-07 build by tools/gen_sigs.py).
// The Steam build (2015-10-22) runs its code re-encoded by a protector, decrypted a few seconds after start:
// as in Wasteland Storms, the plugin installs from the C runtime's GetStartupInfoW call or a thread that checks
// every 250 ms, scans every code section, and tries a Steam form of each signature the GOG form misses.

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdarg>
#include <cmath>
#include "MinHook.h"

#define TD_VERSION "0.9.2-beta3"
#define TD_DIAG 0          // spawn diagnostics (test builds only)

// ---------------------------------------------------------------- logging --
static char g_modDir[MAX_PATH] = "";
static char g_logPath[MAX_PATH] = "Thunderdome.log";
static DWORD g_logStart = 0;

static void InitPaths(HMODULE self) {
    if (GetModuleFileNameA(self, g_modDir, MAX_PATH)) {
        char* slash = strrchr(g_modDir, '\\');
        if (slash) slash[1] = 0;
        snprintf(g_logPath, MAX_PATH, "%sThunderdome.log", g_modDir);
    }
}

static void LogLine(const char* fmt, ...) {
    FILE* f = nullptr;
    if (fopen_s(&f, g_logPath, "a") != 0 || !f) return;
    SYSTEMTIME st; GetLocalTime(&st);
    DWORD t = GetTickCount() - g_logStart;
    fprintf(f, "[%02d:%02d:%02d +%5lu.%01lus] ", st.wHour, st.wMinute, st.wSecond, (unsigned long)(t / 1000), (unsigned long)((t % 1000) / 100));
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f);
    fclose(f);
}

// The previous session's log is kept as Thunderdome.previous.log.
static void LogStart() {
    g_logStart = GetTickCount();
    char prev[MAX_PATH];
    snprintf(prev, MAX_PATH, "%sThunderdome.previous.log", g_modDir);
    MoveFileExA(g_logPath, prev, MOVEFILE_REPLACE_EXISTING);
    FILE* f = nullptr;
    if (fopen_s(&f, g_logPath, "w") == 0 && f) fclose(f);
}

// ------------------------------------------------------ signature scanning --
struct GameSignature {
    const char* name;
    const char* pattern;   // "48 8B ?? ..." -- ?? is a wildcard byte
    bool required;         // optional ones are found another way when the pattern misses (see ResolveInActivate)
    uintptr_t resolved;
    int matches;
    bool alreadyHooked;     // found behind another mod's hook (E9 jmp at the start)
};
static GameSignature g_sigs[] = {
    { "CMissionManager::Load", "40 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 D9 48 81 EC A0 00 00 00 48 C7 45 1F FE FF FF FF 48 89 9C 24 E8 00 00 00 48 8B F2", true, 0, 0, false },
    { "CMissionManager::SetRestartPointEnable", "48 89 5C 24 08 57 48 83 EC 20 45 0F B6 D8 48 8B FA 48 8B D9", true, 0, 0, false },
    { "CArenaSpawner::UpdatePostSim", "48 89 54 24 10 48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 18 FF FF FF", true, 0, 0, false },
    { "CSpawnedEntityHandler::GetResourceSetSpawnTypeId", "48 89 5C 24 08 41 8B D8 4C 63 DA 4C 8B D1 41 83 F8 FF 74 ??", true, 0, 0, false },
    { "CSpawnedEntityHandler::LoadResourceSets", "48 89 6C 24 20 41 54 41 55 41 56 48 83 EC 30 48 89 5C 24 50", true, 0, 0, false },
    { "s_SpawnSystemContext (load of the pointer)", "48 8B 05 ?? ?? ?? ?? 88 88 8B 01 00 00 C3 CC CC", true, 0, 0, false },
    { "CPerimeterWarcryerObject::UpdatePostSim", "48 89 5C 24 10 56 48 83 EC 20 80 B9 DA 01 00 00 00 48 8B F2 48 8B D9", true, 0, 0, false },
    { "SetBlackboardValue<float>", "48 89 5C 24 08 48 89 74 24 10 F3 0F 11 54 24 18 57 48 83 EC 30", true, 0, 0, false },
    { "CPerimeterHandlerSystem::InActivate", "48 89 5C 24 08 33 DB 4C 8B C9 48 85 D2 74 ?? 4C 8B 42 08 4D 85 C0", false, 0, 0, false },
    { "CCharacterManager instance (load of the pointer)", "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 48 08", true, 0, 0, false },
    { "CArenaSpawner::GetCharactersInArenaNow", "48 8B C4 57 48 83 EC 70 48 C7 44 24 20 FE FF FF FF 48 89 58 08 48 89 68 10 48 89 70 20", true, 0, 0, false },
    { "GameFactionsIsHostile", "48 83 EC 28 E8 ?? ?? ?? ?? 83 F8 01 0F 94 C0 48 83 C4 28 C3", true, 0, 0, false },
    { "CSpawnedEntityHandler::IsResourceSetLoadingOrLoaded", "48 89 5C 24 08 57 48 83 EC 20 0F B6 C2 48 8B D9 48 8D 3C 80", true, 0, 0, false },
    { "GameLocationSystemLoad", "80 61 67 DF F6 41 67 04 75 ?? 48 83 79 20 00 75 ?? E9 ?? ?? ?? ??", true, 0, 0, false },
    { "CResourceLoader::UpdateResourceIfCached", "48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 48 83 EC 40 48 8B E9 49 8B F1 45 8B E8 49 8B C9 8B FA 41 81 F8 51 B3 AE D6", true, 0, 0, false },
};
enum { SIG_LOAD = 0, SIG_SETENABLE, SIG_ARENAUPDATE, SIG_GETSETID, SIG_LOADSETS, SIG_SPAWNCTX, SIG_WARCRYER, SIG_SETBBFLOAT, SIG_INACTIVATE,
       SIG_CHARMGR, SIG_INARENANOW, SIG_ISHOSTILE, SIG_SETLOADED, SIG_LOCLOAD, SIG_UPDATECACHED, SIG_COUNT };

// Steam forms (analysis/steam/steam_forms.py, checked on a dump of the running Steam game, 2026-11-28): every reg-reg
// instruction in the other ModRM direction (GOG `48 8B F2` mov rsi,rdx is `48 89 D6` there), no empty REX on prologue
// pushes. nullptr = the GOG form is found on Steam as it is. GameFactionsIsHostile: its sete has another ModRM there
// (`0F 94 D0`), so that byte is a wildcard. InActivate has no Steam form: the protector replaced its body (see
// ResolveInActivate).
static const char* g_steamPatterns[] = {
    "55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 D9 48 81 EC A0 00 00 00 48 C7 45 1F FE FF FF FF 48 89 9C 24 E8 00 00 00 48 89 D6",
    "48 89 5C 24 08 57 48 83 EC 20 45 0F B6 D8 48 89 D7 48 89 CB",
    nullptr,
    "48 89 5C 24 08 44 89 C3 4C 63 DA 49 89 CA 41 83 F8 FF 74 ??",
    nullptr,
    nullptr,
    "48 89 5C 24 10 56 48 83 EC 20 80 B9 DA 01 00 00 00 48 89 D6 48 89 CB",
    nullptr,
    nullptr,
    nullptr,
    "48 89 E0 57 48 83 EC 70 48 C7 44 24 20 FE FF FF FF 48 89 58 08 48 89 68 10 48 89 70 20",
    "48 83 EC 28 E8 ?? ?? ?? ?? 83 F8 01 0F 94 ?? 48 83 C4 28 C3",
    "48 89 5C 24 08 57 48 83 EC 20 0F B6 C2 48 89 CB 48 8D 3C 80",
    nullptr,
    "48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 48 83 EC 40 48 89 CD 4C 89 CE 45 89 C5 4C 89 C9 89 D7 41 81 F8 51 B3 AE D6",
};
static_assert(sizeof(g_steamPatterns) / sizeof(g_steamPatterns[0]) == SIG_COUNT, "one Steam form per signature");
static bool g_sigSteamForm[SIG_COUNT];
static const char* g_inactivateHow = "not looked for";

static uintptr_t g_scanStart[4], g_scanEnd[4];      // the code section(s) the signatures are looked for in
static int g_scanRegions = 0;
static unsigned int g_exeTimeStamp = 0;
static char g_versionStatus[300] = "not checked";

static bool ScanBytes(const unsigned char* bytes, const bool* wild, int len, GameSignature& sig) {
    sig.matches = 0; sig.resolved = 0;
    for (int r = 0; r < g_scanRegions && sig.matches < 2; r++) {
        const unsigned char* p = (const unsigned char*)g_scanStart[r];
        const unsigned char* end = (const unsigned char*)g_scanEnd[r] - len;
        __try {                                          // the pages were checked readable; a protector may still change them
            for (; p <= end; p++) {
                if (!wild[0] && p[0] != bytes[0]) continue;
                int i = 1;
                for (; i < len; i++) if (!wild[i] && p[i] != bytes[i]) break;
                if (i == len) {
                    if (++sig.matches == 1) sig.resolved = (uintptr_t)p;
                    else break;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { sig.matches = 0; sig.resolved = 0; break; }
    }
    return sig.matches == 1;
}

// Another ASI may already have hooked the same function: MinHook replaces the
// first 5 bytes with `jmp rel32` and leaves the rest untouched, so if the plain
// pattern finds nothing, look for E9 + 4 wildcards + the pattern from byte 5 on.
static bool ScanPatternText(GameSignature& sig, const char* pattern) {
    unsigned char bytes[128]; bool wild[128]; int len = 0;
    for (const char* c = pattern; *c && len < 128; ) {
        while (*c == ' ') c++;
        if (!*c) break;
        if (c[0] == '?') { wild[len] = true; bytes[len] = 0; len++; c += 2; continue; }
        unsigned int v = 0; sscanf_s(c, "%2x", &v); bytes[len] = (unsigned char)v; wild[len] = false; len++; c += 2;
    }
    sig.alreadyHooked = false;
    if (ScanBytes(bytes, wild, len, sig)) return true;
    if (sig.matches != 0 || len < 12) return false;
    bytes[0] = 0xE9; wild[0] = false;
    for (int i = 1; i < 5; i++) wild[i] = true;
    if (!ScanBytes(bytes, wild, len, sig)) return false;
    sig.alreadyHooked = true;
    return true;
}

// GOG form first, then the Steam form (see g_steamPatterns).
static bool ScanPattern(GameSignature& sig) {
    int i = (int)(&sig - g_sigs);
    g_sigSteamForm[i] = false;
    if (ScanPatternText(sig, sig.pattern) || sig.matches || !g_steamPatterns[i]) return sig.matches == 1;
    g_sigSteamForm[i] = ScanPatternText(sig, g_steamPatterns[i]);
    return g_sigSteamForm[i];
}

// Signatures found in their Steam form are used as they are on the Steam build they were checked on (2026-11-28); on
// any other build only when <game>\scripts\steam_try.txt exists (the opt-in of a Steam test).
static const unsigned GOG_EXE_TIMESTAMP = 0x566520B2u, STEAM_EXE_TIMESTAMP = 0x5628A448u;
static bool SteamTryEnabled() {
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    char* slash = strrchr(path, '\\'); if (slash) slash[1] = 0;
    strcat_s(path, "scripts\\steam_try.txt");
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static int SteamFormsUsed() {
    int n = 0;
    for (int i = 0; i < SIG_COUNT; i++) if (g_sigs[i].matches == 1 && g_sigSteamForm[i]) n++;
    return n;
}

// ----------------------------------------------------------- code section --
// Which section holds the game's code. The GOG build names it .text. The protector of the Steam build renames every
// section (.bss .data1 .data ... .xpdata .xtext); the game's code runs from .xpdata, decrypted a few seconds after
// start, and BaseOfCode points at .bss. So without a .text the code section is the one holding BaseOfCode, else the
// first executable one, and the scan waits until it is decrypted, then also covers every other big section full of
// code (as Wasteland Storms does). Nothing is read before VirtualQuery says the pages are readable.
static char g_codeSection[96] = "none";
static bool g_codeReady = false;     // renamed sections: the code section is decrypted and was scanned
static int g_lastCodeRuns = -1, g_stableChecks = 0;
static bool g_deferred = false;      // installing from the waiting thread: no message box (it would sit behind the starting game)

static bool RangeReadable(uintptr_t p, size_t n) {
    uintptr_t end = p + n;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
        if (!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
            || (mbi.Protect & PAGE_GUARD)) return false;
        p = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    }
    return true;
}

// Compiled code is full of int3 (CC) padding between functions; encrypted code has almost none. Counts CC CC CC CC
// runs; -1 = not readable.
static int CountPadding(const uint8_t* p, size_t n) {
    int runs = 0;
    __try {
        for (size_t k = 0; k + 4 <= n; k += 4)
            if (*(const uint32_t*)(p + k) == 0xCCCCCCCCu) runs++;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return runs;
}

static int SectionPaddingRuns(const IMAGE_SECTION_HEADER* sec, uintptr_t base) {
    size_t n = sec->Misc.VirtualSize < 0x1000000 ? sec->Misc.VirtualSize : 0x1000000;   // first 16 MB
    if (!RangeReadable(base + sec->VirtualAddress, n)) return -1;
    return CountPadding((const uint8_t*)(base + sec->VirtualAddress), n);
}

static int PickCodeSection(const IMAGE_SECTION_HEADER* sec, int i, const char* why) {
    char name[9] = { 0 }; memcpy(name, sec->Name, 8);
    snprintf(g_codeSection, sizeof(g_codeSection), "%s (%s)", name, why);
    return i;
}

static int CodeSectionIndex(const IMAGE_NT_HEADERS64* nt, uintptr_t base) {
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    int n = nt->FileHeader.NumberOfSections;
    for (int i = 0; i < n; i++)
        if (memcmp(sec[i].Name, ".text", 5) == 0) return PickCodeSection(sec + i, i, "named .text");
    DWORD boc = nt->OptionalHeader.BaseOfCode;
    for (int i = 0; i < n; i++)
        if (boc >= sec[i].VirtualAddress && boc < sec[i].VirtualAddress + sec[i].Misc.VirtualSize)
            return PickCodeSection(sec + i, i, "holds BaseOfCode");
    for (int i = 0; i < n; i++)
        if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) return PickCodeSection(sec + i, i, "first executable");
    return -1;
}

static void AddScanRegion(uintptr_t base, const IMAGE_SECTION_HEADER* sec) {
    if (g_scanRegions >= 4) return;
    g_scanStart[g_scanRegions] = base + sec->VirtualAddress;
    g_scanEnd[g_scanRegions] = g_scanStart[g_scanRegions] + sec->Misc.VirtualSize;
    if (g_scanRegions++) {
        char name[9] = { 0 }; memcpy(name, sec->Name, 8);
        strcat_s(g_codeSection, " + ");
        strcat_s(g_codeSection, name);
    }
}

static bool InScanRegion(uintptr_t a, size_t n) {
    for (int r = 0; r < g_scanRegions; r++)
        if (a >= g_scanStart[r] && a + n <= g_scanEnd[r]) return true;
    return false;
}

// Name of the section an address is in, for the signature table.
static const char* SectionNameOf(uintptr_t a) {
    static char name[9];
    auto base = (uintptr_t)GetModuleHandleA(nullptr);
    auto nt = (const IMAGE_NT_HEADERS64*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (a >= base + sec[i].VirtualAddress && a < base + sec[i].VirtualAddress + sec[i].Misc.VirtualSize) {
            memset(name, 0, sizeof(name)); memcpy(name, sec[i].Name, 8);
            return name;
        }
    return "-";
}

// Padding runs of every section of 1 MB or more, for the log ("-" = not readable).
static const char* SectionPaddingText() {
    static char text[400];
    auto base = (uintptr_t)GetModuleHandleA(nullptr);
    auto nt = (const IMAGE_NT_HEADERS64*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    text[0] = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (sec[i].Misc.VirtualSize < 0x100000) continue;
        char name[9] = { 0 }; memcpy(name, sec[i].Name, 8);
        int runs = SectionPaddingRuns(sec + i, base);
        char item[48];
        if (runs < 0) snprintf(item, sizeof(item), "%s%s -", text[0] ? ", " : "", name);
        else snprintf(item, sizeof(item), "%s%s %d", text[0] ? ", " : "", name, runs);
        strcat_s(text, item);
    }
    return text;
}

// ------------------------------------------------------------ InActivate --
// CPerimeterHandlerSystem::InActivate. The GOG pattern finds it on GOG. On Steam the protector replaced its body (it
// starts with GOG's first instruction, then enters the protector's virtual machine), so it is found through its call in
// CPerimeterWarcryerObject::UpdatePostSim: the first `lea rdx,[rbx+128h]` (the War Crier's SPerimeterLocationData)
// with a call right after it. On Steam that call goes to a protector stub: it sums a run of code bytes
// ((sum + byte) << 7, 32 bits) and returns into a stored address XORed with the sum. The same sum is done here.
static uintptr_t DecodeGuardStub(uintptr_t stub) {
    static const unsigned char head[] = { 0x50, 0x50, 0x41, 0x50, 0x52, 0x51, 0x48, 0x31, 0xC0, 0x4C, 0x8D, 0x05 };
    static const unsigned char mid[] = { 0x48, 0x31, 0xC9, 0x48, 0x8D, 0x15 };
    static const unsigned char loop[] = { 0x41, 0x8A, 0x08, 0x49, 0xFF, 0xC0, 0x01, 0xC8, 0xC1, 0xE0, 0x07, 0x49, 0x39, 0xD0, 0x72, 0xF0,
                                          0x4C, 0x8B, 0x05 };
    static const unsigned char xorKey[] = { 0x49, 0x31, 0xC0 };
    if (!RangeReadable(stub, 0x40)) return 0;
    __try {
        const uint8_t* p = (const uint8_t*)stub;
        if (memcmp(p, head, sizeof(head)) || memcmp(p + 0x10, mid, sizeof(mid)) || memcmp(p + 0x20, loop, sizeof(loop))
            || memcmp(p + 0x37, xorKey, sizeof(xorKey))) return 0;
        const uint8_t* lo = p + 0x10 + *(const int32_t*)(p + 0x0C);
        const uint8_t* hi = p + 0x1A + *(const int32_t*)(p + 0x16);
        const uint8_t* key = p + 0x37 + *(const int32_t*)(p + 0x33);
        if (hi <= lo || hi - lo > 256 || !RangeReadable((uintptr_t)lo, hi - lo) || !RangeReadable((uintptr_t)key, 8)) return 0;
        uint32_t sum = 0;
        for (const uint8_t* q = lo; q < hi; q++) sum = (sum + *q) << 7;
        return (uintptr_t)(*(const uint64_t*)key ^ sum);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static void ResolveInActivate() {
    GameSignature& s = g_sigs[SIG_INACTIVATE];
    if (s.matches == 1) { g_inactivateHow = "by signature"; return; }
    uintptr_t w = g_sigs[SIG_WARCRYER].resolved;
    g_inactivateHow = "not found: no lea rdx,[rbx+128h] + call in the War Crier's UpdatePostSim";
    if (!w || !RangeReadable(w, 0x150)) return;
    __try {
        for (int k = 0; k < 0x140; k++) {
            const uint8_t* p = (const uint8_t*)w + k;
            if (memcmp(p, "\x48\x8D\x93\x28\x01\x00\x00\xE8", 8) != 0) continue;
            uintptr_t t = (uintptr_t)(p + 12) + *(const int32_t*)(p + 8);
            bool viaStub = false;
            if (uintptr_t real = DecodeGuardStub(t)) { t = real; viaStub = true; }
            if (!InScanRegion(t, 16) || memcmp((const void*)t, "\x48\x89\x5C\x24\x08", 5) != 0) {
                g_inactivateHow = viaStub ? "not found: the protector stub led to unexpected code" : "not found: the War Crier's call leads to unexpected code";
                return;
            }
            s.resolved = t;
            s.matches = 1;
            g_inactivateHow = viaStub ? "through the War Crier's call and the protector stub it goes through" : "through the War Crier's call";
            return;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_inactivateHow = "not found: reading the War Crier's code failed"; }
}

static bool ResolveGameAddresses() {
    uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) { snprintf(g_versionStatus, sizeof(g_versionStatus), "no DOS header"); return false; }
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) { snprintf(g_versionStatus, sizeof(g_versionStatus), "no PE header"); return false; }
    g_exeTimeStamp = nt->FileHeader.TimeDateStamp;
    int cs = CodeSectionIndex(nt, base);
    if (cs < 0) { snprintf(g_versionStatus, sizeof(g_versionStatus), "no code section"); return false; }
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt) + cs;
    g_scanRegions = 0;
    if (!RangeReadable(base + sec->VirtualAddress, sec->Misc.VirtualSize)) {
        snprintf(g_versionStatus, sizeof(g_versionStatus), "code section %s not readable yet", g_codeSection);
        return false;
    }
    if (memcmp(sec->Name, ".text", 5) != 0) {
        // renamed sections: scan once the code section is decrypted (thousands of int3 runs, the same count for 1 s),
        // together with every other big section full of code
        int runs = SectionPaddingRuns(sec, base);
        g_stableChecks = (runs >= 1000 && runs == g_lastCodeRuns) ? g_stableChecks + 1 : 0;
        g_lastCodeRuns = runs;
        if (g_stableChecks < 4) {
            snprintf(g_versionStatus, sizeof(g_versionStatus), "code section %s not decrypted yet (%d int3 runs)", g_codeSection, runs);
            return false;
        }
        g_codeReady = true;
        AddScanRegion(base, sec);
        const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
            if (i != cs && s[i].Misc.VirtualSize >= 0x100000 && SectionPaddingRuns(s + i, base) >= 1000) AddScanRegion(base, s + i);
    } else AddScanRegion(base, sec);

    int failed = 0; char failList[240] = "";
    for (int i = 0; i < SIG_COUNT; i++) {
        if (!ScanPattern(g_sigs[i]) && g_sigs[i].required) {
            failed++;
            size_t l = strlen(failList);
            snprintf(failList + l, sizeof(failList) - l, "%s%s(x%d)", l ? ", " : "", g_sigs[i].name, g_sigs[i].matches);
        }
    }
    if (failed) {
        snprintf(g_versionStatus, sizeof(g_versionStatus), "signature not found: %s (exe timestamp 0x%08X, code section %s)", failList, g_exeTimeStamp, g_codeSection);
        return false;
    }
    ResolveInActivate();
    if (SteamFormsUsed() && g_exeTimeStamp != STEAM_EXE_TIMESTAMP && !SteamTryEnabled()) {
        snprintf(g_versionStatus, sizeof(g_versionStatus), "all required signatures found, %d of them in their Steam form; not enabled on this unknown build: no scripts\\steam_try.txt (exe timestamp 0x%08X)",
            SteamFormsUsed(), g_exeTimeStamp);
        return false;
    }
    snprintf(g_versionStatus, sizeof(g_versionStatus), "OK (exe timestamp 0x%08X, code section %s, %s)", g_exeTimeStamp, g_codeSection,
        g_exeTimeStamp == GOG_EXE_TIMESTAMP ? "the GOG build this was made on" : g_exeTimeStamp == STEAM_EXE_TIMESTAMP ? "the Steam build" : "a build not seen by the author -- please report how it works");
    return true;
}

// Not one signature matched: the code is not readable yet (Steam's DRM keeps it encrypted until the game starts), as
// opposed to a build that differs.
static bool NoSignatureMatched() {
    for (int i = 0; i < SIG_COUNT; i++) if (g_sigs[i].matches) return false;
    return true;
}

// ------------------------------------------------- 1. resource sets --
// Spawn type and faction hashes of the sets the gate waves use (Roadkills). Loading more at once (10 sets)
// froze the game for a moment in testing, so only these two.
struct WantedSet { const char* name; unsigned type, faction; uint8_t id; };
static WantedSet g_wanted[] = {
    { "roadkills defender", 1049477367u, 4264560240u, 0xFF },
    { "roadkills gimp", 2970139294u, 4264560240u, 0xFF },
};
static const int WANTED = sizeof(g_wanted) / sizeof(g_wanted[0]);

typedef uint8_t (*GetSetIdFn)(void* handler, int type, unsigned spawnTypeHash, unsigned factionHash);
typedef void (*LoadSetsFn)(void* handler, const uint8_t* ids /* 0xFF-terminated, max 20 */, char priority);
typedef bool (*SetLoadedFn)(void* handler, uint8_t id);
typedef void (*LocLoadFn)(void* locationInfo);
typedef void (*ArenaUpdateFn)(void* spawner, void* ctx);
static GetSetIdFn GetResourceSetSpawnTypeId = nullptr;
static LoadSetsFn LoadResourceSets = nullptr;
static SetLoadedFn IsResourceSetLoadingOrLoaded = nullptr;
static LocLoadFn GameLocationSystemLoad = nullptr;
static ArenaUpdateFn ArenaUpdate_orig = nullptr;
static void** g_spawnContext = nullptr;          // CSpawnedEntityHandler* s_SpawnSystemContext
static void* g_preloadedFor = nullptr;           // the handler the sets were requested on
static int g_preloads = 0;
static int g_setReloads = 0;

// The handler's status of a resource set (CSpawnedEntityHandler::LoadResourceSets 0x140548B20): an array of 0x28-byte
// entries at +0x1B8, the SLocationInfo* at +8 and the hold count at +0x22. LoadResourceSets only loads the location when
// the count goes from 0 to 1. A save load unloads the location (GameLocationSystem, not the handler) and leaves the
// count as it was, so a second LoadResourceSets only raised the count and the set stayed unloaded (test 2026-11-04
// 20:33: "requested 2 resource set(s)" after the reload, no LOC request, then "spawn waits on sets: 11 -> waiting").
// A set that is still held but not loaded is loaded again directly, as LoadResourceSets does for its first hold.
static uint8_t* SetStatus(void* h, uint8_t id) { return (uint8_t*)h + 0x1B8 + id * 0x28; }

static void PreloadSets(void* h) {
    uint8_t ids[21]; int n = 0;
    for (int i = 0; i < WANTED; i++) {
        uint8_t id = 0xFF;
        __try { id = GetResourceSetSpawnTypeId(h, 0, g_wanted[i].type, g_wanted[i].faction); }
        __except (EXCEPTION_EXECUTE_HANDLER) { id = 0xFF; }
        g_wanted[i].id = id;
        if (id == 0xFF) {
            LogLine("  resource set %-20s -> id %u (not found, skipped)", g_wanted[i].name, id);
            continue;
        }
        int16_t holds = 0; void* info = nullptr; bool present = false; bool reloaded = false;
        __try {
            uint8_t* st = SetStatus(h, id);
            holds = *(int16_t*)(st + 0x22);
            info = *(void**)(st + 8);
            if (holds > 0 && info) {
                present = IsResourceSetLoadingOrLoaded(h, id);
                if (!present) { GameLocationSystemLoad(info); reloaded = true; }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { holds = -1; }
        if (holds == 0) {
            LogLine("  resource set %-20s -> id %u", g_wanted[i].name, id);
            if (n < 20) ids[n++] = id;
        } else if (holds > 0 && reloaded) {
            g_setReloads++;
            LogLine("  resource set %-20s -> id %u, held %d time(s) but unloaded: loaded again", g_wanted[i].name, id, holds);
        } else if (holds > 0) {
            LogLine("  resource set %-20s -> id %u, held %d time(s), %s", g_wanted[i].name, id, holds, info ? "loaded or loading" : "no location (skipped)");
        } else {
            LogLine("  resource set %-20s -> id %u: its status could not be read (skipped)", g_wanted[i].name, id);
        }
    }
    ids[n] = 0xFF;
    if (n) {
        LoadResourceSets(h, ids, 0);
        LogLine("  requested %d resource set(s), held for the rest of the session", n);
    }
}

// The probe this replaces requested the sets once per session; this does it once per spawn handler, in case
// the game ever rebuilds the handler (a new pointer) within a session, and again after every save load: a load
// (death, reload) unloads the sets but keeps the handler, and wave 2's gimps then waited on them forever (test
// 2026-11-04: "LOC unload ...roadkills_gimp" at the reload, then "spawn waits on sets: 11 -> waiting").
static void ArenaUpdate_hook(void* spawner, void* ctx) {
    void* h = g_spawnContext ? *g_spawnContext : nullptr;
    if (h && h != g_preloadedFor) {
        g_preloadedFor = h;
        g_preloads++;
        LogLine("arena spawner active (%p): loading the gate enemies' resources", spawner);
        PreloadSets(h);
    }
    ArenaUpdate_orig(spawner, ctx);
}

static void ArenaLevelForget();   // section 4

// ------------------------------------------------- 2. fast-travel point --
static const uint64_t THUNDERDOME_RESTART_POINT = 0x37601FEEull;   // CRestartPoint in global/global.blo
typedef void (*SetEnableFn)(void* missionManager, uint64_t id, bool enable);
typedef void (*LoadFn)(void* missionManager, const void* saveContainer);
static SetEnableFn SetRestartPointEnable = nullptr;
static LoadFn Load_orig = nullptr;
static int g_loads = 0;

static void Load_hook(void* mgr, const void* save) {
    Load_orig(mgr, save);
    ArenaLevelForget();
    g_preloadedFor = nullptr;   // the load unloaded the gate enemies' sets: request them again at the next arena update
    SetRestartPointEnable(mgr, THUNDERDOME_RESTART_POINT, true);
    g_loads++;
    LogLine("save loaded: Thunderdome fast-travel point switched on");
}

// ---------------------------------------------------- 3. War Crier buff --
// CPerimeterWarcryerObject (GOG build): object id +0x14, SPerimeterLocationData at +0x128 (location index word +0x128, the flag
// CPerimeterHandlerSystem::Activate requires at +0x12A), active +0x1DA. UpdatePostSim switches the object off for good when its location's
// main camp mission is completed; the arena's location index (assigned when the container loads) counts as one.
static const unsigned TD_WARCRYER_ID = 0xBE874485u;   // td_warcryer.object (tools/thunderdome_warcryer.py)
typedef void (*WarcryerUpdateFn)(void* obj, void* ctx);
static WarcryerUpdateFn WarcryerUpdate_orig = nullptr;
static void* g_warcryerSeen = nullptr;
static int g_warcryerRearms = 0;
static void ArenaLevelUpdate(uint8_t* warcryer);

static void WarcryerUpdate_hook(void* obj, void* ctx) {
    __try {
        uint8_t* b = (uint8_t*)obj;
        if (*(unsigned*)(b + 0x14) == TD_WARCRYER_ID) {
            unsigned short loc = *(uint16_t*)(b + 0x128);
            if (obj != g_warcryerSeen) {
                g_warcryerSeen = obj;
                LogLine("arena War Crier %p: location index %04X -> FFFF, active %d -> 1", obj, loc, b[0x1DA]);
            }
            *(uint16_t*)(b + 0x128) = 0xFFFF;
            b[0x1DA] = 1;
            if (!b[0x12A]) {
                b[0x12A] = 1;
                if (++g_warcryerRearms <= 50) LogLine("arena War Crier: re-armed after a deactivation (%d)", g_warcryerRearms);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    WarcryerUpdate_orig(obj, ctx);
    if (obj == g_warcryerSeen) ArenaLevelUpdate((uint8_t*)obj);
}

// ------------------------------------------------ 4. War Crier strength --
// The player's blackboard is CCharacter +0xD90 (NScriptGameModule::GetTargetBlackboardForObject; CPerimeterHandlerSystem::Update
// writes the buff there too); writers hold its lock, a thread id stored at *(bb + 0x408). The player character is
// CCharacterManager::GetPlayerCharacter: *(*(manager + 0x37A8) + 0x20). War Crier: activated +0x1D9, meter / max +0x164 / +0x168,
// SPerimeterLocationData at +0x128 (what InActivate gets).
static const unsigned BB_LOC_DIFF = 0xD3FC585Eu;   // HashString("current_location_difficulty")
static const float ARENA_LEVEL = 10.0f;
typedef bool (*SetBbFloatFn)(void* bb, unsigned key, float v, int persistence);
typedef void (*InActivateFn)(void* system, void* data);
static SetBbFloatFn SetBbFloat_orig = nullptr;
static InActivateFn InActivate_orig = nullptr;
static void** g_charManager = nullptr;
static volatile float g_gameLevel = -1.0f;     // the last level the game wrote (-1: none seen yet)
static float g_raisedFrom = -1.0f;              // the game's level when it was raised
static uint8_t* volatile g_raisedFor = nullptr;  // the character whose blackboard holds ARENA_LEVEL, or null
static volatile DWORD g_ownWrite = 0;           // thread id while this plugin writes the level
static int g_raises = 0, g_restores = 0, g_replaced = 0, g_levelLines = 0;
static bool g_levelOn = false;                  // both hooks installed: without InActivate the level would never go back

static uint8_t* PlayerCharacter() {
    __try {
        uint8_t* m = g_charManager ? (uint8_t*)*g_charManager : nullptr;
        uint8_t* p = m ? *(uint8_t**)(m + 0x37A8) : nullptr;
        return p ? *(uint8_t**)(p + 0x20) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static bool WriteLevel(uint8_t* ch, float v) {
    bool ok = false;
    __try {
        uint8_t* bb = ch + 0xD90;
        volatile LONG64* lock = *(volatile LONG64**)(bb + 0x408);
        LONG64 me = GetCurrentThreadId();
        bool held = *lock == me;                 // called from inside a write of this blackboard
        if (!held) while (InterlockedCompareExchange64(lock, me, 0) != 0) SwitchToThread();
        g_ownWrite = (DWORD)me;
        ok = SetBbFloat_orig(bb, BB_LOC_DIFF, v, 0);
        g_ownWrite = 0;
        if (!held) InterlockedCompareExchange64(lock, 0, me);
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_ownWrite = 0; }
    return ok;
}

static void RestoreLevel(const char* why) {
    uint8_t* ch = g_raisedFor;
    if (!ch) return;
    g_raisedFor = nullptr;
    if (PlayerCharacter() != ch) {
        if (++g_levelLines <= 200) LogLine("arena level: %s, the player character changed, nothing to restore", why);
        return;
    }
    bool ok = WriteLevel(ch, g_gameLevel);
    g_restores++;
    if (++g_levelLines <= 200) LogLine("arena level: %s, location difficulty back to %.0f (%s)", why, g_gameLevel, ok ? "ok" : "write failed");
}

static void ArenaLevelUpdate(uint8_t* b) {
    if (!g_levelOn) return;
    bool full = false;
    __try { full = b[0x1D9] && *(float*)(b + 0x164) >= *(float*)(b + 0x168); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (!full || g_raisedFor) return;
    if (g_gameLevel < 0.0f) {
        if (++g_levelLines <= 200) LogLine("arena level: War Crier full, but the game's location difficulty was not seen yet: not raised");
        g_raisedFor = (uint8_t*)1;               // once per activation; InActivate clears it
        return;
    }
    uint8_t* ch = PlayerCharacter();
    if (!ch) return;
    g_raisedFrom = g_gameLevel;
    bool ok = WriteLevel(ch, ARENA_LEVEL);
    g_raisedFor = ch;
    g_raises++;
    if (++g_levelLines <= 200) LogLine("arena level: War Crier full, location difficulty %.0f -> %.0f (%s)", g_gameLevel, ARENA_LEVEL, ok ? "ok" : "write failed");
}

static bool SetBbFloat_hook(void* bb, unsigned key, float v, int persistence) {
    if (key == BB_LOC_DIFF && g_ownWrite != GetCurrentThreadId()) {
        g_gameLevel = v;
        uint8_t* ch = g_raisedFor;
        if (ch && ch != (uint8_t*)1 && bb == ch + 0xD90 && v == g_raisedFrom) {
            if (++g_replaced == 1 && ++g_levelLines <= 200)
                LogLine("arena level: the game wrote location difficulty %.0f, stored %.0f instead (the next ones are counted at session end)", v, ARENA_LEVEL);
            v = ARENA_LEVEL;
        } else if (ch && ch != (uint8_t*)1) {
            g_raisedFor = (uint8_t*)1;           // the game's value wins; no new raise until the War Crier switches off
            if (++g_levelLines <= 200)
                LogLine("arena level: the game set location difficulty %.0f (%s), kept; raised again after the War Crier switches off", v,
                    bb == ch + 0xD90 ? "another level" : "another blackboard");
        }
    }
    return SetBbFloat_orig(bb, key, v, persistence);
}

// A loaded save brings its own blackboard.
static void ArenaLevelForget() { g_raisedFor = nullptr; }

static void InActivate_hook(void* system, void* data) {
    InActivate_orig(system, data);
    if (g_warcryerSeen && data == (uint8_t*)g_warcryerSeen + 0x128) {
        if (g_raisedFor == (uint8_t*)1) g_raisedFor = nullptr;
        else RestoreLevel("War Crier off");
    }
}

// ------------------------------------------------ 5. fighters only --
// CArenaSpawner::GetCharactersInArenaNow (only caller: CArenaSpawner::UpdatePostSim) fills a std::vector<CCharacter*> with every
// living non-player CCharacter among its shape trigger's subjects ("arena_bounds": the cage and the fighters' entry platform), and
// the wave takes them as its enemies. The NPCs around the cage (Gutgash guards, stronghold civilians: CCharacters of faction 6, Crow
// Dazzler's) stood in that shape, so wave 1 counted 5 enemies that never die and spawned none (test 2026-11-04 18:38, "inArena 5 |
// wave#1 spawned 5/8 maxActive 4"). Entries that are not hostile to the player are dropped: GameFactionsIsHostile is the check the
// War Crier counts with, CCharacter::GetFaction reads +0x4F8, the entries are CCharacter object starts (world position +0x208).
typedef void (*InArenaNowFn)(void* spawner, void* shape, void* out);
typedef bool (*IsHostileFn)(int a, int b);
static InArenaNowFn InArenaNow_orig = nullptr;
static IsHostileFn FactionsIsHostile = nullptr;
// The snipers on the entry platform (td_sniper.a / td_sniper.b) stand in that shape too, but they are no wave's enemies (the
// user's choice, 2026-11-03): counted, a sniper still up on the platform kept the wave from ending (Steam 2026-11-29, steamdiag2:
// "FIGHTER ... faction 3 at 322.0 396.5 2359.2" among the counted). Their template is named td_sniper in the arena data; the
// name hash is the CGameObject's m_NameHash, read at both +0x20 and +0x28 of the entry (the CGameObject part may start at +8).
static const unsigned SNIPER_NAME_HASH = 0x78CE9D8Au;       // jenkins("td_sniper")
static int g_snipersOut = 0, g_sniperLines = 0;
static uint8_t* g_sniperLast = nullptr;
static int g_dropped = 0, g_dropLines = 0, g_droppedN = 0;
static void* g_droppedSeen[64];
static bool g_fighterLogged = false;

#if TD_DIAG
static void DiagSpawner(const uint8_t* spawner, uint8_t** begin, uint8_t** end);
#endif
static void InArenaNow_hook(void* spawner, void* shape, void* out) {
    InArenaNow_orig(spawner, shape, out);
    uint8_t* pl = PlayerCharacter();
    if (!pl || !out) return;
    __try {
        int pf = *(int*)(pl + 0x4F8);
        uint8_t*** v = (uint8_t***)out;          // begin, end, end of capacity
        uint8_t** w = v[0];
        for (uint8_t** r = v[0]; r < v[1]; r++) {
            uint8_t* c = *r;
            int f = c ? *(int*)(c + 0x4F8) : 0;
            int at = !c ? 0 : *(unsigned*)(c + 0x20) == SNIPER_NAME_HASH ? 0x20 : *(unsigned*)(c + 0x28) == SNIPER_NAME_HASH ? 0x28 : 0;
            if (at) {
                g_snipersOut++;
                if (c != g_sniperLast && ++g_sniperLines <= 20) {
                    g_sniperLast = c;
                    const float* p = (const float*)(c + 0x208);
                    LogLine("arena: sniper %p at %.1f %.1f %.1f (name at +0x%X) is not counted as a fighter", c, p[0], p[1], p[2], at);
                }
                continue;
            }
            if (c && !FactionsIsHostile(pf, f)) {
                g_dropped++;
                bool seen = false;
                for (int i = 0; i < g_droppedN; i++) if (g_droppedSeen[i] == c) { seen = true; break; }
                if (!seen) {
                    if (g_droppedN < 64) g_droppedSeen[g_droppedN++] = c;
                    const float* p = (const float*)(c + 0x208);
                    if (++g_dropLines <= 60)
                        LogLine("arena: %p at %.1f %.1f %.1f (faction %d, player %d) is not hostile, not counted as a fighter", c, p[0], p[1], p[2], f, pf);
                }
                continue;
            }
            if (c && !g_fighterLogged) {
                g_fighterLogged = true;
                LogLine("arena: first fighter counted: %p (faction %d, player %d)", c, f, pf);
            }
            *w++ = c;
        }
        v[1] = w;
#if TD_DIAG
        DiagSpawner((const uint8_t*)spawner, v[0], w);
#endif
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// The arena ships from the dropzone, so its members have revision 1 and the game's archives revision 0, and UpdateResourceIfCached
// re-creates a cached resource when the revision is higher. For an effect that deletes the SEffectRTSystem a playing instance still uses:
// the handles already lead to the new entry, so IsGameEffectEntryUsed says the old one is free. At night cold_breath_ai is playing when
// the arena loads after a fast travel, and the game crashes once that memory is reused (AVAMain+0xF8C5CF, EffectFragments_F). The arena's
// .effc are the game's own, so an effect already in the cache stays: revision 0 is what the game's archives pass.
typedef bool (*UpdateCachedFn)(void* loader, unsigned revision, unsigned ext, const char* name, const unsigned char* data, unsigned size);
static UpdateCachedFn UpdateCached_orig = nullptr;
static volatile LONG g_effectsKept = 0;
static bool UpdateCached_hook(void* loader, unsigned revision, unsigned ext, const char* name, const unsigned char* data, unsigned size) {
    size_t n = revision && name ? strlen(name) : 0;
    if (n <= 5 || strcmp(name + n - 5, ".effc") != 0) return UpdateCached_orig(loader, revision, ext, name, data, size);
    bool cached = UpdateCached_orig(loader, 0, ext, name, data, size);
    if (cached && InterlockedIncrement(&g_effectsKept) <= 20) LogLine("effect already cached, kept: %s (revision %u)", name, revision);
    return cached;
}

// ------------------------------------------------------------- startup --
static const char* InstallHook(uintptr_t target, LPVOID hook, LPVOID* orig) {
    if (!target) return "not found";
    MH_STATUS c = MH_CreateHook((LPVOID)target, hook, orig);
    if (c != MH_OK) return MH_StatusToString(c);
    return MH_StatusToString(MH_EnableHook((LPVOID)target));
}

#if TD_DIAG
// ---------------------------------------------------- spawn diagnostics --
// Test builds only (Steam, 2026-11-28: no sniper seen on the entry platform). As ThunderdomeProbe does on GOG: every
// CSpawnPoint::Spawn near the cage (SPAWNPT), the spawn handler's answer (IsSpawnPossible, OnFailed) and the created entity
// (CreateEntityEnd) for those points (SPAWNQ), and the events that start waves 3 and 5 and end the snipers (EVENT). The snipers are
// td_sniper.a (object 0180B3D3: waves 3 and 5) and td_sniper.b (11057C06: wave 5). GOG offsets, checked on the Steam dump: spawn
// point id at this +0x24, matrix translation +0x158, SSpawnInstanceInfo +0x198 (spawn point id first); queue item: position +0x38,
// spawn point id +0x88, state +0x154, error +0x155.
// steamdiag2 (2026-11-29, Steam: a wave ended and the next never came): the arena spawners' state (SPAWNER, on change), the
// characters a stalled spawner still counts as fighters (FIGHTER), each spawner's completion events (EVENT wNtop/wNgate done) and
// every queue line of the spawners' own spawns (ids below 0x10000), which the 600-line cap of the crowd hid.
static GameSignature g_diagSigs[] = {
    { "CSpawnPoint::Spawn", "48 89 74 24 18 57 48 81 EC A0 00 00 00 48 8B F9 48 8D 54 24 20", false, 0, 0, false },
    { "CSpawnedEntityHandler::IsSpawnPossible", "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 41 54 48 83 EC 20 80 B9 89 01 00 00 00", false, 0, 0, false },
    { "CSpawnQueueItem::OnFailed", "88 91 55 01 00 00 0F B6 91 54 01 00 00", false, 0, 0, false },
    { "CSpawnedEntityHandler::CreateEntityEnd", "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B 92 20 01 00 00", false, 0, 0, false },
    { "NEvent::CEventImpl::Send", "48 89 6C 24 18 57 48 83 EC 20 80 79 12 00", false, 0, 0, false },
};
static const char* g_diagSteam[] = {
    "48 89 74 24 18 57 48 81 EC A0 00 00 00 48 89 CF 48 8D 54 24 20",
    nullptr,
    nullptr,
    "48 89 5C 24 08 57 48 83 EC 20 48 89 D3 48 8B 92 20 01 00 00",
    nullptr,
};
enum { DG_SPAWN = 0, DG_POSSIBLE, DG_FAILED, DG_CREATEEND, DG_EVENT, DG_COUNT };
static const unsigned SNIPER_A = 0x0180B3D3u, SNIPER_B = 0x11057C06u;
static const unsigned DIAG_EVENTS[] = { 0x90EF1ADDu, 0x15BC5BF1u, 0xC9711872u, 0xF5967E28u, 0xDAFE2DB4u, 0xA477E4ADu,   // thunderdome.wave1..6.start
                                        0x7C1E5A01u, 0x9D2801BAu,                                                    // finale start, fight end
                                        0xA87CBFF5u, 0x51111485u, 0x56C416C0u, 0xBBFA4A67u,                          // the spawners' completion
                                        0xDC4031A2u, 0x7062E09Bu, 0x3C73A709u, 0xBA1AAA58u,                          // events (A48F9DA9): enable
                                        0x4C7BF921u, 0x23979538u, 0x50A7F4A9u, 0x64E2CBF5u,                          // the other relay, then
                                        0x95870C50u, 0xF207918Cu, 0x426C0228u, 0x72C6E962u,                          // fire the enabled one
                                        0x440512FEu, 0x5590061Eu, 0x58A4F7CFu, 0xDE2B4EEDu };
static const char* DIAG_EVENT_NAMES[] = { "wave1.start", "wave2.start", "wave3.start", "wave4.start", "wave5.start", "wave6.start",
                                          "finale start", "fight end",
                                          "w2top done a", "w2top done b", "w2gate done a", "w2gate done b",
                                          "w3top done a", "w3top done b", "w3gate done a", "w3gate done b",
                                          "w4top done a", "w4top done b", "w4gate done a", "w4gate done b",
                                          "w5top done a", "w5top done b", "w5gate done a", "w5gate done b",
                                          "w6top done a", "w6top done b", "w6gate done a", "w6gate done b" };

static bool NearCage(float x, float z) { return fabsf(x - 317.3f) < 80.0f && fabsf(z - 2370.7f) < 80.0f; }
static const char* SniperTag(unsigned id) { return id == SNIPER_A ? "SNIPER A " : id == SNIPER_B ? "SNIPER B " : ""; }
static volatile LONG g_diagLines = 0, g_diagWaveLines = 0;
static bool DiagWanted(unsigned id, float x, float z, bool important) {
    if (id == SNIPER_A || id == SNIPER_B) return true;
    if (!NearCage(x, z)) return false;
    if (id < 0x10000u) return InterlockedIncrement(&g_diagWaveLines) <= 4000;          // an arena spawner's request
    return important || InterlockedIncrement(&g_diagLines) <= 600;
}

typedef void (*SpawnPtFn)(void*);
typedef bool (*IsSpawnPossibleFn)(void*, void*, void*, void*);
typedef void (*QueueFailedFn)(void*, int);
typedef void (*CreateEndFn)(void*, void*);
typedef void (*EventSendFn)(void*, void*);
static SpawnPtFn SpawnPt_orig; static IsSpawnPossibleFn IsSpawnPossible_orig; static QueueFailedFn QueueFailed_orig;
static CreateEndFn CreateEnd_orig; static EventSendFn EventSend_orig;

static void SpawnPt_hook(void* p) {
    unsigned id = 0; float x = 0, y = 0, z = 0; bool ok = false;
    __try {
        const uint8_t* b = (const uint8_t*)p;
        id = *(const unsigned*)(b + 0x24);
        const float* t = (const float*)(b + 0x158); x = t[0]; y = t[1]; z = t[2];
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (ok && DiagWanted(id, x, z, false)) LogLine("SPAWNPT %sid %08X pos %.1f %.1f %.1f", SniperTag(id), id, x, y, z);
    SpawnPt_orig(p);
}

static bool IsSpawnPossible_hook(void* h, void* info, void* pos, void* res) {
    bool r = IsSpawnPossible_orig(h, info, pos, res);
    unsigned id = 0; float x = 0, y = 0, z = 0; int flags = -1; bool ok = false;
    __try {
        id = *(const unsigned*)info; x = ((const float*)pos)[0]; y = ((const float*)pos)[1]; z = ((const float*)pos)[2];
        flags = ((const uint8_t*)res)[0]; ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (ok && DiagWanted(id, x, z, !r))
        LogLine("SPAWNQ IsSpawnPossible %s%08X pos %.1f %.1f %.1f -> %d%s (result flags %02X)", SniperTag(id), id, x, y, z, (int)r,
            r ? "" : (flags & 4) ? " REFUSED too far" : (flags & 2) ? " REFUSED blocked/loading disabled" : (flags & 1) ? " REFUSED resources" : " REFUSED", flags);
    return r;
}

static bool ReadQueueItem(void* item, unsigned* id, float* p, int* state, int* err) {
    __try {
        const uint8_t* b = (const uint8_t*)item;
        *id = *(const unsigned*)(b + 0x88);
        p[0] = *(const float*)(b + 0x38); p[1] = *(const float*)(b + 0x3C); p[2] = *(const float*)(b + 0x40);
        *state = b[0x154]; *err = b[0x155];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static void QueueFailed_hook(void* item, int code) {
    unsigned id = 0; float p[3] = { 0 }; int state = 0, err = 0;
    if (ReadQueueItem(item, &id, p, &state, &err) && DiagWanted(id, p[0], p[2], true))
        LogLine("SPAWNQ OnFailed %s%08X pos %.1f %.1f %.1f error code %d (state was %d)", SniperTag(id), id, p[0], p[1], p[2], code, state);
    QueueFailed_orig(item, code);
}

static void CreateEnd_hook(void* h, void* item) {
    unsigned id = 0; float p[3] = { 0 }; int state = 0, err = 0;
    bool ok = ReadQueueItem(item, &id, p, &state, &err);
    CreateEnd_orig(h, item);
    int after = 0, err2 = 0; unsigned id2; float p2[3];
    ReadQueueItem(item, &id2, p2, &after, &err2);
    if (ok && DiagWanted(id, p[0], p[2], false))
        LogLine("SPAWNQ CreateEntityEnd %s%08X pos %.1f %.1f %.1f (state %d -> %d, error %d)", SniperTag(id), id, p[0], p[1], p[2], state, after, err2);
}

static volatile LONG g_atWaves = 0;
static volatile bool g_atFinale = false, g_atFightEnd = false;
static void EventSend_hook(void* e, void* data) {
    unsigned a = 0, b = 0;
    __try { a = *(const unsigned*)((uint8_t*)e + 8); b = *(const unsigned*)((uint8_t*)e + 0xC); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    for (int i = 0; i < (int)(sizeof(DIAG_EVENTS) / sizeof(DIAG_EVENTS[0])); i++)
        if (a == DIAG_EVENTS[i] || b == DIAG_EVENTS[i]) {
            LogLine("EVENT %s (%08X %08X)", DIAG_EVENT_NAMES[i], a, b);
            if (i >= 1 && i <= 5) g_atWaves++;
            if (i == 6) g_atFinale = true;
            if (i == 7) g_atFightEnd = true;
            break;
        }
    EventSend_orig(e, data);
}

// CArenaSpawner (GOG PDB, read by ThunderdomeProbe): m_SpawnWaves +0x190 (16-byte entries), m_SpawnRequests +0x1D0 (24-byte),
// m_CurrentWave +0x214, m_SpawningActive +0x218, m_Completed +0x219; CArenaSpawnerWave: m_WaveIndex +0xE0, m_MaxActiveEnemies
// +0x118, m_TotalEnemies +0x120, m_Spawned +0x124, m_State +0x128. A line when a spawner's state changes; when an active spawner
// keeps counting fighters without a change for 30 s, the fighters it counts (CCharacter: health +0x184/+0x180, faction +0x4F8,
// position +0x208).
static struct { const uint8_t* sp; char last[160]; DWORD since, listed; } g_spawners[24];
static volatile LONG g_spawnerLines = 0;
static void AutotestSeen(uint8_t** begin, uint8_t** end);
static volatile DWORD g_lastSpawnerChange = 0;
static volatile bool g_lastSpawnerChangeSeen = false;
static void DiagSpawner(const uint8_t* sp, uint8_t** begin, uint8_t** end) {
    AutotestSeen(begin, end);
    char now[160];
    long long fighters = end - begin;
    __try {
        int cur = *(const int*)(sp + 0x214);
        uint8_t* wb = *(uint8_t**)(sp + 0x190); uint8_t* we = *(uint8_t**)(sp + 0x198);
        long long nw = (we - wb) / 16, req = (*(uint8_t**)(sp + 0x1D8) - *(uint8_t**)(sp + 0x1D0)) / 24;
        char w[96] = "-";
        if (cur >= 0 && cur < nw) {
            const uint8_t* wave = *(uint8_t**)(wb + 16 * cur);
            if (wave) sprintf_s(w, "wave#%d spawned %d/%d maxActive %d state %d", *(const int*)(wave + 0xE0), *(const int*)(wave + 0x124),
                                *(const int*)(wave + 0x120), *(const int*)(wave + 0x118), *(const int*)(wave + 0x128));
        }
        sprintf_s(now, "current %d/%lld active %d completed %d requests %lld fighters %lld | %s", cur, nw, sp[0x218], sp[0x219], req, fighters, w);
    } __except (EXCEPTION_EXECUTE_HANDLER) { strcpy_s(now, "<unreadable spawner>"); }
    int i = 0;
    while (i < 24 && g_spawners[i].sp && g_spawners[i].sp != sp) i++;
    if (i == 24) return;
    auto& e = g_spawners[i];
    DWORD t = GetTickCount();
    if (!e.sp || strcmp(now, e.last)) {
        e.sp = sp; strcpy_s(e.last, now); e.since = t; e.listed = 0; g_lastSpawnerChange = t; g_lastSpawnerChangeSeen = true;
        if (InterlockedIncrement(&g_spawnerLines) <= 4000) LogLine("SPAWNER %p: %s", sp, now);
        return;
    }
    if (fighters <= 0 || !sp[0x218] || t - e.since < 30000 || (e.listed && t - e.listed < 30000)) return;
    e.listed = t;
    if (InterlockedIncrement(&g_spawnerLines) > 4000) return;
    LogLine("SPAWNER %p: no change for %lu s, %lld fighter(s) counted:", sp, (unsigned long)((t - e.since) / 1000), fighters);
    for (uint8_t** r = begin; r < end && r - begin < 16; r++) {
        __try {
            uint8_t* c = *r;
            const float* p = (const float*)(c + 0x208);
            LogLine("  FIGHTER %p hp %.0f/%.0f faction %d at %.1f %.1f %.1f (+0x1C %08X +0x20 %08X +0x24 %08X +0x28 %08X)", c, *(float*)(c + 0x184),
                    *(float*)(c + 0x180), *(int*)(c + 0x4F8), p[0], p[1], p[2], *(unsigned*)(c + 0x1C), *(unsigned*)(c + 0x20), *(unsigned*)(c + 0x24), *(unsigned*)(c + 0x28));
        } __except (EXCEPTION_EXECUTE_HANDLER) { LogLine("  FIGHTER <unreadable>"); }
    }
}

// ------------------------------------------------------------ autotest --
// Unattended fight (scripts\td_autotest.txt present; test builds only, with the test arena data whose fight-start shape trigger is
// on). From CPlayer::UpdateController (the per-frame hook Convoys and Storms use too; found behind their hooks): 15 s after the
// save loads Max is put next to the arena; 20 s after its War Crier shows up, inside the cage, which starts the fight. Max cannot
// die (CDamageable +0xEA: SetHealth keeps him at 0.1). Every fighter the arena counts is killed 6 s after it was first counted, again every 3 s while it lives
// (CDamageable::SetHealth(0, DAMAGE_UNKNOWN), as the scripts' InstantDeath); the snipers are not counted, so they stay. The log
// says "AUTOTEST done" at the fight end, "AUTOTEST stall" when no spawner changed for 120 s. CCharacter::InitTransform (this =
// character + 8) is the game's teleport (MadMaxMP). GOG addresses 0x14013EEF0, 0x1401BE6C0; Steam forms from the dump.
static GameSignature g_atSigs[] = {
    { "CPlayer::UpdateController", "48 8B C4 41 54 48 81 EC 90 00 00 00 48 C7 44 24 20 FE FF FF FF 48 89 58 08 48 89 68 10 48 89 70 18 48 89 78 20 0F 29 70 E8 0F 28 F1 48 8B E9 F3 0F 10 81 00 03 00 00", false, 0, 0, false },
    { "CCharacter::InitTransform", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 48 8B F9 48 8B 89 F0 02 00 00", false, 0, 0, false },
    { "CDamageable::SetHealth", "48 89 5C 24 08 57 48 83 EC 70 80 B9 EA 00 00 00 00", false, 0, 0, false },
};
static const char* g_atSteam[] = {
    "48 89 E0 41 54 48 81 EC 90 00 00 00 48 C7 44 24 20 FE FF FF FF 48 89 58 08 48 89 68 10 48 89 70 18 48 89 78 20 0F 29 70 E8 0F 28 F1 48 89 CD F3 0F 10 81 00 03 00 00",
    "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 48 89 CF 48 8B 89 F0 02 00 00",
    nullptr,
};
static const unsigned DAMAGE_UNKNOWN = 0xC9F61D0Du;          // jenkins("Unknown"), CDamageInflictor::DAMAGE_UNKNOWN (Steam dump)
typedef void (*UpdateControllerFn)(void*, float);
typedef void (*InitTransformFn)(void*, const float*);
typedef void (*SetHealthFn)(void*, float, const unsigned*);
static UpdateControllerFn UpdateController_orig = nullptr;
static InitTransformFn CharInitTransform = nullptr;
static SetHealthFn DamageableSetHealth = nullptr;
static bool g_atOn = false;
static int g_atPhase = 0, g_atKills = 0;
static DWORD g_atT = 0;
static CRITICAL_SECTION g_atLock;
static struct { uint8_t* c; DWORD first, last, killedAt; } g_atSeen[64];

static void AutotestSeen(uint8_t** begin, uint8_t** end) {
    if (!g_atOn) return;
    DWORD t = GetTickCount();
    EnterCriticalSection(&g_atLock);
    for (uint8_t** r = begin; r < end; r++) {
        int i = 0, freeI = -1;
        for (; i < 64; i++) { if (g_atSeen[i].c == *r) break; if (freeI < 0 && (!g_atSeen[i].c || t - g_atSeen[i].last > 60000)) freeI = i; }
        if (i < 64) g_atSeen[i].last = t;
        else if (freeI >= 0) { g_atSeen[freeI].c = *r; g_atSeen[freeI].first = g_atSeen[freeI].last = t; g_atSeen[freeI].killedAt = 0; }
    }
    LeaveCriticalSection(&g_atLock);
}

static void Teleport(uint8_t* ch, float x, float y, float z, const char* what) {
    float m[16];
    __try {
        memcpy(m, ch + 0x1D8, sizeof m);
        m[12] = x; m[13] = y; m[14] = z;
        CharInitTransform(ch + 8, m);
        LogLine("AUTOTEST teleport %s: %.1f %.1f %.1f", what, x, y, z);
    } __except (EXCEPTION_EXECUTE_HANDLER) { LogLine("AUTOTEST teleport %s faulted", what); }
}

static void AutotestTick() {
    if (!g_atOn || g_atPhase >= 9 || !g_loads) return;
    uint8_t* ch = PlayerCharacter();
    if (!ch) return;
    DWORD t = GetTickCount();
    __try { ch[0xEA] = 1; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (g_atPhase == 0) { g_atT = t; g_atPhase = 1; LogLine("AUTOTEST save loaded, Max cannot die; next to the arena in 15 s"); return; }
    if (g_atPhase == 1 && t - g_atT >= 15000) { Teleport(ch, 290.0f, 394.5f, 2404.0f, "next to the arena"); g_atPhase = 2; g_atT = t; return; }
    if (g_atPhase == 2) {
        if (g_warcryerSeen) { g_atPhase = 3; g_atT = t; LogLine("AUTOTEST arena loaded, into the cage in 20 s"); }
        else if (t - g_atT > 120000) { LogLine("AUTOTEST stall: the arena did not load in 120 s"); g_atPhase = 9; }
        return;
    }
    if (g_atPhase == 3 && t - g_atT >= 20000) { Teleport(ch, 317.7f, 393.6f, 2370.0f, "into the cage"); g_atPhase = 4; g_atT = t; g_lastSpawnerChange = t; return; }
    if (g_atPhase != 4) return;
    // the fight-start trigger fires on entering its box: out and in again while no spawner has shown up (tries 2 and 3)
    static int reentries = 0;
    if (!g_lastSpawnerChangeSeen && reentries < 2 && t - g_atT >= 25000) {
        reentries++;
        Teleport(ch, 290.0f, 394.5f, 2404.0f, "out of the cage (no fight yet)");
        g_atPhase = 3; g_atT = t - 12000;      // back in after 8 s
        return;
    }
    if (g_atFightEnd) { LogLine("AUTOTEST done: fight end (%ld wave start(s) seen, finale %d, %d kill(s))", (long)g_atWaves, (int)g_atFinale, g_atKills); g_atPhase = 9; return; }
    if (t - g_lastSpawnerChange > 120000) {
        LogLine("AUTOTEST stall: no spawner change for 120 s (%ld wave start(s) seen, finale %d, %d kill(s))", (long)g_atWaves, (int)g_atFinale, g_atKills);
        g_atPhase = 9; return;
    }
    EnterCriticalSection(&g_atLock);
    for (auto& e : g_atSeen) {
        // again every 3 s while it lives: a character killed while it cannot die yet (on the platform, before its jump) is
        // kept at 0.1 and heals back (autotest 2026-11-29 17:00: two of them stood at 100/100 afterwards)
        if (!e.c || t - e.last > 500 || t - e.first < 6000 || (e.killedAt && t - e.killedAt < 3000)) continue;
        float now = 0;
        __try { now = *(float*)(e.c + 0x184); } __except (EXCEPTION_EXECUTE_HANDLER) { now = 0; }
        if (now <= 0) continue;
        bool retry = e.killedAt != 0;
        e.killedAt = t;
        float hp = -1, x = 0, y = 0, z = 0;
        __try {
            hp = *(float*)(e.c + 0x184); const float* p = (const float*)(e.c + 0x208); x = p[0]; y = p[1]; z = p[2];
            // a retry clears CDamageable +0xE9/+0xEA first: with either set SetHealth stops at 0.1 (the Top Dogs stood at 0.1 of
            // 750 for minutes in the 17:04 run; in play they go down to Max's blows)
            if (hp > 0) { if (retry) { e.c[0xE9] = 0; e.c[0xEA] = 0; } DamageableSetHealth(e.c, 0.0f, &DAMAGE_UNKNOWN); g_atKills++; }
        } __except (EXCEPTION_EXECUTE_HANDLER) { hp = -2; }
        LogLine("AUTOTEST kill %p at %.1f %.1f %.1f (hp was %.1f%s)", e.c, x, y, z, hp, retry ? ", retry, can-not-die flags cleared" : "");
    }
    LeaveCriticalSection(&g_atLock);
}

static void UpdateController_hook(void* thiz, float dt) {
    UpdateController_orig(thiz, dt);
    AutotestTick();
}

static void InstallAutotest() {
    char path[MAX_PATH];
    snprintf(path, MAX_PATH, "%std_autotest.txt", g_modDir);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return;
    InitializeCriticalSection(&g_atLock);
    for (int i = 0; i < 3; i++) {
        GameSignature& s = g_atSigs[i];
        if (!ScanPatternText(s, s.pattern) && !s.matches && g_atSteam[i]) ScanPatternText(s, g_atSteam[i]);
        LogLine("autotest: %-28s matches %d%s", s.name, s.matches, s.alreadyHooked ? " (already hooked)" : "");
        if (s.matches != 1) { LogLine("autotest: off (signature missing)"); return; }
    }
    CharInitTransform = (InitTransformFn)g_atSigs[1].resolved;
    DamageableSetHealth = (SetHealthFn)g_atSigs[2].resolved;
    g_atOn = true;
    LogLine("autotest: ON, UpdateController hook %s", InstallHook(g_atSigs[0].resolved, (LPVOID)UpdateController_hook, (LPVOID*)&UpdateController_orig));
}

static void InstallDiagnostics() {
    InstallAutotest();
    LPVOID hooks[DG_COUNT] = { (LPVOID)SpawnPt_hook, (LPVOID)IsSpawnPossible_hook, (LPVOID)QueueFailed_hook, (LPVOID)CreateEnd_hook, (LPVOID)EventSend_hook };
    LPVOID* origs[DG_COUNT] = { (LPVOID*)&SpawnPt_orig, (LPVOID*)&IsSpawnPossible_orig, (LPVOID*)&QueueFailed_orig, (LPVOID*)&CreateEnd_orig, (LPVOID*)&EventSend_orig };
    for (int i = 0; i < DG_COUNT; i++) {
        GameSignature& s = g_diagSigs[i];
        bool steam = false;
        if (!ScanPatternText(s, s.pattern) && !s.matches && g_diagSteam[i]) steam = ScanPatternText(s, g_diagSteam[i]);
        const char* how = s.matches == 1 ? InstallHook(s.resolved, hooks[i], origs[i]) : "not found";
        LogLine("diagnostics: %-40s %s (matches %d%s%s)", s.name, how, s.matches, steam ? ", Steam form" : "", s.alreadyHooked ? ", already hooked" : "");
    }
}
#endif

// Test switch, shared with the author's other mods: MADMAX_MODS_DEFER=1 in the environment, or a file
// scripts\force_steam_path.txt, forces the deferred (Steam) startup path.
static bool g_forcePollOnly = false;
static bool ForceDefer() {
    char v[8];
    if (GetEnvironmentVariableA("MADMAX_MODS_DEFER", v, sizeof(v)) > 0 && v[0] == '1') return true;
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    char* slash = strrchr(path, '\\'); if (slash) slash[1] = 0;
    strcat_s(path, "scripts\\force_steam_path.txt");
    FILE* f = nullptr;
    if (fopen_s(&f, path, "r") != 0 || !f) return false;
    char text[8] = { 0 };
    fread(text, 1, 4, f); fclose(f);
    g_forcePollOnly = strncmp(text, "poll", 4) == 0;
    return true;
}

static void InstallMod(bool ok) {
    LogLine("game check: %s", g_versionStatus);
    for (int i = 0; i < SIG_COUNT; i++)
        LogLine("  %-50s %s in %s (matches %d)%s%s", g_sigs[i].name, g_sigs[i].matches == 1 ? "OK" : "--",
            g_sigs[i].resolved ? SectionNameOf(g_sigs[i].resolved) : "-", g_sigs[i].matches,
            g_sigs[i].alreadyHooked ? " -- already hooked by another mod, chaining behind it" : "", g_sigSteamForm[i] ? " (Steam form)" : "");
    LogLine("  InActivate: %s", g_inactivateHow);
    if (!ok) {
        char msg[700];
        snprintf(msg, sizeof(msg),
            "Thunderdome: the plugin could not find the game functions it needs in this executable.\n\n"
            "Reason: %s\n\n"
            "The arena still loads, but the enemies that come in through the gate may never appear "
            "(the fight then stops at wave 2) and the fast-travel point may switch off after loading a save. "
            "Please report your game version (store + patch) to the mod author.", g_versionStatus);
        if (!g_deferred) MessageBoxA(NULL, msg, "Mad Max - Thunderdome", MB_OK | MB_ICONWARNING);
        else LogLine("not installed: the plugin does nothing this session -- please send this log to the mod author.");
        return;
    }
    uintptr_t insn = g_sigs[SIG_SPAWNCTX].resolved;                  // mov rax,[rip+disp32]
    g_spawnContext = (void**)(insn + 7 + *(int32_t*)(insn + 3));
    insn = g_sigs[SIG_CHARMGR].resolved;                              // mov rcx,[rip+disp32]
    g_charManager = (void**)(insn + 7 + *(int32_t*)(insn + 3));
    GetResourceSetSpawnTypeId = (GetSetIdFn)g_sigs[SIG_GETSETID].resolved;
    LoadResourceSets = (LoadSetsFn)g_sigs[SIG_LOADSETS].resolved;
    IsResourceSetLoadingOrLoaded = (SetLoadedFn)g_sigs[SIG_SETLOADED].resolved;
    GameLocationSystemLoad = (LocLoadFn)g_sigs[SIG_LOCLOAD].resolved;
    SetRestartPointEnable = (SetEnableFn)g_sigs[SIG_SETENABLE].resolved;
    LogLine("arena hook: %s", InstallHook(g_sigs[SIG_ARENAUPDATE].resolved, (LPVOID)ArenaUpdate_hook, (LPVOID*)&ArenaUpdate_orig));
    LogLine("save-load hook: %s", InstallHook(g_sigs[SIG_LOAD].resolved, (LPVOID)Load_hook, (LPVOID*)&Load_orig));
    LogLine("war crier hook: %s", InstallHook(g_sigs[SIG_WARCRYER].resolved, (LPVOID)WarcryerUpdate_hook, (LPVOID*)&WarcryerUpdate_orig));
    if (g_sigs[SIG_INACTIVATE].matches == 1) {
        const char* inact = InstallHook(g_sigs[SIG_INACTIVATE].resolved, (LPVOID)InActivate_hook, (LPVOID*)&InActivate_orig);
        const char* bb = strcmp(inact, "MH_OK") == 0
            ? InstallHook(g_sigs[SIG_SETBBFLOAT].resolved, (LPVOID)SetBbFloat_hook, (LPVOID*)&SetBbFloat_orig) : "skipped";
        g_levelOn = strcmp(inact, "MH_OK") == 0 && strcmp(bb, "MH_OK") == 0;
        LogLine("arena level hooks: SetBlackboardValue<float> %s, InActivate %s", bb, inact);
    } else {
        LogLine("arena level hooks: InActivate not found, the War Crier does not raise the arena level this session");
    }
    FactionsIsHostile = (IsHostileFn)g_sigs[SIG_ISHOSTILE].resolved;
    LogLine("arena fighters hook: %s", InstallHook(g_sigs[SIG_INARENANOW].resolved, (LPVOID)InArenaNow_hook, (LPVOID*)&InArenaNow_orig));
    LogLine("effect cache hook: %s", InstallHook(g_sigs[SIG_UPDATECACHED].resolved, (LPVOID)UpdateCached_hook, (LPVOID*)&UpdateCached_orig));
#if TD_DIAG
    InstallDiagnostics();
#endif
    LogLine("ready");
}

// Padding runs of the code section (see CodeSectionIndex); -1 = not readable.
static int TextPaddingRuns() {
    auto base = (uintptr_t)GetModuleHandleA(nullptr);
    auto nt = (const IMAGE_NT_HEADERS64*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    int i = CodeSectionIndex(nt, base);
    return i < 0 ? -1 : SectionPaddingRuns(IMAGE_FIRST_SECTION(nt) + i, base);
}

// What kind of executable this is: a different build shows a different timestamp and size; the protector of the
// Steam build renames every section.
static void LogExeInfo() {
    auto base = (const uint8_t*)GetModuleHandleA(nullptr);
    auto nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    char sections[768] = { 0 };
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        char name[9] = { 0 }; memcpy(name, sec[i].Name, 8);
        DWORD c = sec[i].Characteristics;
        char item[64]; snprintf(item, sizeof(item), "%s%s(%X at +%X %c%c%c)", i ? " " : "", name, (unsigned)sec[i].Misc.VirtualSize,
            (unsigned)sec[i].VirtualAddress, c & IMAGE_SCN_MEM_READ ? 'R' : '-', c & IMAGE_SCN_MEM_WRITE ? 'W' : '-', c & IMAGE_SCN_MEM_EXECUTE ? 'X' : '-');
        strcat_s(sections, item);
    }
    LogLine("executable: timestamp 0x%08X, image size 0x%X, sections: %s", (unsigned)nt->FileHeader.TimeDateStamp,
        (unsigned)nt->OptionalHeader.SizeOfImage, sections);
    LogLine("code section: %s; int3 padding runs per section: %s (thousands = readable code; near 0 = still encrypted)",
        g_codeSection, SectionPaddingText());
}

static volatile LONG g_installed = 0;
static CRITICAL_SECTION g_installLock;
static bool TryInstall(const char* how, bool wait) {
    // The game's main thread (GetStartupInfoW) never waits here: while the other trigger scans or installs, the game
    // goes on starting.
    if (!wait) { if (!TryEnterCriticalSection(&g_installLock)) return false; }
    else EnterCriticalSection(&g_installLock);
    bool done = g_installed != 0;
    if (!done) {
        bool ok = ResolveGameAddresses();
        if (ok || g_codeReady || !NoSignatureMatched()) {                 // readable now (a build that differs still ends here)
            g_installed = 1;
            LogLine("game code ready (%s), installing", how);
            InstallMod(ok);
            done = true;
        }
    }
    LeaveCriticalSection(&g_installLock);
    return done;
}

typedef void (WINAPI* GetStartupInfoWFn)(LPSTARTUPINFOW info, uintptr_t chain);
static GetStartupInfoWFn GetStartupInfoW_orig = nullptr;
// The second argument is not part of GetStartupInfoW; mm_sdk-based plugins pass a marker through it, so it is
// forwarded untouched.
static void WINAPI GetStartupInfoW_hook(LPSTARTUPINFOW info, uintptr_t chain) {
    GetStartupInfoW_orig(info, chain);
    if (!g_installed) TryInstall("C runtime startup", false);
}

// Looks again every 250 ms for up to 5 minutes, logging what the sections look like every 10 s.
static DWORD WINAPI WaitForGameCode(LPVOID) {
    for (int i = 0; i < 1200 && !g_installed; i++) {
        Sleep(250);
        if (TryInstall("found while waiting", true)) return 0;
        if (i % 40 == 39)
            LogLine("waiting for game code (%d s): %s; int3 padding runs per section: %s", (i + 1) / 4, g_versionStatus, SectionPaddingText());
    }
    if (!g_installed) {
        LogLine("code padding runs now: %d (thousands = the code is readable, so the functions really are not there)", TextPaddingRuns());
        LogLine("gave up after 5 minutes: none of the game functions were found -- please send this log to the mod author.");
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_DETACH) {
        LogLine("cached effects kept: %ld", (long)g_effectsKept);
        LogLine("session end: %d save load(s), resources requested %d time(s), War Crier re-armed %d time(s), arena level raised %d / restored %d time(s), "
            "game writes replaced %d time(s), non-hostile characters left out of the arena count %d time(s), snipers %d time(s), unloaded held sets loaded again %d time(s)", g_loads, g_preloads, g_warcryerRearms,
            g_raises, g_restores, g_replaced, g_dropped, g_snipersOut, g_setReloads);
        return TRUE;
    }
    if (reason != DLL_PROCESS_ATTACH) return TRUE;

    DisableThreadLibraryCalls(hModule);
    InitPaths(hModule);
    LogStart();
    MH_STATUS init = MH_Initialize();
    InitializeCriticalSection(&g_installLock);
    bool defer = ForceDefer();
    bool ok = ResolveGameAddresses();
    LogLine("Thunderdome %s", TD_VERSION);
    LogLine("MinHook: %s", MH_StatusToString(init));
    LogExeInfo();
    if ((!ok && NoSignatureMatched() && !g_codeReady) || defer) {
        g_deferred = true;
        MH_STATUS e = MH_ERROR_DISABLED;
        if (!g_forcePollOnly) {
            LPVOID gsi = (LPVOID)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetStartupInfoW");
            MH_STATUS c = gsi ? MH_CreateHook(gsi, (LPVOID)GetStartupInfoW_hook, (LPVOID*)&GetStartupInfoW_orig) : MH_ERROR_FUNCTION_NOT_FOUND;
            e = (c == MH_OK) ? MH_EnableHook(gsi) : c;
        }
        LogLine("game code not readable yet (Steam DRM?), installing at game startup: %s; also checking again every 250 ms", MH_StatusToString(e));
        HANDLE th = CreateThread(nullptr, 0, WaitForGameCode, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
        return TRUE;
    }
    InstallMod(ok);
    return TRUE;
}
