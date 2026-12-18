#pragma once
#include <stdint.h>

// Battle-only NPC level ceiling. Growth, evolution and saved levels stay at 100.
// uint8_t Combatant::level and the existing link/save layouts are unchanged.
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
  return level + late(level, 50) * (2 + 2 * tier) / 10;
}
inline uint8_t wildLevel(uint8_t base, uint8_t tier, int8_t roll, uint8_t stageBonus) {
  return clampLevel(wildBase(base, tier) + roll + 2 * tier + stageBonus, 3);
}
inline uint8_t rebaseWild(uint8_t preview, uint8_t previewBase, uint8_t rosterBase, uint8_t tier) {
  return clampLevel((int32_t)preview - wildBase(previewBase, tier) + wildBase(rosterBase, tier), 3);
}
inline uint8_t towerLevel(uint8_t base, uint16_t streak) {
  // Keep early growth; at Lv.100, the first foe is 120 and floors add 2-3 levels.
  return clampLevel(base + late(base, 50) * 2 / 5 + (int32_t)streak * 2 / 3 +
                    (int32_t)streak * late(base, 50) / 25);
}
inline uint8_t bossLevel(uint8_t base) {
  return clampLevel(base + 6 + late(base, 45) * 4 / 5);
}
inline uint8_t rivalLevel(uint8_t base, uint8_t stage, uint8_t index) {
  if (stage > 9) stage = 9;
  return clampLevel(base + 1 + stage / 3 + late(base, 50) * (6 + stage) / 10 + (index == 2 ? 1 : 0));
}
inline bool scaledGym(bool hard, uint8_t base) { return base >= (hard ? 70 : 90); }
inline uint8_t gymLevel(uint8_t original, uint8_t top, uint8_t base, bool hard) {
  if (!scaledGym(hard, base)) return clampLevel(original);
  // Preserve each leader's roster offsets; later leaders are stronger.
  const int32_t target = hard ? base + 12 + late(base, 70) * 2 / 5 + top / 3
                              : base + 5 + late(base, 90) / 2 + top / 5;
  return clampLevel(target - (int32_t)top + original);
}
inline uint8_t training(uint8_t level, uint8_t ivCap) {
  int32_t amount = late(level, 100) * 2;
  return amount > ivCap ? ivCap : (uint8_t)amount;
}
}
