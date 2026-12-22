#include <windows.h>
#include <tlhelp32.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

// --- оффсеты ---
static constexpr uintptr_t CLIENT_BASE_OFFSET = 0x006E93EC;
static constexpr uintptr_t OFF_X      = 0x60;
static constexpr uintptr_t OFF_Y      = 0x64;
static constexpr uintptr_t OFF_Z      = 0x68;
static constexpr uintptr_t OFF_PITCH  = 0x6C;
static constexpr uintptr_t OFF_YAW    = 0x70;
static constexpr uintptr_t OFF_ROLL   = 0x74;
static constexpr uintptr_t ENTITY_STRIDE = 0x154;
static constexpr int       SLOT_RANGE    = 32;

// HP относительно X
static constexpr uintptr_t HP_OFFSET_FROM_X = 0x9C;

// Ники в engine.dll: слот 1 = 0x01204052, шаг 0x250
static constexpr uintptr_t NICK_SLOT1_OFFSET = 0x01204052;
static constexpr uintptr_t NICK_STRIDE       = 0x250;

static constexpr float EYE_HEIGHT         = 17.0f;
static constexpr float PLAYER_HALF_HEIGHT = 36.0f;
static constexpr float FOV_H              = 90.0f;

struct Vec3 { float x, y, z; };
struct Box  { float x1, y1, x2, y2; int hp; bool hpValid; char nick[32]; bool valid; };

static HWND    g_overlay = nullptr;
static HWND    g_menu    = nullptr;
static HANDLE  g_proc    = nullptr;
static uintptr_t g_clientBases[2] = {0, 0};
static int       g_clientBaseCount = 0;
static uintptr_t g_activeClientBase = 0;
static uintptr_t g_engineBase = 0;
static int     g_W = 0, g_H = 0;
static HFONT   g_font = nullptr;

static Box  g_boxes[64];
static int  g_boxCount = 0;
static Vec3 g_mePos{0, 0, 0};
static float g_meYaw = 0.0f, g_mePitch = 0.0f;
static int   g_debugLocalIndex = -1;

// --- флаги меню ---
static bool  g_espEnabled      = true;
static bool  g_hpEnabled       = true;
static bool  g_nickEnabled     = true;
static bool  g_weaponEnabled   = false;
static bool  g_ignoreHpFilter  = false;
static bool  g_invertPitch     = true;
static bool  g_debug           = false;
static float g_pitchScale      = 3.0f;

static const float g_pitchScales[] = { 1.0f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f };
static int g_pitchScaleIdx = 3;

static HWND g_chkEsp=nullptr, g_chkHp=nullptr, g_chkNick=nullptr, g_chkWeapon=nullptr;
static HWND g_chkIgnoreHp=nullptr, g_chkInvert=nullptr, g_chkDebug=nullptr, g_btnScale=nullptr;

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

static uintptr_t FindModuleBase(DWORD pid, const wchar_t* module) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32W me{}; me.dwSize = sizeof(me);
    uintptr_t base = 0;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, module) == 0) {
                base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return base;
}

template <typename T>
static bool Read(HANDLE proc, uintptr_t addr, T& out) {
    SIZE_T r = 0;
    return ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(addr), &out, sizeof(T), &r)
           && r == sizeof(T);
}

