#pragma once
#include <stdint.h>

// Keep the historical on-disk levelMinutes scale (2 units per level).
// Only real-time accumulation changes. Fractional progress uses the existing
// lvslp/snapshot byte, with bit 7 marking the new representation.
#define MINUTES_PER_LEVEL 2  // historical storage units, NOT real minutes
#define GROWTH_AWAKE_MINUTES_PER_LEVEL 10
#define SLEEP_MINUTES_PER_LEVEL 30
#define SLEEP_PROGRESS_QUANTUM 60  // stable v3.111.5 save fraction scale
#define GROWTH_AWAKE_STEP (MINUTES_PER_LEVEL * SLEEP_PROGRESS_QUANTUM / GROWTH_AWAKE_MINUTES_PER_LEVEL)
#define GROWTH_SLEEP_STEP (MINUTES_PER_LEVEL * SLEEP_PROGRESS_QUANTUM / SLEEP_MINUTES_PER_LEVEL)
#define LEGACY_MINUTES_PER_LEVEL 10
#define LEVEL_MINUTES_UNSET 0xFFFFFFFFUL
#define MAX_LEVEL 100
#define GROWTH_OFFLINE_LIMIT (14UL * 24UL * 60UL)
static_assert(SLEEP_PROGRESS_QUANTUM < 128 && (MINUTES_PER_LEVEL * SLEEP_PROGRESS_QUANTUM) % SLEEP_MINUTES_PER_LEVEL == 0 && (MINUTES_PER_LEVEL * SLEEP_PROGRESS_QUANTUM) % GROWTH_AWAKE_MINUTES_PER_LEVEL == 0, "Invalid growth clock ratios");
namespace GrowthClock {
constexpr uint32_t cap = (MAX_LEVEL - 1) * MINUTES_PER_LEVEL;
constexpr uint8_t quantum = SLEEP_PROGRESS_QUANTUM;
constexpr uint16_t perLevel = MINUTES_PER_LEVEL * quantum;
inline uint8_t decode(uint8_t stored) {
  if (stored & 0x80) { uint8_t v = stored & 0x7f; return v < quantum ? v : 0; }
  return stored < 5 ? (uint8_t)((uint16_t)stored * quantum / 5) : 0;
}
inline uint8_t encode(uint8_t fraction) { return 0x80 | (fraction < quantum ? fraction : 0); }
inline void advance(uint32_t &units, uint8_t &fraction, uint32_t minutes, bool asleep) {
  if (units >= cap) { units = cap; fraction = 0; return; }
  // 64-bit intermediate prevents overflow with an invalid/very distant RTC.
  uint64_t fine = (uint64_t)units * quantum + (fraction < quantum ? fraction : 0) + (uint64_t)minutes * (asleep ? GROWTH_SLEEP_STEP : GROWTH_AWAKE_STEP);
  const uint32_t maxFine = cap * quantum;
  if (fine >= maxFine) { units = cap; fraction = 0; return; }
  units = (uint32_t)(fine / quantum); fraction = (uint8_t)(fine % quantum);
}
inline uint16_t intoLevel(uint32_t units, uint8_t fraction) {
  if (units >= cap) return perLevel;
  return (units % MINUTES_PER_LEVEL) * quantum + (fraction < quantum ? fraction : 0);
}
inline uint16_t minutesRemaining(uint32_t units, uint8_t fraction, bool asleep) {
  if (units >= cap) return 0;
  const uint16_t remaining = perLevel - intoLevel(units, fraction);
  const uint8_t step = asleep ? GROWTH_SLEEP_STEP : GROWTH_AWAKE_STEP;
  return (remaining + step - 1) / step;
}
}
