#pragma once
#include <cstdint>
#include <string>

struct Offsets {
    uintptr_t dwEntityList = 0;
    uintptr_t dwLocalPlayerPawn = 0;
    uintptr_t dwViewMatrix = 0;
    uintptr_t dwBuildNumber = 0;

    // Поля сущностей
    uintptr_t m_iHealth = 0;
    uintptr_t m_iTeamNum = 0;
    uintptr_t m_vOldOrigin = 0;
    uintptr_t m_hPlayerPawn = 0;
};

// Загрузка offsets.json с GitHub (упрощённый парсер)
bool LoadOffsets(Offsets& off);