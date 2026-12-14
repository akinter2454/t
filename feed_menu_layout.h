#pragma once
// Five evenly spaced controls in the existing round-screen food panel.
static constexpr int FEED_MENU_X = 53;
static constexpr int FEED_MENU_Y = 286;
static constexpr int FEED_MENU_CELL = 72;
static constexpr int FEED_MENU_COUNT = 5;
static constexpr int FEED_MENU_W = FEED_MENU_CELL * FEED_MENU_COUNT;
static constexpr int FEED_MENU_H = 68;
static inline int feedMenuCenter(int slot) { return FEED_MENU_X + FEED_MENU_CELL * slot + FEED_MENU_CELL / 2; }
static inline int feedMenuSlot(int x, int y) {
  if (x < FEED_MENU_X || x >= FEED_MENU_X + FEED_MENU_W || y < FEED_MENU_Y || y >= FEED_MENU_Y + FEED_MENU_H) return -1;
  return (x - FEED_MENU_X) / FEED_MENU_CELL;
}
