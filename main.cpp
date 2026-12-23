#include <windows.h>
#include <commctrl.h>
#include <tlhelp32.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cctype>

static constexpr uintptr_t CLIENT_PTR_OFFSET = 0x2D2F4;
static constexpr uintptr_t OFF_X = 0x1DC;
static constexpr uintptr_t OFF_Y = 0x1E0;
static constexpr uintptr_t OFF_Z = 0x1E4;
static constexpr uintptr_t OFF_YAW = 0x1E8;
static constexpr uintptr_t OFF_PITCH = 0x1EC;

static constexpr int MAX_ENTITIES = 64;
static constexpr float EYE_HEIGHT         = 17.0f;
static constexpr float PLAYER_HALF_HEIGHT = 36.0f;
static constexpr float FOV_H              = 90.0f;

struct Vec3 { float x, y, z; };
struct Box  {
    float x1, y1, x2, y2;
    int hp; bool hpValid;
    char nick[32];
    bool valid;
    int k;
    int team;
    bool visible;
    uintptr_t entAddr;
    Vec3 pos;
};

static HWND    g_overlay = nullptr;
static HWND    g_menu    = nullptr;
static HANDLE  g_proc    = nullptr;
static uintptr_t g_clientBases[2] = {0, 0};
static uintptr_t g_clientSizes[2] = {0, 0};
static int       g_clientBaseCount = 0;
static uintptr_t g_engineBase = 0;
static int     g_W = 0, g_H = 0;
static HFONT   g_font = nullptr;

static Box  g_boxes[64];
static int  g_boxCount = 0;
static Vec3 g_mePos{0, 0, 0};
static float g_meYaw = 0.0f, g_mePitch = 0.0f;
static int   g_debugLocalIndex = -1;
static int   g_myTeam = 0;
static uintptr_t g_debugCl = 0;
static uint32_t  g_debugPtr = 0;
static uintptr_t g_debugOff = CLIENT_PTR_OFFSET;

static uint32_t g_localPlayerPtr = 0;
static int g_entityStride = 0;
static int g_hpOffset = -1;
static int g_teamOffset = -1;
static int g_visOffset = -1;
static DWORD g_lastScanTry = 0;

static char g_nickTable[33][32];
static bool g_nickTaken[33];

static bool  g_espEnabled      = true;
static bool  g_hpEnabled       = true;
static bool  g_nickEnabled     = true;
static bool  g_skeletonEnabled = false;
static bool  g_ignoreHpFilter  = false;
static bool  g_invertPitch     = true;
static bool  g_debug           = false;
static bool  g_antiRecoil      = false;
static bool  g_aimRmb          = false;
static bool  g_aimBind         = false;
static bool  g_radarEnabled    = true;
static bool  g_aimbotEnabled   = false;
static bool  g_binding         = false;
static int   g_bindKey         = VK_F9;
static float g_pitchScale      = 3.0f;
static float g_aimRadius       = 220.0f;
static float g_aimSpeed        = 1.5f;
static float g_recoilOffset    = 0.0f;

static const float g_pitchScales[] = { 1.0f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f };
static int g_pitchScaleIdx = 3;

static HWND g_chkEsp=nullptr, g_chkHp=nullptr, g_chkNick=nullptr, g_chkSkel=nullptr;
static HWND g_chkIgnoreHp=nullptr, g_chkInvert=nullptr, g_chkDebug=nullptr;
static HWND g_chkAim=nullptr, g_chkAimRmb=nullptr, g_chkAimBind=nullptr, g_btnBind=nullptr;
static HWND g_chkAntiRecoil=nullptr, g_chkRadar=nullptr;
static HWND g_btnScale=nullptr;
static HWND g_sldAim=nullptr, g_lblAim=nullptr;
static HWND g_sldRad=nullptr, g_lblRad=nullptr;

static HBRUSH g_menuBgBrush = nullptr;

static DWORD FindProcessId(const wchar_t* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do { if (_wcsicmp(pe.szExeFile, name) == 0) { pid = pe.th32ProcessID; break; } }
        while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static bool FindModuleInfo(DWORD pid, const wchar_t* module, uintptr_t& base, uintptr_t& size) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{}; me.dwSize = sizeof(me);
    bool found = false;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, module) == 0) {
                base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                size = me.modBaseSize;
                found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

template <typename T>
static bool Read(HANDLE proc, uintptr_t addr, T& out) {
    SIZE_T r = 0;
    return ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(addr), &out, sizeof(T), &r)
           && r == sizeof(T);
}

static bool ReadBlock(HANDLE proc, uintptr_t addr, void* buf, size_t len) {
    SIZE_T r = 0;
    return ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(addr), buf, len, &r) && r == len;
}

static void ReadNick(HANDLE proc, uintptr_t addr, char* out, int maxLen) {
    memset(out, 0, maxLen);
    SIZE_T r = 0;
    if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(addr), out, maxLen - 1, &r)) return;
    for (int i = 0; i < maxLen - 1; ++i) {
        unsigned char c = (unsigned char)out[i];
        if (c == 0 || c == '\\' || c < 32) { out[i] = 0; break; }
    }
}

