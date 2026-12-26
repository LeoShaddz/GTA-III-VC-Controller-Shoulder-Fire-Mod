// VCShoulderFire - GTA Vice City 1.0 + GInput
// A pe: segurando RB, o LB atira (igual ao B). Ativo so com ControlsSet=1.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <string>
#include <vector>

#pragma pack(push, 1)
struct PadState {
    short LSX, LSY, RSX, RSY;
    short LB, LT, RB, RT;
    short Up, Down, Left, Right;
    short Start, Select, Square, Triangle, Cross, Circle;
};
#pragma pack(pop)

static HMODULE g_self;
static std::string g_dir, g_root, g_ginputIni;
static bool g_enabled = true, g_blockLB = true, g_log = true;
static bool g_searched = false, g_active = false, g_latch = false;
static FILETIME g_time = {};
static DWORD g_lastCheck = 0;
typedef void (__cdecl *UpdatePadsFn)();
static UpdatePadsFn g_orig = (UpdatePadsFn)0x4AB6C0;

static std::string LogPath() {
    char t[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, t);
    return std::string(t) + "VCShoulderFire.log";
}

static void Log(const char* fmt, ...) {
    if (!g_log) return;
    FILE* f = fopen(LogPath().c_str(), "a");
    if (!f) return;
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f); fclose(f);
}

static std::string DirOf(HMODULE m) {
    char p[MAX_PATH] = {};
    GetModuleFileNameA(m, p, MAX_PATH);
    char* s = strrchr(p, '\\');
    if (s) s[1] = 0;
    return p;
}

