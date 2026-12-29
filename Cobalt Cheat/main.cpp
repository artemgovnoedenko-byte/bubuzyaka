#include <cmath>
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <cstdio>
#include <vector>
#include <string>
#include "offsets.h"
#include "memory.h"
#include "esp.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

Memory mem;
Offsets off;
bool g_running = true;

HWND g_overlay = nullptr;
int g_screenW = 0, g_screenH = 0;

LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (msg == WM_KEYDOWN && wParam == VK_INSERT) { g_running = !g_running; }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Прочитать строку из памяти (char[])
std::string ReadString(uintptr_t addr, size_t maxLen = 64) {
    char buf[64] = {0};
    if (addr && mem.hProcess) {
        ReadProcessMemory(mem.hProcess, (LPCVOID)addr, buf, maxLen - 1, nullptr);
    }
    return std::string(buf);
}

void DrawESP(HDC hdc, const std::vector<Entity>& entities, const ViewMatrix& vm, int localTeam) {
    HPEN penEnemy = CreatePen(PS_SOLID, 2, RGB(255, 60, 60));
    HPEN penHPGreen = CreatePen(PS_SOLID, 3, RGB(0, 255, 0));
    HPEN penHPYellow = CreatePen(PS_SOLID, 3, RGB(255, 255, 0));
    HPEN penHPRed = CreatePen(PS_SOLID, 3, RGB(255, 0, 0));
    HGDIOBJ oldPen = SelectObject(hdc, penEnemy);
    HGDIOBJ oldFont = SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT));

    for (const auto& e : entities) {
        if (e.health <= 0) continue;           // HP = 0 → пропадает
        if (e.team == localTeam) continue;     // только враги

        Vec2 screen;
        if (!WorldToScreen(e.origin, vm, g_screenW, g_screenH, screen)) continue;

        int boxW = 40, boxH = 80;
        int left = (int)screen.x - boxW / 2;
        int top = (int)screen.y - boxH;

        // Рамка
        SelectObject(hdc, penEnemy);
        Rectangle(hdc, left, top, left + boxW, top + boxH);

        // HP-бар слева (вертикальный)
        float hpRatio = (float)e.health / (float)(e.maxHealth > 0 ? e.maxHealth : 100);
        if (hpRatio > 1.0f) hpRatio = 1.0f;
        int hpBarH = (int)(boxH * hpRatio);
        int hpBarX = left - 6;

        HPEN hpPen;
        if (hpRatio >= 0.7f) hpPen = penHPGreen;
        else if (hpRatio >= 0.35f) hpPen = penHPYellow;
        else hpPen = penHPRed;

        SelectObject(hdc, hpPen);
        MoveToEx(hdc, hpBarX, top + boxH, NULL);
        LineTo(hdc, hpBarX, top + boxH - hpBarH);

        // Число HP справа от бара
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        char hpText[16];
        sprintf_s(hpText, "%d", e.health);
        TextOutA(hdc, hpBarX - 22, top + boxH / 2 - 6, hpText, (int)strlen(hpText));

        // Ник над боксом
        if (!e.name.empty()) {
            SetTextColor(hdc, RGB(255, 255, 255));
            TextOutA(hdc, left, top - 16, e.name.c_str(), (int)e.name.size());
        }

        // Дистанция под боксом
        float dist = (float)sqrt(
            (e.origin.x - vm.m[3][0]) * (e.origin.x - vm.m[3][0]) +
            (e.origin.y - vm.m[3][1]) * (e.origin.y - vm.m[3][1]) +
            (e.origin.z - vm.m[3][2]) * (e.origin.z - vm.m[3][2])
        );
        char distText[32];
        sprintf_s(distText, "%.0fm", dist);
        SetTextColor(hdc, RGB(200, 200, 200));
        TextOutA(hdc, left + boxW / 2 - 10, top + boxH + 2, distText, (int)strlen(distText));

        // Оружие под дистанцией
        if (!e.weapon.empty()) {
            SetTextColor(hdc, RGB(180, 180, 255));
            TextOutA(hdc, left + boxW / 2 - 20, top + boxH + 16, e.weapon.c_str(), (int)e.weapon.size());
        }
    }

    SelectObject(hdc, oldFont);
    SelectObject(hdc, oldPen);
    DeleteObject(penEnemy);
    DeleteObject(penHPGreen);
    DeleteObject(penHPYellow);
    DeleteObject(penHPRed);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int) {
    AllocConsole();
    freopen("CONOUT$", "w", stdout);
    printf("[Zebra] CS2 External Cheat v2 (ESP + HP + Name + Dist + Weapon)\n");

    if (!LoadOffsets(off)) {
        printf("[Zebra] Failed to load offsets.\n");
        getchar();
        return 1;
    }

    if (!mem.Attach(L"cs2.exe")) {
        printf("[Zebra] cs2.exe not found.\n");
        getchar();
        return 1;
    }

    mem.clientBase = mem.GetModuleBase(L"client.dll");
    if (!mem.clientBase) {
        printf("[Zebra] client.dll not found.\n");
        getchar();
        return 1;
    }

    WNDCLASSW wc = {};
    wc.lpfnWndProc = OverlayProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"CS2Overlay";
    RegisterClassW(&wc);

    g_screenW = GetSystemMetrics(SM_CXSCREEN);
    g_screenH = GetSystemMetrics(SM_CYSCREEN);

    g_overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                                L"CS2Overlay", L"", WS_POPUP,
                                0, 0, g_screenW, g_screenH,
                                NULL, NULL, hInst, NULL);
    SetLayeredWindowAttributes(g_overlay, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(g_overlay, SW_SHOW);

    MSG msg;
    while (g_running) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        uintptr_t localPawn = mem.Read<uintptr_t>(mem.clientBase + off.dwLocalPlayerPawn);
        if (!localPawn) { Sleep(10); continue; }

        int localTeam = mem.Read<int>(localPawn + off.m_iTeamNum);
        ViewMatrix vm = mem.Read<ViewMatrix>(mem.clientBase + off.dwViewMatrix);
        uintptr_t entityList = mem.Read<uintptr_t>(mem.clientBase + off.dwEntityList);
        if (!entityList) { Sleep(10); continue; }

        std::vector<Entity> entities;
        uintptr_t listEntry = mem.Read<uintptr_t>(entityList + 0x10);
        if (listEntry) {
            for (int i = 0; i < 64; i++) {
                uintptr_t controller = mem.Read<uintptr_t>(listEntry + i * 0x78);
                if (!controller) continue;

                int pawnHandle = mem.Read<int>(controller + off.m_hPlayerPawn);
                if (!pawnHandle) continue;

                uintptr_t entry2 = mem.Read<uintptr_t>(entityList + 0x8 * ((pawnHandle & 0x7FFF) >> 9) + 0x10);
                if (!entry2) continue;
                uintptr_t pawn = mem.Read<uintptr_t>(entry2 + 0x78 * (pawnHandle & 0x1FF));
                if (!pawn) continue;

                Entity e;
                e.pawn = pawn;
                e.health = mem.Read<int>(pawn + off.m_iHealth);
                e.maxHealth = mem.Read<int>(pawn + 0x348); // m_iMaxHealth (из дампа)
                e.team = mem.Read<int>(pawn + off.m_iTeamNum);
                e.origin = mem.Read<Vec3>(pawn + off.m_vOldOrigin);

                // Ник из контроллера (m_sSanitizedPlayerName)
                // Оффсет может отличаться — если ник пустой/мусор, скажи, поправим
                e.name = ReadString(controller + 0x640, 32);

                // Оружие: m_pClippingWeapon -> +0x10 -> +0x20 -> m_szName
                uintptr_t clipping = mem.Read<uintptr_t>(pawn + 0x12B0); // m_pClippingWeapon (из issue #220)
                if (clipping) {
                    uintptr_t w1 = mem.Read<uintptr_t>(clipping + 0x10);
                    if (w1) {
                        uintptr_t w2 = mem.Read<uintptr_t>(w1 + 0x20);
                        if (w2) {
                            std::string wname = ReadString(w2, 32);
                            // Убираем префикс "weapon_"
                            size_t pos = wname.find("weapon_");
                            if (pos != std::string::npos) wname = wname.substr(pos + 7);
                            e.weapon = wname;
                        }
                    }
                }

                if (e.health > 0 && e.health <= 100) entities.push_back(e);
            }
        }

        HDC hdc = GetDC(g_overlay);
        PatBlt(hdc, 0, 0, g_screenW, g_screenH, BLACKNESS);
        DrawESP(hdc, entities, vm, localTeam);
        ReleaseDC(g_overlay, hdc);

        Sleep(16);
    }

    mem.Detach();
    return 0;
}