static bool IsValidNick(const char* s) {
    if (!s || s[0] == 0) return false;
    int len = (int)strlen(s);
    if (len < 3 || len > 31) return false;
    if (strstr(s, "mcolor") || strstr(s, ".mdl") || strchr(s, '\\')) return false;
    if (strstr(s, "models/") || strstr(s, "topcolor") || strstr(s, "bottomcolor")) return false;
    bool hasAlnum = false;
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c) || c >= 128) { hasAlnum = true; break; }
    }
    return hasAlnum;
}

static void KillOtherInstances() {
    DWORD myPid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID != myPid &&
                (_wcsicmp(pe.szExeFile, L"cobalt.exe") == 0 ||
                 _wcsicmp(pe.szExeFile, L"cscheat.exe") == 0)) {
                HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (h) { TerminateProcess(h, 0); CloseHandle(h); }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    Sleep(200);
}

static bool WorldToScreen(const Vec3& ent, float& sx, float& sy) {
    const float PI = 3.14159265358979f;
    float eyeZ = g_mePos.z + EYE_HEIGHT;
    float dx = ent.x - g_mePos.x;
    float dy = ent.y - g_mePos.y;
    float dz = ent.z - eyeZ;

    float pitchSign = g_invertPitch ? -1.0f : 1.0f;
    float yaw   = g_meYaw * PI / 180.0f;
    float pitch = (g_mePitch * g_pitchScale * pitchSign) * PI / 180.0f;
    float cy = cosf(yaw), sy_ = sinf(yaw);
    float cp = cosf(pitch), sp = sinf(pitch);

    float fwd[3]   = { cp * cy, cp * sy_, -sp };
    float right[3] = { sy_, -cy, 0.0f };
    float up[3]    = { sp * cy, sp * sy_, cp };

    float f = dx*fwd[0]   + dy*fwd[1]   + dz*fwd[2];
    float r = dx*right[0] + dy*right[1] + dz*right[2];
    float u = dx*up[0]    + dy*up[1]    + dz*up[2];

    if (f < 1.0f) return false;

    float focal = (g_W * 0.5f) / tanf(FOV_H * 0.5f * PI / 180.0f);
    sx = g_W * 0.5f + (r / f) * focal;
    sy = g_H * 0.5f - (u / f) * focal;
    return true;
}

