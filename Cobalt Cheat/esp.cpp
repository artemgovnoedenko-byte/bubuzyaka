#include "esp.h"
#include <cmath>

bool WorldToScreen(const Vec3& world, const ViewMatrix& vm, int screenW, int screenH, Vec2& out) {
    float w = vm.m[3][0] * world.x + vm.m[3][1] * world.y + vm.m[3][2] * world.z + vm.m[3][3];
    if (w < 0.001f) return false;

    float x = vm.m[0][0] * world.x + vm.m[0][1] * world.y + vm.m[0][2] * world.z + vm.m[0][3];
    float y = vm.m[1][0] * world.x + vm.m[1][1] * world.y + vm.m[1][2] * world.z + vm.m[1][3];

    out.x = (screenW / 2.0f) * (x / w + 1.0f);
    out.y = (screenH / 2.0f) * (1.0f - y / w);
    return true;
}