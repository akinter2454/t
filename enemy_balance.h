#pragma once
#include <stdint.h>

// Battle-only technical ceiling; generated NPC levels use gentler mode curves.
// Growth, saved levels and wire layouts remain unchanged.
constexpr uint8_t MAX_ENEMY_LEVEL = 220;
namespace EnemyBalance {
inline uint8_t clampLevel(int32_t level, uint8_t minimum = 1) {
  return level < minimum ? minimum : level > MAX_ENEMY_LEVEL ? MAX_ENEMY_LEVEL : (uint8_t)level;
}
inline int32_t late(uint8_t level, uint8_t threshold) {
  return level > threshold ? level - threshold : 0;
}
inline int32_t wildBase(uint8_t level, uint8_t tier) {
  if (tier > 2) tier = 2;
  return level - late(level, 50) / 5 + late(level, 50) * tier / 6;
}
inline uint8_t wildLevel(uint8_t base, uint8_t tier, int8_t roll, uint8_t stageBonus) {
  if (tier > 2) tier = 2;
  return clampLevel(wildBase(base, tier) + roll + 2 * tier + stageBonus, 3);
}
inline uint8_t rebaseWild(uint8_t preview, uint8_t previewBase, uint8_t rosterBase, uint8_t tier) {
  return clampLevel((int32_t)preview - wildBase(previewBase, tier) + wildBase(rosterBase, tier), 3);
}
inline uint8_t towerLevel(uint8_t base, uint16_t streak) {
  int32_t level = base - late(base, 50) / 10 + (int32_t)streak +
                  (int32_t)streak * late(base, 50) / 200;
  return clampLevel(level > 150 ? 150 : level);
}
inline uint8_t bossLevel(uint8_t base) {
  return clampLevel(base + 2 + late(base, 50) / 5);
}
inline uint8_t rivalLevel(uint8_t base, uint8_t stage, uint8_t index) {
  if (stage > 9) stage = 9;
  return clampLevel((int32_t)base - 4 + stage + late(base, 50) / 10 + (index == 2 ? 1 : 0));
}
// Preserve the original leader roster as a floor, with continuous scaling.
// No artificial player-level reduction (including early gyms).
inline uint8_t gymLevel(uint8_t original, uint8_t top, uint8_t base, bool hard) {
  int32_t target = (int32_t)base + (hard ? -2 + top / 8 : -18 + top / 10);
  if (target < top) target = top;
  return clampLevel(target - top + original);
}
inline uint8_t training(uint8_t level, uint8_t ivCap) {
  int32_t amount = late(level, 100) / 2;
  return amount > ivCap ? ivCap : (uint8_t)amount;
}
}