static void AlignOverlay() {
    HWND cs = FindWindowW(nullptr, L"Counter-Strike");
    if (!cs) { ShowWindow(g_overlay, SW_HIDE); return; }
    RECT rc; GetClientRect(cs, &rc);
    POINT pt{0, 0}; ClientToScreen(cs, &pt);
    g_W = rc.right - rc.left;
    g_H = rc.bottom - rc.top;
    SetWindowPos(g_overlay, HWND_TOPMOST, pt.x, pt.y, g_W, g_H,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static bool ValidateCoords(uintptr_t entAddr, Vec3& pos) {
    if (entAddr < 0x10000) return false;
    if (!Read(g_proc, entAddr + OFF_X, pos.x)) return false;
    if (!Read(g_proc, entAddr + OFF_Y, pos.y)) return false;
    if (!Read(g_proc, entAddr + OFF_Z, pos.z)) return false;
    if (pos.x != pos.x || pos.y != pos.y || pos.z != pos.z) return false;
    if (fabsf(pos.x) > 4096.0f || fabsf(pos.y) > 4096.0f || fabsf(pos.z) > 2048.0f) return false;
    if (fabsf(pos.x) + fabsf(pos.y) + fabsf(pos.z) < 0.01f) return false;
    return true;
}

static void DetectStrideAndOffsets() {
    if (!g_localPlayerPtr) return;

    Vec3 me{};
    if (!ValidateCoords(g_localPlayerPtr, me)) return;

    const int strides[] = { 0x154, 0x15C, 0x164, 0x16C, 0x174, 0x17C, 0x184, 0x18C,
                            0x194, 0x19C, 0x1A4, 0x1AC, 0x1B4, 0x1BC, 0x1C4, 0x1CC,
                            0x1D4, 0x1DC, 0x1E4, 0x1EC, 0x1F4, 0x1FC, 0x204, 0x20C,
                            0x214, 0x21C, 0x224, 0x22C, 0x234, 0x23C, 0x244, 0x24C,
                            0x254, 0x25C, 0x264, 0x26C, 0x274, 0x27C, 0x284, 0x28C,
                            0x294, 0x29C, 0x2A4, 0x2AC, 0x2B4, 0x2BC, 0x2C4, 0x2CC,
                            0x2D4, 0x2DC, 0x2E4 };

    g_entityStride = 0;
    for (int si = 0; si < (int)(sizeof(strides)/sizeof(strides[0])); ++si) {
        int stride = strides[si];
        for (int k = -4; k <= 4; ++k) {
            if (k == 0) continue;
            uintptr_t addr = (uintptr_t)g_localPlayerPtr + (uintptr_t)(k * stride);
            Vec3 pos{};
            if (!ValidateCoords(addr, pos)) continue;
            float dx = pos.x - me.x, dy = pos.y - me.y, dz = pos.z - me.z;
            if (dx*dx + dy*dy + dz*dz > 1.0f && dx*dx + dy*dy + dz*dz < 4000.0f * 4000.0f) {
                g_entityStride = stride;
                break;
            }
        }
        if (g_entityStride) break;
    }

    const int hpOffsets[] = { 0xE0, 0xE4, 0xE8, 0xEC, 0xF0, 0xF4, 0xF8, 0xFC,
                              0x100, 0x104, 0x108, 0x10C, 0x110, 0x114, 0x118, 0x11C,
                              0x120, 0x124, 0x128, 0x12C, 0x130, 0x134, 0x138, 0x13C,
                              0x140, 0x144, 0x148, 0x14C, 0x150, 0x154, 0x158, 0x15C,
                              0x160, 0x164, 0x168, 0x16C, 0x170, 0x174, 0x178, 0x17C,
                              0x180, 0x184, 0x188, 0x18C, 0x190, 0x194, 0x198, 0x19C,
                              0x1A0, 0x1A4, 0x1A8, 0x1AC, 0x1B0, 0x1B4, 0x1B8, 0x1BC,
                              0x1C0, 0x1C4, 0x1C8, 0x1CC, 0x1D0, 0x1D4, 0x1D8, 0x1DC,
                              0x1F0, 0x1F4, 0x1F8, 0x1FC, 0x200, 0x204, 0x208, 0x20C };

    if (g_hpOffset < 0 && g_entityStride) {
        for (int hi = 0; hi < (int)(sizeof(hpOffsets)/sizeof(hpOffsets[0])); ++hi) {
            int ho = hpOffsets[hi];
            int validCount = 0;
            for (int k = -4; k <= 4; ++k) {
                if (k == 0) continue;
                uintptr_t addr = (uintptr_t)g_localPlayerPtr + (uintptr_t)(k * g_entityStride);
                Vec3 pos{};
                if (!ValidateCoords(addr, pos)) continue;
                int32_t hp = 0;
                if (Read(g_proc, addr + (uintptr_t)ho, hp) && hp > 0 && hp <= 100) ++validCount;
            }
            if (validCount >= 1) { g_hpOffset = ho; break; }
        }
    }

    const int teamOffsets[] = { 0x110, 0x114, 0x118, 0x11C, 0x120, 0x124, 0x128, 0x12C, 0x130, 0x134, 0x138, 0x13C };
    if (g_teamOffset < 0 && g_entityStride) {
        for (int ti = 0; ti < (int)(sizeof(teamOffsets)/sizeof(teamOffsets[0])); ++ti) {
            int to = teamOffsets[ti];
            int t1 = 0, t2 = 0;
            Read(g_proc, (uintptr_t)g_localPlayerPtr + (uintptr_t)to, t1);
            for (int k = -4; k <= 4; ++k) {
                if (k == 0) continue;
                uintptr_t addr = (uintptr_t)g_localPlayerPtr + (uintptr_t)(k * g_entityStride);
                Vec3 pos{};
                if (!ValidateCoords(addr, pos)) continue;
                Read(g_proc, addr + (uintptr_t)to, t2);
                if (t1 != t2 && t2 >= 0 && t2 <= 3) { g_teamOffset = to; break; }
            }
            if (g_teamOffset >= 0) break;
        }
    }

    if (g_visOffset < 0 && g_entityStride) {
        for (int vo = 0x118; vo <= 0x1A0; vo += 4) {
            int v = 0;
            for (int k = -4; k <= 4; ++k) {
                if (k == 0) continue;
                uintptr_t addr = (uintptr_t)g_localPlayerPtr + (uintptr_t)(k * g_entityStride);
                Vec3 pos{};
                if (!ValidateCoords(addr, pos)) continue;
                if (Read(g_proc, addr + (uintptr_t)vo, v) && (v == 0 || v == 1)) { g_visOffset = vo; break; }
            }
            if (g_visOffset >= 0) break;
        }
    }
}

static void BuildNickTable() {
    memset(g_nickTable, 0, sizeof(g_nickTable));
    for (int s = 1; s <= 32; ++s) {
        uintptr_t addr = g_engineBase + 0x39C + (uintptr_t)(s - 1) * 0x250;
        char tmp[32] = {0};
        ReadNick(g_proc, addr, tmp, 32);
        if (!IsValidNick(tmp)) continue;
        strncpy(g_nickTable[s], tmp, 31);
        g_nickTable[s][31] = 0;
    }
}

static bool IsAimKeyDown() {
    if (g_aimRmb && (GetAsyncKeyState(VK_RBUTTON) & 0x8000)) return true;
    if (g_aimBind && (GetAsyncKeyState(g_bindKey) & 0x8000)) return true;
    return false;
}

static void DoAimbot() {
    bool firing = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

    if (g_antiRecoil && firing) g_recoilOffset += 0.8f;
    else g_recoilOffset *= 0.75f;
    if (g_recoilOffset > 60.0f) g_recoilOffset = 60.0f;
    if (g_recoilOffset < 0.05f) g_recoilOffset = 0.0f;

    if (!g_aimbotEnabled) return;
    if (!IsAimKeyDown()) return;

    int cx = g_W / 2;
    int cy = g_H / 2;
    float bestD2 = g_aimRadius * g_aimRadius;
    int best = -1;
    float bestX = 0.0f, bestY = 0.0f;

    for (int i = 0; i < g_boxCount; ++i) {
        const Box& b = g_boxes[i];
        if (!b.valid || !b.hpValid || b.hp <= 0) continue;
        if (g_myTeam != 0 && b.team == g_myTeam) continue;

        float tx = (b.x1 + b.x2) * 0.5f;
        float ty = b.y1 + (b.y2 - b.y1) * 0.22f + g_recoilOffset;
        float dx = tx - cx;
        float dy = ty - cy;
        float d2 = dx*dx + dy*dy;
        if (d2 < bestD2) {
            bestD2 = d2;
            best = i;
            bestX = tx;
            bestY = ty;
        }
    }

    if (best < 0) return;

    float dx = bestX - cx;
    float dy = bestY - cy;
    if (fabsf(dx) < 0.8f && fabsf(dy) < 0.8f) return;

    int mx = (int)(dx * g_aimSpeed);
    int my = (int)(dy * g_aimSpeed);
    if (mx == 0 && fabsf(dx) > 0.4f) mx = (dx > 0) ? 1 : -1;
    if (my == 0 && fabsf(dy) > 0.4f) my = (dy > 0) ? 1 : -1;

    if (mx != 0 || my != 0) mouse_event(MOUSEEVENTF_MOVE, mx, my, 0, 0);
}

static void UpdateFrame() {
    AlignOverlay();

    if (!g_localPlayerPtr) {
        DWORD now = GetTickCount();
        if (now - g_lastScanTry > 500) {
            g_lastScanTry = now;
            for (int i = 0; i < g_clientBaseCount; ++i) {
                uintptr_t base = g_clientBases[i];
                if (!base) continue;
                uint32_t ptr = 0;
                if (Read(g_proc, base + CLIENT_PTR_OFFSET, ptr) && ptr > 0x10000 && ptr < 0x7FFFFFFF) {
                    g_localPlayerPtr = ptr;
                    g_debugCl = base;
                    g_debugPtr = ptr;
                    break;
                }
            }
        }
        if (!g_localPlayerPtr) { g_boxCount = 0; return; }
    }

    Vec3 me{};
    if (!ValidateCoords((uintptr_t)g_localPlayerPtr, me)) {
        g_localPlayerPtr = 0;
        g_boxCount = 0;
        return;
    }
    g_mePos = me;

    float yaw = 0.0f, pitch = 0.0f;
    if (Read(g_proc, (uintptr_t)g_localPlayerPtr + OFF_YAW, yaw) && yaw >= -360.0f && yaw <= 360.0f) g_meYaw = yaw;
    else g_meYaw = 0.0f;
    if (Read(g_proc, (uintptr_t)g_localPlayerPtr + OFF_PITCH, pitch) && pitch >= -90.0f && pitch <= 90.0f) g_mePitch = pitch;
    else g_mePitch = 0.0f;

    if (g_entityStride == 0) DetectStrideAndOffsets();
    if (g_entityStride == 0) { g_boxCount = 0; return; }

    if (g_teamOffset >= 0) {
        int mt = 0;
        Read(g_proc, (uintptr_t)g_localPlayerPtr + (uintptr_t)g_teamOffset, mt);
        g_myTeam = mt;
    } else g_myTeam = 0;

    BuildNickTable();
    memset(g_nickTaken, 0, sizeof(g_nickTaken));
    g_boxCount = 0;
    g_debugLocalIndex = 0;

    for (int k = -32; k <= 32; ++k) {
        if (k == 0) continue;
        uintptr_t entAddr = (uintptr_t)g_localPlayerPtr + (uintptr_t)(k * g_entityStride);
        Vec3 pos{};
        if (!ValidateCoords(entAddr, pos)) continue;

        float dx = pos.x - g_mePos.x;
        float dy = pos.y - g_mePos.y;
        if (dx*dx + dy*dy < 1.0f) continue;

        int hp = 0;
        bool hpValid = false;
        if (g_hpOffset >= 0) {
            int32_t hpTmp = 0;
            if (Read(g_proc, entAddr + (uintptr_t)g_hpOffset, hpTmp) && hpTmp > 0 && hpTmp <= 100) {
                hp = hpTmp; hpValid = true;
            }
        }
        if (!g_ignoreHpFilter) { if (!hpValid) continue; }

        Vec3 feet = { pos.x, pos.y, pos.z - PLAYER_HALF_HEIGHT };
        Vec3 head = { pos.x, pos.y, pos.z + PLAYER_HALF_HEIGHT };
        float fx, fy, hx, hy;
        if (!WorldToScreen(feet, fx, fy)) continue;
        if (!WorldToScreen(head, hx, hy)) continue;

        float boxH = fy - hy;
        if (boxH < 4 || boxH > 1200) continue;
        float boxW = boxH * 0.45f;
        float cx = fx;

        if (g_boxCount >= (int)(sizeof(g_boxes)/sizeof(g_boxes[0]))) break;

        Box& b = g_boxes[g_boxCount++];
        b.x1 = cx - boxW * 0.5f;
        b.x2 = cx + boxW * 0.5f;
        b.y1 = hy;
        b.y2 = fy;
        b.hp = hp;
        b.hpValid = hpValid;
        b.nick[0] = 0;
        b.valid = true;
        b.k = k;
        b.team = 0;
        b.visible = false;
        b.entAddr = entAddr;
        b.pos = pos;

        if (g_teamOffset >= 0) {
            int team = 0;
            Read(g_proc, entAddr + (uintptr_t)g_teamOffset, team);
            b.team = team;
        }
        if (g_visOffset >= 0) {
            int vis = 0;
            Read(g_proc, entAddr + (uintptr_t)g_visOffset, vis);
            b.visible = (vis != 0);
        }

        int slot = (k > 0) ? k : (32 + k);
        if (slot >= 1 && slot <= 32 && g_nickTable[slot][0] != 0 && !g_nickTaken[slot]) {
            strncpy(b.nick, g_nickTable[slot], 31);
            b.nick[31] = 0;
            if (IsValidNick(b.nick)) g_nickTaken[slot] = true;
            else b.nick[0] = 0;
        }
    }

    DoAimbot();
}

static void DrawShadowText(HDC dc, int x, int y, const wchar_t* text) {
    SetTextColor(dc, RGB(0, 0, 0));
    TextOutW(dc, x + 1, y + 1, text, (int)wcslen(text));
    SetTextColor(dc, RGB(255, 255, 255));
    TextOutW(dc, x, y, text, (int)wcslen(text));
}

static void DrawSkeleton(HDC dc, const Box& b) {
    float h = b.y2 - b.y1;
    float w = b.x2 - b.x1;
    float cx = (b.x1 + b.x2) * 0.5f;
    int hr = (int)(h * 0.08f);
    int hcy = (int)(b.y1 + h * 0.12f);
    Ellipse(dc, (int)cx - hr, hcy - hr, (int)cx + hr, hcy + hr);
    MoveToEx(dc, (int)cx, hcy + hr, nullptr);
    LineTo(dc, (int)cx, (int)(b.y1 + h * 0.70f));
    MoveToEx(dc, (int)(cx - w * 0.30f), (int)(b.y1 + h * 0.45f), nullptr);
    LineTo(dc, (int)cx, (int)(b.y1 + h * 0.28f));
    LineTo(dc, (int)(cx + w * 0.30f), (int)(b.y1 + h * 0.45f));
    MoveToEx(dc, (int)(cx - w * 0.15f), (int)(b.y1 + h * 0.95f), nullptr);
    LineTo(dc, (int)cx, (int)(b.y1 + h * 0.70f));
    LineTo(dc, (int)(cx + w * 0.15f), (int)(b.y1 + h * 0.95f));
}

static void DrawRadar(HDC dc) {
    const int rx = 8, ry = 8;
    const int rs = 140;
    const int cx = rx + rs / 2;
    const int cy = ry + rs / 2;
    HBRUSH bg = CreateSolidBrush(RGB(15, 15, 20));
    RECT rr = { rx, ry, rx + rs, ry + rs };
    FillRect(dc, &rr, bg);
    DeleteObject(bg);
    HPEN bpen = CreatePen(PS_SOLID, 2, RGB(40, 60, 90));
    HGDIOBJ op = SelectObject(dc, bpen);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, rx + 2, ry + 2, rx + rs - 2, ry + rs - 2);
    SelectObject(dc, ob);
    const float PI = 3.14159265358979f;
    float yawRad = -g_meYaw * PI / 180.0f;
    float cs = cosf(yawRad), sn = sinf(yawRad);
    float scale = 0.04f;
    float maxR = rs * 0.5f - 6.0f;
    for (int i = 0; i < g_boxCount; ++i) {
        const Box& b = g_boxes[i];
        if (!b.valid) continue;
        float dx = b.pos.x - g_mePos.x;
        float dy = b.pos.y - g_mePos.y;
        float rx2 = dx * cs - dy * sn;
        float ry2 = dx * sn + dy * cs;
        float px = rx2 * scale;
        float py = ry2 * scale;
        float d2 = px*px + py*py;
        if (d2 > maxR * maxR) { float d = sqrtf(d2); px = px / d * maxR; py = py / d * maxR; }
        int sx = cx + (int)px;
        int sy = cy - (int)py;
        COLORREF col = (g_myTeam != 0 && b.team == g_myTeam) ? RGB(0, 255, 0) : (b.visible ? RGB(255, 40, 40) : RGB(230, 230, 230));
        HBRUSH dot = CreateSolidBrush(col);
        RECT dr = { sx - 3, sy - 3, sx + 4, sy + 4 };
        FillRect(dc, &dr, dot);
        DeleteObject(dot);
    }
    HBRUSH pd = CreateSolidBrush(RGB(60, 140, 255));
    RECT pr = { cx - 4, cy - 4, cx + 5, cy + 5 };
    FillRect(dc, &pr, pd);
    DeleteObject(pd);
    SelectObject(dc, op);
    DeleteObject(bpen);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dc, &ps.rcPaint, black);
        DeleteObject(black);
        if (g_espEnabled) {
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            HGDIOBJ oldFont = SelectObject(dc, g_font);
            SetBkMode(dc, TRANSPARENT);
            for (int i = 0; i < g_boxCount; ++i) {
                const Box& b = g_boxes[i];
                if (!b.valid) continue;
                COLORREF boxColor = (g_myTeam != 0 && b.team == g_myTeam) ? RGB(0, 255, 0) : (b.visible ? RGB(255, 40, 40) : RGB(235, 235, 235));
                HPEN pen = CreatePen(PS_SOLID, 2, boxColor);
                HGDIOBJ oldPen = SelectObject(dc, pen);
                Rectangle(dc, (int)b.x1, (int)b.y1, (int)b.x2, (int)b.y2);
                if (g_skeletonEnabled) {
                    HPEN spen = CreatePen(PS_SOLID, 1, boxColor);
                    SelectObject(dc, spen);
                    DrawSkeleton(dc, b);
                    SelectObject(dc, oldPen);
                    DeleteObject(spen);
                }
                float hpFrac = b.hp / 100.0f;
                if (hpFrac < 0) hpFrac = 0;
                if (hpFrac > 1) hpFrac = 1;
                if (g_hpEnabled && b.hpValid) {
                    float barW = 4.0f;
                    float barX = b.x1 - barW - 4.0f;
                    float barH = b.y2 - b.y1;
                    HBRUSH bgBrush = CreateSolidBrush(RGB(35, 35, 35));
                    RECT bg = { (LONG)barX, (LONG)b.y1, (LONG)(barX + barW), (LONG)b.y2 };
                    FillRect(dc, &bg, bgBrush);
                    DeleteObject(bgBrush);
                    COLORREF hpColor = RGB(0, 255, 0);
                    if (hpFrac < 0.30f) hpColor = RGB(255, 0, 0);
                    else if (hpFrac < 0.60f) hpColor = RGB(255, 255, 0);
                    HBRUSH hpBrush = CreateSolidBrush(hpColor);
                    float filledH = barH * hpFrac;
                    RECT fill = { (LONG)barX, (LONG)(b.y2 - filledH), (LONG)(barX + barW), (LONG)b.y2 };
                    FillRect(dc, &fill, hpBrush);
                    DeleteObject(hpBrush);
                }
                float textY = b.y1 - 3.0f;
                if (g_hpEnabled && b.hpValid) {
                    wchar_t hpTxt[32];
                    swprintf(hpTxt, 32, L"%d HP", b.hp);
                    SIZE hpSz{};
                    GetTextExtentPoint32W(dc, hpTxt, (int)wcslen(hpTxt), &hpSz);
                    textY -= hpSz.cy;
                    int tx = (int)((b.x1 + b.x2) * 0.5f - hpSz.cx * 0.5f);
                    DrawShadowText(dc, tx, (int)textY, hpTxt);
                }
                if (g_nickEnabled && b.nick[0] != 0) {
                    wchar_t wnick[64] = {0};
                    MultiByteToWideChar(CP_ACP, 0, b.nick, -1, wnick, 64);
                    SIZE nSz{};
                    GetTextExtentPoint32W(dc, wnick, (int)wcslen(wnick), &nSz);
                    textY -= nSz.cy + 2.0f;
                    int tx = (int)((b.x1 + b.x2) * 0.5f - nSz.cx * 0.5f);
                    DrawShadowText(dc, tx, (int)textY, wnick);
                }
                if (g_debug) {
                    wchar_t kbuf[160];
                    swprintf(kbuf, 160, L"k=%d t=%d v=%d", b.k, b.team, (int)b.visible);
                    DrawShadowText(dc, (int)b.x1, (int)b.y2 + 2, kbuf);
                }
                SelectObject(dc, oldPen);
                DeleteObject(pen);
            }
            SelectObject(dc, oldFont);
            SelectObject(dc, oldBrush);
        }
        if (g_radarEnabled) DrawRadar(dc);
        int cx = g_W / 2;
        int cy = g_H / 2;
        if (g_aimbotEnabled) {
            HPEN cpen = CreatePen(PS_SOLID, 1, RGB(0, 255, 0));
            HGDIOBJ op = SelectObject(dc, cpen);
            HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Ellipse(dc, cx - (int)g_aimRadius, cy - (int)g_aimRadius,
                        cx + (int)g_aimRadius, cy + (int)g_aimRadius);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(cpen);
        }
        HBRUSH dotBrush = CreateSolidBrush(RGB(255, 0, 0));
        RECT dr = { cx - 2, cy - 2, cx + 3, cy + 3 };
        FillRect(dc, &dr, dotBrush);
        DeleteObject(dotBrush);
        if (g_debug) {
            SetTextColor(dc, RGB(255, 255, 255));
            wchar_t buf[512];
            swprintf(buf, 512,
                L"me: %.1f %.1f %.1f | yaw: %.2f pitch: %.2f | boxes: %d | ptr: 0x%08X | cl: 0x%08X | str: 0x%X | hpOff: 0x%X | teamOff: 0x%X | visOff: 0x%X | mt: %d",
                g_mePos.x, g_mePos.y, g_mePos.z, g_meYaw, g_mePitch,
                g_boxCount, (unsigned)g_debugPtr, (unsigned)g_debugCl,
                (unsigned)g_entityStride, (unsigned)g_hpOffset, (unsigned)g_teamOffset, (unsigned)g_visOffset, g_myTeam);
            TextOutW(dc, 10, 10, buf, (int)wcslen(buf));
        }
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static void UpdateBindButton() {
    if (!g_btnBind) return;
    wchar_t buf[64];
    swprintf(buf, 64, L"Bind key: [%s]", g_binding ? L"..." : L"set");
    SetWindowTextW(g_btnBind, buf);
}

static LRESULT CALLBACK MenuProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_ERASEBKGND) {
        HDC dc = (HDC)w;
        RECT rc; GetClientRect(h, &rc);
        FillRect(dc, &rc, g_menuBgBrush);
        return 1;
    }
    if (m == WM_CTLCOLORSTATIC) {
        HDC dc = (HDC)w;
        SetTextColor(dc, RGB(230, 230, 235));
        SetBkColor(dc, RGB(24, 24, 30));
        return (LRESULT)g_menuBgBrush;
    }
    if (m == WM_CREATE) {
        HINSTANCE hi = GetModuleHandleW(nullptr);
        g_menuBgBrush = CreateSolidBrush(RGB(24, 24, 30));
        CreateWindowW(L"STATIC", L"COBALT CHEAT", WS_CHILD | WS_VISIBLE, 12, 10, 250, 22, h, nullptr, hi, nullptr);
        int y = 40;
        auto addHeader = [&](const wchar_t* txt) {
            CreateWindowW(L"STATIC", txt, WS_CHILD | WS_VISIBLE, 12, y, 250, 18, h, nullptr, hi, nullptr);
            y += 20;
        };
        auto addCheck = [&](const wchar_t* txt, int id) -> HWND {
            HWND w2 = CreateWindowW(L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 18, y, 244, 20, h, (HMENU)(INT_PTR)id, hi, nullptr);
            y += 22;
            return w2;
        };
        addHeader(L"── ESP ──");
        g_chkEsp  = addCheck(L"ESP boxes", 1);
        g_chkHp   = addCheck(L"HP bar + text", 2);
        g_chkNick = addCheck(L"Nick", 3);
        g_chkSkel = addCheck(L"Skeleton", 4);
        g_chkIgnoreHp = addCheck(L"Ignore HP filter", 5);
        g_chkRadar = addCheck(L"Radar", 6);
        SendMessageW(g_chkEsp, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(g_chkHp, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(g_chkNick, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(g_chkRadar, BM_SETCHECK, BST_CHECKED, 0);
        y += 6;
        addHeader(L"── AIMBOT ──");
        g_chkAim = addCheck(L"Aimbot", 20);
        g_chkAimRmb = addCheck(L"Trigger: RMB", 21);
        g_chkAimBind = addCheck(L"Trigger: bind key", 22);
        g_chkAntiRecoil = addCheck(L"Anti-recoil", 23);
        y += 4;
        g_lblAim = CreateWindowW(L"STATIC", L"Aim speed: 1.50x", WS_CHILD | WS_VISIBLE, 18, y, 244, 16, h, nullptr, hi, nullptr);
        y += 16;
        g_sldAim = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS, 18, y, 244, 24, h, (HMENU)30, hi, nullptr);
        SendMessageW(g_sldAim, TBM_SETRANGE, TRUE, MAKELONG(10, 300));
        SendMessageW(g_sldAim, TBM_SETPOS, TRUE, 150);
        y += 28;
        g_lblRad = CreateWindowW(L"STATIC", L"Aim radius: 220", WS_CHILD | WS_VISIBLE, 18, y, 244, 16, h, nullptr, hi, nullptr);
        y += 16;
        g_sldRad = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS, 18, y, 244, 24, h, (HMENU)31, hi, nullptr);
        SendMessageW(g_sldRad, TBM_SETRANGE, TRUE, MAKELONG(50, 500));
        SendMessageW(g_sldRad, TBM_SETPOS, TRUE, 220);
        y += 28;
        g_btnBind = CreateWindowW(L"BUTTON", L"Bind key: [set]", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 18, y, 244, 24, h, (HMENU)32, hi, nullptr);
        y += 30;
        g_btnScale = CreateWindowW(L"BUTTON", L"Pitch scale: 3.0", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 18, y, 244, 24, h, (HMENU)33, hi, nullptr);
        y += 30;
        y += 6;
        addHeader(L"── MISC ──");
        g_chkInvert = addCheck(L"Invert pitch", 40);
        g_chkDebug  = addCheck(L"Debug info", 41);
        SendMessageW(g_chkInvert, BM_SETCHECK, BST_CHECKED, 0);
        y += 8;
        CreateWindowW(L"BUTTON", L"Hide menu (F8)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 18, y, 244, 26, h, (HMENU)50, hi, nullptr);
        y += 30;
        CreateWindowW(L"BUTTON", L"Exit", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 18, y, 244, 26, h, (HMENU)51, hi, nullptr);
        return 0;
    }
    if (m == WM_HSCROLL) {
        if ((HWND)l == g_sldAim) {
            int pos = (int)SendMessageW(g_sldAim, TBM_GETPOS, 0, 0);
            g_aimSpeed = pos / 100.0f;
            wchar_t buf[64];
            swprintf(buf, 64, L"Aim speed: %.2fx", g_aimSpeed);
            SetWindowTextW(g_lblAim, buf);
        } else if ((HWND)l == g_sldRad) {
            int pos = (int)SendMessageW(g_sldRad, TBM_GETPOS, 0, 0);
            g_aimRadius = (float)pos;
            wchar_t buf[64];
            swprintf(buf, 64, L"Aim radius: %d", pos);
            SetWindowTextW(g_lblRad, buf);
        }
        return 0;
    }
    if (m == WM_COMMAND) {
        int id = LOWORD(w);
        if (id == 1) g_espEnabled      = SendMessageW(g_chkEsp, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 2) g_hpEnabled       = SendMessageW(g_chkHp, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 3) g_nickEnabled     = SendMessageW(g_chkNick, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 4) g_skeletonEnabled = SendMessageW(g_chkSkel, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 5) g_ignoreHpFilter  = SendMessageW(g_chkIgnoreHp, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 6) g_radarEnabled    = SendMessageW(g_chkRadar, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 20) g_aimbotEnabled  = SendMessageW(g_chkAim, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 21) g_aimRmb         = SendMessageW(g_chkAimRmb, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 22) g_aimBind        = SendMessageW(g_chkAimBind, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 23) g_antiRecoil     = SendMessageW(g_chkAntiRecoil, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 40) g_invertPitch    = SendMessageW(g_chkInvert, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 41) g_debug          = SendMessageW(g_chkDebug, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 32) { g_binding = true; UpdateBindButton(); return 0; }
        if (id == 33) {
            g_pitchScaleIdx = (g_pitchScaleIdx + 1) % 6;
            g_pitchScale = g_pitchScales[g_pitchScaleIdx];
            wchar_t buf[64];
            swprintf(buf, 64, L"Pitch scale: %.1f", g_pitchScale);
            SetWindowTextW(g_btnScale, buf);
            return 0;
        }
        if (id == 50) { ShowWindow(h, SW_HIDE); return 0; }
        if (id == 51) { PostQuitMessage(0); return 0; }
        return 0;
    }
    if (m == WM_CLOSE) { PostQuitMessage(0); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, LPWSTR, int) {
    KillOtherInstances();
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    DWORD pid = 0;
    while (!(pid = FindProcessId(L"hl.exe"))) Sleep(500);
    g_proc = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!g_proc) return 1;

    g_clientBaseCount = 0;
    uintptr_t base = 0, size = 0;
    if (FindModuleInfo(pid, L"client_s.dll", base, size)) {
        g_clientBases[g_clientBaseCount] = base;
        g_clientSizes[g_clientBaseCount] = size;
        ++g_clientBaseCount;
    }
    base = 0; size = 0;
    if (FindModuleInfo(pid, L"client.dll", base, size)) {
        bool dup = false;
        for (int i = 0; i < g_clientBaseCount; ++i) if (g_clientBases[i] == base) dup = true;
        if (!dup) {
            g_clientBases[g_clientBaseCount] = base;
            g_clientSizes[g_clientBaseCount] = size;
            ++g_clientBaseCount;
        }
    }

    g_engineBase = 0;
    while (!g_engineBase) {
        uintptr_t b = 0, s = 0;
        if (FindModuleInfo(pid, L"engine.dll", b, s)) g_engineBase = b;
        else Sleep(500);
    }

    g_font = CreateFontW(-14, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = L"CobaltOverlay";
    RegisterClassExW(&wc);

    g_W = GetSystemMetrics(SM_CXSCREEN);
    g_H = GetSystemMetrics(SM_CYSCREEN);

    g_overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"CobaltOverlay", L"CobaltOverlay",
        WS_POPUP, 0, 0, g_W, g_H,
        nullptr, nullptr, hi, nullptr);

    SetLayeredWindowAttributes(g_overlay, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(g_overlay, SW_SHOW);

    WNDCLASSEXW mc{};
    mc.cbSize = sizeof(mc);
    mc.lpfnWndProc = MenuProc;
    mc.hInstance = hi;
    mc.lpszClassName = L"CobaltMenu";
    mc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    mc.hbrBackground = nullptr;
    RegisterClassExW(&mc);

    g_menu = CreateWindowExW(
        WS_EX_TOPMOST,
        L"CobaltMenu", L"Cobalt Cheat",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        50, 50, 290, 590,
        nullptr, nullptr, hi, nullptr);
    ShowWindow(g_menu, SW_SHOW);

    bool f8Prev = false;
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        bool f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
        if (f8 && !f8Prev) ShowWindow(g_menu, IsWindowVisible(g_menu) ? SW_HIDE : SW_SHOW);
        f8Prev = f8;
        if (g_binding) {
            for (int k = 1; k < 256; ++k) {
                if (k == VK_LBUTTON || k == VK_RBUTTON || k == VK_ESCAPE) continue;
                if (GetAsyncKeyState(k) & 0x8000) {
                    g_bindKey = k;
                    g_binding = false;
                    UpdateBindButton();
                    break;
                }
            }
        }
        UpdateFrame();
        InvalidateRect(g_overlay, nullptr, FALSE);
        UpdateWindow(g_overlay);
        Sleep(10);
    }
}