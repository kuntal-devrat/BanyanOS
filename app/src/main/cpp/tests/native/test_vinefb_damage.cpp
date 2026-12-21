#include "../../display/vinefb_damage.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace vine::display;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main() {
    alignas(64) static uint8_t page[4096];
    std::memset(page, 0, sizeof page);
    DamageRect r;
    CHECK(!damage_since(page, 0, 1, &r));
    damage_publish(page, 1, {10, 20, 30, 40});
    damage_publish(page, 2, {5, 50, 15, 60});
    CHECK(damage_since(page, 0, 1, &r) && r.x0 == 10 && r.y1 == 40);
    CHECK(damage_since(page, 0, 2, &r) && r.x0 == 5 && r.y0 == 20 && r.x1 == 30 && r.y1 == 60);
    CHECK(damage_since(page, 1, 2, &r) && r.x0 == 5 && r.y0 == 50);
    CHECK(!damage_since(page, 0, 3, &r));
    CHECK(!damage_since(page, 2, 2, &r));
    for (uint32_t s = 3; s < 100; s++) damage_publish(page, s, {s, s, s + 1, s + 1});
    CHECK(!damage_since(page, 0, 99, &r));
    CHECK(damage_since(page, 95, 99, &r) && r.x0 == 96 && r.x1 == 100);
    CHECK(!damage_since(page, 60, 99, &r));
    damage_publish(page, 0xfffffffeu, {1, 1, 2, 2});
    damage_publish(page, 0xffffffffu, {3, 3, 4, 4});
    damage_publish(page, 0u, {0, 0, 9, 9});
    CHECK(damage_since(page, 0xfffffffdu, 0u, &r) && r.x0 == 0 && r.x1 == 9);
    std::puts("damage ok");
    return 0;
}
