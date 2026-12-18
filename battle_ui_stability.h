#pragma once
#include <stdint.h>

struct BattleResultRect {
  int x, y, w, h;
  bool contains(int px, int py) const {
    return px >= x && py >= y && px < x + w && py < y + h;
  }
};
namespace BattleUi {
constexpr BattleResultRect RESULT_PANEL = {73, 259, 320, 145};
constexpr BattleResultRect RETRY = {89, 352, 140, 44};
constexpr BattleResultRect HUB = {237, 352, 140, 44};
constexpr BattleResultRect HUB_ONLY = {133, 352, 200, 44};
constexpr BattleResultRect WIN_NEXT = {89, 361, 140, 44};
constexpr BattleResultRect WIN_HUB = {237, 361, 140, 44};
inline BattleResultRect switchCell(uint8_t slot) {
  return {78 + (slot % 2) * 158, 263 + (slot / 2) * 39, 152, 36};
}
// Search the whole roster, including members switched out earlier.
// The current combatant is stored independently, so never inspect that slot.
template<class CombatantT>
inline int8_t otherReady(const CombatantT *team, uint8_t count, uint8_t current) {
  for (uint8_t i = 0; i < count; ++i)
    if (i != current && !team[i].fainted()) return (int8_t)i;
  return -1;
}
}
