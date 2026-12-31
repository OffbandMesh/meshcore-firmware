#pragma once

#include <stdint.h>

#define SIM_VERIFY_1(cond) do { if (!(cond)) return 0; } while (0)
#define SIM_VERIFY_2(cond, ret) do { if (!(cond)) return (ret); } while (0)
#define SIM_VERIFY_PICK(a, b, name, ...) name
#define VERIFY(...) SIM_VERIFY_PICK(__VA_ARGS__, SIM_VERIFY_2, SIM_VERIFY_1, 0)(__VA_ARGS__)

#define minof(a, b) ((a) < (b) ? (a) : (b))
static inline uint32_t min32(uint32_t x, uint32_t y) { return x < y ? x : y; }