static bool Exists(const std::string& p) {
    DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void Search(const std::string& dir, int depth, std::vector<std::string>& out) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (strcmp(fd.cFileName, ".") && strcmp(fd.cFileName, "..") && depth < 12 &&
                !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                Search(dir + fd.cFileName + "\\", depth + 1, out);
        } else if (!lstrcmpiA(fd.cFileName, "GInputVC.ini")) {
            out.push_back(dir + fd.cFileName);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void FindGInputIni() {
    if (!g_ginputIni.empty()) { Log("Caminho manual: %s", g_ginputIni.c_str()); return; }
    // 1) ao lado do GInputVC.asi que esta carregado
    HMODULE gi = GetModuleHandleA("GInputVC.asi");
    if (gi && Exists(DirOf(gi) + "GInputVC.ini")) {
        g_ginputIni = DirOf(gi) + "GInputVC.ini";
    } else {
        // 2) todas as pastas a partir da raiz do jogo
        std::vector<std::string> found;
        Search(g_root, 0, found);
        for (auto& p : found) Log("Encontrado: %s", p.c_str());
        for (auto& p : found) {
            std::string d = p.substr(0, p.find_last_of('\\') + 1);
            if (Exists(d + "GInputVC.asi")) { g_ginputIni = p; break; }
        }
        if (g_ginputIni.empty() && !found.empty()) g_ginputIni = found[0];
    }
    if (g_ginputIni.empty()) Log("GInputVC.ini nao encontrado; mod inativo.");
    else Log("Usando: %s", g_ginputIni.c_str());
}

// Le o arquivo linha por linha, em qualquer secao; ignora comentarios.
static int ReadControlsSet() {
    FILE* f = fopen(g_ginputIni.c_str(), "r");
    if (!f) return -1;
    char line[1024]; int value = -1;
    while (fgets(line, sizeof(line), f)) {
        char* p = line;
        if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;
        while (*p == ' ' || *p == '\t') p++;
        if (_strnicmp(p, "ControlsSet", 11)) continue;
        p += 11;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '=') { value = atoi(p + 1); break; }
    }
    fclose(f);
    return value;
}

// Rele o GInputVC.ini quando ele for alterado.
static void Refresh() {
    DWORD now = GetTickCount();
    if (g_searched && now - g_lastCheck < 1000) return;
    g_lastCheck = now;
    if (!g_searched) { FindGInputIni(); g_searched = true; }
    if (g_ginputIni.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExA(g_ginputIni.c_str(), GetFileExInfoStandard, &d)) { g_active = false; return; }
    if (!CompareFileTime(&d.ftLastWriteTime, &g_time)) return;
    g_time = d.ftLastWriteTime;
    int v = ReadControlsSet();
    g_active = v == 1;
    Log("ControlsSet=%d -> mod %s", v, g_active ? "ATIVO" : "inativo");
}

// Leitura direta do controle (XInput), caso o RB/LB nao apareca no CPad.
struct XPad { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
typedef DWORD (WINAPI *XGetStateFn)(DWORD, XPad*);

static void ReadXInput(bool& lb, bool& rb) {
    static XGetStateFn get = NULL;
    static bool tried = false;
    if (!tried) {
        tried = true;
        const char* dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
        for (int i = 0; i < 3 && !get; i++) {
            HMODULE h = LoadLibraryA(dlls[i]);
            if (h) get = (XGetStateFn)GetProcAddress(h, "XInputGetState");
        }
        Log("XInput %s", get ? "carregado" : "indisponivel");
    }
    lb = rb = false;
    if (!get) return;
    for (DWORD i = 0; i < 4; i++) {
        XPad x = {};
        if (get(i, &x) != ERROR_SUCCESS) continue;
        lb |= (x.buttons & 0x0100) != 0;
        rb |= (x.buttons & 0x0200) != 0;
    }
}

static void Apply(const char* origin) {
    Refresh();
    PadState* pad = (PadState*)0x7DBCB0; // Pads[0].NewState
    bool onFoot = false;
    if (((void*(__cdecl*)())0x4BC120)())                  // FindPlayerPed
        onFoot = !((void*(__cdecl*)())0x4BC1E0)();        // FindPlayerVehicle
    bool paused = *(bool*)0xA10B36 || *(bool*)0xA10B76;
    if (!onFoot || paused) { g_latch = false; return; }

    bool xlb, xrb;
    ReadXInput(xlb, xrb);
    bool lb = pad->LB || xlb, rb = pad->RB || xrb;

    static int last = -1, lines = 0;
    int state = (pad->LB ? 1 : 0) | (pad->RB ? 2 : 0) | (xlb ? 4 : 0) | (xrb ? 8 : 0);
    if (state != last && lines < 80) {
        last = state; lines++;
        Log("[%s] CPad LB=%d RB=%d | XInput LB=%d RB=%d | ativo=%d", origin,
            pad->LB, pad->RB, xlb, xrb, g_active);
    }
    if (!g_active) return;

    if (rb && lb) { pad->Circle = 255; g_latch = true; }
    if (!lb) g_latch = false;
    if (g_blockLB && (rb || g_latch)) pad->LB = 0;
}

// Pontos principais: quando o jogo pergunta se o botao de tiro esta apertado.
typedef int (__fastcall *PadQueryFn)(void*, void*);
static int __fastcall HookedGetWeapon(void* self, void* edx) {
    if (self == (void*)0x7DBCB0) Apply("GetWeapon");
    return ((PadQueryFn)0x4AA830)(self, edx);
}
static int __fastcall HookedWeaponJustDown(void* self, void* edx) {
    if (self == (void*)0x7DBCB0) Apply("WeaponJustDown");
    return ((PadQueryFn)0x4AA7B0)(self, edx);
}

// Segundo ponto de entrada: CPad::Update, caso outro plugin desvie o UpdatePads.
typedef void (__fastcall *UpdateFn)(void*, void*, int);
static UpdateFn g_origUpdate = (UpdateFn)0x4AB0C0;
static bool g_viaUpdate = false;

static void __fastcall HookedUpdate(void* self, void* edx, int arg) {
    g_origUpdate(self, edx, arg);
    if (self == (void*)0x7DBCB0) { g_viaUpdate = true; Apply("CPad::Update"); }
}

static void __cdecl HookedUpdatePads() {
    g_viaUpdate = false;
    g_orig();
    if (!g_viaUpdate) Apply("UpdatePads");
}

static int HookCalls(DWORD target, void* hook) {
    BYTE* base = (BYTE*)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    BYTE* p = base + s->VirtualAddress;
    BYTE* end = p + s->Misc.VirtualSize - 5;
    int count = 0;
    for (; p < end; p++) {
        if (*p != 0xE8 || (DWORD)(p + 5) + *(DWORD*)(p + 1) != target) continue;
        DWORD old;
        VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old);
        *(DWORD*)(p + 1) = (DWORD)hook - (DWORD)(p + 5);
        VirtualProtect(p + 1, 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p, 5);
        count++;
    }
    return count;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    g_self = inst;
    g_dir = DirOf(g_self);
    g_root = DirOf(NULL);
    std::string ini = g_dir + "VCShoulderFire.ini";
    g_enabled = GetPrivateProfileIntA("Main", "Enabled", 1, ini.c_str()) != 0;
    g_blockLB = GetPrivateProfileIntA("Main", "BlockLB", 1, ini.c_str()) != 0;
    g_log = GetPrivateProfileIntA("Main", "Log", 1, ini.c_str()) != 0;
    char path[MAX_PATH] = {};
    GetPrivateProfileStringA("Main", "GInputIni", "", path, MAX_PATH, ini.c_str());
    if (path[0]) g_ginputIni = (path[1] == ':') ? std::string(path) : g_root + path;
    if (g_log) DeleteFileA(LogPath().c_str());
    Log("Mod carregado de: %s", g_dir.c_str());
    Log("Raiz do jogo: %s", g_root.c_str());
    if (!g_enabled) return TRUE;
    if (IsBadReadPtr((void*)0x667BF0, 4) || *(DWORD*)0x667BF0 != 0x53E58955) {
        Log("Versao do exe nao suportada (precisa ser 1.0).");
        return TRUE;
    }
    int n = HookCalls(0x4AB6C0, (void*)HookedUpdatePads);
    int m = HookCalls(0x4AB0C0, (void*)HookedUpdate);
    int w = HookCalls(0x4AA830, (void*)HookedGetWeapon);
    int j = HookCalls(0x4AA7B0, (void*)HookedWeaponJustDown);
    Log("Hooks instalados: UpdatePads=%d Update=%d GetWeapon=%d WeaponJustDown=%d", n, m, w, j);
    return TRUE;
}