static void ReadNick(HANDLE proc, uintptr_t addr, char* out, int maxLen) {
    memset(out, 0, maxLen);
    SIZE_T r = 0;
    if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(addr), out, maxLen - 1, &r)) return;
    for (int i = 0; i < maxLen - 1; ++i) {
        unsigned char c = (unsigned char)out[i];
        if (c == 0 || c == '\\' || c < 32 || c > 126) {
            out[i] = 0;
            break;
        }
    }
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
                 _wcsicmp(pe.szExeFile, L"cscheat.exe") == 0 ||
                 _wcsicmp(pe.szExeFile, L"cscheat_dbg.exe") == 0)) {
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

static uint32_t GetEntityPtr() {
    for (int i = 0; i < g_clientBaseCount; ++i) {
        uintptr_t base = g_clientBases[i];
        if (!base) continue;
        uint32_t ptr = 0;
        if (Read(g_proc, base + CLIENT_BASE_OFFSET, ptr) && ptr > 0x10000) {
            g_activeClientBase = base;
            return ptr;
        }
    }
    g_activeClientBase = 0;
    return 0;
}

static void UpdateFrame() {
    AlignOverlay();
    if (!g_espEnabled) { g_boxCount = 0; return; }

    uint32_t entityPtr = GetEntityPtr();
    if (!entityPtr) { g_boxCount = 0; return; }

    Read(g_proc, entityPtr + OFF_X, g_mePos.x);
    Read(g_proc, entityPtr + OFF_Y, g_mePos.y);
    Read(g_proc, entityPtr + OFF_Z, g_mePos.z);
    Read(g_proc, entityPtr + OFF_PITCH, g_mePitch);
    Read(g_proc, entityPtr + OFF_YAW, g_meYaw);

    int localIndex = 0;
    if (!Read(g_proc, entityPtr, localIndex) || localIndex < 0 || localIndex > 255) localIndex = 0;
    g_debugLocalIndex = localIndex;

    g_boxCount = 0;

    // Перебор слотов вокруг локального игрока: k = -32..32 (k=0 — сам)
    for (int k = -SLOT_RANGE; k <= SLOT_RANGE; ++k) {
        if (k == 0) continue;

        uintptr_t entAddr = entityPtr + (uintptr_t)(k * (int)ENTITY_STRIDE);
        uintptr_t xAddr = entAddr + OFF_X;

        int32_t hp = 0;
        if (!Read(g_proc, xAddr + HP_OFFSET_FROM_X, hp)) continue;

        bool hpValid = (hp > 0 && hp <= 100);

        if (!g_ignoreHpFilter) {
            if (hp <= 0) continue; // отсекаем трупы на локальных
        } else {
            if (hp < 0 && hp > -1000) continue; // явный -1 (труп)
        }

        Vec3 ent{};
        if (!Read(g_proc, xAddr,     ent.x)) continue;
        if (!Read(g_proc, xAddr + 4, ent.y)) continue;
        if (!Read(g_proc, xAddr + 8, ent.z)) continue;
        if (ent.x == 0 && ent.y == 0 && ent.z == 0) continue;
        if (ent.x != ent.x) continue;

        float dx = ent.x - g_mePos.x, dy = ent.y - g_mePos.y;
        if (dx*dx + dy*dy < 1.0f) continue;
        if (fabsf(ent.x) > 9999 || fabsf(ent.y) > 9999) continue;

        Vec3 feet = { ent.x, ent.y, ent.z - PLAYER_HALF_HEIGHT };
        Vec3 head = { ent.x, ent.y, ent.z + PLAYER_HALF_HEIGHT };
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

        // ник по слоту: localIndex + k (если localIndex валиден), иначе k
        int slot = (localIndex > 0 ? localIndex + k : k);
        if (slot < 1) slot = 1;
        if (slot > 32) slot = 32;

        uintptr_t nickAddr = g_engineBase + NICK_SLOT1_OFFSET + (uintptr_t)(slot - 1) * NICK_STRIDE;
        ReadNick(g_proc, nickAddr, b.nick, 32);
        if (b.nick[0] == 0) ReadNick(g_proc, nickAddr + 0xFA, b.nick, 32);

        b.valid = true;
    }
}

static void DrawShadowText(HDC dc, int x, int y, const wchar_t* text) {
    SetTextColor(dc, RGB(0, 0, 0));
    TextOutW(dc, x + 1, y + 1, text, (int)wcslen(text));
    SetTextColor(dc, RGB(255, 255, 255));
    TextOutW(dc, x, y, text, (int)wcslen(text));
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);

        HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dc, &ps.rcPaint, black);
        DeleteObject(black);

        HPEN pen = CreatePen(PS_SOLID, 2, RGB(0, 255, 0));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        HGDIOBJ oldFont = SelectObject(dc, g_font);
        SetBkMode(dc, TRANSPARENT);

        for (int i = 0; i < g_boxCount; ++i) {
            const Box& b = g_boxes[i];
            if (!b.valid) continue;

            Rectangle(dc, (int)b.x1, (int)b.y1, (int)b.x2, (int)b.y2);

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
        }

        SelectObject(dc, oldFont);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);

        if (g_debug) {
            SetTextColor(dc, RGB(255, 255, 255));
            wchar_t buf[256];
            swprintf(buf, 256, L"me: %.1f %.1f %.1f | yaw: %.2f pitch: %.2f | boxes: %d | idx: %d | cl: 0x%08X",
                     g_mePos.x, g_mePos.y, g_mePos.z, g_meYaw, g_mePitch,
                     g_boxCount, g_debugLocalIndex, (unsigned)g_activeClientBase);
            TextOutW(dc, 10, 10, buf, (int)wcslen(buf));
        }

        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK MenuProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CREATE) {
        HINSTANCE hi = GetModuleHandleW(nullptr);

        CreateWindowW(L"STATIC", L"Cobalt Cheat",
                      WS_CHILD | WS_VISIBLE, 12, 10, 220, 20, h, nullptr, hi, nullptr);

        g_chkEsp = CreateWindowW(L"BUTTON", L"ESP boxes",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 12, 40, 220, 22, h, (HMENU)1, hi, nullptr);
        SendMessageW(g_chkEsp, BM_SETCHECK, BST_CHECKED, 0);

        g_chkHp = CreateWindowW(L"BUTTON", L"HP bar + text",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 12, 66, 220, 22, h, (HMENU)2, hi, nullptr);
        SendMessageW(g_chkHp, BM_SETCHECK, BST_CHECKED, 0);

        g_chkNick = CreateWindowW(L"BUTTON", L"Nick",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 12, 92, 220, 22, h, (HMENU)3, hi, nullptr);
        SendMessageW(g_chkNick, BM_SETCHECK, BST_CHECKED, 0);

        g_chkWeapon = CreateWindowW(L"BUTTON", L"Weapon (soon)",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 12, 118, 220, 22, h, (HMENU)4, hi, nullptr);

        g_chkIgnoreHp = CreateWindowW(L"BUTTON", L"Ignore HP filter (public)",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 12, 144, 220, 22, h, (HMENU)5, hi, nullptr);

        g_chkInvert = CreateWindowW(L"BUTTON", L"Invert pitch",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 12, 170, 220, 22, h, (HMENU)8, hi, nullptr);
        SendMessageW(g_chkInvert, BM_SETCHECK, BST_CHECKED, 0);

        g_chkDebug = CreateWindowW(L"BUTTON", L"Debug info",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 12, 196, 220, 22, h, (HMENU)10, hi, nullptr);

        g_btnScale = CreateWindowW(L"BUTTON", L"Pitch scale: 3.0",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 12, 226, 220, 26, h, (HMENU)11, hi, nullptr);

        CreateWindowW(L"BUTTON", L"Hide menu (F8)",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 12, 256, 220, 26, h, (HMENU)7, hi, nullptr);
        CreateWindowW(L"BUTTON", L"Exit",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 12, 286, 220, 26, h, (HMENU)9, hi, nullptr);

        return 0;
    }

    if (m == WM_COMMAND) {
        int id = LOWORD(w);
        if (id == 1) g_espEnabled     = SendMessageW(g_chkEsp, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 2) g_hpEnabled      = SendMessageW(g_chkHp, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 3) g_nickEnabled    = SendMessageW(g_chkNick, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 4) g_weaponEnabled  = SendMessageW(g_chkWeapon, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 5) g_ignoreHpFilter = SendMessageW(g_chkIgnoreHp, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 8) g_invertPitch    = SendMessageW(g_chkInvert, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 10) g_debug         = SendMessageW(g_chkDebug, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (id == 11) {
            g_pitchScaleIdx = (g_pitchScaleIdx + 1) % 6;
            g_pitchScale = g_pitchScales[g_pitchScaleIdx];
            wchar_t buf[64];
            swprintf(buf, 64, L"Pitch scale: %.1f", g_pitchScale);
            SetWindowTextW(g_btnScale, buf);
            return 0;
        }
        if (id == 7) { ShowWindow(h, SW_HIDE); return 0; }
        if (id == 9) { PostQuitMessage(0); return 0; }
        return 0;
    }

    if (m == WM_CLOSE) { PostQuitMessage(0); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, LPWSTR, int) {
    KillOtherInstances();

    DWORD pid = 0;
    while (!(pid = FindProcessId(L"hl.exe"))) Sleep(500);
    g_proc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!g_proc) return 1;

    g_clientBaseCount = 0;
    uintptr_t b1 = FindModuleBase(pid, L"client_s.dll");
    uintptr_t b2 = FindModuleBase(pid, L"client.dll");
    if (b1) g_clientBases[g_clientBaseCount++] = b1;
    if (b2 && b2 != b1) g_clientBases[g_clientBaseCount++] = b2;

    while (!(g_engineBase = FindModuleBase(pid, L"engine.dll"))) Sleep(500);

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
    mc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassExW(&mc);

    g_menu = CreateWindowExW(
        WS_EX_TOPMOST,
        L"CobaltMenu", L"Cobalt Cheat",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        50, 50, 280, 380,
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

        UpdateFrame();
        InvalidateRect(g_overlay, nullptr, FALSE);
        UpdateWindow(g_overlay);
        Sleep(16);
    }
}