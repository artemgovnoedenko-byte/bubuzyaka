#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

struct Vec2 { float x, y; };
struct Vec3 { float x, y, z; };
struct ViewMatrix { float m[4][4]; };

struct Entity {
    uintptr_t pawn;
    int health;
    int maxHealth;
    int team;
    Vec3 origin;
    std::string name;
    std::string weapon;
};

bool WorldToScreen(const Vec3& world, const ViewMatrix& vm, int screenW, int screenH, Vec2& out);