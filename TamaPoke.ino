// TamaPoke - tamagotchi pixel art inspirado en la gen 1
// para Waveshare ESP32-S3-Touch-AMOLED-1.75
//
// Librerias (Library Manager o repo de Waveshare):
//   - "GFX Library for Arduino" (moononournation), con soporte CO5300 QSPI
//   - "SensorLib" (Lewis He), driver tactil CST9217
//
// Placa: ESP32S3 Dev Module | Flash 16MB | PSRAM: OPI PSRAM | USB CDC On Boot: Enabled
//
// Los sprites y la tabla de especies se generan con tools/sprites.py (emit).

#include <Arduino.h>
#include <Wire.h>
#include <SD_MMC.h>
#ifndef TAMAPOKE_EMU
#include <U8g2lib.h>
#endif
#include "feed_menu_layout.h"
#include "Arduino_GFX_Library.h"
#include "TouchDrvCSTXXX.hpp"
#include "pin_config.h"
#include "species.h"
#include "dex.h"
#include "types.h"
#include "moves.h"
#include "battle.h"
#include "enemy_balance.h"
#include "battle_ui_stability.h"
#include "party_thumbnail.h"
#include "trainers.h"
#include "link.h"
#include "linknow.h"
#include "backs.h"
#include "badges.h"
#include "avatars.h"
#include "noart.h"
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include "party.h"
#include "save.h"
#include "pet.h"
#include "digimon.h"
#include "care_slots.h"
#include "sdmon.h"
#include "rtcbat.h"
#include "i18n.h"
#include "audio.h"
#include "feedback.h"
#include "game_extras.h"
#include "personality.h"
#include "ui_sprites.h"
#include "egg_themes.h"
#include "ui_info_sprites.h"
#include "ui_extra_sprites.h"
#include "ui_info_layout.h"
#include "digi_thumbnail.h"
#include "digi_sprite_format.h"
#include "habitat_assets.h"
#include "habitat_time_assets.h"
#include "training_art.h"
#include "sketch_types.h"

// Version del firmware. Subir este numero en cada release (y manifest.json para
// el instalador web). Se muestra en la pantalla de ajustes y por serie al arrancar.
#define FW_VERSION "3.113.13"
static_assert(EGG_THEME_COUNT == 11 + DIGI_DEVICE_SLOT_COUNT, "Every Digimon device needs an egg theme");
// Round 466x466 panel center. These geometry constants must be declared before
// the text fitting helpers below; GitHub Actions compiles in strict C++ order.
#define CX 233
#define CY 233
#define C565(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
// Set to 1 only for a connected USB soak test. Serial printf can itself cause
// a visible hitch, so normal builds keep frame diagnostics completely off.
#define TAMAPOKE_FRAME_DIAG 0

Arduino_DataBus *bus = new Arduino_ESP32QSPI(
  LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 *panel = new Arduino_CO5300(
  bus, LCD_RESET, 0 /*rotation*/, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);
// Framebuffer completo en PSRAM: dibujamos todo y hacemos flush() (sin parpadeo)

Arduino_Canvas *gfx = new Arduino_Canvas(LCD_WIDTH, LCD_HEIGHT, panel);

// v3.105.0 visual feedback FX ------------------------------------------------
// UI-only timers: no gameplay/save fields are changed. Short embedded sprite
// bursts make taps, rewards and Shiny appearances readable on the 466px AMOLED.
static uint32_t trainFxUntil = 0;
static int16_t trainFxX = CX, trainFxY = CY;
static uint8_t trainFxGrade = 0;  // 1 hit/block, 2 good, 3 perfect/gold
static uint32_t itemFxUntil = 0;
static uint8_t itemFxId = XITEM_COUNT;
static uint8_t itemFxOption = 0;
static uint32_t treasureFxUntil = 0;
static uint8_t treasureFxChest = 0;
static uint32_t btlShinyFxUntil[2] = {0,0};
static int32_t btlShinyFxKey[2] = {-1,-1};

// v3.106.0 battle feedback. Damage popups are derived directly from TurnLog,
// never recomputed in the renderer, so displayed damage always matches combat.
struct BattleDamagePopup {
  uint16_t amount = 0;
  uint16_t effPct = 100;
  uint32_t started = 0;
  uint32_t until = 0;
  bool crit = false;
};
static BattleDamagePopup btlDamageFx[2];   // 0 = player, 1 = foe

// Fresh wild registrations get a short NEW card before the normal result UI.
static uint32_t btlDexNewUntil = 0;
static int16_t btlDexNewDex = 0;
static bool btlDexNewJogress = false;
static bool btlDexNewShiny = false;

// v3.108.0 finish-polish transient UI state. None of these fields are saved.
// Wild reveal prevents a newly selected encounter from appearing as a static
// menu swap, while the evolution result card gives transformations a readable
// completion beat before control returns to the normal home HUD.
static uint32_t wildRevealStarted = 0;
static uint32_t wildRevealUntil = 0;
static int16_t wildPresentedDex = -32768;
static uint8_t wildPresentedMode = 0xFF;
static bool wildPresentedReveal = false;

static uint32_t evolveResultUntil = 0;
static int16_t evolveResultFromDex = -1;
static int16_t evolveResultToDex = -1;
static bool evolveResultJogress = false;
static bool evolveResultShiny = false;

// v3.61.3 render path ---------------------------------------------------------
// Arduino_Canvas already owns a complete RGB565 framebuffer in PSRAM. PMD pixel
// art is by far the hottest drawing path after the full catalog expansion, so
// write solid zoomed runs straight into that framebuffer instead of calling
// fillRect() thousands of times per sprite frame. This does NOT change the
// visual output or animation cadence; it only removes virtual-call/clipping
// overhead from each source pixel run.
static inline void canvasFillRectFast(int x, int y, int w, int h, uint16_t col) {
  if (w <= 0 || h <= 0) return;
  int x0 = x < 0 ? 0 : x;
  int y0 = y < 0 ? 0 : y;
  int x1 = x + w; if (x1 > LCD_WIDTH) x1 = LCD_WIDTH;
  int y1 = y + h; if (y1 > LCD_HEIGHT) y1 = LCD_HEIGHT;
  if (x0 >= x1 || y0 >= y1) return;
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) { gfx->fillRect(x0, y0, x1 - x0, y1 - y0, col); return; }
  const int ww = x1 - x0;
  uint16_t *row0 = fb + (uint32_t)y0 * LCD_WIDTH + x0;
  // Fill one row, then duplicate it for the zoomed vertical run. Most PMD
  // rectangles are s pixels tall, so this turns repeated PSRAM scalar stores
  // into optimized memcpy() calls without changing a single output pixel.
  for (int xx = 0; xx < ww; ++xx) row0[xx] = col;
  const size_t rowBytes = (size_t)ww * sizeof(uint16_t);
  for (int yy = y0 + 1; yy < y1; ++yy) {
    uint16_t *dst = fb + (uint32_t)yy * LCD_WIDTH + x0;
    memcpy(dst, row0, rowBytes);
  }
}

// v3.105.0 enhanced UI + motion-FX sprite renderer --------------------------
// Recurring game objects now use 24x24 4bpp indexed pixel art. Each sprite has
// its own 8-shade RGB565 palette, so small props can carry real outlines,
// shadows, secondary colors and highlights without adding PNG files to the SD.
// Same-color pixels are still grouped into horizontal runs for fast Canvas IO.
static void drawUiSprite4bpp(const UiSprite4bpp *spr, int x, int y, uint8_t scale,
                             bool disabled = false) {
  if (!spr || !spr->px || !spr->pal || !scale) return;
  for (int r = 0; r < UI_SPR_H; ++r) {
    int c = 0;
    while (c < UI_SPR_W) {
      int pi = r * UI_SPR_W + c;
      uint8_t packed = spr->px[pi >> 1];
      uint8_t idx = (pi & 1) ? (packed >> 4) : (packed & 0x0F);
      if (!idx) { ++c; continue; }
      int run = 1;
      while (c + run < UI_SPR_W) {
        int pj = r * UI_SPR_W + c + run;
        uint8_t qv = spr->px[pj >> 1];
        uint8_t q = (pj & 1) ? (qv >> 4) : (qv & 0x0F);
        if (q != idx) break;
        ++run;
      }
      uint16_t col = disabled ? (idx >= 5 ? UI_WHITE : UI_TRACK) : spr->pal[idx & 7];
      canvasFillRectFast(x + c * scale, y + r * scale, run * scale, scale, col);
      c += run;
    }
  }
}

// Egg-only 40px renderer. Existing 24px sprites and palette indexing are unchanged.
static void drawEggArt(const UiSprite4bpp *spr, int x, int y, uint8_t size) {
  if (!spr || !spr->px || !spr->pal || !size) return;
  for (int r=0; r<EGG_ART_W; ++r) {
    const int y0=r*size/EGG_ART_W, y1=(r+1)*size/EGG_ART_W;
    if(y1<=y0) continue;
    for(int c=0;c<EGG_ART_W;) {
      int p=r*EGG_ART_W+c;
      uint8_t idx=(spr->px[p>>1]>>((p&1)*4))&15u;
      int run=1;
      while(c+run<EGG_ART_W) {int q=p+run; if(((spr->px[q>>1]>>((q&1)*4))&15u)!=idx)break; ++run;}
      const int x0=c*size/EGG_ART_W, x1=(c+run)*size/EGG_ART_W;
      if(idx && x1>x0) canvasFillRectFast(x+x0,y+y0,x1-x0,y1-y0,spr->pal[idx]);
      c+=run;
    }
  }
}

// v3.110.1 display-only sprites. Original training art is intentionally separate.
static bool gInfoCaptureHome = false;
static bool gInfoHomeBoundsValid = false;
static UiInfoRect gInfoHomeBounds = {0,0,0,0};
static void infoHomeBounds(int x,int y,int w,int h) {
  if(!gInfoCaptureHome || w<=0 || h<=0)return;
  gInfoHomeBounds={(int16_t)x,(int16_t)y,(int16_t)w,(int16_t)h};
  gInfoHomeBoundsValid=true;
}
static void drawInfoSprite(const UiInfoSprite *spr,int x,int y) {
  if(!spr)return;
  for(uint8_t row=0;row<spr->size;++row) {
    uint8_t col=0;
    while(col<spr->size) {
      uint16_t at=row*spr->size+col;
      uint8_t v=pgm_read_byte(spr->pixels+(at>>1));
      uint8_t idx=(at&1)?v>>4:v&15;
      uint8_t run=1;
      while(col+run<spr->size) {
        uint16_t next=at+run;uint8_t b=pgm_read_byte(spr->pixels+(next>>1));
        if(((next&1)?b>>4:b&15)!=idx)break;
        ++run;
      }
      if(idx)canvasFillRectFast(x+col,y+row,run,1,pgm_read_word(spr->palette+idx));
      col+=run;
    }
  }
}
static void drawTowerBuffIcon(uint8_t id, int x, int y) {
  switch (id) {
    case TBUFF_POWER: drawInfoSprite(&UI_INFO_TYPE_FIGHTING,x+3,y+3); break;
    case TBUFF_GUARD: drawUiSprite4bpp(&TRAIN_SHIELD_IDLE,x,y,1); break;
    case TBUFF_SPEED: drawUiSprite4bpp(&TRAIN_BOLT_A,x,y,1); break;
    case TBUFF_HP: drawUiSprite4bpp(&TRAIN_HEART_IDLE,x,y,1); break;
    case TBUFF_BALANCE: drawUiSprite4bpp(&EVENT_STAR,x,y,1); break;
  }
}
static void drawInfoTypePair(uint8_t t1,uint8_t t2,int cx,int y);
static void drawHomeInfoEmote();

// Only training uses 48px / 15-color art; legacy 24px UI remains unchanged.
// Row runs go straight to the existing Canvas buffer. No allocations or I/O.
static void drawTrainingArt(uint8_t id, int x, int y, uint8_t scale) {
  if (id >= ART_COUNT || scale == 0) return;
  const uint8_t *px = TRAINING_ART_PX[id];
  const uint16_t *pal = TRAINING_ART_PAL[TRAINING_ART_GROUP[id]];
  for (int r = 0; r < 48; ++r) {
    int c = 0;
    while (c < 48) {
      int pi = r * 48 + c;
      uint8_t v = px[pi >> 1];
      uint8_t idx = (pi & 1) ? v >> 4 : v & 15;
      if (!idx) { ++c; continue; }
      int run = 1;
      while (c + run < 48) {
        int pj = pi + run;
        uint8_t next = px[pj >> 1];
        if (((pj & 1) ? next >> 4 : next & 15) != idx) break;
        ++run;
      }
      canvasFillRectFast(x + c * scale, y + r * scale, run * scale, scale, pal[idx]);
      c += run;
    }
  }
}

static inline bool uiFxActive(uint32_t until, uint32_t now) {
  return until && (int32_t)(until - now) > 0;
}

static void startTrainingFx(int16_t x, int16_t y, uint8_t grade) {
  // v3.108.6: training intentionally has no transient overlay sprite.  Keep
  // this hook so the scoring code stays stable, but do not start an FX timer.
  (void)x; (void)y; (void)grade;
  trainFxUntil = 0;
  trainFxGrade = 0;
}

static void drawTrainingFx() {
  // Intentionally empty: no check ring, impact spark or success overlay.
}

static void startItemFx(uint8_t id, uint8_t option = 0) {
  itemFxId = id; itemFxOption = option;
  itemFxUntil = millis() + 900UL;
}
static void drawItemUseFx(int16_t cx, int16_t cy);

static void startTreasureFx(uint8_t chest) {
  treasureFxChest = chest;
  treasureFxUntil = millis() + 1200UL;
}

static void drawTreasureRevealFx(int16_t cx, int16_t cy) {
  uint32_t now = millis();
  if (!uiFxActive(treasureFxUntil, now)) return;
  uint32_t left = treasureFxUntil - now;
  const UiSprite4bpp *a = ((left / 95U) & 1U) ? &FX_SHINY_A : &FX_SHINY_B;
  uint8_t sc = left > 650 ? 3 : 2;
  drawUiSprite4bpp(a, cx - 70, cy - 58, sc);
  drawUiSprite4bpp(a, cx + 22, cy - 34, 2);
  // four short rays give the chest an opening flash without expensive particles.
  uint16_t ray = treasureFxChest == 1 ? 0xF55B :
                 treasureFxChest == 2 ? 0x8E5E : UI_BAR_WARN;
  int len = left > 600 ? 36 : 22;
  gfx->drawLine(cx-len,cy,cx-12,cy,ray); gfx->drawLine(cx+12,cy,cx+len,cy,ray);
  gfx->drawLine(cx,cy-len,cx,cy-12,ray); gfx->drawLine(cx,cy+12,cx,cy+len,ray);
}

static void drawShinyFxAt(int16_t cx, int16_t cy, uint32_t until) {
  uint32_t now = millis();
  if (!uiFxActive(until, now)) return;
  uint32_t left = until - now;
  const UiSprite4bpp *spr = ((left / 100U) & 1U) ? &FX_SHINY_A : &FX_SHINY_B;
  drawUiSprite4bpp(spr, cx - 62, cy - 58, 2);
  drawUiSprite4bpp(spr, cx + 14, cy - 18, 2);
  if (left > 560) drawUiSprite4bpp(&FX_ITEM_RING_A, cx - 36, cy - 36, 3);
}

static void btlResetVisualFx() {
  btlShinyFxUntil[0] = btlShinyFxUntil[1] = 0;
  btlShinyFxKey[0] = btlShinyFxKey[1] = -1;
  btlDamageFx[0] = BattleDamagePopup();
  btlDamageFx[1] = BattleDamagePopup();
  btlDexNewUntil = 0;
  btlDexNewDex = 0;
  btlDexNewJogress = false;
  btlDexNewShiny = false;
}

// Present a full-width horizontal band from the completed Canvas. A full Canvas
// flush transfers 466x466 every frame even when the lower care controls have not
// changed. On the animated home/gallery paths we can safely send only the moving
// band while still drawing the whole frame off-screen first, so no half-drawn
// image is ever visible on the AMOLED.
static inline void canvasPresentBand(int y, int h) {
  if (y < 0) { h += y; y = 0; }
  if (y + h > LCD_HEIGHT) h = LCD_HEIGHT - y;
  if (h <= 0) return;
  if (y == 0 && h == LCD_HEIGHT) { gfx->flush(); return; }
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) { gfx->flush(); return; }
  panel->draw16bitRGBBitmap(0, y, fb + (uint32_t)y * LCD_WIDTH, LCD_WIDTH, h);
}

// Korean UI uses Arduino_GFX's bundled QuanPixel CJK font. It is an 8x8 pixel
// font, so it preserves the TamaPoke pixel-art look while covering Hangul.
static void applyLanguageFont() {
#ifndef TAMAPOKE_EMU
  if (gLang == LANG_KO) {
    gfx->setUTF8Print(true);
    gfx->setFont(u8g2_font_quan7_h_cjk);
  } else {
    gfx->setUTF8Print(false);
    gfx->setFont((const GFXfont *)NULL);
  }
#endif
}

// Arduino_GFX's built-in 5x7 font treats cursor Y as the top of the text cell,
// while U8g2 fonts use cursor Y as the glyph baseline. TamaPoke's UI coordinates
// were authored for the built-in font, so Hangul otherwise appears one font
// height too high. QuanPixel also has a small left-side bearing relative to the
// legacy cell. Track the active scale and compensate both axes only in Korean:
//   Y: +7 px per text-size step (baseline -> top-left coordinates)
//   X: +1 px per text-size step (visual left-edge alignment)
// Other languages keep their original coordinates byte-for-byte.
#define KO_FONT_X_BIAS 1
#define KO_FONT_BASELINE_Y 7
static uint8_t gUiTextScale = 1;
static void uiSetTextSize(uint8_t s) {
  if (s == 0) s = 1;
  gUiTextScale = s;
  gfx->setTextSize(s);
}
static void uiSetCursor(int16_t x, int16_t y) {
#ifndef TAMAPOKE_EMU
  if (gLang == LANG_KO) {
    x += (int16_t)(KO_FONT_X_BIAS * gUiTextScale);
    y += (int16_t)(KO_FONT_BASELINE_Y * gUiTextScale);
  }
#endif
  gfx->setCursor(x, y);
}

static uint16_t utf8GlyphCount(const char *s) {
  uint16_t n = 0;
  if (!s) return 0;
  for (const uint8_t *p = (const uint8_t *)s; *p; ++p) {
    if ((*p & 0xC0) != 0x80) ++n;
  }
  return n;
}

// Centered Korean labels used to be measured as 8 px for *every* UTF-8 glyph.
// That overestimates ASCII embedded in Korean UI ("KO >", "Lv.1", times,
// numbers), pulling mixed strings visibly to the left. QuanPixel's Hangul cell is
// 8 px wide while the legacy-style ASCII advance is approximately 6 px, so
// measure each UTF-8 codepoint by class instead of counting all glyphs equally.
static int uiTextWidth(const char *s, uint8_t size) {
  if (!s) return 0;
  int units = 0;
  const uint8_t *p = (const uint8_t *)s;
  while (*p) {
    if (*p < 0x80) {
      units += 6;
      ++p;
    } else {
      units += (gLang == LANG_KO ? 8 : 6);
      ++p;
      while ((*p & 0xC0) == 0x80) ++p;
    }
  }
  return units * size;
}
static int uiTextHalfWidth(const char *s, uint8_t size) { return uiTextWidth(s, size) / 2; }

// Prefer a more readable label size, but never let a single-line UI string run
// outside its box.  The display font only supports integer scaling, so fitting
// means stepping down one size at a time.  Callers provide the real usable
// width (after padding/icons/counters), which keeps Korean names and translated
// strings from being clipped when the accessibility-sized text is enabled.
static uint8_t uiFitTextSize(const char *s, uint8_t preferred,
                             uint8_t minimum, int16_t maxWidth) {
  if (preferred < minimum) preferred = minimum;
  while (preferred > minimum && uiTextWidth(s, preferred) > maxWidth) --preferred;
  return preferred;
}

// Last-resort safety for long Korean names and translated strings. Shrinking to
// size 1 is not enough when a label is genuinely longer than its box, so make
// a UTF-8-safe ellipsis instead of letting a partial Hangul codepoint or the
// following text escape the panel.
static void uiEllipsize(const char *src, char *dst, size_t dstSize,
                        uint8_t size, int16_t maxWidth) {
  if (!dst || dstSize == 0) return;
  dst[0] = 0;
  if (!src) return;
  if (uiTextWidth(src, size) <= maxWidth) {
    snprintf(dst, dstSize, "%s", src);
    return;
  }
  const char *dots = "..";
  const int dotsW = uiTextWidth(dots, size);
  size_t out = 0;
  const uint8_t *p = (const uint8_t *)src;
  while (*p && out + 4 < dstSize) {
    size_t cp = 1;
    if ((*p & 0xE0) == 0xC0) cp = 2;
    else if ((*p & 0xF0) == 0xE0) cp = 3;
    else if ((*p & 0xF8) == 0xF0) cp = 4;
    if (out + cp + 3 >= dstSize) break;
    memcpy(dst + out, p, cp);
    out += cp;
    dst[out] = 0;
    if (uiTextWidth(dst, size) + dotsW > maxWidth) {
      out -= cp;
      dst[out] = 0;
      break;
    }
    p += cp;
  }
  strncat(dst, dots, dstSize - strlen(dst) - 1);
}

// Conservative usable chord of the circular 466x466 panel at this text row.
// This keeps centered text away from the black bezel near the top/bottom even
// when a caller supplies a rectangular maxWidth that would technically fit.
static int16_t uiRoundTextWidth(int16_t y, uint8_t size, int16_t margin = 12) {
  const int16_t radius = 231;
  int16_t h = (int16_t)(8 * size);
  int16_t d0 = abs(y - CY);
  int16_t d1 = abs((y + h) - CY);
  int16_t d = d0 > d1 ? d0 : d1;
  if (d >= radius) return 0;
  float half = sqrtf((float)radius * radius - (float)d * d);
  int16_t w = (int16_t)(half * 2.0f) - margin * 2;
  return w > 0 ? w : 0;
}

static uint8_t uiDrawCenteredFit(const char *s, int16_t centerX, int16_t y,
                                 int16_t maxWidth, uint8_t preferred,
                                 uint8_t minimum = 1) {
  int16_t roundWidth = uiRoundTextWidth(y, minimum);
  if (centerX == CX && roundWidth > 0 && roundWidth < maxWidth) maxWidth = roundWidth;
  uint8_t size = uiFitTextSize(s, preferred, minimum, maxWidth);
  char fitted[192];
  uiEllipsize(s, fitted, sizeof(fitted), size, maxWidth);
  uiSetTextSize(size);
  uiSetCursor(centerX - uiTextHalfWidth(fitted, size), y);
  gfx->print(fitted);
  return size;
}

static uint8_t uiDrawLeftFit(const char *s, int16_t x, int16_t y,
                             int16_t maxWidth, uint8_t preferred,
                             uint8_t minimum = 1) {
  uint8_t size = uiFitTextSize(s, preferred, minimum, maxWidth);
  char fitted[192];
  uiEllipsize(s, fitted, sizeof(fitted), size, maxWidth);
  uiSetTextSize(size);
  uiSetCursor(x, y);
  gfx->print(fitted);
  return size;
}

// Shared page chrome is defined in the render section after lerp565(), but
// detail sheets live earlier in this single-file sketch and need declarations.
static bool drawPartyPokemonIcon(int16_t dex, int x, int y, int w, int h, bool sil = false) {
  return drawFittedPartyThumbnail(thumbs.get(dex), x, y, w, h, sil, 0x18C4,
    [](int px, int py, int pw, int ph, uint16_t color) { gfx->fillRect(px, py, pw, ph, color); });
}

static void uiGamePageBase(const char *title, const char *subtitle, uint16_t accent);
static void uiGameCard(int x, int y, int w, int h, uint16_t accent, bool strong);
static void uiGameButton(int x, int y, int w, int h, const char *label,
                         uint16_t accent, bool enabled, uint8_t textSize);
static void uiGameBackHint(const char *label);
static void drawEvolutionResultCard();
static void drawEvolutionPickerPanel();
static void openNormalEvolutionDialog();
static bool evolutionPickerTap(int16_t x, int16_t y);

TouchDrvCST92xx touch;
Pet pet;

// sprite animado de la SD para la especie actual (si existe el archivo)
SdMon mon;          // sprite B/N (respaldo y minijuego si no hay PMD)
PmdMon pmd;         // sprite PMD multi-accion (pantalla principal)
PmdMon evoPmd;      // forma anterior, solo durante el parpadeo de evolucion
int16_t monFor = -2;
bool monShinyFor = false;
static void invalidateDigiSpriteCaches();
static bool drawDigiFrameCentered(uint16_t spriteId,uint8_t frame,int centerX,
                                  int groundY,int scale,bool flip,bool silhouette,bool shiny=false);
// v3.90.1: Digimon keep the stable DGI1/2/3 file format, but use the same
// *movement roles* as the Pokemon PMD actor. The numbers below are DGI frame
// numbers (0..14), not the 1..15 numbers used by the COLOR reference sheet.
//
// Verified by the user's DMC 1~5 preview:
//   IDLE  0 <-> 1
//   WALK  0 <-> 1, original art faces left; mirror only while moving right
//   EAT   9 <-> 8
//   REFUSE 10 with horizontal flip
//
// The remaining roles use the matching COLOR action frames and are shared by
// DMC, Pendulum and DMUL so all Digimon can behave like the Pokemon actor
// without changing DGI3 or copying PMD image resources.
enum DigiMotionRole : uint8_t {
  DIGI_MOTION_IDLE = 0,
  DIGI_MOTION_WALK,
  DIGI_MOTION_EAT,
  DIGI_MOTION_SLEEP,
  DIGI_MOTION_HURT,
  DIGI_MOTION_SICK,
  DIGI_MOTION_ATTACK,
  DIGI_MOTION_POSE,
  DIGI_MOTION_REFUSE
};

static uint8_t digiMotionFrame(uint8_t role,uint32_t elapsed){
  switch(role){
    case DIGI_MOTION_IDLE:   return (elapsed/450u)&1u;              // 0,1
    case DIGI_MOTION_WALK:   return (elapsed/320u)&1u;              // 0,1
    case DIGI_MOTION_EAT:    return ((elapsed/260u)&1u)?8u:9u;      // 9,8
    case DIGI_MOTION_SLEEP:  return 11u+((elapsed/850u)&1u);        // 11,12
    case DIGI_MOTION_HURT:   return 13u+((elapsed/320u)&1u);        // 13,14; battle impact + jitter
    case DIGI_MOTION_SICK:   return 13u+((elapsed/450u)&1u);        // 13,14; home unmet-care state, no jitter
    case DIGI_MOTION_ATTACK: return 6u+((elapsed/300u)&1u);         // 6,7
    case DIGI_MOTION_POSE:   return 1u+((elapsed/300u)&1u);         // 1,2
    case DIGI_MOTION_REFUSE: return 10u;
    default: return 0u;
  }
}

static void digiBehNext();  // defined after global beh state


// comportamiento del bicho en pantalla
struct {
  uint8_t mode = 0;     // 0 idle, 1 paseo, 2 gesto one-shot
  uint8_t act = PMD_IDLE;
  uint32_t t0 = 0;      // inicio de la animacion en curso
  uint32_t until = 0;   // fin del estado actual
  float x = 233, targetX = 233;
  uint32_t stepAt = 0;
  bool faceRight = false;
} beh;

static void homeWalkBegin(uint32_t now) {
  // Choose the opposite half, not a random nearby point. Retain the same safe
  // center limits used by the original home scene.
  beh.targetX = (beh.x < 233) ? (282 + random(40)) : (145 + random(40));
  beh.stepAt = now;
  beh.mode = 1;
  beh.t0 = now;
  beh.until = now + 12000;
}
static bool homeWalkStep(uint32_t now) {
  uint32_t dt = now - beh.stepAt;
  beh.stepAt = now;
  if (dt > 120) dt = 120; // no jumps after opening a menu or reading SD
  float d = beh.targetX - beh.x;
  float step = dt * 0.065f; // about 65 display pixels/sec
  beh.faceRight = d > 0;
  if (fabsf(d) <= step || fabsf(d) < 0.5f) {
    beh.x = beh.targetX;
    beh.mode = 0;
    beh.t0 = now;
    beh.until = now + 900 + random(1200);
    return false;
  }
  beh.x += d > 0 ? step : -step;
  return true;
}
static void homeRest(uint32_t now) {
  beh.mode = 0;
  beh.t0 = now;
  beh.until = now + 900;
  beh.stepAt = now;
}
static void homeFallbackMotion(uint32_t now, bool mobile) {
  if (!mobile) { homeRest(now); return; }
  if ((int32_t)(now-beh.until) >= 0) homeWalkBegin(now);
  if (beh.mode == 1) homeWalkStep(now);
}

// Same high-level home-screen scheduler as Pokemon:
// walk ~35%, expressive pose ~25%, otherwise idle.
static void digiBehNext(){
  uint32_t now=millis();
  beh.t0=now;
  int r=random(100);
  if(r<65){
    homeWalkBegin(now);
  }else if(r<78){
    beh.mode=2;
    beh.until=now+1800;
  }else{
    beh.mode=0;
    beh.until=now+2000+random(3000);
  }
}

#define PET_GROUND 304  // linea de suelo de la mascota
PmdMon galleryPmd;  // sprite grande de la vista detalle de la galeria (PMD/TPK2+TPK3, legal)

// galeria pokedex
bool galleryOpen = false;
bool galleryDirty = false;
// 16 to a page, and the Pokedex is browsed ONE REGION AT A TIME. Three
// generations flat is 25 pages of swiping to reach Hoenn, which is not a
// Pokedex, it is a scroll. A vertical swipe changes region and a horizontal one
// pages within it, so nothing is ever more than ten pages from the front.
// ALL is deliberately not offered here -- it is the thing being replaced.
#define GAL_PER_PAGE 9
#define GAL_REGIONS (REGION_COUNT - 1)          // the real regions, not ALL
#define GAL_SPAN (galleryFilteredCount())
#define GAL_PAGES (max(1,(int)((GAL_SPAN + GAL_PER_PAGE - 1) / GAL_PER_PAGE)))
uint8_t galleryRegion = 0;
static uint8_t galleryFilter=0;
static bool galleryFilterOpen=false;
static bool galleryPickFromList=false;
static uint8_t eggCategory=0;
static bool eggCategoryOpen=true;
static uint16_t galleryFilteredCount();
static int16_t galleryFilteredAt(uint16_t ordinal);
static bool digiDexChooserTap(int16_t x,int16_t y);
static void openDigiDex();
static int16_t gGalleryPanelDex = -1;  // v3.61.3 partial-present validity
// Both the Pokedex and the gym ladder now open on a REGION CHOOSER rather than
// dropping you into whichever region was last viewed. The vertical swipe that
// changes region still works, but it is invisible, so on its own it meant the
// Johto and Hoenn content looked absent.
bool galleryPick = false;
bool gymPick = false;
static bool eggChooseOpen=false;
uint8_t rpickPage = 0;      // the region chooser is paged; shared by all 3 modes
int galleryPage = 0;        // GAL_PAGES paginas de GAL_PER_PAGE
int16_t galleryDetail = 0;  // dex en vista detalle, 0 = rejilla

bool screenOff = false;       // pulsacion corta del boton PWR
bool cardOpen = false;        // ficha del bicho (deslizar vertical)
bool kbOpen = false;
enum : uint8_t { KB_PET = 0, KB_TRAINER };
uint8_t kbTarget = KB_PET;          // teclado para renombrar al bicho
char nameBuf[12] = "";
uint8_t nameLen = 0;
#define CARD_PAGES 4   // profile, stats, moves, progress -- medals moved to
                       // the player card, where the totals already live
uint8_t cardPage = 0;         // 0 perfil, 1 stats+medallas
// Menu overlay: opened by tapping the pet's name on the main screen. The
// horizontal swipe is already taken by the Pokedex (it pages through 10 pages
// internally), so a hub on that axis would be ambiguous; the header was inert
// and is the only free surface left.
bool menuOpen = false;
bool digiDexOpen = false;
uint8_t digiDexPage = 0;
uint8_t digiDexGroup = 0; // 0 all, 1..26 device indices, 27 shared special
uint8_t digiDexFilter = 0; // all, missing, shiny, raised
static uint8_t digiDexChooser=1; // 0 list, 1 family, 2 device, 3 filter
static uint8_t digiDexFamily=0,digiDexChoosePage=0;
static int16_t digiDexFilteredAt(uint16_t ordinal);
static uint8_t digiDexPages();
int16_t digiDexDetail = -1;
void renderDigiDex();
void digiDexTap(int16_t x, int16_t y);
#define MENU_X 78
#define MENU_W 310
#define MENU_ROW_H 44
#define MENU_ROW_GAP 5
#define MENU_ROWS 7
#define MENU_H (24 + MENU_ROWS * MENU_ROW_H + (MENU_ROWS - 1) * MENU_ROW_GAP)
#define MENU_Y ((LCD_HEIGHT - MENU_H) / 2)
#define MENU_ROW_Y(i) (MENU_Y + 12 + (i) * (MENU_ROW_H + MENU_ROW_GAP))

// Korean-only v3.18 inventory flow. The FOOD icon first opens the classic
// six-icon quick selector: four original foods, earned growth items, and TMs.
// Only the last two enter a full-screen list, so one tap of actual food always
// returns to the pet and makes the eating animation visible.
bool bagOpen = false;
uint8_t bagTab = 0;       // 0 earned growth items, 1 type TMs
uint8_t bagPage = 0;
uint8_t tmPendingType = T_NONE;
uint8_t tmPendingMove = 0;
uint8_t bagBulkId = XITEM_EXP, bagBulkOption = 0xff;
uint8_t bagCompactChoice = 0; // 0 none, 1 training stat, 2 IV stat
bool battleHubOpen = false;
bool battleHubChallenges = false;
bool wildOpen = false;
uint8_t wildScopeMode=0,wildScopePage=0; int16_t wildScope=-1;
uint8_t wildMode = 0;          // 0 chooser, 1 Pokemon, 2 Digimon
int16_t wildCandidate = 0;
uint8_t wildCandidateLevel = 1;
uint8_t wildCandidateBase = 1; // base at the time of encounter reveal
uint8_t wildCandidateRarity = 0; // 0 common, 1 rare, 2 very rare
bool exploreOpen = false;
bool exploreChoosingType = false;
uint8_t explorePage = 0;
bool bossOpen = false;
bool towerOpen = false;
bool rivalOpen = false;

// Party screen. partyPick != 0 means the newcomer needs a slot: the player
// either taps someone to replace or lets it go.
bool partyOpen = false;
bool partyPick = false;
uint8_t partyDetail = 0;   // 0 = the grid, else slot + 1
// The box, reached from the party screen. `boxSwapFrom` is the party slot
// waiting for something to trade with, 0 when nothing is pending.
bool boxOpen = false;
uint16_t boxPage = 0;
// v3.106.0 compact box filter. 0=all, 1=Pokemon, 2=Digimon, 3=Shiny, 4=locked.
// Depositing from the party temporarily forces ALL so empty destinations remain visible.
uint8_t boxFilter = 0;
uint8_t boxSwapFrom = 0;   // party slot + 1, armed from the party side
uint16_t boxSel = 0;        // box slot + 1, armed from the box side
// The box gets the same detail sheet the party has. Tapping a box slot used to
// yank the creature into the party immediately, which is a surprising amount to
// happen from one tap -- and left nowhere to put a RELEASE button.
uint16_t boxDetail = 0;        // box slot + 1 whose sheet is open
// The RELEASE confirm, on whichever sheet is up. One flag rather than two,
// because only one sheet can be open at a time and partyDetail/boxDetail
// already say which.
bool releaseConfirm = false;
#define BOX_PER_PAGE 6
uint32_t partyBannerUntil = 0;   // "<name> joined the party!"
char partyBannerName[32] = "";
uint32_t eventResultUntil = 0;
char eventResultText[96] = "";
#define PARTY_CELL_W 150
#define PARTY_CELL_H 70
#define PARTY_GRID_X 78
#define PARTY_GRID_Y 88

bool clockOpen = false;       // pantalla de ajuste de hora (deslizar abajo)
bool batteryDiagOpen = false; // Waveshare/AXP2101 live telemetry page
int clockH = 12, clockM = 0;  // hora en edicion

// escena de bano: espuma sobre el bicho y limpieza al reventar
uint32_t bathUntil = 0;
bool bathPending = false;
struct { int16_t x, y; uint8_t r, ph; } bubbles[14];
uint32_t feedMenuUntil = 0;   // selector de comida abierto hasta este millis

// 방어 훈련: 게이지 타이밍 게임. 바늘이 좌우로 왕복하고 중앙의 방어
// 구간에 들어왔을 때 화면을 한 번 터치한다. 12라운드 고정이라 규칙이
// 단순하고, SD 스프라이트/물리/충돌 계산을 전혀 사용하지 않아 프레임
// 드랍이나 멈춤 가능성을 최소화한다. PERFECT=3, GOOD=2, BLOCK=1점.
bool gameOpen = false;
uint32_t gameOverUntil = 0;           // non-zero = result screen
uint16_t gameScore = 0;
uint8_t gameGain = 0;
bool gameNewHi = false;
uint8_t gameIvReward = XITEM_COUNT;
uint8_t gameIvRewardCount = 0;
bool gameShinyBerryReward = false;
uint8_t defRound = 0;                 // completed attempts, 0..12
uint16_t defBlocks = 0, defGoods = 0, defPerfects = 0;
uint32_t defRoundStarted = 0;
uint32_t defFeedbackUntil = 0;
uint8_t defFeedback = 0;              // 1 BLOCK, 2 GOOD, 3 PERFECT, 4 MISS
int16_t defStoppedX = 233;             // screen center; CX is defined later
#define DEF_GAUGE_X 66
#define DEF_GAUGE_W 334
#define DEF_GAUGE_Y 246
#define DEF_GAUGE_H 38
#define DEF_ROUNDS 12
#define DEF_FEEDBACK_MS 520

// saco de entrenamiento (entrena la fuerza)
bool sackOpen = false;
uint32_t sackUntil = 0, sackOverUntil = 0;
enum DigiAnimKind : uint8_t { DIGI_ANIM_NONE, DIGI_ANIM_TOUCH, DIGI_ANIM_TRAIN };
static uint8_t digiActionKind = DIGI_ANIM_NONE;
static uint32_t digiActionUntil = 0;
// Evolution presentation:
// - while evolving: fixed DGI frame 2 (no 1<->2 sprite wobble)
// - after evolution completes: play the existing Pose 1<->2 celebration briefly
static bool digiWasEvolving = false;
static uint32_t digiEvolveCelebrateUntil = 0;
static void digiReact(uint8_t kind,uint32_t duration=1800){if(pet.currentIsDigimon()){digiActionKind=kind;digiActionUntil=millis()+duration;}}
uint16_t sackHits = 0;
float sackShake = 0;
uint32_t sackArtHitUntil = 0;
uint8_t sackGain = 0;
bool sackNewHi = false;
uint8_t sackIvReward = XITEM_COUNT;
uint8_t sackIvRewardCount = 0;
bool sackShinyBerryReward = false;

// training submenu (the 5th icon): routes to the trainer for each stat.
// ATK = punching bag, SPEED = lightning targets, DEF = timing gauge.
bool trainOpen = false;

// v3.62.9 training persistence guard. Training results can touch the pet save,
// a guaranteed IV berry and a rare Shiny Berry at once. Writing those NVS blobs
// back-to-back inside the minigame render/touch path can stall flash long enough
// to look like (or become) a reset. Keep gameplay state in RAM, then commit the
// pet and extras on separate loop passes after the minigame has closed.
uint8_t trainingPersistPhase = 0;
uint32_t trainingPersistAfter = 0;

static void queueTrainingPersist() {
  trainingPersistPhase = 1;
  trainingPersistAfter = millis() + 250UL;
}

// move picker, opened from the MOVES card page. Most learnsets are level 0, so
// a level-up "you learned a move" prompt would almost never fire -- the moveset
// is edited on demand instead.
bool movePickOpen = false;
uint8_t movePickSlot = 0;   // which of the 4 slots is being replaced
uint8_t movePickParty = 0;  // 0 = the live pet, else the party slot + 1
uint8_t movePickPage = 0;
#define MOVE_ROW_Y(i) (96 + (i) * 58)
#define MOVE_PICK_PER_PAGE 5
#define MOVE_PICK_Y(i) (76 + (i) * 58)
// level-up learn prompt: modal, and deliberately without a timeout -- it
// decides what the creature is for the rest of its life, and once banked into
// the party, forever.
#define LEARN_ROW_Y(i) (104 + (i) * 56)
#define LEARN_SKIP_Y 334

// ---------- battle ----------
// The move menu is a 2x2 grid rather than four stacked rows: the round panel
// has to fit both creatures, both HP bars and the menu, and four full-width
// rows do not leave room for the sprites.
bool battleOpen = false;
bool btlTower = false;       // battle belongs to the endless Battle Tower
bool btlBoss = false;        // three-member type boss battle
bool btlRival = false;       // persistent Korean rival trainer
uint8_t btlBossType = T_NORMAL;
bool btlBossPhase2 = false;  // v3.25 boss enrages below half HP
bool btlWild = false;          // one-off unregistered wild encounter
int16_t btlWildDex = 0;
uint8_t btlWeather = WEATHER_CLEAR;
uint8_t btlRivalSpecial = RIVSPEC_NONE;

enum : uint8_t {
  SCR_STARTER = 0, SCR_REGION, SCR_GALLERY, SCR_DEXPICK, SCR_MOVEPICK, SCR_BOX,
  SCR_PARTY, SCR_KEYBOARD, SCR_CARD, SCR_PLAYER, SCR_CLOCK, SCR_GYM, SCR_GYMPICK,
  SCR_LAN, SCR_PICK, SCR_BATTLE, SCR_WIN, SCR_LEARN, SCR_TRAIN, SCR_MENU,
  SCR_GAME, SCR_MAIN, SCR_COUNT
};
extern const char *const SCREEN_NAME[SCR_COUNT];   // const is internal linkage in C++

// Declared HERE, above every use. tools/emu/build.sh generates a proto.h with
// every prototype at the top, so the emulator compiled these happily while
// arduino-cli -- which relies on the IDE's auto-prototyping and does not always
// produce one -- did not. A green emulator build is not proof the firmware
// builds; only arduino-cli is.
void bootReport();
uint8_t uiCurrentScreen();
void invalidateHomePresent();
// Declared here because renderMonSheet() and the sheet's tap handlers use both
// ~4000 lines above where they are defined. The emulator generates a proto.h and
// would compile it either way; arduino-cli would not, and that has shipped once.
void uiConfirmRects(int *b1Top, int *b1Bot, int *b2Top, int *b2Bot);
void renderParty();
void renderBox();
void renderBag();
static uint8_t bagTmPages();
void bagTap(int16_t x, int16_t y);
void drawCareTabs();
bool careTabTap(int16_t x, int16_t y);
void renderBattleHub();
void battleHubTap(int16_t x, int16_t y);
static void openBattleHub(bool challenges = false);
static void backBattleHub();
static void startUnifiedChallenge();
void renderWildEncounter();
void wildEncounterTap(int16_t x, int16_t y);
void startWildBattle(int16_t dex, uint8_t lvl);
void renderExplore();
void exploreTap(int16_t x, int16_t y);
static void backExplore();
void renderBoss();
void bossTap(int16_t x, int16_t y);
void renderTower();
void towerTap(int16_t x, int16_t y);
void renderRival();
void rivalTap(int16_t x, int16_t y);
void startRivalBattle();
void startVitalityGame();
void renderVitality();
void vitalityTap(int16_t x, int16_t y);
void leaveVitality();
void renderRandomEvent();
static void extraRewardLabel(char *out, size_t n, uint8_t kind, uint8_t id, uint8_t count);
void startTowerBattle();
void startBossBattle();
void pickDefault(uint8_t cap);
static void openLocalBattlePicker(uint8_t mode, uint8_t cap);
static void returnFromPicker();
static void drawDigiListIcon(uint16_t dex, bool shiny, uint8_t slot, int x, int y);
static void stepDefenseGauge(uint32_t now);
static void updateTrainingState(uint32_t now);
static void finishSack(uint32_t now);
static void finishSpeed(uint32_t now);
static uint8_t squadCapForRegion(uint8_t region, uint8_t idx, bool hard);
static int careSlotDex(uint8_t slot);
static uint8_t careSnapshotLevel(const CareSnapshot &cs, uint32_t nowEpoch);
static bool combatantFromCareSlot(uint8_t slot, Combatant &c, uint32_t nowEpoch, uint8_t capLvl);
void drawConfirmPanel(const char *q, const char *sub1, const char *sub2,
                      uint16_t subCol, const char *o1, uint16_t c1, uint16_t t1,
                      const char *o2, uint16_t c2, uint16_t t2);
const char *const SCREEN_NAME[SCR_COUNT] = {
  "starter", "region", "gallery", "dexpick", "movepick", "box",
  "party", "keyboard", "card", "player", "clock", "gym", "gympick",
  "lan", "pick", "battle", "win", "learn", "train", "menu",
  "minigame", "main"
};

// Badge art for a region, or nullptr when that region has none yet.
//
// NEVER `BADGES_ART[region % BADGE_REGIONS]`. The moment GYM_REGIONS outgrew
// BADGE_REGIONS -- which happened when Kalos landed and the upstream badge set
// stops at Unova -- 5 % 5 = 0 silently dressed Kalos in KANTO's badges, on both
// the win screen and the player card. A wrong badge is worse than an honest
// blank: it claims you won something you did not. The callers draw a
// placeholder instead, and static_assert below stops the array being indexed
// out of range whatever the two counts are.
static_assert(BADGE_REGIONS <= GYM_REGIONS,
              "more badge sheets than ladders -- BADGES_ART would be indexed by a region that does not exist");
static const BadgeArt *badgeArtFor(uint8_t region, uint8_t i) {
  if (region >= BADGE_REGIONS || i >= TRAINER_GYMS) return nullptr;
  return &BADGES_ART[region][i];
}

// Does this region have its own badge art? Split out with a primitive return
// type so the tests can ask: the emulator's genproto.py emits every prototype
// ABOVE the includes, where the BadgeArt struct does not exist yet.
bool badgeArtExists(uint8_t region, uint8_t i) { return badgeArtFor(region, i) != nullptr; }


// v3.61.4: Galar and Paldea use lightweight original pixel emblems rather than
// borrowing older-region art. They are deliberately simple, type-coloured
// device badges (not ripped game assets) and remain distinct for all 8 leaders.
static bool modernBadgeRegion(uint8_t region) { return region == 7 || region == 8; }
static void drawModernBadge(uint8_t region, uint8_t i, int cx, int cy, int scale, bool earned) {
  const Trainer &tr = TRAINER_SETS[region % GYM_REGIONS].list[i % TRAINER_GYMS];
  uint16_t col = earned ? typeColor(tr.type) : UI_TRACK;
  uint16_t edge = earned ? UI_INK : UI_TRACK;
  int r = 8 * scale;
  if (region == 7) { // Galar: league medallion + one of eight puzzle tabs
    gfx->fillCircle(cx, cy, r, col);
    gfx->drawCircle(cx, cy, r, edge);
    gfx->drawCircle(cx, cy, r - 2 * scale, UI_WHITE);
    static const int8_t TX[8] = {0,5,7,5,0,-5,-7,-5};
    static const int8_t TY[8] = {-7,-5,0,5,7,5,0,-5};
    int tx = cx + TX[i & 7] * scale, ty = cy + TY[i & 7] * scale;
    gfx->fillCircle(tx, ty, 2 * scale, col);
    gfx->drawCircle(tx, ty, 2 * scale, edge);
  } else { // Paldea: compact academy shield/diamond
    gfx->fillTriangle(cx, cy - r, cx - r, cy, cx, cy + r, col);
    gfx->fillTriangle(cx, cy - r, cx + r, cy, cx, cy + r, col);
    gfx->drawLine(cx, cy - r, cx - r, cy, edge);
    gfx->drawLine(cx - r, cy, cx, cy + r, edge);
    gfx->drawLine(cx, cy + r, cx + r, cy, edge);
    gfx->drawLine(cx + r, cy, cx, cy - r, edge);
    int notch = ((i & 3) - 1) * 2 * scale;
    gfx->fillCircle(cx + notch, cy, 2 * scale, UI_WHITE);
    gfx->drawCircle(cx + notch, cy, 2 * scale, edge);
  }
}

Combatant btlYou, btlFoe;
bool btlOver = false;
bool btlWon = false;
bool btlNewBadge = false;
uint32_t btlWinUntil = 0;   // nonzero holds the result until explicit action
// A trainer fight is a run of 1v1s: both sides queue their squad and the next
// one steps up when the current one faints. This is the whole difficulty curve
// -- no gating, just attrition, so one strong creature sweeps Brock and dies
// four deep into Lance.
// The ladder is now sequential: a leader opens once the previous one is beaten,
// tracked per difficulty so hard mode is its own run. This replaces the earlier
// "no gating, attrition is the gate" rule -- with both ladders level-capped,
// nothing stopped you opening with Lance and simply losing, which read as a
// dead end rather than a challenge.
// reaction test (trains SPEED)
bool spdOpen = false;
uint32_t spdUntil = 0, spdOverUntil = 0, spdBorn = 0;
int16_t spdX = 0, spdY = 0;
uint16_t spdHits = 0, spdMisses = 0;   // spdHits is the score (gold targets give +2)
uint8_t spdIvReward = XITEM_COUNT;
uint8_t spdIvRewardCount = 0;
bool spdShinyBerryReward = false;
uint16_t spdCombo = 0, spdBestCombo = 0;
uint8_t spdGain = 0;
bool spdNewHi = false;
bool spdGold = false;                  // rare bonus lightning target

bool hpOpen = false;
uint32_t hpRoundStarted = 0, hpFeedbackUntil = 0, hpOverUntil = 0;
uint8_t hpRound = 0, hpFeedback = 0, hpGain = 0;
uint16_t hpScore = 0;
uint8_t hpIvReward = XITEM_COUNT, hpIvRewardCount = 0;
bool hpShinyBerryReward = false;
#define HP_ROUNDS 12

bool gymOpen = false;
bool gymHard = false;   // which ladder the list is showing

// LAN battle. `lanOpen` is the pairing screen; once both squads are known the
// normal battle screen takes over with btlLink set.
bool lanOpen = false;
Link lan;
// What the shared region chooser is being used FOR. It only changes the
// subtitle and whether there is a way back: at first boot every count would
// read zero, which tells the player nothing, and there is nowhere to go back to.
#define RPICK_FOR_GYMS  0
#define RPICK_FOR_DEX   1
#define RPICK_FOR_START 2
// Three rows is what the round panel fits above the BACK label. The dex now
// lists four regions and will list more, so the chooser PAGES rather than
// growing -- and every paged screen in this sketch has to be driven by
// swipe_test, which is why that test exists at all.
#define RPICK_PER_PAGE  3
extern uint8_t rpickPage;
static void renderRegionPick(uint8_t mode);   // the region chooser, defined below
// Not static: swipe_test drives these so it asks the FIRMWARE for the page
// count instead of recomputing it from its own copy of RPICK_PER_PAGE, which
// would prove the transcription rather than the screen.
uint8_t rpickRegions(uint8_t mode);           // rows this mode lists (gyms: 3)
uint8_t rpickPageCount(uint8_t mode);
uint8_t rpickModeNow();                       // which chooser is up, or 0xFF
static bool rpickSwipe(int dir);              // true if it handled the gesture
static int regionPickTap(int16_t x, int16_t y, uint8_t mode);
static void drawEggRegion();          // defined with the egg screen helpers
static int eggRegionTap(int16_t x, int16_t y);
static void drawBtlBack();
static uint16_t boxPageCount();
static int boxVisibleIndex(uint16_t displayIndex);
static void btlLinkPoll();   // defined with the battle code, called from render()
static void btlSwitchTo(uint8_t i);
static void btlResolve(uint8_t yourMove);
// The peer's whole team, kept live. A trainer's replacements are built fresh
// from TRAINERS[] because they only ever arrive once; a linked opponent can
// switch OUT and back IN, so its creatures have to remember how battered they
// are. Host side only -- the guest takes absolute health off the wire.
Combatant btlFoeSquad[TRAINER_TEAM_MAX];
uint8_t btlFoeSquadN = 0;
uint8_t btlMyAct = 0;        // host: our own action, latched until theirs lands
// Which ladder the gym screen and the current fight belong to. The battle keeps
// its own copy so that leaving the gym list mid-fight cannot retarget the badge.
// The BOX button on the party screen. It was 150x32 with a pixel-exact hit
// test, which is a small target on a round panel -- reported as hard to press,
// same complaint as the battle grid. Now bigger AND padded: the drawn size grew
// too, so the button looks like the size it actually is rather than hiding a
// generous hit area behind a small graphic.
// The smallest a primary button may be. The battle grid and party BOX both
// use fingertip-sized targets instead of sizing controls only around labels.
#define UI_TAP_MIN 44

#define BOXBTN_X 146
#define BOXBTN_Y 320
#define BOXBTN_W 174
#define BOXBTN_H UI_TAP_MIN
#define BOXBTN_PAD 8
// CLOSE sits below BOX with a real gap between them. They used to touch at
// y=372, and BOX's padding then reached to 380 -- so the top of CLOSE was
// inside BOX's hit area and taps there opened the box instead of closing the
// screen. Padding one button into its neighbour just moves the problem along.
#define PARTYCLOSE_Y 376
#define PARTYCLOSE_H UI_TAP_MIN
#define PARTYCLOSE_X 133
#define PARTYCLOSE_W 200

// The confirm panel, in ONE place. Three callers draw it -- the evolve/farewell/
// retire dialog on the main screen, and letting a banked creature go from the
// party or box sheet -- and hit_test asserts against the same numbers through
// uiConfirmRects(). Copies of this geometry in the tap handler are exactly how
// a YES button ends up somewhere the drawing is not.
#define CONFIRM_X 73
#define CONFIRM_Y 156
#define CONFIRM_W 320
#define CONFIRM_H 188
#define CONFIRM_BTN_X 93
#define CONFIRM_BTN_W 280
#define CONFIRM_BTN_H 52
#define CONFIRM_B1_Y 206
#define CONFIRM_B2_Y 268

// The two buttons on the party/box detail sheet. A third full-width row would
// not fit above BACK, and BRING BACK was h=38 -- under UI_TAP_MIN, the shape
// section 4 of CLAUDE.md keeps warning about.
//
// THEY ARE NOT EQUAL HALVES, and that is the whole point. The first version
// centred the pair on 233 with a dead gap between them -- which put the gap at
// the CENTRE OF THE PANEL, the one place a thumb naturally lands, so BRING BACK
// "did not work" and was reported as broken. Worse, every build up to v3.5 drew
// BRING BACK as a FULL-WIDTH button centred exactly there, so muscle memory
// aimed straight at the dead zone.
//
// The primary action now owns the centre. RELEASE is narrower, offset right,
// and still over UI_TAP_MIN -- it is irreversible, so it should be reachable
// but never the thing you hit by aiming at the middle. The gap between them is
// wider than before, not narrower.
#define PDET_BTN_Y 336
#define PDET_BTN_H 48
#define PDET_L_X 70
#define PDET_L_W 180
#define PDET_R_X 266
#define PDET_R_W 120
static_assert(PDET_L_X < 233 && 233 < PDET_L_X + PDET_L_W,
              "the panel centre must land on the sheet's PRIMARY button, not between the two");
static_assert(PDET_R_X > PDET_L_X + PDET_L_W + 8,
              "the destructive button needs a real dead gap before it");

uint8_t gymRegion = 0;
uint8_t btlRegion = 0;
#define TRAINERS (TRAINER_SETS[gymRegion % GYM_REGIONS].list)
#define BTL_TRAINERS (TRAINER_SETS[btlRegion % GYM_REGIONS].list)
bool gShowAllAvatars = false;  // emulator screenshot aid, never set on hardware
bool btlPetIn = false;       // was the live pet in the squad?
uint8_t btlExpCandy = 0;
uint8_t btlTrainGain = 0;    // what the win trained, for the win screen
uint8_t btlTrainWhich = 0;
bool btlLink = false;      // this fight is against another device
bool btlLinkHost = false;
static bool gymUnlocked(uint8_t idx, bool hard) {
  return idx == 0 || pet.hasBadge(gymRegion, idx - 1, hard);
}

// Team select. Candidate 0 is the live pet, 1..PARTY_SLOTS are the banked
// party members, and the remaining candidates are box members. A 32-bit mask
// covers the full 1 + 6 + 18 roster without moving any saved creature.
bool pickOpen = false;
// The team picker serves the gym ladder and the LAN screen both. PICK_LAN is
// not a trainer index: squadCap() already returns an uncapped six for anything
// past the roster, which is what a LAN battle wants -- two players who know
// each other can bring what they like.
#define PICK_LAN   0xFF
#define PICK_BOSS  0xFE
#define PICK_WILD  0xFD
#define PICK_TOWER 0xFC
#define PICK_RIVAL 0xFB
// Local battle picker bit layout. The five live-raising slots come first so
// care slots 1..5 are always visible together on the first page. Party/box
// remain available on their own tabs without moving or rewriting saved data.
#define PICK_CARE_BASE  0
#define PICK_PARTY_BASE CARE_SLOT_COUNT
#define PICK_BOX_BASE   (CARE_SLOT_COUNT + PARTY_SLOTS)
#define PICK_LOCAL_COUNT (CARE_SLOT_COUNT + PARTY_SLOTS + BOX_SLOTS)
static_assert(PICK_LOCAL_COUNT <= 64, "battle selection exceeds mask");
static void lanOffer(bool host);
uint8_t pickTrainer = 0;
uint8_t pickRegion = 0;      // region latched when a gym leader opens the team picker
bool pickHard = false;
bool pickUnifiedChallenge = false;
bool lanWantHost = true;   // which button opened the picker
uint64_t squadMask = UINT64_MAX;   // everything, until the player says otherwise
uint8_t pickPage = 0;
uint8_t pickSourceTab = 0;  // 0=current+party, 1=box; selection persists across tabs
#define PICK_PER_PAGE 6
#define PICK_CELL_W 150
#define PICK_CELL_H 68
#define PICK_X(i) (78 + ((i) % 2) * (PICK_CELL_W + 10))
#define PICK_Y(i) (108 + ((i) / 2) * (PICK_CELL_H + 6))
#define PICK_TAB_Y 70
#define PICK_TAB_H 30
#define PICK_TAB_W 100
#define PICK_TAB_X(i) (73 + (i) * (PICK_TAB_W + 10))
#define PICK_GO_Y 350
// BACK beside FIGHT on the team-select screen. There was no way out of it but a
// swipe, which is invisible -- the same complaint as everywhere else.
#define PICK_BTN_W 155
#define PICK_BTN_H UI_TAP_MIN
#define PICK_BACK_X (233 - PICK_BTN_W - 7)
#define PICK_GO_X (233 + 7)
bool playerOpen = false;
// One badge page per gym region, then the medals. Three ladders will not fit on
// one page, and the page you are on IS the region -- no extra control needed,
// and horizontal paging already works everywhere else.
uint8_t playerPage = 0;
#define PLAYER_PAGES (GYM_REGIONS + 3)
#define playerBadgeRegion (playerPage % GYM_REGIONS)
uint8_t gymPage = 0;
#define GYM_ROWS 5
#define GYM_ROW_Y(i) (110 + (i) * 50)
uint8_t btlTrainerBase = 1, btlTrainerTop = 1; // frozen throughout the match
int8_t btlTrainer = -1;      // index into TRAINERS, -1 = a one-off fight
bool btlHard = false;
Combatant btlSquad[TRAINER_TEAM_MAX + 1];
uint8_t btlSquadN = 0, btlSquadAt = 0;
uint8_t btlFoeAt = 0;

// Animation. Deliberately built on the thumbnails the screen already draws
// rather than on PmdMon: three PmdMon blobs are live already, and the battle
// has to stay graceful on a board with no SD at all (S_NO_SPRITES). Index 0 is
// you, 1 is the foe.
uint32_t btlLungeUntil[2] = { 0, 0 };   // acted: leans toward the opponent
uint32_t btlHitUntil[2] = { 0, 0 };     // was hit: jitters and flashes
uint16_t btlHpShown[2] = { 0, 0 };      // bars ease toward the real value
// Two streamed sprites, so the creatures can actually swing and flinch. They
// cost ~135 KB of PSRAM each on average and are freed when the fight ends. The
// player's side is NOT the global `pmd`: the active creature may be a banked
// party member rather than the live pet.
PmdMon btlPmd[2];
int16_t btlPmdDex[2] = { 0, 0 };
static uint16_t btlDigiPixels[2][48*48];
static int16_t btlDigiFor[2]={-1,-1};
static int8_t btlDigiFrame[2]={-1,-1};
static uint16_t btlDigiTransparent[2]={0,0};
static bool loadBattleDigi(uint8_t who,uint16_t id,uint8_t frame);
// A faint used to swap the next creature in instantly, inside the same call
// that resolved the turn -- which is why it felt like a jump cut. The swap is
// now deferred: the fainted one drops out of frame, and the replacement slides
// in only once the player dismisses that message.
uint32_t btlFaintUntil[2] = { 0, 0 };
uint32_t btlEnterUntil[2] = { 0, 0 };
int8_t btlSwapWho = -1;        // 0 = your side, 1 = the foe's, -1 = nothing due
#define BTL_FAINT_MS 700
#define BTL_ENTER_MS 420
// battle menu: 0 = FIGHT/POKEMON, 1 = the moves, 2 = the switch list
uint8_t btlMenu = 0;
#define BTL_LUNGE_MS 260
#define BTL_HIT_MS 420
char btlMsg[6][96];
uint8_t btlMsgCount = 0;   // queued lines; a tap shows the next

#define BTL_CELL_W 160
#define BTL_CELL_H 44
#define BTL_GRID_X 69
#define BTL_GRID_Y 274
#define BTL_CELL_X(i) (BTL_GRID_X + ((i) % 2) * (BTL_CELL_W + 8))
#define BTL_CELL_Y(i) (BTL_GRID_Y + ((i) / 2) * (BTL_CELL_H + 8))

// A cell's HIT area is bigger than the cell that is drawn. On the board the two
// bottom buttons were much harder to hit than the top two: the drawn cells are
// only 44 px tall, there was an 8 px dead gap between the rows, and everything
// below the bottom row was dead too -- so a finger landing low, or a touch panel
// reading a few pixels high, missed entirely. Nothing else is tappable in this
// area while the grid is open, so the slop costs nothing.
//
// The gap between the two rows and the two columns is split down the middle, and
// the bottom row additionally claims the empty space beneath it.
#define BTL_HIT_PAD 4
// The bottom row keeps extra room downward, but not so much that it reaches the
// BACK bar below it -- the mistake made once already with BOX and CLOSE.
#define BTL_HIT_BOTTOM 6
// BACK, under the grid: the move and switch screens had no way out except
// choosing something.
// The gym list's EASY/HARD pill. It was 24 px tall, which is half a fingertip.
// Sits between the title and the first leader row. At 72 with a 44 px height it
// ran to 116 and overlapped the first row, which begins at 110 -- introduced
// when the pill was enlarged to a real tap target.
#define GYMDIF_Y 60
#define GYMDIF_H UI_TAP_MIN
#define BTL_BACK_W 190
#define BTL_BACK_H UI_TAP_MIN
#define BTL_BACK_X (233 - BTL_BACK_W / 2)
#define BTL_BACK_Y 384
#define BTL_HIT_X0(i) (BTL_CELL_X(i) - BTL_HIT_PAD)
// The far edges stop one pixel short so the four boxes TILE: the gap between
// two cells is split down the middle with no pixel left over and none shared.
#define BTL_HIT_X1(i) (BTL_CELL_X(i) + BTL_CELL_W + BTL_HIT_PAD - 1)
#define BTL_HIT_Y0(i) (BTL_CELL_Y(i) - BTL_HIT_PAD)
#define BTL_HIT_Y1(i) (BTL_CELL_Y(i) + BTL_CELL_H - 1 + \
                       ((i) / 2 ? BTL_HIT_BOTTOM : BTL_HIT_PAD))

// Which cell a point falls in, or -1. Exposed (not static) so a test can sweep
// the panel and prove there are no dead pixels between the cells -- the bug that
// made the bottom row hard to press was a gap, not a wrong rectangle.
int btlCellIndexAt(int16_t x, int16_t y);

// Used by BOTH the move grid and the switch grid. They had a copy each of the
// same rectangle test, which is exactly how two halves of one control drift.
static inline bool btlCellHit(int i, int16_t x, int16_t y) {
  return x >= BTL_HIT_X0(i) && x <= BTL_HIT_X1(i) &&
         y >= BTL_HIT_Y0(i) && y <= BTL_HIT_Y1(i);
}
#define TRAIN_X 73
#define TRAIN_Y 52
#define TRAIN_W 320
#define TRAIN_H 370
#define TRAIN_ROW_H 56
#define TRAIN_ROW_GAP 8
#define TRAIN_ROW_Y(i) (TRAIN_Y + 54 + (i) * (TRAIN_ROW_H + TRAIN_ROW_GAP))

// las 9 especies con sprite propio en flash (respaldo sin SD): dex -> indice
int flashIdxForDex(int16_t dex) {
  static const int8_t IDX[10] = { -1, 3, 4, 5, 0, 1, 2, 6, 7, 8 };
  return (dex >= 1 && dex <= 9) ? IDX[dex] : -1;
}

#define PET_CY 202  // centro vertical del sprite

// v3.98.0: five live raising tabs. They sit between the status line and the
// sprite; small enough not to cover the pet, large enough for the round touch UI.
#define HOME_EGG_SIZE 120
#define HOME_EGG_CY 220
#define HOME_EGG_AURA_R 66
#define CARE_TAB_Y 112
#define CARE_TAB_W 54
#define CARE_TAB_H 24
#define CARE_TAB_GAP 8
#define CARE_TAB_X0 (CX - (CARE_SLOT_COUNT * CARE_TAB_W + (CARE_SLOT_COUNT - 1) * CARE_TAB_GAP) / 2)

static const uint16_t INK_K = 0x18C4;  // spriteColor('k')

// botones de icono siguiendo el arco inferior de la pantalla redonda
// (los exteriores van mas altos para no salirse del circulo)
struct Btn {
  int16_t cx, cy;
  const char *const *icon;
};
// Five across the arc: spacing tightened 62 -> 54 so the outer pair stays far
// enough in to keep its old y. Lifting them instead would have run the row into
// the ENE/HYG bars, which end at y=361 -- the buttons are 52 tall, so any centre
// above 387 overlaps them.
// Four, not five. The ball had its own icon here until it became DEFENCE's
// trainer and moved into the training menu -- at which point tapping it just
// opened the same menu the dumbbell does, two icons for one destination.
// They sit on the panel's curve: y = 406 - dx^2/729.
#define BTN_COUNT 4
// Referred to by NAME, never by literal index. Removing the ball icon shifted
// every index by one and drawButtons() still had `i != 2` meaning LIGHT -- which
// silently made the BATH button the one that wakes the pet.
#define BTN_FOOD  0
#define BTN_LIGHT 1
#define BTN_BATH  2
#define BTN_TRAIN 3
Btn buttons[BTN_COUNT] = {
  { 134, 393, SPR_ICON_FOOD },   // comer
  { 200, 405, SPR_ICON_LIGHT },  // luz
  { 266, 405, SPR_ICON_CLEAN },  // bano
  { 332, 393, SPR_ICON_TRAIN },  // entrenar
};
#define BTN_HALF 30  // The drawn and touch bounds use the same 60px square.

// grietas del huevo (pixeles 'k' sobre el sprite)
static const uint8_t CRACK1[][2] = { {15,8},{16,9},{15,10} };
static const uint8_t CRACK2[][2] = { {11,13},{12,14},{11,15},{20,12},{19,13},{20,14} };
// estrellas del modo noche
static const uint16_t STARS[][2] = { {120,140},{330,120},{370,210},{95,230},{280,90},{160,95} };

bool wasPressed = false;
// Consume the release of a training press even after its screen closes.
static bool trainingGesture = false;
// v3.103.0 UI-only hatch animation state. It never changes save data; it only
// remembers that an egg was actually rendered before the creature appeared.
bool uiEggWasVisible = false;
uint32_t uiHatchFxUntil = 0;
// R3: only transient display state; no changes to saves, RNG or hatch timing.
static uint8_t uiEggThemeLast = 10;
static uint32_t uiEggTapAt = 0;
static bool uiEggTapValid = false;
static uint8_t selectedEggTheme() {
  return eggThemeForSource(pet.eggSource, REGION_COUNT, REGION_ALL);
}
// eleccion de inicial (primera partida): Bulbasaur / Charmander / Squirtle, 3 filas
// The first-boot starter list is the FRONT of each region's starter array in
// dex.h -- not a copy of it. That array is also the pool a region's first egg
// is drawn from (pet.cpp rollInRegion), where Kanto's five deliberately include
// Pikachu and Eevee; the choice screen shows the canonical three and leaves the
// rest to the egg. starter_test pins the first three of every region, so
// reordering that array cannot silently change the first screen anyone sees.
#define STARTER_SHOWN 3
int16_t starterOf(uint8_t region, uint8_t i) {
  const RegionInfo &rg = REGIONS[region % REGION_COUNT];
  if (i >= rg.starterCount) i = 0;
  return rg.starters[i];
}
uint8_t starterCountShown(uint8_t region) {
  uint8_t n = REGIONS[region % REGION_COUNT].starterCount;
  return n < STARTER_SHOWN ? n : STARTER_SHOWN;
}

// First boot runs region -> starter. This is NOT persisted: a reset between the
// two lands back on the region, which is the harmless direction to fail in --
// nothing has been chosen yet, and pet.setRegion() is idempotent.
static bool starterRegionDone = false;
#define STARTER_ROW_Y 110
#define STARTER_ROW_H 70
#define STARTER_ROW_GAP 8
// boton-CTA de evolucion (centrado, mitad de pantalla)
#define EVO_BTN_W 256
#define EVO_BTN_H 64
#define EVO_BTN_X (CX - EVO_BTN_W / 2)
#define EVO_BTN_Y 172
// Evolution now lives on the stats card instead of covering the home Pokemon.
#define CARD_EVO_X 116
#define CARD_EVO_Y 312
#define CARD_EVO_W 234
#define CARD_EVO_H 46
// boton-CTA de despedida (mas ancho: lleva el nombre + frase)
#define FAR_BTN_W 408
#define FAR_BTN_H 58
#define FAR_BTN_X (CX - FAR_BTN_W / 2)
#define FAR_BTN_Y 176
// el CST9217 avisa por el pin INT cuando hay datos tactiles; lo usamos para no
// leer el bus I2C mientras el chip esta dormido (esa lectura se colgaba ~1s)
volatile bool gTouchIrq = false;
void IRAM_ATTR touchIsr() { gTouchIrq = true; }
uint32_t lastRender = 0;
// proteccion del AMOLED: atenuado por inactividad
uint32_t lastInteract = 0;
uint8_t dimStage = 0;        // 0 awake, 1 dimmed (90s); 5min enters true screenOff
bool swallowGesture = false; // el toque que despierta no acciona nada
uint32_t holdStart = 0;     // pulsacion larga sobre el bicho
uint32_t confirmUntil = 0;  // dialogo "soltar?" activo hasta este millis
uint8_t choiceKind = 0;     // 0 none, 1 normal evolution, 2 farewell, 3 retire, 4 Jogress, 5 Pokemon branch picker
// Pokemon split-evolution picker. Transient only: no save-layout change. Four
// candidates per page keeps Eevee's eight branches readable on the 466px circle.
static int16_t evoPickOpts[MAX_EVO_OPTIONS];
static uint8_t evoPickCount = 0;
static uint8_t evoPickPage = 0;
static int16_t evoPickTarget = -1;
static bool evoPickConfirm = false;
uint32_t choiceUntil = 0;   // se cierra solo a este millis
int16_t tX0, tY0, tXl, tYl; // gesto en curso (inicio y ultima posicion)
uint32_t tStart = 0;
bool holdFired = false;

// v3.61.5: loop() snapshots millis() before touch handling, but a touch can
// update lastInteract a few milliseconds later. Unsigned subtraction of that
// "future" timestamp used to look like ~49 days of idle time and immediately
// forced screenOff. Use a signed delta (still safe across the normal millis()
// wrap for short intervals) and centralize screen power transitions.
static inline uint32_t safeElapsedMs(uint32_t now, uint32_t then) {
  int32_t d = (int32_t)(now - then);
  return d < 0 ? 0UL : (uint32_t)d;
}

static void setScreenOffState(bool off, uint32_t now) {
  if (screenOff == off) return;
  screenOff = off;
  pet.setScreenOff(off);
  audioSetScreenAwake(!off);

  // Never let an old CST9217 press leak across an off/on transition.
  gTouchIrq = false;
  wasPressed = false;
  trainingGesture = false;
  swallowGesture = false;

  if (!off) {
    lastInteract = now;
    invalidateHomePresent();
  }
}

void setup() {
  Serial.setRxBufferSize(8192);  // la transferencia a SD llega en bloques de 2 KB
  Serial.begin(115200);
  // CRITICO: sin esto, Serial.print BLOQUEA el juego cuando no hay un
  // monitor serie abierto en el host (el bufer TX del USB CDC se llena
  // y nadie lo vacia) -> con timeout 0 los mensajes se descartan
  Serial.setTxTimeoutMs(0);
  Serial.printf("TamaPoke fw v%s\n", FW_VERSION);
  bootReport();   // why the last run ended, and what it was doing
  loadLang();  // saved language; KO is the default on a fresh install
  Wire.begin(IIC_SDA, IIC_SCL);
  // CST9217 (tactil), AXP2101 (PMU) y PCF85063 (RTC) comparten este bus I2C.
  // Red de seguridad para PMU/RTC (SensorLib NO respeta este timeout en el
  // tactil; el cuelgue del tactil dormido se resuelve gateando por INT, ver
  // handleTouch).
  Wire.setTimeOut(50);
  // SensorLib reads touch bytes through Stream, which has its own timeout.
  Wire.setTimeout(20);

  // CRITICO: encender la alimentacion del panel (BLDO1=OLED VDD 3.3V) ANTES de
  // inicializar el display. Si el PMU se reseteo (drenaje total), este rail
  // queda OFF y la pantalla se ve negra aunque el resto de la placa funcione.
  pmuEnablePanel();

  // QSPI a 80MHz (por defecto 40): el flush del framebuffer es el cuello de
  // botella del fps (~56ms a 40MHz). Si el panel mostrara basura, bajar a 40M.
  if (!gfx->begin(80000000)) Serial.println("gfx->begin() fallo");
  applyLanguageFont();
  panel->setBrightness(180);

  touch.setPins(TP_RESET, TP_INT);
  bool touchOk = false;
  for (int i = 0; i < 3 && !touchOk; i++) {  // a veces falla al primer intento
    touchOk = touch.begin(Wire, 0x5A, IIC_SDA, IIC_SCL);
    if (!touchOk) delay(150);
  }
  if (!touchOk) Serial.println("CST9217 no detectado");
  // begin() deja el chip en modo comando (lee la identidad y no sale);
  // hace falta un reset por hardware para que vuelva a reportar toques
  touch.reset();
  touch.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
  touch.setMirrorXY(true, true);  // el panel esta montado girado 180 grados
  // INT activo-bajo: salta cuando hay datos. Gatea las lecturas I2C (ver loop)
  pinMode(TP_INT, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(TP_INT), touchIsr, FALLING);

  party.begin();
  extras.begin();   // Pet::newEgg() can consume an armed Shiny Charm safely
  pet.begin();
  sdBegin();
  party.beginStorage(sdReady);
  thumbs.load();

  // reloj real: aplica el tiempo que estuvo apagado
  rtcBegin();
  batBegin();
  pwrSetup();
  uint32_t e = rtcEpoch();
  if (e == 0) {
    rtcSetEpoch(1767225600UL);  // RTC virgen: semilla (la hora absoluta da igual,
    e = rtcEpoch();             // solo importan las diferencias)
    Serial.println("RTC sin hora: sembrado, sin progresion offline esta vez");
  }
  careSlots.begin(pet, e); // choose scalar OR snapshot before offline catch-up
  extras.syncObservedPet(pet);

  audioBegin();  // ES8311 + I2S + amplificador (suena un jingle de arranque)
  feedbackBegin(); // optional external haptic hook; stock 1.75-B has no onboard motor

  lastInteract = millis();
}

// carga/descarga el sprite de SD cuando cambia la especie
void ensureMon() {
  if (pet.speciesId == monFor && monShinyFor == pet.shiny && !sdDirty) return;
  sdDirty = false;
  monFor = pet.speciesId;
  monShinyFor = pet.shiny;
  mon.unload();
  pmd.unload();
  beh.x = beh.targetX = 233;
  beh.mode = 0;
  beh.until = 0;
  beh.faceRight = false;
  beh.stepAt = 0;
  // DEX_ENABLED is authoritative. Even if an older microSD still contains a
  // retired/temporarily-disabled p<ID>.bin, never render it from stale media.
  if (pet.speciesId >= 1 && pet.speciesId <= DEX_COUNT && speciesHasArt(pet.speciesId)) {
    pmd.load(pet.speciesId, pet.shiny);          // principal: PMD
    if (!pmd.loaded) mon.load(pet.speciesId, pet.shiny);  // respaldo: B/N
  }
}

static bool creatureHasArt(int16_t id) {
  return isDigimonId(id) || (id>=1 && id<=DEX_COUNT && speciesHasArt(id));
}

void loop() {
  uint32_t now = millis();
  feedbackUpdate();
  pet.update(now);

  // The link is pumped here rather than from the LAN screen, because it has to
  // keep running through the battle too: linkNowPoll() drains what the radio
  // parked on the WiFi task, and tick() is what resends a lost packet and gives
  // up on a peer that has gone quiet.
  if (lan.live()) {
    linkNowPoll();
    lan.tick(now);
  }

  // avisa con un sonido cuando el bicho pasa a estar listo para evolucionar
  // (incluye el caso de cumplir al despertar). canEvolveNow es false durmiendo.
  // v3.110.8: evolution readiness is visual only; no unsolicited audio.
  // One haptic event at the start of a transformation. The stock 1.75-B build
  // has no motor, so feedbackPulse() is a no-op unless an external haptic pin
  // is explicitly defined in a hardware fork.
  static bool wasTransforming = false;
  static bool transformWasJogress = false;
  static int16_t transformFromDex = -1;
  bool transforming = pet.evolving();
  if (transforming && !wasTransforming) {
    transformWasJogress = pet.evolvingJogress();
    transformFromDex = pet.prevSpeciesId;
    feedbackPulse(transformWasJogress ? 180 : 120);
  }
  if (!transforming && wasTransforming && isCreatureId(pet.speciesId)) {
    evolveResultFromDex = isCreatureId(transformFromDex) ? transformFromDex : pet.prevSpeciesId;
    evolveResultToDex = pet.speciesId;
    evolveResultJogress = transformWasJogress;
    evolveResultShiny = pet.shiny;
    evolveResultUntil = now + 3000UL;
  }
  wasTransforming = transforming;
  // aviso sombrio cuando el bicho esta a punto de escaparse por abandono
  // Neglect readiness is also visual only.

  // Finish timed sessions before accepting a press at the deadline.
  updateTrainingState(millis());
  handleTouch();
  audioSetTrainingActive(gameOpen || sackOpen || spdOpen || hpOpen);
  // Existing timed-result fallback. A fresh press has already had priority.
  now = millis();
  if (sackOpen && sackOverUntil && (int32_t)(now - sackOverUntil) >= 0) leaveSack();
  if (spdOpen && spdOverUntil && (int32_t)(now - spdOverUntil) >= 0) leaveSpeed();
  if (hpOpen && hpOverUntil && (int32_t)(now - hpOverUntil) >= 0) leaveVitality();
  if (!battleOpen) audioMusic(MUS_NONE); // no battle music in home/menus
  handleSerial();
  ensureMon();

  // Input handlers may call millis() after the loop's original timestamp was
  // captured. Refresh now so every later idle/power decision sees a time that
  // is not older than lastInteract. safeElapsedMs() below is the second guard.
  now = millis();

  if (!screenOff && (!eventResultUntil || (int32_t)(now - eventResultUntil) >= 0)) {
    const uint8_t notice = extras.takeCareRewardNotice();
    if (notice) {
      const char *message = "이전 미션 보상 지급";
      if (notice & CARE_REWARD_DAILY) {
        message = (notice & CARE_REWARD_LEGACY) ? "회복사탕 +1 · 이전 미션 보상 지급"
                                               : "오늘 첫 돌보기 · 회복사탕 +1";
      }
      snprintf(eventResultText, sizeof(eventResultText), "%s", message);
      eventResultUntil = now + 2300UL;
    }
  }

  // A sprite pack can arrive long after the card was mounted: the web installer
  // streams it over PUT into the FIRMWARE THAT IS ALREADY RUNNING. gRegionArt was
  // computed once in sdBegin(), so without this the region a player just spent ten
  // minutes downloading stayed greyed out reading NEEDS PACK until they rebooted --
  // indistinguishable, from the player's side, from the download having failed.
  // Quietly, because the host is still parsing this serial stream.
  if (sdArtDirty) {
    sdArtDirty = false;
    invalidateDigiSpriteCaches();
    sdScanRegionArt(false);
  }

  // A farewell or release just finished: the creature is waiting for a slot.
  // With room it simply joins; with a full party the player is taken straight
  // to the party screen to choose who it replaces, or to let it go.
  if (pet.endedKind != CER_NONE && !partyPick) {
    // party first, then the box; only a full box makes it your choice
    if (party.storageAdd(pet.endedMon)) {
      snprintf(partyBannerName, sizeof(partyBannerName), "%s",
               pet.endedMon.nick[0] ? pet.endedMon.nick : creatureName(pet.endedMon.dex));
      partyBannerUntil = now + 3500;
      pet.endedKind = CER_NONE;
      // Party arrival banner is visual only.
    } else if(party.storageWritable()) {
      partyPick = true;
      boxOpen=false;boxDetail=0;boxSel=0;
      partyOpen = true;
      menuOpen = false;
    }
  }

  // pulsacion corta del PWR: pantalla on/off
  static uint32_t lastPwr = 0;
  if (now - lastPwr > 250) {
    lastPwr = now;
    if (pwrShortPressed()) {
      // The side button is the only allowed wake source. While awake it still
      // acts as a convenient manual screen-off toggle.
      setScreenOffState(!screenOff, now);
    }
  }

  updateBrightness(now);

  // vuelca el autoguardado periodico SOLO con la pantalla atenuada/apagada o
  // durmiendo: la escritura a NVS congela ~1s ambos cores (caché de flash off),
  // y aqui no hay animacion que se corte ni dedo esperando respuesta. Con 90s
  // de inactividad la pantalla ya atenua, asi que se vuelca enseguida; el uso
  // activo persiste igual por los guardados de cada accion (comer/jugar/...).
  // A queued training result owns its own staggered persistence path below.
  // Do not let the generic idle/sleep saver flush pet + extras back-to-back and
  // accidentally recreate the flash-write burst this guard was added to avoid.
  bool idlePersist = screenOff || dimStage >= 1 || pet.sleeping;
  bool carePersist = pet.careSaveReady(now) && safeElapsedMs(now,lastInteract)>=350UL &&
                     !battleOpen && !gameOpen && !sackOpen && !spdOpen && !hpOpen;
  const bool trainingClosed = !gameOpen && !sackOpen && !spdOpen && !hpOpen;
  if (!trainingPersistPhase && pet.savePending() && trainingClosed && (idlePersist || carePersist)) {
    pet.flushSave();
  } else if (!trainingPersistPhase && extras.savePending() && trainingClosed && (idlePersist || carePersist)) {
    extras.flushPendingSave();
  }

  // Never block result-screen input with NVS writes. Wait for the result to
  // close, the closing finger to lift, and a short quiet interval; keep the
  // existing separate pet/extras commits and no writes during gameplay.
  bool trainingPersistSafe = trainingClosed && !wasPressed && !trainingGesture &&
                             safeElapsedMs(now,lastInteract) >= 250UL;
  if (trainingPersistSafe && trainingPersistPhase &&
      (int32_t)(now - trainingPersistAfter) >= 0) {
    if (trainingPersistPhase == 1) {
      if (pet.savePending()) pet.flushSave();
      trainingPersistPhase = 2;
      trainingPersistAfter = millis() + 160UL;
    } else {
      if (extras.savePending()) extras.flushPendingSave();
      trainingPersistPhase = 0;
      trainingPersistAfter = 0;
    }
    now = millis();
  }

  // anota la hora real cada 30 s (se persiste en cada save del juego)
  static uint32_t lastClock = 0;
  if (now - lastClock > 30000) {
    lastClock = now;
    uint32_t e = rtcEpoch();
    if (e) pet.lastSeenEpoch = e;
  }

  // Observe hatch/evolution for research and roll random events only while the
  // home is available. Pending events wait for the player to return.
  extras.observePet(pet);
  bool extrasCanEvent = !battleOpen && !pickOpen && !gymOpen &&
                        !partyOpen && !galleryOpen && !cardOpen && !playerOpen &&
                        !clockOpen && !kbOpen && !trainOpen && !gameOpen &&
                        !sackOpen && !spdOpen && !hpOpen && !bagOpen &&
                        !exploreOpen && !battleHubOpen && !bossOpen && !towerOpen && !rivalOpen &&
                        !menuOpen && !eventResultUntil && !eggChooseOpen && !digiDexOpen;
  bool wasExploring=extras.explorationActive()||extras.explorationReady();
  uint8_t oldCandy=extras.itemCount(XITEM_EXP);
  extras.update(pet, extrasCanEvent);
  if(wasExploring && !extras.explorationActive() && !extras.explorationReady()){
    snprintf(eventResultText,sizeof(eventResultText),"탐험 보상 지급 · 경험치사탕 +%u",(unsigned)(extras.itemCount(XITEM_EXP)-oldCandy));
    eventResultUntil=millis()+2300UL;
  }

  // v3.46: periodically verify the compact critical-progress guard even while
  // the device stays powered on. This catches an unexpected in-RAM rollback or
  // partial primary-save loss without waiting for the next reboot.
  static uint32_t lastProgressGuard = 0;
  if (now - lastProgressGuard > 600000UL) {
    lastProgressGuard = now;
    pet.verifyCriticalProgress();
  }

  // latido de salud cada 5 min (para el soak test; se descarta si no hay monitor)
  static uint32_t lastHealth = 0;
  if (now - lastHealth > 300000) {
    lastHealth = now;
    Serial.printf("HEALTH up=%lus heap=%u min=%u\n", (unsigned long)(now / 1000),
                  ESP.getFreeHeap(), ESP.getMinFreeHeap());
  }


  // v3.61.3 fixed-cadence scheduler -------------------------------------------
  // Do not "stabilize" by lowering FPS. Active games/battles retain the proven
  // 85 ms cadence (~11.8 fps) and normal animated UI retains 100 ms (10 fps).
  // The renderer optimizations below are responsible for meeting that budget.
  // If one exceptional frame overruns (e.g. an SD species load), schedule the
  // next frame immediately after it finishes -- no extra 20/28/36 ms penalty and
  // no skipped deadline. This avoids the deliberate frame drops introduced by
  // the v3.61.2 heavy-scene pacing while preserving touch responsiveness.
  bool activeAnimated = gameOpen || sackOpen || spdOpen || hpOpen || battleOpen ||
                        (wildOpen && isCreatureId(wildCandidate) &&
                         (wildRevealUntil || (!isDigimonId(wildCandidate) && galleryPmd.loaded))) ||
                        pet.evolving();
  const uint32_t targetFrameMs = activeAnimated ? 85UL : 100UL;
  static uint32_t nextFrameAt = 0;

  uint32_t sinceInput = safeElapsedMs(now, lastInteract);
  bool inputNeedsFrame = (lastInteract != 0 && lastInteract > lastRender &&
                          sinceInput < 120UL);
  if (inputNeedsFrame && (int32_t)(nextFrameAt - now) > 8) nextFrameAt = now;

  // When the AMOLED is explicitly off there is nothing to present. Keep game
  // time/events/saves running, but do zero Canvas->panel transfers until the
  // physical side button wakes it. This saves power without lowering a single
  // visible-frame cadence: 85/100 ms remain unchanged whenever the screen is on.
  if (screenOff) {
    nextFrameAt = 0;
  } else if (nextFrameAt == 0 || (int32_t)(now - nextFrameAt) >= 0) {
    uint32_t frameStart = millis();
    lastRender = frameStart;
    render();
    uint32_t frameDone = millis();
#if TAMAPOKE_FRAME_DIAG
    uint32_t frameMs = frameDone - frameStart;
#endif

    // Start-to-start cadence. Never add a recovery delay after an overrun; the
    // completed Canvas is already tear-safe. If rendering took longer than the
    // budget, the next loop is immediately eligible rather than dropping a frame.
    uint32_t deadline = frameStart + targetFrameMs;
    nextFrameAt = ((int32_t)(deadline - frameDone) > 0) ? deadline : frameDone;

#if TAMAPOKE_FRAME_DIAG
    // Optional soak diagnostics. Disabled in release builds because a USB CDC
    // printf at the wrong moment can itself become the slow frame being measured.
    static uint32_t lastSlowFrameLog = 0;
    static uint32_t frames10s = 0, overruns10s = 0, sumFrame10s = 0, maxFrame10s = 0;
    frames10s++; sumFrame10s += frameMs; if (frameMs > maxFrame10s) maxFrame10s = frameMs;
    if (frameMs > targetFrameMs) overruns10s++;
    if (frameMs > 120UL && frameDone - lastSlowFrameLog > 5000UL) {
      lastSlowFrameLog = frameDone;
      Serial.printf("RENDER slow=%lums target=%lums heap=%u psram=%u\n",
                    (unsigned long)frameMs, (unsigned long)targetFrameMs,
                    (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());
    }
    static uint32_t lastFrameStats = 0;
    if (frameDone - lastFrameStats >= 10000UL) {
      uint32_t avg = frames10s ? sumFrame10s / frames10s : 0;
      uint8_t fscr = uiCurrentScreen();
      Serial.printf("FRAME10S screen=%s n=%lu avg=%lums max=%lums over=%lu target=%lums\n",
                    fscr < SCR_COUNT ? SCREEN_NAME[fscr] : "?",
                    (unsigned long)frames10s, (unsigned long)avg,
                    (unsigned long)maxFrame10s, (unsigned long)overruns10s,
                    (unsigned long)targetFrameMs);
      frames10s = overruns10s = sumFrame10s = maxFrame10s = 0;
      lastFrameStats = frameDone;
    }
#endif
  }

}

// brillo segun sueno + inactividad (proteccion del AMOLED)
void updateBrightness(uint32_t now) {
  // Visible pet animations keep an already-awake panel from timing out, but
  // v3.61.5 never lets them wake a screenOff panel by themselves.
  if (!screenOff && (pet.evolving() || pet.ceremony || pet.eating() || pet.showHeart())) {
    lastInteract = now;
  }
  // Never interpret a touch timestamp written a few milliseconds after the
  // caller's old loop timestamp as billions of milliseconds of inactivity.
  uint32_t idle = safeElapsedMs(now, lastInteract);

  // v3.61.5: after five minutes without interaction, enter the same true
  // screen-off state as the side button. The display is not merely dimmed: it
  // stops receiving frame transfers, the PA is muted, and touch cannot wake it.
  // Only the physical AXP2101 side button returns from this state.
  if (!screenOff && idle > 300000UL) {
    setScreenOffState(true, now);
  }

  // Player-requested rest used to force brightness down to 25 immediately,
  // which made the wake/light control and the rest of the interface difficult
  // to see. Rest now changes only the pet state; it does not darken the panel.
  // While the pet is visibly resting we also suppress idle dimming so the
  // interface remains readable. Explicit screen-off still turns the panel off.
  dimStage = pet.sleeping ? 0 : ((idle > 300000) ? 2 : (idle > 90000) ? 1 : 0);
  uint8_t target = usbPresent() ? 180 : 145;
  if (dimStage == 1) target = 60;
  else if (dimStage == 2) target = 8;
  if (screenOff) target = 0;
  static uint8_t current = 255;
  if (target != current) {
    current = target;
    panel->setBrightness(target);
  }
}

// ---------- consola serie (provision de SD + depuracion) ----------

void handleSerial() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;
  if (sdSerialCommand(line)) return;

  if (line.startsWith("DIGI START ")) {
    digiPet.start((uint8_t)line.substring(11).toInt());
    Serial.printf("DIGI %s Ver.%u Lv.%u\n", digiPet.species().name, digiPet.version, digiPet.level());
    Serial.println("DONE");
  } else if (line.startsWith("DIGI TRAIN ")) {
    String a=line.substring(11); a.toUpperCase();
    DigiTrain k=a=="DEF"?DIGI_DEF:a=="SPE"?DIGI_SPE:a=="HP"?DIGI_HP:DIGI_ATK;
    digiPet.train(k);
    Serial.printf("DIGI TRAIN %u/%u/%u/%u\n",digiPet.training[0],digiPet.training[1],digiPet.training[2],digiPet.training[3]);
    Serial.println("DONE");
  } else if (line == "DIGI EVOLVE") {
    bool ok=digiPet.evolve();
    Serial.printf("DIGI %s %s Lv.%u\n",ok?"EVOLVED":"WAIT",digiPet.species().name,digiPet.level());
    Serial.println("DONE");
  } else if (line == "DIGI JOGRESS") {
    bool ok=digiPet.jogress();
    Serial.printf("DIGI %s %s Lv.%u\n",ok?"JOGRESSED":"WAIT",digiPet.species().name,digiPet.level());
    Serial.println("DONE");
  } else if (line == "DIGI STATS") {
    Serial.printf("DIGI Ver.%u %s stage=%u Lv.%u canEvo=%d\n",digiPet.version,digiPet.species().name,digiPet.species().stage,digiPet.level(),digiPet.canEvolve());
    Serial.printf("type=%s/%s moves=%s,%s,%s,%s\n",typeName(digiPet.type1()),digiPet.type2()==T_NONE?"-":typeName(digiPet.type2()),MOVE_TBL[digiPet.moves[0]].name,MOVE_TBL[digiPet.moves[1]].name,MOVE_TBL[digiPet.moves[2]].name,MOVE_TBL[digiPet.moves[3]].name);
    Serial.printf("stat=%u/%u/%u/%u iv=%u/%u/%u/%u train=%u/%u/%u/%u shinyCandy=BLOCKED\n",
      digiPet.stat(DIGI_ATK),digiPet.stat(DIGI_DEF),digiPet.stat(DIGI_SPE),digiPet.stat(DIGI_HP),
      digiPet.iv[0],digiPet.iv[1],digiPet.iv[2],digiPet.iv[3],digiPet.training[0],digiPet.training[1],digiPet.training[2],digiPet.training[3]);
    Serial.println("DONE");
  } else if (line == "HATCH") {
    pet.eggTap(); pet.eggTap(); pet.eggTap();
    Serial.println("DONE");
  } else if (line.startsWith("SPEC ")) {
    int n = line.substring(5).toInt();
    if (n >= 1 && n <= DEX_COUNT) {
      pet.prevSpeciesId = pet.speciesId;
      pet.speciesId = n;
      Serial.printf("especie #%d %s\n", n, DEX_TBL[n].name);
    }
    Serial.println("DONE");
  } else if (line.startsWith("LVL ")) {
    // level() is 1 + age/rate, so the age for level N is (N-1) rates -- this
    // used to set N and hand back N+1, which is a poor thing for a command
    // named LVL to do when it is what every balance check is anchored on.
    long want = line.substring(4).toInt();
    if (want < 1) want = 1;
    if (want > MAX_LEVEL) want = MAX_LEVEL;
    pet.ageMinutes = (uint32_t)(want - 1) * MINUTES_PER_LEVEL;
    pet.levelMinutes = pet.ageMinutes;
    pet.sleepLevelRemainder = 0;
    pet.saveNow();
    Serial.printf("lvl=%u\n", pet.level());
  } else if (line.startsWith("MISS ")) {
    // MISS <n>: sets the care mistakes -- "descuidos", the desc= on STATS.
    // Each one pushes every evolution threshold up a level, so a creature that
    // was neglected early evolves late; MISS 0 forgives that. Its sibling
    // commands are IV, TR and LVL.
    long m = line.substring(5).toInt();
    if (m < 0) m = 0;
    if (m > MAX_LEVEL) m = MAX_LEVEL;
    pet.careMistakes = (uint8_t)m;
    pet.saveNow();
    Serial.printf("desc=%u\n", pet.careMistakes);
  } else if (line.startsWith("TR ")) {
    // TR <atk> <def> <spe>: sets the TRAINING (this game's EVs), for testing a
    // fully-raised creature without playing the minigames for an hour. Each is
    // clamped to trMaxFor(iv), the same IV-bound ceiling the games enforce, so
    // this cannot produce a creature the player could not have raised.
    int v[3] = { 0, 0, 0 };
    int n = sscanf(line.c_str() + 3, "%d %d %d", &v[0], &v[1], &v[2]);
    if (n >= 1) {
      int a = v[0], d = (n >= 2) ? v[1] : v[0], e = (n >= 3) ? v[2] : v[0];
      pet.trAtk = (uint8_t)(a < 0 ? 0 : (a > pet.trMaxAtk() ? pet.trMaxAtk() : a));
      pet.trDef = (uint8_t)(d < 0 ? 0 : (d > pet.trMaxDef() ? pet.trMaxDef() : d));
      pet.trSpe = (uint8_t)(e < 0 ? 0 : (e > pet.trMaxSpe() ? pet.trMaxSpe() : e));
      pet.saveNow();
    }
    Serial.printf("tr=%u/%u/%u topes=%u/%u/%u\n", pet.trAtk, pet.trDef, pet.trSpe,
                  pet.trMaxAtk(), pet.trMaxDef(), pet.trMaxSpe());
  } else if (line.startsWith("IV ")) {
    // IV <fue> <def> <vel> <vit>: fija los valores individuales (pruebas).
    // Con "IV 31 31 31 31" se ve el techo; con "IV 8 8 8 8" el suelo.
    int v[4] = { 16, 16, 16, 16 };
    int n = sscanf(line.c_str() + 3, "%d %d %d %d", &v[0], &v[1], &v[2], &v[3]);
    if (n >= 1) {
      for (int i = 0; i < 4; i++) v[i] = v[i] < 0 ? 0 : (v[i] > 31 ? 31 : v[i]);
      pet.ivAtk = v[0];
      pet.ivDef = (n >= 2) ? v[1] : v[0];
      pet.ivSpe = (n >= 3) ? v[2] : v[0];
      pet.ivHp = (n >= 4) ? v[3] : v[0];
      if (pet.trAtk > pet.trMaxAtk()) pet.trAtk = pet.trMaxAtk();
      if (pet.trDef > pet.trMaxDef()) pet.trDef = pet.trMaxDef();
      if (pet.trSpe > pet.trMaxSpe()) pet.trSpe = pet.trMaxSpe();
    }
    pet.saveNow();   // IV used to change RAM only and never write
    Serial.printf("iv=%u/%u/%u/%u topes=%u/%u/%u\n", pet.ivAtk, pet.ivDef,
                  pet.ivSpe, pet.ivHp, pet.trMaxAtk(), pet.trMaxDef(), pet.trMaxSpe());
    Serial.println("DONE");
  } else if (line.startsWith("TIME ")) {
    uint32_t e = (uint32_t)line.substring(5).toInt();
    rtcSetEpoch(e);
    pet.setClock(e);
    Serial.printf("rtc=%u\n", rtcEpoch());
    Serial.println("DONE");
  } else if (line.startsWith("RTCSET ")) {  // solo RTC (simular apagados en pruebas)
    rtcSetEpoch((uint32_t)line.substring(7).toInt());
    Serial.printf("rtc=%u\n", rtcEpoch());
    Serial.println("DONE");
  } else if (line == "TIME") {
    Serial.printf("rtc=%u\n", rtcEpoch());
    Serial.println("DONE");
  } else if (line == "SAVECHK") {
    Serial.printf("save tr=%u/%u/%u badges=%u hard=%u region=%u\n",
                  pet.trAtk, pet.trDef, pet.trSpe,
                  pet.badgeCount(false), pet.badgeCount(true), pet.region);
    Serial.println("DONE");
  } else if (line == "GAL") {
    galleryOpen = !galleryOpen;
    galleryDetail = 0;
    galleryDirty = true;
    if (!galleryOpen) galleryPmd.unload();
    Serial.println("DONE");
  } else if (line == "EGGS") {
    // simula 20 tiradas de huevo (no cambia el estado del juego)
    for (int i = 0; i < 20; i++) {
      int16_t d = pet.pickEggSpecies(false);
      Serial.printf("%d:%s(r%u) ", d, DEX_TBL[d].name, DEX_TBL[d].rarity);
    }
    Serial.println();
    Serial.println("DONE");
  } else if (line.startsWith("EGG ")) {
    // EGG <dex> [shiny]: hatch a chosen species right now. The legendary and
    // shiny IV guarantees only apply at hatch time, so this is the only way to
    // exercise them on hardware (SHINY below just toggles the flag afterwards).
    int dex = 0, sh = 0;
    int n = sscanf(line.c_str() + 4, "%d %d", &dex, &sh);
    if (n >= 1 && dex >= 1 && dex <= DEX_COUNT) {
      pet.dbgHatchAs(dex, sh != 0);
      Serial.printf("%s%s iv=%u/%u/%u/%u\n", DEX_TBL[dex].name,
                    pet.shiny ? " *SHINY*" : "", pet.ivAtk, pet.ivDef,
                    pet.ivSpe, pet.ivHp);
    }
    Serial.println("DONE");
  } else if (line.startsWith("BATTLE")) {
    // BATTLE <dex> [level] -- the only way in until the trainer roster exists
    int dex = 0, lvl = 0;
    int n = sscanf(line.c_str() + 6, "%d %d", &dex, &lvl);
    if (n >= 1 && dex >= 1 && dex <= DEX_COUNT) {
      startBattle(dex, EnemyBalance::clampLevel(lvl > 0 ? lvl : pet.level()));
      Serial.printf("battle vs %s Lv.%u\n", DEX_TBL[dex].name, btlFoe.level);
    } else {
      Serial.println("uso: BATTLE <dex> [nivel]");
    }
    Serial.println("DONE");
  } else if (line == "SHINY") {  // alterna shiny del actual (pruebas)
    pet.shiny = !pet.shiny;
    Serial.printf("shiny=%d\n", pet.shiny);
    Serial.println("DONE");
  } else if (line.startsWith("NICK ")) {
    pet.rename(line.substring(5).c_str());
    Serial.printf("nick=%s\n", pet.nick);
    Serial.println("DONE");
  } else if (line == "CAREDAY") {  // simula un dia nuevo cuidado (pruebas)
    pet.setClock(pet.lastSeenEpoch + 86400);
    pet.caress();
    Serial.printf("streak=%u bond=%u medals=0x%X\n", pet.streak, pet.bond, pet.medals);
    Serial.println("DONE");
  } else if (line == "BYE") {
    pet.startFarewell();
    Serial.println("DONE");
  } else if (line == "RUN") {
    pet.startRunaway();
    Serial.println("DONE");
  } else if (line == "BEEP") {
    sfxPlay(SFX_HATCH);  // prueba de audio
    Serial.println("DONE");
  } else if (line == "ABANDON") {
    pet.dbgRunawayReady();  // fuerza el estado "lista para escaparse" (test del boton)
    Serial.println("DONE");
  } else if (line == "EXPORT") {
    // Prints the whole save as a block of IMPORT commands. Pasting that block
    // back is the restore -- there is no separate format to get wrong, and no
    // single 2000-character line for a terminal to mangle.
    pet.flushSave(); extras.flushPendingSave();
    static uint8_t buf[SAVE_SERIAL_CAP];
    size_t n = saveExport(buf, sizeof(buf));
    if (!n) { Serial.println("EXPORT FAIL"); return; }
    Serial.printf("# TamaPoke save, %u bytes. Paste this whole block back.\n",
                  (unsigned)n);
    for (size_t i = 0; i < n; i += 48) {
      Serial.print("IMPORT ");
      for (size_t j = i; j < i + 48 && j < n; j++) Serial.printf("%02X", buf[j]);
      Serial.println();
    }
    Serial.println("IMPORT");        // the empty one commits
  } else if (line.startsWith("IMPORT")) {
    // IMPORT <hex>   append a chunk
    // IMPORT         commit what has been appended
    static uint8_t in[SAVE_SERIAL_CAP];
    static size_t inN = 0;
    String hex = line.substring(6);
    hex.trim();
    if (hex.length()) {
      if (hex.length() & 1) { Serial.println("IMPORT ODD"); inN = 0; return; }
      for (size_t i = 0; i + 1 < (size_t)hex.length(); i += 2) {
        if (inN >= sizeof(in)) { Serial.println("IMPORT FULL"); inN = 0; return; }
        auto nyb = [](char c) -> int {
          if (c >= '0' && c <= '9') return c - '0';
          if (c >= 'A' && c <= 'F') return c - 'A' + 10;
          if (c >= 'a' && c <= 'f') return c - 'a' + 10;
          return -1;
        };
        const char *hs = hex.c_str();
        int hi = nyb(hs[i]), lo = nyb(hs[i + 1]);
        if (hi < 0 || lo < 0) { Serial.println("IMPORT BAD"); inN = 0; return; }
        in[inN++] = (uint8_t)((hi << 4) | lo);
      }
      return;                        // silent while collecting
    }
    if (!inN) { Serial.println("IMPORT EMPTY"); return; }
    bool ok = saveImport(in, inN);
    Serial.println(ok ? "IMPORT OK" : "IMPORT REJECTED");
    inN = 0;
    if (ok) { Serial.println("DONE"); delay(100); ESP.restart(); }
  } else if (line == "WIPE") {
    if(party.storageReady()||!party.storageWritable()){Serial.println("WIPE BLOCKED: back up SD archive first");return;}
    pet.factoryReset();     // borra NVS y reinicia -> partida nueva (eleccion de inicial)
    Serial.println("DONE");
    delay(100);
    ESP.restart();
  } else if (line.startsWith("PARTY")) {
    // PARTY          list the party
    // PARTY <dex>    bank a level-50 specimen (fills slots up for testing)
    // PARTY CLEAR    empty it
    String arg = line.substring(5);
    arg.trim();
    if (arg == "CLEAR") {
      for (int i = 0; i < PARTY_SLOTS; i++) party.releaseAt(i);
    } else if (arg.length()) {
      int d = arg.toInt();
      if (d >= 1 && d <= DEX_COUNT) {
        PartyMon m;
        m.dex = d;
        m.level = 50;
        m.ivAtk = m.ivDef = m.ivSpe = m.ivHp = 20;
        m.trAtk = m.trDef = m.trSpe = 50;
        Serial.println(party.add(m) ? "added" : "party full");
      }
    }
    Serial.printf("party %u/%u:", party.count(), PARTY_SLOTS);
    for (int i = 0; i < PARTY_SLOTS; i++) {
      const PartyMon &m = party.slots[i];
      if (m.empty()) Serial.print(" -");
      else Serial.printf(" %s%s(nv%u)", creatureName(m.dex), m.shiny ? "*" : "", m.level);
    }
    Serial.println();
    Serial.println("DONE");
  } else if (line == "REG") {
    Serial.printf("pokedex %u/%u:", pet.registeredCount(), regionDexCount(REGION_ALL));
    for (int i = 1; i <= DEX_COUNT; i++)
      if (pet.isRegistered(i)) Serial.printf(" %d", i);
    Serial.println();
    Serial.println("DONE");
  } else if (line == "HEALTH") {
    Serial.printf("up=%lus heap=%u min=%u sd=%d mon=%d\n",
                  (unsigned long)(millis() / 1000), ESP.getFreeHeap(),
                  ESP.getMinFreeHeap(), sdReady, pmd.loaded || mon.loaded);
    // PSRAM is where the sprites and the framebuffer live, so a memory problem
    // shows up here long before it shows up in the heap figure above.
    Serial.printf("psram=%u screen=%s btlspr=%d/%d\n", (unsigned)ESP.getFreePsram(),
                  SCREEN_NAME[uiCurrentScreen() % SCR_COUNT],
                  btlPmd[0].loaded ? 1 : 0, btlPmd[1].loaded ? 1 : 0);
    Serial.println("DONE");
  } else if (line == "BAT") {
    Serial.printf("pmu=%d battery=%d gauge=%d vbat=%umV vbus_in=%d vbus_good=%d vbus=%umV vsys=%umV charging=%d discharging=%d chg=%s temp=%.1fC\n",
                  pmuReady(), batConnected(), batPercent(), batVoltageMv(),
                  usbPresent(), vbusGood(), vbusVoltageMv(), systemVoltageMv(),
                  batCharging(), batDischarging(), batChargerStatusText(),
                  pmuTemperatureC());
    Serial.println("source=Waveshare AXP2101 official telemetry API");
    Serial.println("DONE");
  } else if (line == "STATS") {
    Serial.printf("spec=%d nv=%u com=%u fel=%u ene=%u lim=%u desc=%u sd=%d mon=%d bat=%d mv=%u usb=%d rtc=%u\n",
                  pet.speciesId, pet.level(), pet.fullness, pet.joy, pet.energy,
                  pet.hygiene, pet.careMistakes, sdReady, mon.loaded,
                  batPercent(), batVoltageMv(), usbPresent(), rtcEpoch());
    Serial.printf("peso=%u fue=%u def=%u vel=%u vit=%u baya=%d\n",
                  pet.weight, pet.atkStat(), pet.defStat(), pet.speStat(),
                  pet.vitStat(), pet.berryKnown);
    Serial.printf("iv=%u/%u/%u/%u tr=%u/%u/%u topes=%u/%u/%u\n",
                  pet.ivAtk, pet.ivDef, pet.ivSpe, pet.ivHp,
                  pet.trAtk, pet.trDef, pet.trSpe,
                  pet.trMaxAtk(), pet.trMaxDef(), pet.trMaxSpe());
    Serial.printf("shiny=%d streak=%u/%u bond=%u medals=0x%X(%u) nick=%s\n",
                  pet.shiny, pet.streak, pet.bestStreak, pet.bond, pet.medals,
                  pet.totalMedals, pet.nick);
    Serial.println("DONE");
  }
}

// ---------- entrada tactil ----------

bool inPetZone(int16_t x, int16_t y) {
  return x > 110 && x < 356 && y > 95 && y < 310;
}

// el toque se resuelve al LEVANTAR el dedo para distinguir tap de deslizar
void handleTouch() {
  static uint32_t lastPoll = 0;
  if (millis() - lastPoll < 12) return;  // v3.108.1: ~83 Hz while active for lower touch latency
  lastPoll = millis();

  // v3.61.5 power-save rule: a dark screen can ONLY be woken by the physical
  // AXP2101 side button. Touch IRQs are drained so the controller does not leave
  // INT latched low, but they never change screenOff/lastInteract and can never
  // trigger a UI action. This also prevents a stale touch from firing just after
  // the physical button wakes the panel.
  if (screenOff) {
    if (gTouchIrq) {
      gTouchIrq = false;
      int16_t dx, dy;
      (void)touch.getPoint(&dx, &dy, 1);
    }
    wasPressed = false;
    trainingGesture = false;
    swallowGesture = false;
    return;
  }

  // solo tocamos el bus si el chip aviso por INT o si el dedo sigue abajo (hay
  // que detectar el levantamiento). Leer el CST9217 dormido se colgaba ~1s y
  // congelaba el loop entero; SensorLib no respeta el timeout de Wire.
  if (!gTouchIrq && !wasPressed) return;
  gTouchIrq = false;
  int16_t x, y;
  bool pressed = touch.getPoint(&x, &y, 1) > 0;

  // v3.108.1: resolve normal UI release on the first confirmed no-touch sample.
  // The v3.108.0 second-poll release debounce added a visible 20-40 ms delay on
  // this panel. Swipe/hold separation is still handled by the gesture thresholds.

  // All four trainers use the same press-down path. A result press is handled
  // BEFORE scoring/coordinates, including the punching bag's former dead zone.
  // Latch the gesture until release even if the trainer closes in this call.
  if (gameOpen || sackOpen || spdOpen || hpOpen || trainingGesture) {
    if (pressed && !wasPressed && !trainingGesture) {
      trainingGesture = true;
      lastInteract = millis();
      audioUiGestureStart(); // suppress extra click when a semantic training cue is requested
      if (gameOpen && gameOverUntil) leaveGame();
      else if (sackOpen && sackOverUntil) leaveSack();
      else if (spdOpen && spdOverUntil) leaveSpeed();
      else if (hpOpen && hpOverUntil) leaveVitality();
      else if (gameOpen) gameTap(x, y);
      else if (spdOpen) spdTap(x, y);
      else if (hpOpen) vitalityTap(x, y);
      else if (sackOpen) {
        if (y < 72) leaveSack();
        else sackTap();
      }
      audioTrainingPress();
    }
    wasPressed = pressed;
    if (!pressed) {
      trainingGesture = false;
      lastInteract = millis();
    }
    return;
  }

  if (pressed && !wasPressed) {  // empieza el gesto
    tX0 = tXl = x;
    tY0 = tYl = y;
    tStart = millis();
    holdFired = false;
    swallowGesture = (dimStage > 0);  // dimmed panel: first touch only restores brightness
    // UI chirps are intentionally deferred until finger-up/action completion.
    // Some actions save to NVS; queuing a short beep here could lose it while
    // flash/cache work temporarily stalls the audio task.
    lastInteract = millis();
  } else if (pressed) {  // sigue apoyado
    tXl = x;
    tYl = y;
    // pulsacion larga sin moverse sobre el bicho -> dialogo de soltar
    //
    // Gated on the MAIN screen, not on a hand-maintained list of screens to
    // exclude. That list had gallery/card/keyboard/clock on it and nothing
    // else, so the hold still fired on the party, box, gym, battle, player and
    // menu screens -- every one of which draws something inside inPetZone.
    // On the party screen it was genuinely dangerous: the grid overlaps the
    // zone, so holding a party slot opened "release the live pet?", and that
    // dialog's YES box sits on top of party slot 4. Hold a slot, tap where you
    // think a creature is, lose the creature you are actually raising.
    // One question with one answer, so a new screen cannot be forgotten.
    if (!holdFired && !swallowGesture && uiCurrentScreen() == SCR_MAIN && millis() - tStart > 3000 &&
        abs(tXl - tX0) < 30 && abs(tYl - tY0) < 30 && inPetZone(tX0, tY0) &&
        !pet.isEgg() && !confirmUntil && !pet.ceremony) {
      confirmUntil = millis() + 10000;
      holdFired = true;
    }
  } else if (wasPressed) {  // levanta el dedo: resolver gesto
    lastInteract = millis();
    int dx = tXl - tX0, dy = tYl - tY0;
    uint32_t dt = millis() - tStart;
    if (!holdFired && !swallowGesture) {
      if (abs(dx) > 80 && abs(dy) < 70 && dt < 800) onSwipe(dx > 0 ? 1 : -1);
      else if (abs(dy) > 80 && abs(dx) < 70 && dt < 800) onSwipeV(dy > 0 ? 1 : -1);
      else if (dt < 1500 && abs(dx) < 40 && abs(dy) < 40) {
        // One common tactile feedback path for every normal UI tap. Suppress
        // legacy per-screen TAP requests during the action, then chirp exactly
        // once after it has completed (including NVS-writing rest/wake actions).
        audioUiGestureStart();
        onTap(tX0, tY0);
        audioUiPress();
      }
    }
  }
  wasPressed = pressed;
}

// deslizar vertical: abre/cierra la ficha del bicho

void openClock();  // prototipo

void onSwipeV(int dir) {
  if(eggChooseOpen){if(!eggCategoryOpen){eggCategoryOpen=true;rpickPage=0;}else eggChooseOpen=false;return;}
  if (choiceKind) return;  // confirmation dialogs are modal: swipes must not page/close behind them
  if (pet.awaitingStarter()) return;  // bloqueado durante la eleccion de inicial
  if (uiCurrentScreen() == SCR_DEXPICK || uiCurrentScreen() == SCR_GYMPICK)
    return;                 // on the chooser, vertical does nothing: pick a row
  if (battleOpen) return;   // no swiping out of a fight
  if (pickOpen) { returnFromPicker(); return; }
  if (menuOpen) { menuOpen = false; return; }   // any swipe closes the menu
  if (digiDexOpen) { if(digiDexDetail>=0)digiDexDetail=-1;else if(digiDexChooser==3)digiDexChooser=0;else if(digiDexChooser==2)digiDexChooser=1;else if(!digiDexChooser)digiDexChooser=1;else {digiDexOpen=false;} return; }
  if (bagOpen) { if(bagCompactChoice){bagCompactChoice=0;return;} bagOpen = false; tmPendingType = T_NONE; tmPendingMove = 0; return; }
  if (exploreOpen) { backExplore(); return; }
  if (bossOpen) { bossOpen = false; openBattleHub(true); return; }
  if (towerOpen) { towerOpen = false; openBattleHub(true); return; }
  if (rivalOpen) { rivalOpen = false; openBattleHub(true); return; }
  if (wildOpen) { if(wildScopeMode){wildScopeMode=0;return;} galleryPmd.unload(); wildOpen = false; openBattleHub(); return; }
  if (battleHubOpen) { backBattleHub(); return; }
  if (lanOpen) { lanLeave(); lanOpen = false; openBattleHub(); return; }
  if (gymOpen) {
    // Same gesture as the Pokedex: vertical changes region, horizontal pages.
    gymRegion = (uint8_t)((gymRegion + (dir > 0 ? 1 : GYM_REGIONS - 1)) % GYM_REGIONS);
    gymPage = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  if (playerOpen) { playerOpen = false; return; }
  if (trainOpen) { trainOpen = false; return; }
  if (movePickOpen) { movePickOpen = false; return; }
  if (boxOpen) { boxOpen = false; boxSel = 0; boxDetail=0; boxSwapFrom=0; releaseConfirm=false; return; }   // vertical backs out
  if (partyOpen) {
    if (partyDetail) { partyDetail = 0; return; }
    if (partyPick) { partyPick = false; pet.endedKind = CER_NONE; }
    partyOpen = false;
    return;
  }
  // Either minigame exits on a swipe. A swipe cannot be confused with a ball
  // hit -- the gesture resolver separates them -- which the header tap no
  // longer can now that the ball is hittable up there.
  if (gameOpen) { leaveGame(); return; }
  if (sackOpen) { leaveSack(); return; }
  if (spdOpen) { leaveSpeed(); return; }
  if (hpOpen) { leaveVitality(); return; }
  if (galleryOpen) {
    if(galleryFilterOpen){galleryFilterOpen=false;galleryDirty=true;return;}
    if (galleryDetail) { galleryDetail = 0; galleryPmd.unload(); galleryDirty = true; return; }
    galleryRegion = (uint8_t)((galleryRegion + (dir > 0 ? 1 : GAL_REGIONS - 1)) % GAL_REGIONS);
    galleryPage = 0;
    galleryDirty = true;
    sfxPlay(SFX_TAP);
    return;
  }
  if (kbOpen || pet.ceremony) return;
  if (clockOpen) { clockOpen = false; return; }
  if (cardOpen) {
    if (dir < 0) cardOpen = false;  // arriba cierra la ficha
    return;
  }
  // Swipe down is the PLAYER card, up is the creature's. The clock lost this
  // gesture on purpose -- the menu's SETTINGS row already opens it, and the
  // player card is the thing you reach for far more often.
  if (dir > 0) {
    if (!confirmUntil && !feedMenuUntil) playerOpen = true;
  } else if (!pet.isEgg() && !confirmUntil && !feedMenuUntil) {
    cardOpen = true;                // deslizar arriba: ficha
    cardPage = 0;
  }
}

// party screen: pick a slot (when a newcomer is waiting) or just leave
// A banked creature's sheet: its moves above all, since typing alone does not
// tell you whether that Lapras still has ICE BEAM -- and in hard mode that is
// what decides the fight.
// The detail sheet, shared by the party and the box so the two cannot drift.
// `fromBox` picks which action the LEFT button offers; the right one is always
// RELEASE, which is irreversible and therefore always asks first.
static void drawMonLockBadge(bool locked) {
  const int cx = 358, cy = 58;
  uint16_t bg = locked ? UI_BAR_WARN : UI_TRACK;
  gfx->fillCircle(cx, cy, 19, bg);
  gfx->drawCircle(cx, cy, 19, UI_INK);
  uint16_t col = locked ? UI_INK : UI_WHITE;
  // compact padlock: shackle + body, readable at 1.75 inches without font glyphs.
  gfx->drawCircle(cx, cy - 5, 7, col);
  gfx->fillRect(cx - 9, cy - 4, 18, 14, bg);
  gfx->drawRoundRect(cx - 10, cy - 3, 20, 16, 4, col);
  gfx->fillCircle(cx, cy + 4, 2, col);
}

static bool monLockHit(int16_t x, int16_t y) {
  int dx = x - 358, dy = y - 58;
  return dx * dx + dy * dy <= 26 * 26;
}

void renderMonSheet(const PartyMon &m, bool fromBox) {
  char head[48], ty[32], sub[64];
  snprintf(head, sizeof(head), "%s%s Lv.%u", m.shiny ? "*" : "",
           m.nick[0] ? m.nick : creatureName(m.dex), (unsigned)m.level);
  uint8_t t1=creatureType1(m.dex),t2=creatureType2(m.dex);
  if (t2 == T_NONE) snprintf(ty, sizeof(ty), "%s", localizedTypeName(t1));
  else snprintf(ty, sizeof(ty), "%s/%s", localizedTypeName(t1), localizedTypeName(t2));
  snprintf(sub,sizeof(sub),"%s",ty);
  uiGamePageBase(head, nullptr, m.locked() ? UI_BAR_WARN : C565(0x62,0x8f,0xdc));
  drawInfoTypePair(t1,t2,CX,55);
  drawMonLockBadge(m.locked());
  if(fromBox){gfx->fillRoundRect(90,41,64,34,8,m.favorite()?UI_BAR_WARN:UI_WHITE);uiDrawCenteredFit("즐겨찾기",122,51,60,1,1);}

  for (int i = 0; i < MOVE_SLOTS; i++)
    drawMoveRow(78 + i * 52, m.moves[i], false, m.dex);

  char st[40];
  snprintf(st, sizeof(st), "ATK %u  DEF %u  SPD %u  HP %u",
           party.atkOf(m), party.defOf(m), party.speOf(m), party.vitOf(m));
  gfx->setTextColor(UI_INK);
  uiSetTextSize(1);
  uiSetCursor(CX - uiTextHalfWidth(st, 1), 300);
  gfx->print(st);

  uint8_t pmPers = personalityIdFor(m.dex, m.ivAtk, m.ivDef, m.ivSpe, m.ivHp);
  char pmPs[64];
  snprintf(pmPs, sizeof(pmPs), "성격: %s · %s", personalityNameKo(pmPers), personalityEffectKo(pmPers));
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(1);
  uiSetCursor(CX - uiTextHalfWidth(pmPs, 1), 318);
  gfx->print(pmPs);

  // Bringing one back is only offered while an egg is waiting. Otherwise it
  // would silently destroy whatever creature is currently alive, and a rule the
  // player cannot see is worse than a button they cannot press. A box creature
  // goes to the party instead, which is always allowed if there is room.
  bool eggReady=pet.isEgg()&&!pet.awaitingStarter();
  bool leftOk = fromBox ? (party.storageWritable()&&(eggReady?!m.locked():boxDetail>PARTY_SLOTS)) : eggReady;
  const char *leftLbl = fromBox ? (eggReady?T(S_REVIVE):"배틀팀 지정") : T(S_REVIVE);
  uiGameButton(PDET_L_X, PDET_BTN_Y, PDET_L_W, PDET_BTN_H, leftLbl, UI_BAR_OK, leftOk, 2);

  const char *releaseLbl = m.locked() ? "잠금됨" : T(S_RELEASE_BTN);
  uiGameButton(PDET_R_X, PDET_BTN_Y, PDET_R_W, PDET_BTN_H, releaseLbl, UI_BAR_BAD, !m.locked(), 1);

  if (!leftOk && !fromBox) {
    gfx->setTextColor(UI_TRACK);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth(T(S_REVIVE_EGG), 1), PDET_BTN_Y + PDET_BTN_H + 4);
    gfx->print(T(S_REVIVE_EGG));
  }
  uiGameBackHint(T(S_BACK));

  // Asked before it happens, because nothing gets this creature back: it is not
  // a farewell, it does not join anything, and there is no undo.
  if (releaseConfirm) {
    char q[96];
    snprintf(q, sizeof(q), T(S_RELEASE_FMT), m.nick[0] ? m.nick : creatureName(m.dex));
    drawConfirmPanel(q, T(S_RELEASE_GONE), nullptr, UI_BAR_BAD,
                     T(S_YES), UI_BAR_BAD, UI_WHITE, T(S_NO), UI_TRACK, UI_INK);
  }
  gfx->flush();
}

void renderPartyDetail() {
  // An empty slot means the creature was just let go. Fall through to the grid
  // rather than returning: a bare return draws nothing AND never flushes, which
  // leaves the previous frame frozen on the panel -- the exact failure
  // flush_test exists to catch, and invisible to any screenshot.
  if (party.slots[partyDetail - 1].empty()) {
    partyDetail = 0;
    releaseConfirm = false;
    renderParty();
    return;
  }
  renderMonSheet(party.slots[partyDetail - 1], false);
}

void renderBoxDetail() {
  if (party.storageAt(boxDetail - 1).empty()) {
    boxDetail = 0;
    releaseConfirm = false;
    renderBox();
    return;
  }
  renderMonSheet(party.storageAt(boxDetail - 1), true);
}

// The two buttons' hit areas, so a test can prove they do not overlap without
// copying the geometry -- a test that restates the numbers drifts from them.
// Every primary button's height, so a test can hold them all to UI_TAP_MIN
// instead of waiting for somebody to report the next one by hand.
void uiButtonHeights(int *out, int max, int *n) {
  const int h[] = { BOXBTN_H, PARTYCLOSE_H, BTL_CELL_H + BTL_HIT_PAD * 2 };
  int c = (int)(sizeof(h) / sizeof(h[0]));
  if (c > max) c = max;
  for (int i = 0; i < c; i++) out[i] = h[i];
  if (n) *n = c;
}

// The gym list's difficulty pill against its first leader row. Enlarging the
// pill to a real tap target once pushed it straight over that row -- the third
// overlap of this kind, after BOX/CLOSE and the battle grid against BACK.
// Which home icon is the only one live while the pet sleeps, and where it is.
// Exposed so a test can prove it is the LIGHT: removing an icon once shifted
// every index and quietly made the BATH button the wake-up button.
// Asleep, the LIGHT is the only live icon -- it is what wakes the pet. Both the
// draw path and the tap path ask THIS, so a greyed button can never still be
// tappable and the greying can never point at the wrong icon.
bool uiButtonDisabled(int i) { return pet.sleeping && i != BTN_LIGHT; }

int uiSleepButton(int *cx, int *cy) {
  if (cx) *cx = buttons[BTN_LIGHT].cx;
  if (cy) *cy = buttons[BTN_LIGHT].cy;
  return BTN_LIGHT;
}

void uiButtonAt(int i, int *cx, int *cy, int *half) {
  if (i < 0 || i >= BTN_COUNT) return;
  if (cx) *cx = buttons[i].cx;
  if (cy) *cy = buttons[i].cy;
  if (half) *half = BTN_HALF;
}

void gymHeaderRects(int *pillTop, int *pillBot, int *rowTop) {
  if (pillTop) *pillTop = GYMDIF_Y;
  if (pillBot) *pillBot = GYMDIF_Y + GYMDIF_H;
  if (rowTop) *rowTop = GYM_ROW_Y(0);
}

void partyButtonRects(int *boxTop, int *boxBot, int *closeTop, int *closeBot) {
  if (boxTop) *boxTop = BOXBTN_Y - BOXBTN_PAD;
  if (boxBot) *boxBot = BOXBTN_Y + BOXBTN_H + BOXBTN_PAD;
  if (closeTop) *closeTop = PARTYCLOSE_Y;
  if (closeBot) *closeBot = PARTYCLOSE_Y + PARTYCLOSE_H;
}

// Which of the detail sheet's two buttons a tap landed on. One answer for the
// party and the box, off the same PDET_* constants the sheet is DRAWN with, so
// the graphic and the hit area cannot drift apart.
bool monSheetBtn(int16_t x, int16_t y, bool left) {
  if (y < PDET_BTN_Y || y > PDET_BTN_Y + PDET_BTN_H) return false;
  int x0 = left ? PDET_L_X : PDET_R_X;
  int w = left ? PDET_L_W : PDET_R_W;
  return x >= x0 && x <= x0 + w;
}

// YES / NO on the release confirm. Returns true when the tap was consumed. The
// caller swallows everything else while it is up: a modal that leaks a miss
// through to what is drawn underneath is precisely how an irreversible action
// gets triggered by a fumbled tap, which is the shape CLAUDE.md section 4 keeps
// warning about.
bool monSheetConfirmTap(int16_t x, int16_t y, bool fromBox) {
  int c1t, c1b, c2t, c2b;
  uiConfirmRects(&c1t, &c1b, &c2t, &c2b);
  if (x < CONFIRM_BTN_X || x > CONFIRM_BTN_X + CONFIRM_BTN_W) return false;
  if (y >= c1t && y <= c1b) {            // YES -- and it does not come back
    const PartyMon &m = fromBox ? party.storageAt(boxDetail - 1) : party.slots[partyDetail - 1];
    if (m.locked()) { releaseConfirm = false; sfxPlay(SFX_DENY); return true; }
    if (fromBox) { if(!party.storageRelease(boxDetail - 1)){sfxPlay(SFX_DENY);return true;} boxDetail = 0; }
    else { if(!party.releaseAt(partyDetail - 1)){sfxPlay(SFX_DENY);return true;} partyDetail = 0; }
    // A half-finished swap named a slot that may now be empty, so disarm both
    // sides rather than leaving one pointing at a creature that is gone.
    boxSwapFrom = 0;
    boxSel = 0;
    releaseConfirm = false;
    sfxPlay(SFX_BYE);
    return true;
  }
  if (y >= c2t && y <= c2b) {            // NO
    releaseConfirm = false;
    sfxPlay(SFX_TAP);
    return true;
  }
  return false;
}

void partyTap(int16_t x, int16_t y) {
  if (boxOpen) { boxTap(x, y); return; }
  // The SHEET IS CHECKED FIRST, and that is not cosmetic ordering. It covers the
  // whole screen, and its RELEASE button (x240..370, y336..384) lands inside the
  // BOX button's hit area (x138..328, y312..372) below -- so with BOX tested
  // first, tapping RELEASE opened the box instead. Nothing behind a full-screen
  // sheet may answer a tap.
  if (partyDetail) {
    // The confirm is modal: while it is up nothing else on the sheet responds,
    // or a miss on YES would fall through to the move rows underneath it.
    if (releaseConfirm) { monSheetConfirmTap(x, y, false); return; }
    if (monLockHit(x, y)) {
      party.slots[partyDetail - 1].flags ^= PMON_LOCKED;
      if(!party.save()){party.slots[partyDetail - 1].flags ^= PMON_LOCKED;sfxPlay(SFX_DENY);return;} sfxPlay(SFX_TAP); return;
    }
    if (monSheetBtn(x, y, true)) {           // BRING BACK
      if (!pet.isEgg() || pet.awaitingStarter()) { sfxPlay(SFX_DENY); return; }
      pet.reviveFrom(party.slots[partyDetail - 1]);
      party.releaseAt(partyDetail - 1);      // it is alive now, not banked
      partyDetail = 0;
      boxSwapFrom = 0;
      partyOpen = false;
      sfxPlay(SFX_HATCH);
      return;
    }
    if (monSheetBtn(x, y, false)) {          // RELEASE -- locked favourites refuse it
      if (party.slots[partyDetail - 1].locked()) { sfxPlay(SFX_DENY); return; }
      releaseConfirm = true;
      sfxPlay(SFX_TAP);
      return;
    }
    for (int i = 0; i < MOVE_SLOTS; i++) {   // tap a move to change it
      int ry = 78 + i * 52;
      if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
      movePickParty = partyDetail;
      movePickSlot = i;
      movePickPage = 0;
      movePickOpen = true;
      sfxPlay(SFX_TAP);
      return;
    }
    partyDetail = 0;
    releaseConfirm = false;
    sfxPlay(SFX_TAP);
    return;
  }
  if (!partyPick && y >= BOXBTN_Y - BOXBTN_PAD && y <= BOXBTN_Y + BOXBTN_H + BOXBTN_PAD &&
      x >= BOXBTN_X - BOXBTN_PAD && x <= BOXBTN_X + BOXBTN_W + BOXBTN_PAD) {
    boxOpen = true;                  // open the box, nothing picked yet
    boxPage = 0;
    boxSwapFrom = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  // exit button, and the top band, both always work
  if ((y >= 372 && y <= 416 && x >= 133 && x <= 333) || y < 34) {
    if (partyPick) {                 // declined the swap: the pet is let go
      partyPick = false;
      pet.endedKind = CER_NONE;
    }
    partyOpen = false;
    sfxPlay(SFX_TAP);
    return;
  }
  for (int i = 0; i < PARTY_SLOTS; i++) {
    int cx0 = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int cy0 = PARTY_GRID_Y + (i / 2) * (PARTY_CELL_H + 8);
    if (x < cx0 || x > cx0 + PARTY_CELL_W || y < cy0 || y > cy0 + PARTY_CELL_H) continue;
    if (boxSel) {                    // a box creature is waiting for a slot
      if(!party.storageSwapTeam(i, boxSel - 1)){sfxPlay(SFX_DENY);return;}
      boxSel = 0;
      sfxPlay(SFX_MEDAL);
      return;
    }
    if (!partyPick) {
      if (boxSwapFrom == i + 1) {    // tapped again: take it to the box
        boxOpen = true;
        boxPage = 0;
        sfxPlay(SFX_TAP);
        return;
      }
      if (party.slots[i].empty()) { boxSwapFrom = i + 1; sfxPlay(SFX_TAP); return; }
      partyDetail = i + 1;
      boxSwapFrom = i + 1;           // armed, in case the box is opened next
      sfxPlay(SFX_TAP);
      return;
    }
    if(!party.storageWritable()||!party.replaceAt(i, pet.endedMon)){sfxPlay(SFX_DENY);return;}
    snprintf(partyBannerName, sizeof(partyBannerName), "%s",
             pet.endedMon.nick[0] ? pet.endedMon.nick : creatureName(pet.endedMon.dex));
    partyBannerUntil = millis() + 3500;
    pet.endedKind = CER_NONE;
    partyPick = false;
    partyOpen = false;
    sfxPlay(SFX_MEDAL);
    return;
  }
}

// deslizar: dir +1 = hacia la derecha
void onSwipe(int dir) {
  if (choiceKind) return;  // confirmation dialogs are modal: swipes must not page/close behind them
  // The region chooser pages, and it is checked before everything else because
  // it sits on TOP of the starter/gallery/gym screens -- each of which has its
  // own horizontal handler that would otherwise swallow the gesture. Paging a
  // screen by closing it is the bug this project shipped four times.
  if (rpickSwipe(dir)) return;
  if (pet.awaitingStarter()) return;  // bloqueado durante la eleccion de inicial
  if (battleOpen) return;   // no swiping out of a fight
  if (pickOpen) {   // horizontal pages the candidates, as everywhere else
    uint8_t pages = (pickCandidates() + PICK_PER_PAGE - 1) / PICK_PER_PAGE;
    if (!pages) pages = 1;
    int p = (int)pickPage + (dir > 0 ? -1 : 1);
    if (p >= 0 && p < pages) pickPage = (uint8_t)p;
    else if (pickTrainer != PICK_LAN) {
      int tab = (int)pickSourceTab + (dir > 0 ? -1 : 1);
      if (tab >= 0 && tab <= 2) { pickSourceTab = (uint8_t)tab; pickPage = 0; }
    }
    return;
  }
  if (menuOpen) { menuOpen = false; return; }   // any swipe closes the menu
  if (digiDexOpen) {
    if(digiDexChooser){return;}
    int p = (int)digiDexPage + (dir > 0 ? -1 : 1);
    if (digiDexDetail>=0) { digiDexDetail=-1; return; }
    uint8_t pages = digiDexPages();
    if (p < 0) p=pages-1;
    if (p>=pages) p=0;
    digiDexPage = (uint8_t)p;
    return;
  }
  if (bagOpen) {
    if (bagCompactChoice) { bagCompactChoice = 0; return; }
    if (tmPendingMove && tmPendingMove < MOVE_COUNT) { tmPendingMove = 0; tmPendingType = T_NONE; return; }
    uint8_t pages = bagTab == 0 ? 2 : bagTmPages();
    int p = (int)bagPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) bagOpen = false; else bagPage = (uint8_t)p;
    return;
  }
  if (exploreOpen) {
    if (exploreChoosingType) {
      explorePage = (uint8_t)((explorePage + (dir > 0 ? 2 : 1)) % 3);
    } else backExplore();
    return;
  }
  if (bossOpen) { bossOpen = false; openBattleHub(true); return; }
  if (towerOpen) { towerOpen = false; openBattleHub(true); return; }
  if (rivalOpen) { rivalOpen = false; openBattleHub(true); return; }
  if (wildOpen) { if(wildScopeMode){wildScopeMode=0;return;} galleryPmd.unload(); wildOpen = false; openBattleHub(); return; }
  if (battleHubOpen) { backBattleHub(); return; }
  if (gymOpen) {   // horizontal pages the ladder; vertical backs out
    uint8_t pages = (TRAINER_COUNT + GYM_ROWS - 1) / GYM_ROWS;
    int p = (int)gymPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) { gymPick = true; rpickPage = 0; }  // back to the chooser
    else gymPage = (uint8_t)p;
    return;
  }
  if (playerOpen) {   // horizontal pages it, like the card and the gallery
    int p = (int)playerPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= PLAYER_PAGES) playerOpen = false;
    else playerPage = (uint8_t)p;
    return;
  }
  if (trainOpen) { trainOpen = false; return; }
  if (movePickOpen) {   // the picker is paged; without this its later pages
    uint8_t all[64];    // were simply unreachable
    uint8_t n = learnableList(all, sizeof(all));
    uint8_t pages = n ? (n + MOVE_PICK_PER_PAGE - 1) / MOVE_PICK_PER_PAGE : 1;
    int p = (int)movePickPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) movePickOpen = false;
    else movePickPage = (uint8_t)p;
    return;
  }
  if (boxOpen) {   // horizontal pages the currently filtered box
    uint16_t pages = boxPageCount();
    int p = (int)boxPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) { boxOpen = false; boxSel = 0; }
    else boxPage = (uint16_t)p;
    return;
  }
  if (partyOpen) {
    if (partyDetail) { partyDetail = 0; return; }
    if (partyPick) { partyPick = false; pet.endedKind = CER_NONE; }
    partyOpen = false;
    return;
  }
  if (gameOpen) { leaveGame(); return; }   // swipe out, keeping what you earned
  if (spdOpen) { leaveSpeed(); return; }
  if (hpOpen) { leaveVitality(); return; }
  if (kbOpen || clockOpen) return;
  if (cardOpen) {  // dentro de la ficha: cambiar entre las 4 paginas
    int p = (int)cardPage + (dir > 0 ? -1 : 1);  // izquierda avanza
    cardPage = p < 0 ? 0 : (p > CARD_PAGES - 1 ? CARD_PAGES - 1 : p);
    return;
  }
  if (!galleryOpen) {
    // Swipe LEFT is the gym ladder, RIGHT is the party. The Pokedex lost this
    // gesture: it has a menu row, and gestures are worth more spent on screens
    // without one.
    if (!pet.ceremony && !confirmUntil) {
      if (dir < 0) { openBattleHub(); }
      else {partyOpen = true; boxOpen = true; boxPage=0; boxSel=0; boxDetail=0; boxSwapFrom=0;}
    }
    return;
  }
  if(galleryFilterOpen){galleryFilterOpen=false;galleryDirty=true;return;}
  if (galleryDetail) {  // en detalle: volver a la rejilla
    galleryDetail = 0;
    gGalleryPanelDex = -1;
    galleryPmd.unload();
    galleryDirty = true;
    return;
  }
  int np = galleryPage - dir;  // deslizar a la izquierda avanza pagina
  if (np < 0) {                // back past the first page = the region chooser
    galleryPick = true;galleryPickFromList=true;
    rpickPage = 0;
    galleryPmd.unload();
    return;
  }
  if (np > GAL_PAGES - 1) np = GAL_PAGES - 1;
  if (np != galleryPage) {
    galleryPage = np;
    galleryDirty = true;
  }
}

void onTap(int16_t x, int16_t y) {
  if(eggChooseOpen){
    if(!pet.isEgg()){eggChooseOpen=false;return;}
    if(y>=391){if(!eggCategoryOpen){eggCategoryOpen=true;rpickPage=0;}else eggChooseOpen=false;return;}
    int r=regionPickTap(x,y,RPICK_FOR_START);
    if(r>=0){if(r>=GAL_REGIONS)pet.setDigimonVersion(digimonVersionFromSlot(digimonMenuSlot(r-GAL_REGIONS)));else pet.setRegion((uint8_t)r);eggChooseOpen=false;sfxPlay(SFX_TAP);}return;
  }
  if (pet.awaitingStarter()) {  // primera partida: region y luego inicial
    if (!starterRegionDone) {
      int r = regionPickTap(x, y, RPICK_FOR_START);
      if (r >= 0) {
        if (r >= GAL_REGIONS) {
          uint8_t slot=(uint8_t)(r-GAL_REGIONS);
          pet.setDigimonVersion(digimonVersionFromSlot(digimonMenuSlot(slot)));
          starterRegionDone = false;
        } else {
          pet.setRegion((uint8_t)r);
          starterRegionDone = true;
        }
        sfxPlay(SFX_TAP);
      }
      return;
    }
    if(y>=391){starterRegionDone=false;eggCategoryOpen=true;rpickPage=0;return;}
    for (int i = 0; i < starterCountShown(pet.region); i++) {
      int ry = STARTER_ROW_Y + i * (STARTER_ROW_H + STARTER_ROW_GAP);
      if (x >= 70 && x <= 396 && y >= ry && y <= ry + STARTER_ROW_H) {
        pet.chooseStarter(starterOf(pet.region, (uint8_t)i));
        sfxPlay(SFX_TAP);
        break;
      }
    }
    return;
  }
  if (evolveResultUntil && (int32_t)(evolveResultUntil - millis()) > 0 && uiCurrentScreen() == SCR_MAIN) {
    evolveResultUntil = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  if (battleOpen) {
    battleTap(x, y);
    return;
  }
  // Like render(), touch gives the modal picker priority over every source
  // screen so an old box/gym/boss flag cannot steal the selection tap.
  if (pickOpen) {
    pickTap(x, y);
    return;
  }
  if (bagOpen) { bagTap(x, y); return; }
  if (exploreOpen) { exploreTap(x, y); return; }
  if (bossOpen) { bossTap(x, y); return; }
  if (towerOpen) { towerTap(x, y); return; }
  if (rivalOpen) { rivalTap(x, y); return; }
  if (wildOpen) { wildEncounterTap(x, y); return; }
  if (battleHubOpen) { battleHubTap(x, y); return; }
  if (playerOpen) {
    if(playerPage==GYM_REGIONS+2 && y>=319&&y<=354&&x>=54&&x<412){
      uint8_t action=(x-54)/72;if(action>4)return;
      uint8_t changed=careSlots.applyAllCare(pet,rtcEpoch(),action);
      sfxPlay(changed?SFX_TAP:SFX_DENY);return;
    }
    if (playerPage == 0 && y >= 32 && y < 68) {   // the name: rename yourself
      openKeyboardFor(KB_TRAINER);
      sfxPlay(SFX_TAP);
      return;
    }
    // the avatar is the only other live target; everything else backs out
    if (playerPage == 0 && x > CX - 40 && x < CX + 40 && y > 70 && y < 146) {
      pet.avatar = (uint8_t)((pet.avatar + 1) % AVATAR_COUNT);
      pet.flushSave();
      sfxPlay(SFX_TAP);
      return;
    }
    playerOpen = false;
    return;
  }
  if (lanOpen) {
    lanTap(x, y);
    return;
  }
  if (gymOpen && gymPick) {
    int r = regionPickTap(x, y, RPICK_FOR_GYMS);
    if (r >= 0) {
      gymRegion = (uint8_t)r;
      gymPage = 0;
      gymPick = false;
      sfxPlay(SFX_TAP);
      return;
    }
    if (y > 380) { gymOpen = false; gymPick = false; openBattleHub(); }
    return;
  }
  if (gymOpen) {
    if (y >= GYMDIF_Y && y <= GYMDIF_Y + GYMDIF_H) {   // the difficulty pill
      gymHard = !gymHard;
      sfxPlay(SFX_TAP);
      return;
    }
    if (y >= 380 && y <= 412 && x >= 148 && x <= 318) {   // unified battle hub
      gymOpen = false;
      openBattleHub();
      sfxPlay(SFX_TAP);
      return;
    }
    for (int i = 0; i < GYM_ROWS; i++) {
      uint8_t idx = gymPage * GYM_ROWS + i;
      if (idx >= TRAINER_COUNT) break;
      int ry = GYM_ROW_Y(i);
      if (x < 70 || x > 396 || y < ry || y > ry + 44) continue;
      if (!gymUnlocked(idx, gymHard)) { sfxPlay(SFX_DENY); return; }
      sfxPlay(SFX_TAP);
      gymOpen = false;
      pickTrainer = idx;
      pickRegion = gymRegion;   // freeze the ladder region before leaving the gym list
      pickHard = gymHard;
      pickPage = 0;
      pickSourceTab = 0;
      openLocalBattlePicker(idx, squadCapForRegion(pickRegion, idx, gymHard));
      pickHard = gymHard;
      squadMask = 0;
      return;
    }
    return;
  }
  // Training UI has visual priority over a move-learning offer. Keep touch
  // priority identical so a level-up during training cannot make an invisible
  // learn dialog steal the next training tap.
  if (trainOpen) {
    bool inPanel = (x >= TRAIN_X && x <= TRAIN_X + TRAIN_W &&
                    y >= TRAIN_Y && y <= TRAIN_Y + TRAIN_H);
    if (!inPanel) { trainOpen = false; return; }   // tap outside = back to the pet
    for (int i = 0; i < 4; i++) {
      int ry = TRAIN_ROW_Y(i);
      if (x < TRAIN_X + 18 || x > TRAIN_X + TRAIN_W - 18) continue;
      if (y < ry || y > ry + TRAIN_ROW_H) continue;
      sfxPlay(SFX_TAP);
      trainOpen = false;
      if (i == 0) startSack();
      else if (i == 1) startSpeedGame();
      else if (i == 2) startGame();
      else startVitalityGame();
      return;
    }
    return;
  }
  if (pet.hasLearnOffer()) {
    for (int i = 0; i < MOVE_SLOTS; i++) {
      int ry = LEARN_ROW_Y(i);
      if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
      sfxPlay(SFX_TAP);
      pet.acceptLearn(i);
      return;
    }
    if (x >= 70 && x <= 396 && y >= LEARN_SKIP_Y && y <= LEARN_SKIP_Y + 44) {
      sfxPlay(SFX_TAP);
      pet.declineLearn();
    }
    return;   // modal: nothing else on screen responds until it is answered
  }
  // The menu is modal and has three independent ways out: the CLOSE row, a tap
  // anywhere on the dimmed area outside the panel, and any swipe (see onSwipe).
  // Deliberately no timeout: a menu that vanishes while you read it is worse
  // than one that lingers.
  if (menuOpen) {
    bool inPanel = (x >= MENU_X && x <= MENU_X + MENU_W &&
                    y >= MENU_Y && y <= MENU_Y + MENU_H);
    if (!inPanel) { menuOpen = false; return; }   // tap outside = back to the pet
    for (int i = 0; i < MENU_ROWS; i++) {
      int ry = MENU_ROW_Y(i);
      if (x < MENU_X + 18 || x > MENU_X + MENU_W - 18) continue;
      if (y < ry || y > ry + MENU_ROW_H) continue;
      sfxPlay(SFX_TAP);
      menuOpen = false;
      if (i == 0) { cardOpen = true; cardPage = 1; }
      else if (i == 1) { galleryOpen = true; galleryPick = true; galleryPage = 0; rpickPage = 0; galleryDetail = 0; galleryDirty = true; galleryFilter=0;galleryFilterOpen=false;galleryPickFromList=false; }
      else if (i == 2) { openBattleHub(); }
      else if (i == 3) { openClock(); }
      else if (i == 4) { openDigiDex(); }
      else if (i == 5) {
        if (!pet.canRetireNow()) { sfxPlay(SFX_DENY); return; }
        choiceKind = 3; choiceUntil = millis() + 12000;
      }
      return;                                     // the last row closes the menu
    }
    return;
  }
  if (digiDexOpen) { digiDexTap(x, y); return; }
  if (movePickOpen) {
    uint8_t all[64];
    uint8_t n = learnableList(all, sizeof(all));
    for (uint8_t i = 0; i < MOVE_PICK_PER_PAGE; i++) {
      uint8_t idx = movePickPage * MOVE_PICK_PER_PAGE + i;
      if (idx >= n) break;
      int ry = MOVE_PICK_Y(i);
      if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
      sfxPlay(SFX_TAP);
      // Swapping for a move already in another slot would silently duplicate
      // it, so trade the two slots instead of overwriting.
      uint8_t *tgt = pickTargetMoves();
      for (int s = 0; s < MOVE_SLOTS; s++)
        if (tgt[s] == all[idx] && s != movePickSlot) tgt[s] = tgt[movePickSlot];
      tgt[movePickSlot] = all[idx];
      if (movePickParty) party.save(); else pet.flushSave();
      movePickOpen = false;
      return;
    }
    movePickOpen = false;   // tap anywhere else = back to the moves page
    return;
  }
  if (partyOpen) {
    partyTap(x, y);
    return;
  }
  if (galleryOpen) {
    if (galleryPick) {
      int r = regionPickTap(x, y, RPICK_FOR_DEX);
      if (r >= 0) {
        galleryRegion = (uint8_t)r;
        galleryPage = 0;
        galleryDetail = 0;
        galleryDirty = true;
        galleryPick = false;
        sfxPlay(SFX_TAP);
      } else if (y > 390) {
        if(galleryPickFromList){galleryPick=false;galleryDirty=true;}else galleryOpen = false;
      }
      return;
    }
    galleryTap(x, y);
    return;
  }
  if (kbOpen) {
    keyboardTap(x, y);
    return;
  }
  if (clockOpen) {
    clockTap(x, y);
    return;
  }
  if (pet.ceremony) return;  // durante la despedida no hay botones
  if (cardOpen) {
    if (choiceKind == 5) {
      evolutionPickerTap(x, y);
      return;
    }
    if (choiceKind == 1 || choiceKind == 4 || choiceKind == 5) {
      int c1t, c1b, c2t, c2b;
      uiConfirmRects(&c1t, &c1b, &c2t, &c2b);
      const bool inX = x >= CONFIRM_BTN_X && x <= CONFIRM_BTN_X + CONFIRM_BTN_W;
      bool actionYes = inX && y >= c1t && y <= c1b;
      bool actionNo = inX && y >= c2t && y <= c2b;
      if (actionYes) {
        int16_t old = pet.speciesId;
        bool wasDigimon = pet.currentIsDigimon();
        if(choiceKind==4) pet.jogress(); else pet.evolve();
        if (wasDigimon) {
          if (evoPmd.loaded) evoPmd.unload();
        } else {
          evoPmd.load(old, pet.shiny);
        }
        cardOpen = false;
      } else if (actionNo && choiceKind==1) {
        pet.declineEvolve();
      }
      if (actionYes || actionNo) choiceKind = 0;
      return;
    }
    if (cardPage == 0 && y < 84) openKeyboard();  // tocar el nombre = renombrar
    else if (cardPage == 1 && y >= CARD_EVO_Y && y <= CARD_EVO_Y + CARD_EVO_H) {
      bool normal=pet.canEvolveNow();
      bool jog=pet.canJogressNow();
      if(normal&&jog){
        if(x>=42&&x<=224) openNormalEvolutionDialog();
        else if(x>=242&&x<=424) choiceKind=4;
        else choiceKind=0;
      }else if(normal && x>=CARD_EVO_X && x<=CARD_EVO_X+CARD_EVO_W) openNormalEvolutionDialog();
      else if(jog && x>=CARD_EVO_X && x<=CARD_EVO_X+CARD_EVO_W) choiceKind=4;
      if(choiceKind){choiceUntil=millis()+(choiceKind==5?30000UL:12000UL);sfxPlay(SFX_TAP);}
    }
    else if (cardPage == 2) {
      for (int i = 0; i < MOVE_SLOTS; i++) {   // tap a slot to change it
        int ry = MOVE_ROW_Y(i);
        if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
        sfxPlay(SFX_TAP);
        movePickParty = 0;      // the live pet
        movePickSlot = i;
        movePickPage = 0;
        movePickOpen = true;
        return;
      }
      cardOpen = false;            // anywhere else on the page still exits
    } else {
      cardOpen = false;
    }
    return;
  }
  if (spdOpen) {
    spdTap(x, y);
    return;
  }
  if (gameOpen) {
    gameTap(x, y);
    return;
  }
  if (extras.hasEvent()) {
    uint8_t choice = 0xFF;
    if (x >= 92 && x <= 374 && y >= 270 && y <= 314) choice = 0;

    if (choice != 0xFF && extras.resolveEvent(choice, pet, eventResultText, sizeof(eventResultText))) {
      eventResultUntil = millis() + 3200;
      sfxPlay(choice == 0 ? SFX_MEDAL : SFX_TAP);
    }
    return;
  }
  if (choiceKind) {          // dialogo de decision: boton accion (arriba) / mantener (abajo)
    if (choiceKind == 5) {
      evolutionPickerTap(x, y);
      return;
    }
    int c1t, c1b, c2t, c2b;
    uiConfirmRects(&c1t, &c1b, &c2t, &c2b);
    const bool inX = (x >= CONFIRM_BTN_X && x <= CONFIRM_BTN_X + CONFIRM_BTN_W);
    bool b1 = inX && y >= c1t && y <= c1b;   // accion
    bool b2 = inX && y >= c2t && y <= c2b;   // mantener / quedaros
    if (choiceKind == 1) {                 // normal evolution
      if (b1) {
        int16_t old = pet.speciesId;
        bool wasDigimon = pet.currentIsDigimon();
        pet.evolve();
        if (wasDigimon) { if (evoPmd.loaded) evoPmd.unload(); }
        else evoPmd.load(old, pet.shiny);
      }
      else if (b2) pet.declineEvolve();
    } else if (choiceKind == 4) {          // explicit Jogress
      if (b1) { pet.jogress(); if (evoPmd.loaded) evoPmd.unload(); }
    } else if (choiceKind == 3) {          // retirada a peticion
      if (b1) pet.startRetire();
      // b2 is simply "no": nothing to decline, the row is always there
    } else if (choiceKind == 2) {          // despedida
      if (b1) pet.startFarewell();
      else if (b2) pet.declineFarewell();
    }
    choiceKind = 0;
    return;
  }
  if (confirmUntil) {        // dialogo "soltar?": SI / NO
    if (millis() < confirmUntil && x >= 118 && x <= 218 && y >= 252 && y <= 304) {
      pet.release();
    }
    confirmUntil = 0;
    return;
  }
  if (feedMenuUntil) {       // three berries + earned items + TM
    const int slot = millis() < feedMenuUntil ? feedMenuSlot(x, y) : -1;
    feedMenuUntil = 0;       // one action per opening
    if (slot >= 0 && slot < 3) {
      if (!pet.isEgg() && !pet.sleeping && pet.ceremony == CER_NONE) {
        pet.feedBerry((uint8_t)slot);
        sfxPlay(SFX_EAT);
      }
    } else if (slot >= 3) {
      bagOpen = true;
      bagTab = (slot == 4) ? 1 : 0;
      bagPage = 0;
      tmPendingType = T_NONE;
      tmPendingMove = 0;
      sfxPlay(SFX_TAP);
    }
    return;
  }
  if (careTabTap(x, y)) return;
  if (pet.isEgg()) {
    // the region pill first, or choosing a region would also crack the egg --
    // and a near miss is swallowed rather than counted, since three taps hatch
    if (eggRegionTap(x, y)) return;
    uiEggThemeLast = selectedEggTheme();
    uiEggTapAt = millis();
    uiEggTapValid = true;
    pet.eggTap();
    sfxPlay(SFX_TAP);
    return;
  }
  // The main screen never prompts for a good farewell/retirement anymore.
  // A neglected creature can still expose the runaway CTA, but voluntary
  // endings are opened ONLY from Menu -> 좋은 이별 / 은퇴. This keeps the
  // companion from periodically asking to leave while the player still wants
  // to keep raising it.
  if (x >= FAR_BTN_X && x <= FAR_BTN_X + FAR_BTN_W &&
      y >= FAR_BTN_Y && y <= FAR_BTN_Y + FAR_BTN_H) {
    if (pet.canRunawayNow()) { pet.startRunaway(); return; }
  }
  for (int i = 0; i < BTN_COUNT; i++) {
    int dx = x - buttons[i].cx, dy = y - buttons[i].cy;
    if (dx >= -BTN_HALF && dx < BTN_HALF && dy >= -BTN_HALF && dy < BTN_HALF) {
      if (uiButtonDisabled(i)) { sfxPlay(SFX_DENY); return; }
      sfxPlay(SFX_TAP);
      if (i == BTN_FOOD) { feedMenuUntil = millis() + 6000; }
      else if (i == BTN_LIGHT) pet.toggleLight();
      else if (i == BTN_BATH) startBath();
      else trainOpen = true;
      return;
    }
  }
  // tapping the name/status band opens the menu. This band was inert before,
  // and it sits clear of inPetZone (which starts at y 95).
  if (y >= 28 && y < 94) {
    menuOpen = true;
    sfxPlay(SFX_TAP);
    return;
  }
  // tocar al bicho = caricia
  if (inPetZone(x, y)) {
    pet.caress();
    digiReact(DIGI_ANIM_TOUCH, HEART_MS);
    if (!pet.sleeping) sfxPlay(SFX_HEART);
  }
}

// v3.20 live-care tabs ------------------------------------------------------
void drawCareTabs() {
  if (pet.ceremony != CER_NONE) return;
  for (uint8_t i = 0; i < CARE_SLOT_COUNT; i++) {
    int x = CARE_TAB_X0 + i * (CARE_TAB_W + CARE_TAB_GAP);
    bool active = i == careSlots.active();
    bool has = active ? true : careSlots.has(i);
    int16_t dex = -1;
    if (active) dex = pet.speciesId;
    else if (has && careSlots.snapshot(i)) dex = careSlots.snapshot(i)->speciesId;
    uint16_t edge = UI_TRACK;
    if (isCreatureId(dex)) edge = typeColor(creatureType1(dex));
    else if (has) edge = UI_BAR_WARN;
    gfx->fillRoundRect(x, CARE_TAB_Y, CARE_TAB_W, CARE_TAB_H, 8,
                       active ? UI_WHITE : UI_BG_DAY);
    gfx->drawRoundRect(x, CARE_TAB_Y, CARE_TAB_W, CARE_TAB_H, 8, active ? edge : UI_TRACK);
    gfx->setTextColor(active ? edge : UI_INK);
    uiSetTextSize(1);
    char lab[6];
    if (!has) snprintf(lab, sizeof(lab), "%u+", (unsigned)(i + 1));
    else snprintf(lab, sizeof(lab), "%u", (unsigned)(i + 1));
    uiSetCursor(x + (CARE_TAB_W - uiTextWidth(lab, 1)) / 2, CARE_TAB_Y + 7);
    gfx->print(lab);
  }
}

bool careTabTap(int16_t x, int16_t y) {
  if (pet.ceremony != CER_NONE || y < CARE_TAB_Y - 4 || y > CARE_TAB_Y + CARE_TAB_H + 4) return false;
  for (uint8_t i = 0; i < CARE_SLOT_COUNT; i++) {
    int tx = CARE_TAB_X0 + i * (CARE_TAB_W + CARE_TAB_GAP);
    if (x < tx - 3 || x > tx + CARE_TAB_W + 3) continue;
    if (i == careSlots.active()) { sfxPlay(SFX_TAP); return true; }
    bool targetWasEgg = careSlots.has(i) && careSlots.snapshot(i) && careSlots.snapshot(i)->speciesId < 1;
    uint32_t e = rtcEpoch();
    if (!e) e = pet.lastSeenEpoch;
    if (!careSlots.switchTo(i, pet, e)) { sfxPlay(SFX_DENY); return true; }
    // Animation belongs to the current care slot only.
    uiEggWasVisible = false;
    uiHatchFxUntil = 0;
    uiEggTapValid = false;
      // A tab switch itself is not research. The one exception is an egg that
    // actually hatched while parked; that is a real new observation and earns
    // the same +2 as an egg hatching on-screen.
    if (targetWasEgg && pet.speciesId >= 1) extras.addResearch(pet.speciesId, 2);
    extras.syncObservedPet(pet);
    feedMenuUntil = 0;
    choiceKind = 0;
    confirmUntil = 0;
    monFor = -2;                 // force sprite resync even if same species
    sdDirty = true;
    beh.mode = 0; beh.until = 0; beh.x = beh.targetX = CX; beh.faceRight=false; beh.stepAt=0;
    sfxPlay(SFX_TAP);
    return true;
  }
  return false;
}

// ---------- render ----------

bool gNight = false;  // real night by clock only; rest no longer darkens the interface
uint16_t inkColor() { return gNight ? UI_INK_NIGHT : UI_INK; }

// ---------- escena de fondo: bioma del tipo + hora real del RTC ----------

#define HORIZON 232  // linea donde el cielo se encuentra con el suelo

uint16_t lerp565(uint16_t a, uint16_t b, int i, int n) {
  if (n <= 0) return a;
  int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
  int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
  return (uint16_t)((((ar + (br - ar) * i / n) << 11)) |
                    (((ag + (bg - ag) * i / n) << 5)) | (ab + (bb - ab) * i / n));
}

// v3.108.15: the habitat is still darker at night, but the raised creature
// now follows the same scene very gently instead of remaining day-bright.
// Keep this HOME-only: battle/gallery/detail screens retain their own palette.
static bool gHomePetNightTint = false;
static inline uint16_t homePetNightColor(uint16_t c) {
  if (!gHomePetNightTint || !gNight) return c;
  return lerp565(c, C565(18, 26, 46), 2, 16);
}

// v3.108.0 shared game-page chrome. Older subscreens accumulated their own
// white cards, borders and title placement over many releases. These helpers
// keep the round-screen geometry intact while making the frequently used
// collection/battle/wild/detail pages read as one game UI.
static void uiGamePageBase(const char *title, const char *subtitle, uint16_t accent) {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  // A narrow top capsule stays inside the round panel's small upper chord.
  gfx->fillRoundRect(142, 22, 182, 44, 13, C565(0x18,0x20,0x2c));
  gfx->drawRoundRect(142, 22, 182, 44, 13, accent);
  gfx->fillRoundRect(150, 30, 5, 28, 2, accent);
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(title, CX + 4, 31, 154, 2, 1);
  if (subtitle && subtitle[0]) {
    // v3.108.18: UI_TRACK is a very pale track color and was almost invisible
    // on UI_BG_DAY. Explanatory copy is normal information, not disabled UI.
    gfx->setTextColor(UI_INK);
    uiDrawCenteredFit(subtitle, CX, 72, 330, 1, 1);
  }
}

static void uiGameCard(int x, int y, int w, int h, uint16_t accent, bool strong) {
  uint16_t fill = strong ? lerp565(accent, UI_WHITE, 13, 16) : C565(0xf7,0xf8,0xfb);
  gfx->fillRoundRect(x, y, w, h, 14, fill);
  gfx->drawRoundRect(x, y, w, h, 14, accent);
  gfx->fillRoundRect(x + 7, y + 8, 5, h - 16, 2, accent);
}

static void uiGameButton(int x, int y, int w, int h, const char *label,
                         uint16_t accent, bool enabled, uint8_t textSize) {
  uint16_t fill = enabled ? C565(0x18,0x20,0x2c) : C565(0x55,0x5d,0x69);
  uint16_t edge = enabled ? accent : UI_TRACK;
  gfx->fillRoundRect(x, y, w, h, 12, fill);
  gfx->drawRoundRect(x, y, w, h, 12, edge);
  gfx->setTextColor(enabled ? UI_WHITE : C565(0xb6,0xbb,0xc4));
  uiDrawCenteredFit(label, x + w / 2, y + (h - 16 * textSize / 2) / 2, w - 24, textSize, 1);
}

static void uiGameBackHint(const char *label) {
  // v3.108.18: navigation labels must stay readable; reserve UI_TRACK for
  // genuinely disabled controls and meter tracks.
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(label, CX, 416, 150, 2, 1);
}

// hora del dia 0-23 (de la hora real cacheada cada 30s; 13 si no hay reloj)
int sceneHour() {
  uint32_t e = pet.lastSeenEpoch;
  return e ? (int)((e / 3600) % 24) : 13;
}

// Device-local clock, matching the existing sleep/night schedule.
// 0: day 06:00-16:59, 1: sunset 17:00-19:59, 2: night 20:00-05:59.
static uint8_t habitatPhaseForHour(int hour) {
  if (hour < 6 || hour >= 20) return 2;
  return hour >= 17 ? 1 : 0;
}
static uint8_t habitatPhase() { return habitatPhaseForHour(sceneHour()); }

// Primary-type habitats are compact compiled assets; no runtime SD images.
// The installer and existing creature primary-type mapping are unchanged.
static uint8_t currentSceneType() {
  if (pet.isEgg() || !isCreatureId(pet.speciesId)) return T_NORMAL;
  uint8_t t = creatureType1(pet.speciesId);
  return t < TYPE_COUNT ? t : T_NORMAL;
}

void drawClouds(uint32_t now, uint16_t col) {
  // Keep a clean center corridor for the Pokemon name.
  // Clouds stay smaller and hug the corners so they do not wash out the title.
  int drift = (int)((now / 3200UL) % 14UL);

  int cx1 = 54 + drift;
  int cy1 = 36;
  gfx->fillCircle(cx1, cy1, 12, col);
  gfx->fillCircle(cx1 + 14, cy1 + 2, 10, col);
  gfx->fillCircle(cx1 - 12, cy1 + 3, 9, col);
  gfx->fillRoundRect(cx1 - 12, cy1 + 3, 28, 8, 4, col);

  int cx2 = 404 - drift;
  int cy2 = 86;
  gfx->fillCircle(cx2, cy2, 13, col);
  gfx->fillCircle(cx2 + 15, cy2 + 2, 10, col);
  gfx->fillCircle(cx2 - 13, cy2 + 3, 10, col);
  gfx->fillRoundRect(cx2 - 13, cy2 + 4, 30, 8, 4, col);
}

static void typeSkyColors(uint8_t type, bool night, int h, uint16_t &top, uint16_t &bot) {
  if (night) {
    switch (type) {
      case T_FIRE:     top = C565(0x24, 0x0c, 0x0c); bot = C565(0x4a, 0x16, 0x12); break;
      case T_WATER:    top = C565(0x0b, 0x22, 0x3d); bot = C565(0x1a, 0x4c, 0x72); break;
      case T_ELECTRIC: top = C565(0x1e, 0x1a, 0x30); bot = C565(0x3d, 0x34, 0x5d); break;
      case T_GRASS:    top = C565(0x0f, 0x22, 0x18); bot = C565(0x1c, 0x46, 0x2d); break;
      case T_ICE:      top = C565(0x12, 0x24, 0x34); bot = C565(0x2c, 0x4d, 0x66); break;
      case T_FIGHTING: top = C565(0x1d, 0x14, 0x12); bot = C565(0x44, 0x28, 0x1c); break;
      case T_POISON:   top = C565(0x20, 0x10, 0x28); bot = C565(0x4c, 0x22, 0x60); break;
      case T_GROUND:   top = C565(0x2a, 0x1c, 0x14); bot = C565(0x56, 0x38, 0x26); break;
      case T_FLYING:   top = C565(0x15, 0x21, 0x3a); bot = C565(0x34, 0x4f, 0x73); break;
      case T_PSYCHIC:  top = C565(0x24, 0x0f, 0x32); bot = C565(0x60, 0x2a, 0x66); break;
      case T_BUG:      top = C565(0x15, 0x20, 0x0f); bot = C565(0x34, 0x50, 0x1c); break;
      case T_ROCK:     top = C565(0x21, 0x1d, 0x18); bot = C565(0x4a, 0x3d, 0x2f); break;
      case T_GHOST:    top = C565(0x14, 0x14, 0x24); bot = C565(0x30, 0x30, 0x4d); break;
      case T_DRAGON:   top = C565(0x18, 0x14, 0x30); bot = C565(0x3a, 0x2d, 0x63); break;
      case T_DARK:     top = C565(0x10, 0x10, 0x16); bot = C565(0x26, 0x26, 0x30); break;
      case T_STEEL:    top = C565(0x16, 0x1f, 0x28); bot = C565(0x38, 0x4a, 0x5b); break;
      case T_FAIRY:    top = C565(0x2a, 0x18, 0x30); bot = C565(0x5f, 0x3c, 0x60); break;
      default:         top = C565(0x0c, 0x12, 0x24); bot = C565(0x1e, 0x26, 0x46); break;
    }
    return;
  }

  bool dawn = h < 8;
  bool dusk = h >= 18;
  switch (type) {
    case T_FIRE:
      top = dawn ? C565(0xea, 0x82, 0x58) : dusk ? C565(0xde, 0x58, 0x34) : C565(0xf8, 0xb4, 0x72);
      bot = dawn ? C565(0xff, 0xcd, 0x92) : dusk ? C565(0xff, 0xae, 0x68) : C565(0xff, 0xe0, 0x9d);
      break;
    case T_WATER:
      top = dawn ? C565(0x76, 0xb0, 0xd8) : dusk ? C565(0x4f, 0x84, 0xb8) : C565(0x7d, 0xc9, 0xef);
      bot = dawn ? C565(0xb8, 0xda, 0xec) : dusk ? C565(0x94, 0xb4, 0xdc) : C565(0xe0, 0xf2, 0xfa);
      break;
    case T_ELECTRIC:
      top = dawn ? C565(0xf0, 0xba, 0x49) : dusk ? C565(0xe8, 0x9b, 0x2e) : C565(0xff, 0xd9, 0x4d);
      bot = dawn ? C565(0xff, 0xe1, 0x7f) : dusk ? C565(0xff, 0xc1, 0x66) : C565(0xff, 0xf1, 0xad);
      break;
    case T_GRASS:
      top = dawn ? C565(0x76, 0xc0, 0x74) : dusk ? C565(0x4d, 0x9f, 0x55) : C565(0x8a, 0xdb, 0x8a);
      bot = dawn ? C565(0xba, 0xe8, 0xad) : dusk ? C565(0x90, 0xd4, 0x82) : C565(0xe1, 0xf7, 0xd2);
      break;
    case T_ICE:
      top = dawn ? C565(0x99, 0xc8, 0xea) : dusk ? C565(0x75, 0xa3, 0xc8) : C565(0xb8, 0xe0, 0xf7);
      bot = dawn ? C565(0xd8, 0xec, 0xfb) : dusk ? C565(0xbd, 0xd9, 0xed) : C565(0xf3, 0xfb, 0xff);
      break;
    case T_FIGHTING:
      top = dawn ? C565(0xcc, 0x87, 0x60) : dusk ? C565(0xb5, 0x5d, 0x44) : C565(0xd8, 0xa0, 0x77);
      bot = dawn ? C565(0xef, 0xc1, 0x97) : dusk ? C565(0xdf, 0x95, 0x73) : C565(0xf4, 0xdd, 0xb1);
      break;
    case T_POISON:
      top = dawn ? C565(0xb6, 0x73, 0xc4) : dusk ? C565(0x8e, 0x52, 0xac) : C565(0xce, 0x92, 0xdc);
      bot = dawn ? C565(0xe0, 0xaf, 0xe8) : dusk ? C565(0xc0, 0x8a, 0xd3) : C565(0xf0, 0xd4, 0xf5);
      break;
    case T_GROUND:
      top = dawn ? C565(0xd6, 0xa3, 0x62) : dusk ? C565(0xc4, 0x7d, 0x4c) : C565(0xe3, 0xbd, 0x7d);
      bot = dawn ? C565(0xf4, 0xd1, 0x8f) : dusk ? C565(0xe8, 0xb0, 0x70) : C565(0xfa, 0xe6, 0xb5);
      break;
    case T_FLYING:
      top = dawn ? C565(0x94, 0xc0, 0xf0) : dusk ? C565(0x76, 0x9e, 0xd9) : C565(0xaf, 0xd4, 0xff);
      bot = dawn ? C565(0xd7, 0xea, 0xff) : dusk ? C565(0xb1, 0xce, 0xf2) : C565(0xf3, 0xfb, 0xff);
      break;
    case T_PSYCHIC:
      top = dawn ? C565(0xe2, 0x86, 0xb8) : dusk ? C565(0xcb, 0x5f, 0xa1) : C565(0xf0, 0xa2, 0xcb);
      bot = dawn ? C565(0xf7, 0xc1, 0xde) : dusk ? C565(0xe8, 0x96, 0xc0) : C565(0xff, 0xdf, 0xf0);
      break;
    case T_BUG:
      top = dawn ? C565(0xa4, 0xc2, 0x5a) : dusk ? C565(0x86, 0xa0, 0x38) : C565(0xb7, 0xdb, 0x67);
      bot = dawn ? C565(0xd6, 0xed, 0x9b) : dusk ? C565(0xbc, 0xd7, 0x6a) : C565(0xf0, 0xfa, 0xc9);
      break;
    case T_ROCK:
      top = dawn ? C565(0xb1, 0x99, 0x76) : dusk ? C565(0x98, 0x79, 0x56) : C565(0xc9, 0xb1, 0x8a);
      bot = dawn ? C565(0xdd, 0xcf, 0xa9) : dusk ? C565(0xc8, 0xab, 0x86) : C565(0xf2, 0xe4, 0xc0);
      break;
    case T_GHOST:
      top = dawn ? C565(0x8d, 0x8d, 0xb4) : dusk ? C565(0x72, 0x72, 0x98) : C565(0xa3, 0xa3, 0xc6);
      bot = dawn ? C565(0xcd, 0xcd, 0xe2) : dusk ? C565(0x9c, 0x9c, 0xbd) : C565(0xeb, 0xeb, 0xf7);
      break;
    case T_DRAGON:
      top = dawn ? C565(0x7b, 0x77, 0xde) : dusk ? C565(0x56, 0x51, 0xc4) : C565(0x94, 0x8b, 0xf3);
      bot = dawn ? C565(0xb9, 0xb6, 0xfa) : dusk ? C565(0x86, 0x80, 0xd8) : C565(0xdd, 0xdc, 0xff);
      break;
    case T_DARK:
      top = dawn ? C565(0x7b, 0x76, 0x8d) : dusk ? C565(0x53, 0x4f, 0x63) : C565(0x92, 0x8d, 0xa1);
      bot = dawn ? C565(0xb5, 0xb0, 0xc4) : dusk ? C565(0x7b, 0x77, 0x8d) : C565(0xd8, 0xd4, 0xe2);
      break;
    case T_STEEL:
      top = dawn ? C565(0x96, 0xa8, 0xb7) : dusk ? C565(0x77, 0x8e, 0xa0) : C565(0xb0, 0xc4, 0xd3);
      bot = dawn ? C565(0xd0, 0xdb, 0xe4) : dusk ? C565(0xa5, 0xb9, 0xc9) : C565(0xef, 0xf4, 0xf7);
      break;
    case T_FAIRY:
      top = dawn ? C565(0xf3, 0xa0, 0xc9) : dusk ? C565(0xe7, 0x7d, 0xaf) : C565(0xff, 0xbf, 0xdb);
      bot = dawn ? C565(0xff, 0xd4, 0xe9) : dusk ? C565(0xff, 0xb2, 0xcf) : C565(0xff, 0xed, 0xf6);
      break;
    default:
      if (dawn) { top = C565(0xd1, 0x6a, 0x86); bot = C565(0xf3, 0xb8, 0x7c); }
      else if (dusk) { top = C565(0xc7, 0x5a, 0x4a); bot = C565(0xf0, 0xae, 0x64); }
      else { top = C565(0x8f, 0xc8, 0xea); bot = C565(0xdc, 0xee, 0xe6); }
      break;
  }
}

static uint8_t rgb565Luma(uint16_t c) {
  uint16_t r = ((c >> 11) & 0x1F) * 255 / 31;
  uint16_t g = ((c >> 5) & 0x3F) * 255 / 63;
  uint16_t b = (c & 0x1F) * 255 / 31;
  return (uint8_t)((54u * r + 183u * g + 19u * b) >> 8);
}

static uint16_t scenePokemonNameColor(uint8_t type, bool night) {
  // Match the actual pale/dark header palette in the indexed scene.
  return night ? C565(0xff, 0xf6, 0xdf) : RGB565_BLACK;
}

static uint16_t typeGroundColor(uint8_t type) {
  switch (type) {
    case T_FIRE:     return C565(0x6e, 0x39, 0x2f);
    case T_WATER:    return C565(0x61, 0x8f, 0xaa);
    case T_ELECTRIC: return C565(0xd8, 0xba, 0x4d);
    case T_GRASS:    return C565(0x6b, 0xbb, 0x68);
    case T_ICE:      return C565(0xe7, 0xf3, 0xfb);
    case T_FIGHTING: return C565(0xb7, 0x8c, 0x69);
    case T_POISON:   return C565(0x8f, 0x5b, 0x95);
    case T_GROUND:   return C565(0xcb, 0xa0, 0x61);
    case T_FLYING:   return C565(0xc5, 0xd9, 0xeb);
    case T_PSYCHIC:  return C565(0xd9, 0x8b, 0xb1);
    case T_BUG:      return C565(0x98, 0xb8, 0x3e);
    case T_ROCK:     return C565(0xa8, 0x8d, 0x69);
    case T_GHOST:    return C565(0x78, 0x72, 0x95);
    case T_DRAGON:   return C565(0x79, 0x6f, 0xc5);
    case T_DARK:     return C565(0x5a, 0x56, 0x63);
    case T_STEEL:    return C565(0x9f, 0xb0, 0xbc);
    case T_FAIRY:    return C565(0xf2, 0xbe, 0xd5);
    default:         return C565(0x7e, 0xc0, 0x7f);
  }
}

static void drawBackdropLayer(int x, int y, int w, int h, uint16_t col) {
  gfx->fillRoundRect(x, y, w, h, h / 2, col);
}

static void drawTinyFlower(int x, int y, uint16_t petal, uint16_t core, uint16_t stem) {
  gfx->drawLine(x, y + 2, x, y + 10, stem);
  gfx->fillCircle(x, y, 3, petal);
  gfx->fillCircle(x, y, 1, core);
}

static void drawBushCluster(int x, int y, uint16_t leafA, uint16_t leafB) {
  gfx->fillCircle(x, y, 13, leafA);
  gfx->fillCircle(x - 12, y + 4, 10, leafB);
  gfx->fillCircle(x + 13, y + 4, 10, leafB);
  gfx->fillCircle(x - 2, y - 7, 9, leafB);
}

static void drawRockSprite(int x, int y, uint16_t base, uint16_t shade) {
  gfx->fillCircle(x - 10, y + 4, 8, base);
  gfx->fillCircle(x + 2, y + 2, 10, base);
  gfx->fillCircle(x + 12, y + 6, 7, shade);
  gfx->fillRect(x - 14, y + 6, 30, 7, base);
}

static void drawReedCluster(int x, int y, uint16_t col) {
  gfx->drawLine(x, y + 10, x + 1, y - 6, col);
  gfx->drawLine(x + 5, y + 10, x + 5, y - 10, col);
  gfx->drawLine(x + 10, y + 10, x + 9, y - 4, col);
  gfx->drawLine(x + 3, y - 6, x + 8, y - 10, col);
}

static void drawCrystalSprite(int x, int y, uint16_t face, uint16_t edge) {
  gfx->fillTriangle(x, y - 18, x - 8, y + 2, x + 8, y + 2, face);
  gfx->drawLine(x, y - 18, x - 8, y + 2, edge);
  gfx->drawLine(x - 8, y + 2, x + 8, y + 2, edge);
  gfx->drawLine(x + 8, y + 2, x, y - 18, edge);
  gfx->drawLine(x, y - 18, x, y + 2, edge);
}

static void drawBareTree(int x, int y, uint16_t trunk) {
  gfx->fillRect(x, y - 30, 5, 34, trunk);
  gfx->drawLine(x + 2, y - 22, x - 10, y - 12, trunk);
  gfx->drawLine(x + 2, y - 18, x + 12, y - 10, trunk);
  gfx->drawLine(x + 2, y - 12, x - 8, y - 2, trunk);
  gfx->drawLine(x + 2, y - 8, x + 11, y + 1, trunk);
}

static void drawScenicBackdrop(uint8_t type, uint32_t now, bool night, int horizon,
                               uint16_t top, uint16_t bot, uint16_t soil) {
  uint16_t far = lerp565(bot, night ? C565(0x0c, 0x12, 0x24) : UI_WHITE, night ? 2 : 5, 16);
  uint16_t mid = lerp565(soil, bot, night ? 5 : 3, 8);
  if (type == T_DARK || type == T_GHOST) {
    far = lerp565(far, C565(0x18, 0x18, 0x24), 1, 2);
    mid = lerp565(mid, C565(0x22, 0x22, 0x32), 1, 2);
  } else if (type == T_STEEL) {
    far = lerp565(far, C565(0xd2, 0xdf, 0xe8), 1, 3);
    mid = lerp565(mid, C565(0x7f, 0x92, 0xa0), 1, 3);
  }

  drawBackdropLayer(-70, horizon - 108, 214, 82, far);
  drawBackdropLayer(70, horizon - 124, 214, 92, far);
  drawBackdropLayer(246, horizon - 104, 236, 82, far);
  drawBackdropLayer(-20, horizon - 64, 210, 64, mid);
  drawBackdropLayer(150, horizon - 54, 222, 68, mid);
  drawBackdropLayer(314, horizon - 60, 176, 64, mid);

  if (!night && type != T_GHOST && type != T_DARK && type != T_STEEL) {
    for (int i = 0; i < 3; ++i) {
      int cx = 48 + ((int)(now / 3500UL) + i * 132) % 356;
      int cy = 44 + (i & 1) * 14;
      gfx->fillCircle(cx, cy, 12, UI_WHITE);
      gfx->fillCircle(cx + 13, cy + 4, 10, UI_WHITE);
      gfx->fillCircle(cx - 11, cy + 5, 9, UI_WHITE);
      gfx->fillRoundRect(cx - 15, cy + 5, 32, 9, 5, UI_WHITE);
    }
  }

  switch (type) {
    case T_GRASS:
    case T_BUG:
    case T_FAIRY:
    case T_NORMAL: {
      uint16_t trunk = lerp565(soil, C565(0x58, 0x34, 0x1d), 1, 2);
      uint16_t leafA = night ? lerp565(soil, C565(0x4a, 0x7d, 0x43), 1, 3) : C565(0x79, 0xbf, 0x62);
      uint16_t leafB = night ? lerp565(soil, C565(0x63, 0x95, 0x58), 1, 3) : C565(0x97, 0xd8, 0x7b);
      for (int tx : { 48, 408 }) {
        gfx->fillRect(tx, horizon - 48, 10, 58, trunk);
        gfx->fillCircle(tx + 5, horizon - 60, 22, leafA);
        gfx->fillCircle(tx - 10, horizon - 52, 16, leafB);
        gfx->fillCircle(tx + 18, horizon - 50, 17, leafB);
      }
      drawBushCluster(120, horizon - 8, leafA, leafB);
      drawBushCluster(340, horizon - 10, leafB, leafA);
      break;
    }
    case T_WATER: {
      uint16_t shore = night ? C565(0x9d, 0xc9, 0xe8) : C565(0xd9, 0xf3, 0xff);
      uint16_t reed = night ? C565(0x7d, 0xa9, 0x7a) : C565(0x6f, 0xb6, 0x5c);
      gfx->fillRoundRect(16, horizon - 20, 164, 12, 6, shore);
      gfx->fillRoundRect(306, horizon - 14, 124, 10, 5, shore);
      gfx->fillRoundRect(198, horizon - 8, 48, 10, 5, shore);
      drawReedCluster(52, horizon - 4, reed);
      drawReedCluster(380, horizon - 2, reed);
      gfx->fillCircle(224, horizon - 2, 9, C565(0x7c, 0xc7, 0x7a));
      gfx->fillCircle(233, horizon + 2, 8, C565(0x88, 0xd6, 0x88));
      break;
    }
    case T_FIRE: {
      uint16_t peak = lerp565(soil, C565(0x44, 0x36, 0x32), night ? 1 : 3, 4);
      gfx->fillTriangle(84, horizon - 34, 24, horizon + 10, 144, horizon + 10, peak);
      gfx->fillTriangle(364, horizon - 28, 290, horizon + 16, 440, horizon + 16, peak);
      gfx->fillRect(206, horizon - 2, 48, 8, C565(0xcc, 0x4f, 0x22));
      gfx->fillRect(214, horizon + 1, 30, 4, C565(0xff, 0xb4, 0x4b));
      break;
    }
    case T_ROCK:
    case T_DRAGON: {
      uint16_t peak = lerp565(soil, C565(0x44, 0x36, 0x32), night ? 1 : 3, 4);
      gfx->fillTriangle(90, horizon - 38, 26, horizon + 12, 154, horizon + 12, peak);
      gfx->fillTriangle(362, horizon - 30, 286, horizon + 18, 444, horizon + 18, peak);
      drawRockSprite(206, horizon + 6, peak, lerp565(peak, RGB565_BLACK, 1, 4));
      break;
    }
    case T_ICE: {
      uint16_t face = night ? C565(0xcb, 0xe6, 0xf8) : C565(0xe8, 0xf7, 0xff);
      uint16_t edge = night ? C565(0x79, 0xa9, 0xc8) : C565(0x8d, 0xc0, 0xe4);
      drawCrystalSprite(88, horizon + 8, face, edge);
      drawCrystalSprite(144, horizon + 12, face, edge);
      drawCrystalSprite(338, horizon + 6, face, edge);
      drawCrystalSprite(392, horizon + 10, face, edge);
      break;
    }
    case T_GROUND: {
      uint16_t cactus = night ? C565(0x6a, 0x8e, 0x58) : C565(0x74, 0xaf, 0x62);
      gfx->fillRoundRect(-32, horizon - 4, 230, 48, 24, lerp565(soil, UI_WHITE, 3, 8));
      gfx->fillRoundRect(168, horizon + 2, 278, 50, 26, lerp565(soil, UI_WHITE, 2, 8));
      gfx->fillRect(84, horizon - 16, 8, 30, cactus);
      gfx->fillRect(77, horizon - 4, 7, 15, cactus);
      gfx->fillRect(92, horizon - 10, 7, 15, cactus);
      gfx->fillRect(352, horizon - 18, 8, 32, cactus);
      gfx->fillRect(345, horizon - 6, 7, 15, cactus);
      gfx->fillRect(360, horizon - 12, 7, 15, cactus);
      break;
    }
    case T_FLYING: {
      gfx->fillRoundRect(54, horizon + 6, 98, 18, 10, UI_WHITE);
      gfx->fillRoundRect(306, horizon + 12, 124, 18, 10, UI_WHITE);
      gfx->fillTriangle(118, horizon + 6, 138, horizon + 42, 90, horizon + 42, mid);
      gfx->fillTriangle(352, horizon + 12, 376, horizon + 50, 324, horizon + 50, mid);
      break;
    }
    case T_PSYCHIC: {
      uint16_t aura = night ? C565(0xd9, 0xc9, 0xff) : C565(0xff, 0xee, 0xff);
      gfx->drawCircle(118, horizon - 26, 22, aura);
      gfx->drawCircle(118, horizon - 26, 13, aura);
      gfx->drawCircle(348, horizon - 18, 24, aura);
      gfx->drawCircle(348, horizon - 18, 15, aura);
      break;
    }
    case T_POISON: {
      uint16_t ooze = C565(0x8a, 0xe9, 0x73);
      gfx->fillRoundRect(46, horizon + 8, 126, 22, 11, ooze);
      gfx->fillRoundRect(236, horizon + 14, 154, 18, 9, C565(0x88, 0xef, 0x76));
      gfx->fillRect(76, horizon - 24, 5, 26, mid);
      gfx->fillCircle(78, horizon - 28, 9, C565(0xc1, 0xa2, 0xde));
      gfx->fillRect(342, horizon - 26, 5, 28, mid);
      gfx->fillCircle(344, horizon - 31, 10, C565(0xc1, 0xa2, 0xde));
      break;
    }
    case T_FIGHTING: {
      gfx->fillRect(78, horizon - 18, 310, 30, C565(0xd8, 0xc5, 0x96));
      gfx->drawRect(78, horizon - 18, 310, 30, mid);
      gfx->fillRect(108, horizon - 56, 8, 48, mid);
      gfx->fillRect(346, horizon - 56, 8, 48, mid);
      gfx->fillRect(96, horizon - 50, 30, 6, mid);
      gfx->fillRect(334, horizon - 50, 30, 6, mid);
      break;
    }
    case T_ELECTRIC: {
      gfx->fillRect(88, horizon - 54, 6, 64, mid);
      gfx->fillRect(356, horizon - 62, 6, 72, mid);
      gfx->fillRect(72, horizon - 48, 38, 4, mid);
      gfx->fillRect(340, horizon - 56, 38, 4, mid);
      gfx->fillCircle(208, horizon - 18, 6, C565(0xff, 0xe4, 0x60));
      gfx->fillCircle(258, horizon - 12, 5, C565(0xff, 0xd0, 0x44));
      break;
    }
    case T_GHOST:
    case T_DARK: {
      uint16_t trunk = night ? C565(0x74, 0x72, 0x86) : C565(0x8a, 0x86, 0x98);
      drawBareTree(70, horizon + 8, trunk);
      drawBareTree(376, horizon + 10, trunk);
      gfx->fillRoundRect(176, horizon + 14, 110, 10, 5, lerp565(mid, UI_WHITE, 1, 5));
      break;
    }
    case T_STEEL: {
      gfx->fillRect(0, horizon - 8, 466, 38, lerp565(UI_WHITE, soil, 1, 4));
      gfx->fillRect(0, horizon + 12, 466, 4, mid);
      for (int x = 18; x < 466; x += 52) gfx->fillCircle(x, horizon + 6, 3, mid);
      for (int px : { 108, 233, 358 }) {
        gfx->fillRect(px - 5, horizon - 54, 10, 60, mid);
        gfx->fillRect(px - 26, horizon - 44, 52, 6, mid);
      }
      break;
    }
    default:
      break;
  }

  if (!night && type != T_STEEL && type != T_DARK && type != T_GHOST && type != T_WATER) {
    uint16_t stem = lerp565(soil, C565(0x4c, 0x74, 0x38), 1, 2);
    for (int fx : { 34, 60, 92, 372, 402, 430 }) {
      uint16_t petal = (fx % 3 == 0) ? C565(0xff, 0xb7, 0xd2)
                       : (fx % 3 == 1) ? C565(0xff, 0xec, 0x97)
                                       : C565(0xb9, 0xe7, 0xff);
      drawTinyFlower(fx, horizon + 24 + (fx % 2) * 3, petal, UI_WHITE, stem);
    }
  }
}

static void drawForegroundAccents(uint8_t type, bool night, int horizon, uint16_t soil) {
  uint16_t grass = night ? lerp565(soil, C565(0x2c, 0x42, 0x28), 1, 2)
                         : lerp565(soil, C565(0x74, 0xa6, 0x56), 1, 2);
  switch (type) {
    case T_WATER: {
      uint16_t ripple = night ? C565(0xb6, 0xdd, 0xf4) : C565(0xe6, 0xf8, 0xff);
      for (int x = 22; x < 444; x += 56) {
        gfx->fillRoundRect(x, horizon + 18, 28, 4, 2, ripple);
      }
      break;
    }
    case T_ICE: {
      uint16_t snow = night ? C565(0xdd, 0xf0, 0xff) : UI_WHITE;
      for (int x = 16; x < 450; x += 34) gfx->fillCircle(x, horizon + 28 + ((x / 34) & 1), 2, snow);
      break;
    }
    case T_ROCK:
    case T_GROUND:
    case T_DRAGON: {
      uint16_t peb = lerp565(soil, C565(0x48, 0x3c, 0x36), 1, 2);
      for (int x = 22; x < 446; x += 40) drawRockSprite(x, horizon + 26, peb, soil);
      break;
    }
    case T_GHOST:
    case T_DARK: {
      uint16_t mist = lerp565(soil, UI_WHITE, 1, 8);
      for (int x = 12; x < 446; x += 62) gfx->fillRoundRect(x, horizon + 22, 34, 6, 3, mist);
      break;
    }
    case T_STEEL: {
      uint16_t bolt = lerp565(soil, C565(0x3b, 0x4c, 0x5d), 1, 2);
      for (int x = 18; x < 446; x += 52) {
        gfx->fillRect(x, horizon + 22, 26, 6, bolt);
        gfx->fillCircle(x + 5, horizon + 25, 2, UI_WHITE);
        gfx->fillCircle(x + 21, horizon + 25, 2, UI_WHITE);
      }
      break;
    }
    default: {
      for (int gx = 12; gx < 466; gx += 24) {
        gfx->drawLine(gx, horizon + 30, gx + 2, horizon + 20, grass);
        gfx->drawLine(gx + 4, horizon + 30, gx + 4, horizon + 18, grass);
        gfx->drawLine(gx + 8, horizon + 30, gx + 6, horizon + 21, grass);
      }
      break;
    }
  }
}

static void drawTypeTerrainDetails(uint8_t type, uint32_t now, bool night, int horizon, uint16_t soil, uint16_t ink) {
  uint16_t dk = lerp565(soil, C565(0x10, 0x18, 0x20), night ? 11 : 7, 16);
  uint16_t hi = lerp565(soil, UI_WHITE, 6, 16);
  switch (type) {
    case T_FIRE:
      gfx->fillTriangle(82, horizon, 24, horizon + 34, 140, horizon + 34, dk);
      gfx->fillTriangle(384, horizon + 2, 330, horizon + 36, 438, horizon + 36, dk);
      gfx->fillRect(188, horizon + 8, 90, 12, C565(0xcf, 0x53, 0x22));
      gfx->fillRect(208, horizon + 12, 50, 4, C565(0xff, 0xab, 0x45));
      for (int e = 0; e < 4; e++) gfx->fillRect(120 + e * 66, horizon - 12 - (e & 1) * 7, 4, 6, C565(0xff, 0xae, 0x55));
      break;
    case T_WATER:
      gfx->fillRect(0, horizon - 26, 466, 28, night ? C565(0x1c, 0x34, 0x52) : C565(0x4f, 0x96, 0xc4));
      for (int i = 0; i < 4; i++) {
        int wy = horizon - 22 + i * 6;
        uint16_t fc = night ? C565(0x3a, 0x58, 0x78) : C565(0xbf, 0xe6, 0xf5);
        gfx->fillRect(40 + ((now / 60 + i * 44) % 120), wy, 34, 2, fc);
        gfx->fillRect(292 - ((now / 60 + i * 31) % 100), wy, 28, 2, fc);
      }
      gfx->fillCircle(86, horizon + 18, 12, dk);
      gfx->fillCircle(364, horizon + 14, 8, dk);
      break;
    case T_ELECTRIC:
      gfx->fillRect(86, horizon - 56, 6, 64, dk);
      gfx->fillRect(360, horizon - 62, 6, 70, dk);
      gfx->fillRect(70, horizon - 50, 38, 4, dk);
      gfx->fillRect(344, horizon - 56, 38, 4, dk);
      gfx->fillTriangle(215, horizon - 82, 190, horizon - 22, 225, horizon - 42, C565(0xff, 0xe2, 0x54));
      gfx->fillTriangle(232, horizon - 42, 248, horizon - 84, 210, horizon - 60, C565(0xff, 0xc8, 0x2e));
      break;
    case T_GRASS:
      for (int gx : { 74, 132, 222, 310, 388 }) {
        for (int b = -1; b <= 1; b++) gfx->fillRect(gx + b * 5, horizon + 6, 2, 10 + (b == 0 ? 6 : 0), dk);
      }
      for (int fx : { 104, 188, 286, 352 }) {
        gfx->fillRect(fx, horizon + 12, 3, 10, dk);
        gfx->fillRect(fx - 4, horizon + 16, 11, 3, C565(0xff, 0xf2, 0x88));
        gfx->fillRect(fx, horizon + 12, 3, 11, C565(0xff, 0x8b, 0xb3));
      }
      break;
    case T_ICE:
      for (int x : { 70, 120, 188, 280, 360, 412 }) {
        gfx->fillTriangle(x, horizon, x - 12, horizon + 28, x + 12, horizon + 28, hi);
        gfx->drawLine(x, horizon, x - 12, horizon + 28, dk);
        gfx->drawLine(x - 12, horizon + 28, x + 12, horizon + 28, dk);
        gfx->drawLine(x + 12, horizon + 28, x, horizon, dk);
      }
      for (int f = 0; f < 12; f++) {
        int fx = (f * 39 + now / 35) % 466;
        int fy = (f * 57 + now / 20) % horizon;
        gfx->fillRect(fx, fy, 3, 3, UI_WHITE);
      }
      break;
    case T_FIGHTING:
      gfx->fillRect(78, horizon - 18, 310, 30, C565(0xd8, 0xc5, 0x96));
      gfx->drawRect(78, horizon - 18, 310, 30, dk);
      for (int px : { 108, 358 }) {
        gfx->fillRect(px, horizon - 56, 8, 48, dk);
        gfx->fillRect(px - 12, horizon - 52, 32, 6, dk);
      }
      gfx->fillCircle(CX, horizon - 3, 18, C565(0xb8, 0x30, 0x30));
      gfx->fillCircle(CX, horizon - 3, 10, C565(0xdc, 0xca, 0x94));
      break;
    case T_POISON:
      gfx->fillRoundRect(54, horizon + 8, 118, 22, 10, C565(0x75, 0xdd, 0x62));
      gfx->fillRoundRect(238, horizon + 14, 150, 18, 9, C565(0x88, 0xef, 0x76));
      gfx->fillCircle(96, horizon - 12, 7, C565(0xcb, 0xf7, 0xba));
      gfx->fillCircle(128, horizon - 22, 5, C565(0xcb, 0xf7, 0xba));
      gfx->fillCircle(334, horizon - 10, 6, C565(0xcb, 0xf7, 0xba));
      gfx->fillRect(398, horizon - 44, 4, 44, dk);
      gfx->fillRect(62, horizon - 38, 4, 38, dk);
      gfx->fillRect(394, horizon - 44, 14, 4, dk);
      gfx->fillRect(58, horizon - 38, 14, 4, dk);
      break;
    case T_GROUND:
      gfx->fillRoundRect(-40, horizon - 2, 240, 44, 24, hi);
      gfx->fillRoundRect(154, horizon + 4, 280, 48, 28, lerp565(hi, soil, 3, 8));
      for (int cx : { 92, 348 }) {
        gfx->fillRect(cx, horizon - 18, 6, 26, dk);
        gfx->fillRect(cx - 12, horizon - 6, 30, 6, dk);
        gfx->fillRect(cx - 16, horizon - 14, 14, 5, dk);
        gfx->fillRect(cx + 8, horizon - 20, 14, 5, dk);
      }
      break;
    case T_FLYING:
      drawClouds(now, UI_WHITE);
      gfx->fillRoundRect(48, horizon + 8, 98, 18, 10, hi);
      gfx->fillRoundRect(300, horizon + 14, 124, 18, 10, hi);
      gfx->fillTriangle(118, horizon + 8, 136, horizon + 42, 92, horizon + 42, dk);
      gfx->fillTriangle(346, horizon + 14, 370, horizon + 50, 320, horizon + 50, dk);
      break;
    case T_PSYCHIC:
      gfx->drawCircle(116, horizon - 28, 18, hi);
      gfx->drawCircle(116, horizon - 28, 11, hi);
      gfx->drawCircle(350, horizon - 20, 24, hi);
      gfx->drawCircle(350, horizon - 20, 15, hi);
      for (int sx : { 84, 160, 234, 308, 392 }) {
        gfx->fillRect(sx, horizon + 10, 4, 4, UI_WHITE);
        gfx->fillRect(sx - 3, horizon + 13, 10, 2, UI_WHITE);
      }
      break;
    case T_BUG:
      for (int tx : { 84, 160, 302, 386 }) {
        gfx->fillRect(tx - 4, horizon - 36, 8, 40, dk);
        gfx->fillCircle(tx, horizon - 42, 18, dk);
        gfx->fillCircle(tx - 12, horizon - 34, 11, dk);
        gfx->fillCircle(tx + 12, horizon - 34, 11, dk);
      }
      for (int mx : { 120, 250, 348 }) {
        gfx->fillRect(mx, horizon + 10, 4, 10, C565(0xff, 0xe8, 0xdc));
        gfx->fillCircle(mx + 2, horizon + 10, 8, C565(0xdf, 0x6a, 0x4c));
        gfx->fillRect(mx - 5, horizon + 8, 14, 3, C565(0xff, 0xff, 0xff));
      }
      break;
    case T_ROCK:
      gfx->fillTriangle(120, horizon - 44, 42, horizon + 10, 196, horizon + 10, dk);
      gfx->fillTriangle(334, horizon - 30, 250, horizon + 16, 418, horizon + 16, dk);
      gfx->fillCircle(88, horizon + 20, 12, dk);
      gfx->fillCircle(252, horizon + 24, 16, dk);
      gfx->fillCircle(390, horizon + 18, 10, dk);
      break;
    case T_GHOST:
      if (!night) for (auto &st : STARS) gfx->fillRect(st[0], st[1], 3, 3, UI_WHITE);
      gfx->fillRoundRect(78, horizon + 4, 20, 24, 5, dk);
      gfx->fillRect(86, horizon - 8, 4, 20, dk);
      gfx->fillRect(78, horizon, 20, 4, dk);
      gfx->fillRoundRect(334, horizon + 6, 24, 28, 5, dk);
      gfx->fillRect(344, horizon - 8, 4, 22, dk);
      gfx->fillRect(334, horizon + 2, 24, 4, dk);
      gfx->fillRoundRect(170, horizon + 16, 126, 10, 5, hi);
      break;
    case T_DRAGON:
      gfx->fillTriangle(94, horizon, 38, horizon + 34, 150, horizon + 34, dk);
      gfx->fillTriangle(370, horizon, 300, horizon + 42, 440, horizon + 42, dk);
      for (int px : { 178, 260 }) {
        gfx->fillRect(px, horizon - 46, 12, 56, dk);
        gfx->fillTriangle(px - 8, horizon - 46, px + 6, horizon - 60, px + 20, horizon - 46, dk);
      }
      break;
    case T_DARK:
      gfx->fillCircle(360, 74, 18, C565(0xf0, 0xec, 0xe2));
      gfx->fillCircle(368, 70, 16, lerp565(C565(0x10, 0x10, 0x16), C565(0x26, 0x26, 0x30), 74, 120));
      for (int tx : { 64, 126, 186, 330, 396 }) {
        gfx->fillTriangle(tx, horizon - 34, tx - 16, horizon + 8, tx + 16, horizon + 8, dk);
      }
      gfx->fillRect(0, horizon + 20, 466, 22, lerp565(dk, RGB565_BLACK, 1, 2));
      break;
    case T_STEEL:
      gfx->fillRect(0, horizon - 8, 466, 38, hi);
      gfx->fillRect(0, horizon + 12, 466, 4, dk);
      for (int x = 18; x < 466; x += 52) gfx->fillCircle(x, horizon + 6, 3, dk);
      for (int px : { 108, 233, 358 }) {
        gfx->fillRect(px - 5, horizon - 54, 10, 60, dk);
        gfx->fillRect(px - 26, horizon - 44, 52, 6, dk);
      }
      break;
    case T_FAIRY:
      for (int mx : { 92, 164, 286, 362 }) {
        gfx->fillRect(mx, horizon + 12, 5, 13, dk);
        gfx->fillCircle(mx + 2, horizon + 10, 10, C565(0xff, 0xb1, 0xcf));
        gfx->fillCircle(mx - 4, horizon + 14, 8, C565(0xff, 0xd7, 0xe8));
        gfx->fillCircle(mx + 8, horizon + 14, 8, C565(0xff, 0xd7, 0xe8));
      }
      for (int sx : { 122, 214, 332, 408 }) {
        gfx->fillRect(sx, horizon - 12, 3, 12, UI_WHITE);
        gfx->fillRect(sx - 4, horizon - 8, 11, 3, UI_WHITE);
      }
      break;
    default:
      for (int gx : { 80, 175, 300, 395 })
        for (int b = -1; b <= 1; b++)
          gfx->fillRect(gx + b * 5, horizon + 6, 2, 8 + (b == 0 ? 4 : 0), dk);
      break;
  }
}

static void drawWeatherOverlay(uint8_t weather, uint32_t now, int horizon) {
  if (weather >= WEATHER_COUNT) return;
  if (weather == WEATHER_RAIN || weather == WEATHER_STORM) {
    uint16_t rc = weather == WEATHER_STORM ? C565(0x9f,0xb8,0xd8) : C565(0xa9,0xd4,0xed);
    for (int i=0;i<22;i++) {
      int x=(i*43+(int)(now/18))%490-12;
      int y=(i*71+(int)(now/11))%horizon;
      gfx->drawLine(x,y,x-7,y+14,rc);
    }
    if (weather == WEATHER_STORM && ((now/700)%9)==0) {
      gfx->drawLine(116,34,94,84,C565(0xff,0xef,0x88));
      gfx->drawLine(94,84,112,80,C565(0xff,0xef,0x88));
      gfx->drawLine(112,80,86,130,C565(0xff,0xef,0x88));
    }
  } else if (weather == WEATHER_SNOW) {
    for(int i=0;i<18;i++){int x=(i*37+(int)(now/32))%466;int y=(i*53+(int)(now/20))%horizon;gfx->fillCircle(x,y,2,UI_WHITE);}
  } else if (weather == WEATHER_SAND) {
    uint16_t sc=C565(0xe2,0xc2,0x7f);
    for(int i=0;i<24;i++){int x=(i*29+(int)(now/13))%480-8;int y=70+(i*47+(int)(now/29))%(horizon>90?horizon-80:10);gfx->fillRect(x,y,6,2,sc);}
  } else if (weather == WEATHER_FOG) {
    // v3.42: fog weather is retired. Keep this legacy branch as a no-op so
    // older saved values cannot cover the UI while they are being migrated.
    return;
  }
}

// Map the COMPLETE 116x116 source over the COMPLETE 466x466 display.
// Partial HOME painting uses the same full-screen coordinates as ceremonies.
// No appended bottom strip, repeated-tail ground, or stretched last row.
static void drawTypeScene(uint8_t type, uint32_t now, bool night, int horizon, int sceneBottom = 466) {
  constexpr int HAB_W = HABITAT_WIDTH;
  constexpr int HAB_H = HABITAT_HEIGHT;
  constexpr int HAB_ROW_BYTES = HAB_W / 2;
  static_assert(TYPE_COUNT == HABITAT_TYPE_COUNT, "Habitat type count mismatch");
  static_assert((HAB_W & 1) == 0, "Packed habitat rows require even width");
  if (type >= TYPE_COUNT) type = T_NORMAL;
  if (sceneBottom < 0) sceneBottom = 0;
  if (sceneBottom > LCD_HEIGHT) sceneBottom = LCD_HEIGHT;
  // Art is pre-rendered for each phase: no runtime night color filter.
  (void)night;
  const uint8_t phase = habitatPhase();
  const uint16_t *pal = phase == 0 ? HABITAT_PAL[type] : HABITAT_TIME_PAL[phase - 1][type];
  const uint8_t *pixels = phase == 0 ? HABITAT_PX[type] : HABITAT_TIME_PX[phase - 1][type];
  uint16_t *fb = gfx->getFramebuffer();
  uint16_t row[LCD_WIDTH];
  int previousSourceY = -1;
  for (int y = 0; y < sceneBottom; ++y) {
    const int sy = y * HAB_H / LCD_HEIGHT;
    if (sy != previousSourceY) {
      const uint8_t *src = pixels + sy * HAB_ROW_BYTES;
      for (int x = 0; x < HAB_W; ++x) {
        uint8_t packed = src[x >> 1];
        uint16_t color = pal[(x & 1) ? packed >> 4 : packed & 15];
        // Ceil boundaries match floor(dest * source / display) exactly.
        int x0 = (x * LCD_WIDTH + HAB_W - 1) / HAB_W;
        int x1 = ((x + 1) * LCD_WIDTH + HAB_W - 1) / HAB_W;
        for (int dx = x0; dx < x1; ++dx) row[dx] = color;
      }
      previousSourceY = sy;
    }
    if (fb) memcpy(fb + (uint32_t)y * LCD_WIDTH, row, sizeof(row));
    else {
      int x = 0;
      while (x < LCD_WIDTH) {
        int end = x + 1;
        while (end < LCD_WIDTH && row[end] == row[x]) ++end;
        gfx->fillRect(x, y, end - x, 1, row[x]);
        x = end;
      }
    }
  }
  drawWeatherOverlay(extras.weatherId(pet), now, horizon);
}

void drawScene(uint8_t type, uint32_t now, bool night, bool fullHeight) {
  // Keep the 0..311 fast path for ordinary animation frames. Whenever the
  // lower HUD actually needs a refresh, paint the habitat all the way down.
  // Ceremonies also request fullHeight.
  drawTypeScene(type, now, night, HORIZON, fullHeight ? LCD_HEIGHT : 312);
}


static void drawWeatherIcon(uint8_t w, int x, int y, uint16_t col) {
  // Reuse the five existing weather motifs in one compact pixel-art slot.
  switch (w) {
    case WEATHER_CLEAR:
      gfx->fillRect(x+4,y+4,7,7,col);
      gfx->drawLine(x + 7, y, x + 7, y + 2, col); gfx->drawLine(x + 7, y + 12, x + 7, y + 14, col);
      gfx->drawLine(x, y + 7, x + 2, y + 7, col); gfx->drawLine(x + 12, y + 7, x + 14, y + 7, col);
      break;
    case WEATHER_RAIN:
      gfx->fillRect(x+2,y+3,7,7,col); gfx->fillRect(x+7,y+1,7,9,col);
      gfx->fillRect(x + 3, y + 6, 11, 4, col);
      gfx->drawLine(x + 5, y + 11, x + 3, y + 14, col); gfx->drawLine(x + 11, y + 11, x + 9, y + 14, col);
      break;
    case WEATHER_SNOW:
      gfx->drawLine(x + 7, y, x + 7, y + 14, col); gfx->drawLine(x, y + 7, x + 14, y + 7, col);
      gfx->drawLine(x + 2, y + 2, x + 12, y + 12, col); gfx->drawLine(x + 12, y + 2, x + 2, y + 12, col);
      break;
    case WEATHER_SAND:
      gfx->drawLine(x, y + 4, x + 11, y + 4, col); gfx->drawLine(x + 3, y + 8, x + 14, y + 8, col);
      gfx->drawLine(x, y + 12, x + 9, y + 12, col); gfx->fillRect(x+12,y+11,2,2,col);
      break;
    case WEATHER_STORM:
      gfx->fillRect(x+2,y+2,7,6,col); gfx->fillRect(x+7,y,7,8,col); gfx->fillRect(x + 3, y + 5, 11, 4, col);
      gfx->fillTriangle(x + 8, y + 8, x + 4, y + 14, x + 8, y + 13, C565(0xff,0xe4,0x62));
      gfx->fillTriangle(x + 8, y + 11, x + 12, y + 10, x + 7, y + 16, C565(0xff,0xe4,0x62));
      break;
    case WEATHER_FOG:
      gfx->drawLine(x, y + 4, x + 14, y + 4, col); gfx->drawLine(x + 3, y + 8, x + 13, y + 8, col);
      gfx->drawLine(x, y + 12, x + 10, y + 12, col);
      break;
  }
}

static void drawWeatherText(uint8_t weather, const char *text, int cx, int y, uint16_t col) {
  const int textWidth=uiTextWidth(text,1);
  const int x=cx-(textWidth+24)/2;
  drawWeatherIcon(weather,x,y-3,col);
  gfx->setTextColor(col); uiSetTextSize(1); uiSetCursor(x+24,y); gfx->print(text);
}

static void drawWeatherBadge() {
  uint8_t w = extras.weatherId(pet);
  if (w == WEATHER_FOG || w >= WEATHER_COUNT) w = WEATHER_CLEAR;
  const char *nm = extras.weatherNameKo(w);
  uint16_t col = w==WEATHER_RAIN ? C565(0x5f,0x9d,0xca) : w==WEATHER_SNOW ? C565(0xa8,0xcf,0xea)
                 : w==WEATHER_SAND ? C565(0xc5,0x9e,0x4d) : w==WEATHER_STORM ? C565(0x78,0x6e,0xae)
                 : C565(0xe8,0xb9,0x3f);
  int ww = uiTextWidth(nm, 1) + 38;
  if (ww < 64) ww = 64;
  const int x = 126, y = 27;
  uint16_t bg = gNight ? lerp565(UI_BG_NIGHT, col, 3, 16) : lerp565(UI_WHITE, col, 2, 16);
  gfx->fillRoundRect(x, y, ww, 26, 9, bg);
  gfx->drawRoundRect(x, y, ww, 26, 9, col);
  drawWeatherIcon(w, x + 8, y + 6, col);
  gfx->setTextColor(gNight ? UI_INK_NIGHT : UI_INK);
  uiSetTextSize(1);
  uiSetCursor(x + 28, y + 8);
  gfx->print(nm);
}


// primera partida: elige inicial entre Bulbasaur / Charmander / Squirtle
void renderStarterSelect() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  const char *t = T(S_CHOOSE_STARTER);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(t, 2), 68);
  gfx->print(t);
  for (int i = 0; i < starterCountShown(pet.region); i++) {
    int16_t d = starterOf(pet.region, i);
    const DexEntry &de = DEX_TBL[d];
    int ry = STARTER_ROW_Y + i * (STARTER_ROW_H + STARTER_ROW_GAP);
    gfx->fillRoundRect(70, ry, 326, STARTER_ROW_H, 14, lerp565(de.accent, UI_WHITE, 6, 8));
    gfx->drawRoundRect(70, ry, 326, STARTER_ROW_H, 14, de.accent);
    const uint8_t *th = thumbs.get(d);     // miniatura del inicial (si la SD esta lista)
    if (th) drawThumb(th, 76, ry - 5, 3, false);
    gfx->setTextColor(UI_INK);
    uiSetTextSize(3);
    uiSetCursor(178, ry + 24);
    gfx->print(localizedSpeciesName(d));
  }
  gfx->setTextColor(UI_INK);uiDrawCenteredFit("알 그룹으로",CX,408,150,2,1);
  gfx->flush();
}

// ---------- crash breadcrumbs ----------
//
// "It has a mini crash" is not a bug report you can act on, because the board
// never says WHY it restarted. These three live in RTC memory, which survives
// a panic, a watchdog and a software reset -- everything except pulling the
// power -- so the next boot can say what the firmware was doing when it died.
//
// Written every frame. That is one word to RTC RAM per render, which costs
// nothing next to a full-screen redraw, and it means the crumb always names
// the screen that was actually on the panel rather than the last one opened.
#define CRUMB_MAGIC 0x7AABE10C
RTC_NOINIT_ATTR uint32_t gCrumbMagic;
RTC_NOINIT_ATTR uint32_t gCrumbScreen;
RTC_NOINIT_ATTR uint32_t gCrumbHeap;


// Which screen is on the panel RIGHT NOW, in the same order render() tests.
uint8_t uiCurrentScreen() {
  if(eggChooseOpen && pet.isEgg())return SCR_REGION;
  if (pet.awaitingStarter()) return starterRegionDone ? SCR_STARTER : SCR_REGION;
  // Team selection is a modal overlay. It must win over stale source-screen
  // flags (party/box, boss or gym), otherwise those screens hide the picker.
  if (battleOpen) return btlWinUntil ? SCR_WIN : SCR_BATTLE;
  if (pickOpen) return SCR_PICK;
  if (digiDexOpen) return SCR_MENU;
  if (bagOpen || battleHubOpen || wildOpen || exploreOpen || bossOpen || towerOpen || rivalOpen) return SCR_MENU;
  if (galleryOpen) return galleryPick ? SCR_DEXPICK : SCR_GALLERY;
  if (movePickOpen) return SCR_MOVEPICK;
  if (partyOpen) return boxOpen ? SCR_BOX : SCR_PARTY;
  if (kbOpen) return SCR_KEYBOARD;
  if (cardOpen) return SCR_CARD;
  if (playerOpen) return SCR_PLAYER;
  if (clockOpen) return SCR_CLOCK;
  if (lanOpen) return SCR_LAN;
  if (gymOpen) return gymPick ? SCR_GYMPICK : SCR_GYM;
  // Match render()/touch priority exactly. A level-up move offer can appear
  // while a training session is open; it must wait until training closes.
  if (gameOpen || sackOpen || spdOpen || hpOpen) return SCR_GAME;
  if (trainOpen) return SCR_TRAIN;
  if (pet.hasLearnOffer()) return SCR_LEARN;
  if (menuOpen) return SCR_MENU;
  return SCR_MAIN;
}

static void crumbDrop() {
  // Screen identity only changes on navigation. Updating RTC RAM and querying
  // heap every 85-100 ms added needless work to the render hot path. Keep the
  // crash breadcrumb just as useful by refreshing immediately on a screen
  // change and once per second while remaining on that screen.
  static uint8_t lastScreen = 0xFF;
  static uint32_t lastCrumbAt = 0;
  uint8_t scr = uiCurrentScreen();
  uint32_t now = millis();
  if (scr == lastScreen && now - lastCrumbAt < 1000UL) return;
  lastScreen = scr;
  lastCrumbAt = now;
  gCrumbMagic = CRUMB_MAGIC;
  gCrumbScreen = scr;
  gCrumbHeap = ESP.getFreeHeap();
}

static const char *resetReasonName(int r) {
  switch (r) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_EXT:      return "reset pin";
    case ESP_RST_SW:       return "software (our own restart)";
    case ESP_RST_PANIC:    return "PANIC -- a crash";
    case ESP_RST_INT_WDT:  return "INTERRUPT WATCHDOG";
    case ESP_RST_TASK_WDT: return "TASK WATCHDOG -- something blocked too long";
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_BROWNOUT: return "BROWNOUT -- the supply sagged";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    default: return "unknown";
  }
}

// Printed once at boot. On a clean start it is one line; after a crash it says
// which screen was up and how much heap was left, which is the whole point.
void bootReport() {
  int r = (int)esp_reset_reason();
  bool bad = (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT ||
              r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT);
  Serial.printf("boot: reset=%s heap=%u psram=%u\n", resetReasonName(r),
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());
  if (bad && gCrumbMagic == CRUMB_MAGIC) {
    Serial.printf("CRASH: it died on the '%s' screen with heap=%u\n",
                  gCrumbScreen < SCR_COUNT ? SCREEN_NAME[gCrumbScreen] : "?",
                  (unsigned)gCrumbHeap);
  } else if (bad) {
    Serial.println("CRASH: no breadcrumb (RTC memory was lost too)");
  }
  gCrumbMagic = 0;   // one report per crash, not on every later boot
}

static bool gHomePanelValid = false;
static bool gHomeNeedFullThisFrame = true;
static uint32_t gHomeBottomSig = 0;
void invalidateHomePresent() { gHomePanelValid = false; }

static uint32_t homeBottomSignature() {
  // FNV-1a over the state that affects y>=312. Header/Pokemon animation live in
  // the upper band and therefore do not need to force a full-screen transfer.
  uint32_t h = 2166136261UL;
  auto mix = [&](uint32_t v) { h ^= v; h *= 16777619UL; };
  mix(pet.fullness); mix(pet.joy); mix(pet.energy); mix(pet.hygiene);
  mix(pet.poops); mix(pet.sleeping ? 1 : 0); mix(gNight ? 1 : 0); mix(gLang);
  // v3.108.10: the lower band now keeps the habitat visible with only a
  // creature with another primary type must refresh the cached lower scene.
  mix(currentSceneType());
  mix(habitatPhase()); // Refresh all 466 rows at day/sunset/night boundaries.
  uint32_t disabled = 0;
  for (uint8_t i = 0; i < BTN_COUNT; ++i) if (uiButtonDisabled(i)) disabled |= (1UL << i);
  mix(disabled);
  return h;
}

// Anything in this set draws across the 312-row partial-present boundary.
// A frame containing one of these is NOT a clean cached home panel: if we mark
// it valid, closing the overlay can update only rows 0..311 and leave its lower
// buttons physically stuck on the AMOLED.  Keep this predicate shared by the
// decision and the cache commit so opening/closing paths cannot drift apart.
static bool homeCrossBandActive() {
  // v3.108.19: evolution rays/flash can cross the 312-row cached HOME boundary.
  // Treat the transformation itself as a cross-band overlay so every evolution
  // frame is presented in full and the first normal HOME frame is also clean.
  return pet.isEgg() || pet.ceremony != CER_NONE || pet.evolving() || menuOpen || feedMenuUntil ||
         confirmUntil || choiceKind || evolveResultUntil;
}

static bool homeNeedsFullPresent(uint32_t now) {
  const uint32_t sig = homeBottomSignature();
  const bool overlayCrossesBand = homeCrossBandActive();
  // No periodic full-screen refresh: it created a predictable long frame every
  // 10 seconds. The lower band is deterministic and gets a full present whenever
  // it actually changes, an overlay crosses it, or we return to the home screen.
  (void)now;
  return !gHomePanelValid || overlayCrossesBand || sig != gHomeBottomSig;
}

static void presentHomeFrame() {
  const uint32_t now = millis();
  const uint32_t sig = homeBottomSignature();
  if (gHomeNeedFullThisFrame) {
    gfx->flush();
    // A full transfer that contains an overlay is visually complete, but it is
    // not a reusable HOME lower-panel cache.  Leaving this false forces one
    // clean full transfer on the first frame after the overlay disappears.
    // Afterwards normal 0..311 partial presents resume with no FPS penalty.
    const bool cleanHome = !homeCrossBandActive();
    gHomePanelValid = cleanHome;
    if (cleanHome) gHomeBottomSig = sig;
  } else {
    // Row 312 is where the care panel starts. The Pokemon/poop/scene animation
    // ends above it, so transferring 0..311 preserves full animation FPS while
    // eliminating ~33% of QSPI traffic on unchanged home frames.
    canvasPresentBand(0, 312);
  }
}

void render() {
  crumbDrop();   // so a crash can name the screen it happened on
  if (uiCurrentScreen() != SCR_MAIN) gHomePanelValid = false;
  if(eggChooseOpen){if(pet.isEgg()){renderRegionPick(RPICK_FOR_START);return;}eggChooseOpen=false;}
  if (pet.awaitingStarter()) {  // primera partida: region y luego inicial
    if (!starterRegionDone) renderRegionPick(RPICK_FOR_START);
    else renderStarterSelect();
    return;
  }
  // Modal team picker first: a stale party/box or hub flag may never paint on
  // top of gym/boss selection.
  if (battleOpen) { btlLinkPoll(); renderBattle(); return; }
  if (pickOpen) { renderPick(); return; }
  if (digiDexOpen) { renderDigiDex(); return; }
  if (bagOpen) { renderBag(); return; }
  if (exploreOpen) { renderExplore(); return; }
  if (bossOpen) { renderBoss(); return; }
  if (towerOpen) { renderTower(); return; }
  if (rivalOpen) { renderRival(); return; }
  if (wildOpen) { renderWildEncounter(); return; }
  if (battleHubOpen) { renderBattleHub(); return; }
  if (galleryOpen) {
    if (galleryPick) { renderRegionPick(RPICK_FOR_DEX); return; }
    renderGallery();
    return;
  }
  if (movePickOpen) {
    renderMovePick();
    return;
  }
  if (partyOpen) {
    if (boxOpen) {
      if (boxDetail) renderBoxDetail();
      else renderBox();
    } else if (partyDetail) renderPartyDetail();
    else renderParty();
    return;
  }
  if (gameOpen) {
    renderGame();
    return;
  }
  if (sackOpen) {
    renderSack();
    return;
  }
  if (spdOpen) {
    renderSpeed();
    return;
  }
  if (hpOpen) {
    renderVitality();
    return;
  }
  if (trainOpen) {
    renderTrain();
    return;
  }
  if (kbOpen) {
    renderKeyboard();
    return;
  }
  if (clockOpen) {
    renderClock();
    return;
  }
  if (lanOpen) {
    renderLan();
    return;
  }
  if (gymOpen) {
    if (gymPick) renderRegionPick(RPICK_FOR_GYMS);
    else renderGyms();
    return;
  }
  if (playerOpen) {
    renderPlayer();
    return;
  }
  if (pet.hasLearnOffer()) {
    renderLearn();
    return;
  }
  if (cardOpen) {
    renderCard();
    return;
  }
  // Random events wait until the player is back on the home screen instead of
  // interrupting a battle, menu, Pokedex page or minigame.
  if (extras.hasEvent()) { renderRandomEvent(); return; }
  int h = sceneHour();
  gNight = h < 6 || h >= 20;
  gHomeNeedFullThisFrame = homeNeedsFullPresent(millis());
  // The scene is rendered off-screen first; no black intermediate frame is sent.
  // que un flush DMA solapado nunca capture negro a medias (anti-parpadeo)
  drawScene(currentSceneType(), millis(), gNight, pet.ceremony || gHomeNeedFullThisFrame);
  drawTopHudBand();
  drawWeatherBadge();   // v3.39+: always-visible compact current-weather indicator

  // v3.108.19: do not paint the normal name/level/status header underneath
  // the evolution ceremony. Since v3.108.16 the header has a white 1 px
  // outline, and those glyphs became conspicuous behind the EVOLUTION overlay
  // (especially at night). Keep only the neutral top band/battery/weather, then
  // let the transformation own the scene until the result card appears.
  if (pet.evolving()) {
    drawBattery();
    drawCareTabs();
    drawStreakBadge();
    drawPet();
    if (gHomeNeedFullThisFrame) {
      drawBottomHudBand();
      drawBars();
      drawButtons();
    }
    presentHomeFrame();
    return;
  }

  if (pet.ceremony) {
    const char *msg = (pet.ceremony == CER_FAREWELL) ? T(S_FAREWELL)
                      : (pet.ceremony == CER_RUNAWAY) ? T(S_RUNAWAY)
                                                      : T(S_GOODBYE);
    drawHeader(creatureName(pet.speciesId), scenePokemonNameColor(currentSceneType(), gNight), msg);
    drawCeremony();
    gfx->flush();
    return;
  }

  if (pet.isEgg()) {
    drawHeader(T(S_EGG_HDR), inkColor(), eggMsg());
    drawCareTabs();
    uiEggWasVisible = true;
    const uint8_t cracks = pet.eggCracks();
    const uint32_t eggNow = millis();
    const uint8_t theme = selectedEggTheme();
    if (theme != uiEggThemeLast) uiEggTapValid = false;
    uiEggThemeLast = theme;
    if (uiEggTapValid && eggNow - uiEggTapAt >= 560u) uiEggTapValid = false;
    const UiSprite4bpp eggFrame = eggThemeSprite(theme, eggMotionFrame(cracks, eggNow, uiEggTapAt, uiEggTapValid));
    const UiSprite4bpp *eggSpr = eggFrame.px ? &eggFrame : (cracks >= 2 ? &EGG_CRACK2 : cracks ? &EGG_CRACK1 : &EGG_BASE);
    // Real compressed/upright sprite frames, fixed ground anchor; no SD reads.
    uint16_t eggAura = pet.eggRarity() == R_LEGENDARIO ? C565(0xf1,0xd4,0x6b) :
                       pet.eggRarity() >= R_RARO ? C565(0xc9,0xb6,0xee) :
                       C565(0xf2,0xe7,0xc9);
    // The egg used to float 18 px above the same ground line used by the
    // creature sprites. Lower it so its shell visually rests on PET_GROUND.
    const int eggCy = HOME_EGG_CY;
    if (pet.eggRarity() >= R_RARO) {
      gfx->drawCircle(CX, eggCy, HOME_EGG_AURA_R, lerp565(eggAura, gNight ? UI_BG_NIGHT : UI_BG_DAY, 5, 16));
      gfx->drawCircle(CX, eggCy, HOME_EGG_AURA_R-1, eggAura);
    }
    if (eggFrame.px) drawEggArt(&eggFrame, CX - HOME_EGG_SIZE/2, eggCy - HOME_EGG_SIZE/2, HOME_EGG_SIZE);
    else drawUiSprite4bpp(eggSpr, CX - 60, eggCy - 60, 5);
    if (pet.eggRarity() >= R_RARO) {
      const char *rar = (pet.eggRarity() == R_LEGENDARIO) ? T(S_EGG_LEGEND) : T(S_EGG_RARE);
      gfx->setTextColor(pet.eggRarity() == R_LEGENDARIO ? UI_BAR_WARN : (gNight ? UI_WHITE : 0x4C98));
      uiSetTextSize(2);
      uiSetCursor(CX - uiTextHalfWidth(rar, 2), 316);
      gfx->print(rar);
    }
    char reg[24];
    snprintf(reg, sizeof(reg), T(S_POKEDEX_FMT), pet.registeredCount(), regionDexCount(REGION_ALL));
    // Full-height habitat is already present; keep the lower background visible.
    gfx->setTextColor(inkColor());
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(reg, 2), 344);
    gfx->print(reg);

    if (pet.huntTargetDex() >= 1) {
      char hunt[48];
      int16_t hd = pet.huntTargetDex();
      if (pet.isRegistered(hd))
        snprintf(hunt, sizeof(hunt), "찾기: %s  %u/6", localizedSpeciesName(hd), pet.huntMisses());
      else
        snprintf(hunt, sizeof(hunt), "찾기: N.%03d  %u/6", hd, pet.huntMisses());
      gfx->setTextColor(inkColor());
      uiDrawCenteredFit(hunt, CX, 358, 420, 2, 1);
    }

    // Which generation this egg comes from. It lives HERE rather than in the
    // settings screen because this is the only moment it does anything: the
    // species is decided when the egg appears, so choosing the region is
    // something you do to the egg in front of you.
    drawEggRegion();
  } else {
    if (uiEggWasVisible) {
      uiEggWasVisible = false;
      uiHatchFxUntil = millis() + 1000UL;
    }
    if (uiHatchFxUntil && (int32_t)(uiHatchFxUntil - millis()) > 0) {
      uint32_t leftFx = uiHatchFxUntil - millis();
      drawHeader("부화!", scenePokemonNameColor(currentSceneType(), gNight), "새로운 친구가 태어났어요");
      drawCareTabs();
      if (leftFx > 620UL) {
        const bool compressed = leftFx > 800UL;
        if (!compressed) {
          uint16_t glow = (leftFx & 0x80U) ? UI_WHITE : UI_BAR_WARN;
          gfx->drawCircle(CX, HOME_EGG_CY, HOME_EGG_AURA_R, glow);
          gfx->drawCircle(CX, HOME_EGG_CY, HOME_EGG_AURA_R-1, glow);
        }
        const UiSprite4bpp hatchFrame = eggThemeSprite(uiEggThemeLast, compressed ? 7 : 3);
        if (hatchFrame.px) drawEggArt(&hatchFrame, CX - HOME_EGG_SIZE/2, HOME_EGG_CY - HOME_EGG_SIZE/2, HOME_EGG_SIZE);
        else drawUiSprite4bpp(&EGG_GLOW, CX - 60, HOME_EGG_CY - 60, 5);
      } else {
        drawPet();
        // The original PenC frame has a specific baby. Draw the real hatch result
        // instead, then composite only the themed shell and fragments.
        const UiSprite4bpp shellFrame = eggThemeSprite(uiEggThemeLast, 4);
        if (shellFrame.px) drawEggArt(&shellFrame, CX - HOME_EGG_SIZE/2, HOME_EGG_CY - HOME_EGG_SIZE/2, HOME_EGG_SIZE);
        else drawUiSprite4bpp(&EGG_SHELL, CX - 60, HOME_EGG_CY - 60, 5);
        if (pet.shiny) drawShinyFxAt(CX, PET_CY - 12, uiHatchFxUntil);
      }
      drawCareTabs(); // hatch art must not cover slot controls
      gfx->setTextColor(UI_BAR_WARN);
      uiDrawCenteredFit(creatureName(pet.speciesId), CX, 316, 330, 3, 1);
      gfx->flush();
      return;
    }
    if (uiHatchFxUntil) uiHatchFxUntil = 0;
    char name[48];
    const char *base = pet.nick[0] ? pet.nick : creatureName(pet.speciesId);
    snprintf(name, sizeof(name), T(S_NAME_FMT), pet.shiny ? "*" : "", base, pet.level());
    drawHeader(name, scenePokemonNameColor(currentSceneType(), gNight), statusMsg());
    drawCareTabs();
    drawStreakBadge();
    gInfoHomeBoundsValid=false;
    gInfoCaptureHome=true;
    drawPet();
    gInfoCaptureHome=false;
    drawHomeInfoEmote();
    drawBath();
    drawPoops();
    drawItemUseFx(CX, PET_CY - 10);
    // The lower controls are static for many animation frames. Draw them only
    // when their signature changed (or a full safety/overlay present is due).
    // On partial frames the physical AMOLED keeps the already-correct lower
    // panel while the upper 312 rows continue at the full animation cadence.
    if (gHomeNeedFullThisFrame) {
      // v3.108.10: bring back only a very light darkening band so the four
      // care bars stay readable, but keep the user-made biome visible.
      drawBottomHudBand();
      drawBars();
      drawButtons();
    }
    drawCelebration();
    if (pet.canRunawayNow()) drawRunawayButton();          // CTA sombrio: escapada (abandono)
    // Voluntary farewell/retirement is intentionally menu-only.
  }

  if (pet.sleeping) {
    gfx->setTextColor(UI_INK_NIGHT);
    uiSetTextSize(3);
    uiSetCursor(320, 130);
    gfx->print("Zz");
  }

  // Classic one-tap food selector, expanded with two portals instead of
  // replacing it with a persistent inventory screen. From left to right:
  // red / blue / green berry / earned items / type TMs.
  if (feedMenuUntil) {
    if (millis() > feedMenuUntil) {
      feedMenuUntil = 0;
    } else {
      gfx->fillRoundRect(FEED_MENU_X, FEED_MENU_Y, FEED_MENU_W, FEED_MENU_H, 14, UI_WHITE);
      gfx->drawRoundRect(FEED_MENU_X, FEED_MENU_Y, FEED_MENU_W, FEED_MENU_H, 14, inkColor());
      drawMap(SPR_ICON_FOOD,    16, feedMenuCenter(0) - 24, 296, 3, false);
      drawMap(SPR_ICON_BERRY_B, 16, feedMenuCenter(1) - 24, 296, 3, false);
      drawMap(SPR_ICON_BERRY_G, 16, feedMenuCenter(2) - 24, 296, 3, false);

      // Earned-item bag: procedural icon, so no new SD/GitHub image asset.
      uint16_t ik = inkColor();
      gfx->drawRoundRect(feedMenuCenter(3) - 19, 302, 38, 34, 7, ik);
      gfx->drawRoundRect(feedMenuCenter(3) - 10, 296, 20, 12, 6, ik);
      gfx->fillRect(feedMenuCenter(3) - 2, 311, 4, 16, ik);
      gfx->fillRect(feedMenuCenter(3) - 8, 317, 16, 4, ik);

      // TM portal: deliberately text-like and high contrast at 466x466.
      gfx->fillRoundRect(feedMenuCenter(4) - 21, 299, 42, 38, 8, C565(0x55, 0x69, 0xb7));
      gfx->drawRoundRect(feedMenuCenter(4) - 21, 299, 42, 38, 8, ik);
      gfx->setTextColor(UI_WHITE);
      uiSetTextSize(2);
      uiSetCursor(feedMenuCenter(4) - uiTextHalfWidth("TM", 2), 309);
      gfx->print("TM");
    }
  }

  // dialogo "soltar?" (pulsacion larga sobre el bicho)
  if (confirmUntil) {
    if (millis() > confirmUntil) {
      confirmUntil = 0;
    } else {
      gfx->fillRoundRect(94, 168, 278, 152, 16, UI_WHITE);
      gfx->drawRoundRect(94, 168, 278, 152, 16, UI_INK);
      char q[96];
      snprintf(q, sizeof(q), T(S_RELEASE_FMT), creatureName(pet.speciesId));
      gfx->setTextColor(UI_INK);
      uiSetTextSize(2);
      uiSetCursor(CX - uiTextHalfWidth(q, 2), 196);
      gfx->print(q);
      gfx->fillRoundRect(118, 252, 100, 52, 12, UI_BAR_OK);
      gfx->setTextColor(UI_WHITE);
      uiSetCursor(118 + (100 - uiTextWidth(T(S_YES), 2)) / 2, 270);
      gfx->print(T(S_YES));
      gfx->fillRoundRect(248, 252, 100, 52, 12, UI_BAR_BAD);
      uiSetCursor(248 + (100 - uiTextWidth(T(S_NO), 2)) / 2, 270);
      gfx->print(T(S_NO));
    }
  }

  // dialogo de decision (evolucionar/mantener, despedirse/quedaros)
  if (choiceKind) {
    if (millis() > choiceUntil) choiceKind = 0;
    else drawChoiceDialog();
  }

  // "<name> joined the party!" after a farewell or release
  if (partyBannerUntil) {
    if (millis() > partyBannerUntil) {
      partyBannerUntil = 0;
    } else {
      char b[96];
      snprintf(b, sizeof(b), T(S_PARTY_JOINED), partyBannerName);
      gfx->fillRoundRect(53, 176, 360, 74, 16, UI_BAR_OK);
      gfx->drawRoundRect(53, 176, 360, 74, 16, UI_INK);
      gfx->setTextColor(UI_WHITE);
      uiSetTextSize(2);
      uiSetCursor(CX - uiTextHalfWidth(b, 2), 206);
      gfx->print(b);
    }
  }

  if (eventResultUntil) {
    if (millis() > eventResultUntil) eventResultUntil = 0;
    else {
      gfx->fillRoundRect(63, 176, 340, 72, 16, C565(0x56,0x7b,0x61));
      gfx->drawRoundRect(63, 176, 340, 72, 16, UI_INK);
      gfx->setTextColor(UI_WHITE);
      uiDrawCenteredFit(eventResultText, CX, 198, 308, 2, 1);
    }
  }

  drawEvolutionResultCard();

  if (menuOpen) drawMenu();

  presentHomeFrame();
}

// ---------- 방어 훈련: 게이지 타이밍 ----------

static int16_t defenseNeedleX(uint32_t now) {
  const int range = DEF_GAUGE_W - 12;
  uint16_t speed = (uint16_t)(155 + defRound * 10);  // px/s, gently faster each round
  uint32_t oneWay = (uint32_t)range * 1000UL / (speed ? speed : 1);
  if (oneWay < 650) oneWay = 650;
  uint32_t cycle = oneWay * 2UL;
  uint32_t t = cycle ? (now - defRoundStarted) % cycle : 0;
  int dx = (t <= oneWay)
             ? (int)((uint64_t)range * t / oneWay)
             : (int)((uint64_t)range * (cycle - t) / oneWay);
  // Alternate the starting side so twelve rounds do not feel identical.
  if (defRound & 1) dx = range - dx;
  return (int16_t)(DEF_GAUGE_X + 6 + dx);
}

static int defensePerfectHalf() {
  int v = 31 - (int)defRound;
  return v < 19 ? 19 : v;
}
static int defenseGoodHalf() {
  int v = 68 - (int)defRound * 2;
  return v < 46 ? 46 : v;
}
static int defenseBlockHalf() {
  int v = 108 - (int)defRound * 2;
  return v < 84 ? 84 : v;
}

// Training drops ----------------------------------------------------------
// A properly completed training session always earns five selectable IV berries.
// A 30% bonus roll upgrades the total reward to nine; the player chooses which
// of ATK/DEF/SPE/HP receives each berry in the compact bag.
static uint8_t grantTrainingIvBerry(bool completed, uint8_t &count) {
  count = 0;
  if (!completed) return XITEM_COUNT;
  uint8_t id = XITEM_IV;
  count = random(100) < 30 ? 9 : 5;
  extras.giveItem(id, count);
  return id;
}

// Separate from the original XITEM_SHINY/반짝부적. This rare berry changes the
// CURRENT Pokemon or Digimon and never consumes or replaces the next-egg Shiny boost.
static bool grantTrainingShinyBerry(bool completed) {
  if (!completed || random(100) >= 30) return false;  // 30% per proper completion
  extras.giveItem(XITEM_SHINY_BERRY, 1);
  return true;
}

static void finishDefense() {
  if (gameOverUntil) return;
  gameNewHi = gameScore > pet.gameHi;
  extras.beginBatch();
  gameGain = pet.playResult(gameScore);
  bool rewardReady = defRound >= DEF_ROUNDS;
  gameIvReward = grantTrainingIvBerry(rewardReady, gameIvRewardCount);
  gameShinyBerryReward = grantTrainingShinyBerry(rewardReady);
  extras.endBatch(false);
  queueTrainingPersist();
  sfxPlay(!gameScore ? SFX_DENY : (gameShinyBerryReward || gameIvRewardCount > 1 || gameNewHi ? SFX_MEDAL : SFX_LEVEL));
  gameOverUntil = millis() ? millis() : 1;
}

void startGame() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  gameOpen = true;
  gameOverUntil = 0;
  gameScore = 0;
  gameGain = 0;
  gameNewHi = false;
  gameIvReward = XITEM_COUNT;
  gameIvRewardCount = 0;
  gameShinyBerryReward = false;
  defRound = 0;
  defBlocks = defGoods = defPerfects = 0;
  defRoundStarted = millis();
  defFeedbackUntil = 0;
  defFeedback = 0;
  defStoppedX = CX;
}

void leaveGame() {
  if (!gameOverUntil && gameOpen) finishDefense();
  gameOpen = false;
  digiReact(DIGI_ANIM_TRAIN);
}

void leaveSack() {
  if (!sackOverUntil) {
    extras.beginBatch();
    pet.trainStrength(sackHits);
    extras.endBatch(false);
    queueTrainingPersist();
  }
  sackOpen = false;
  digiReact(DIGI_ANIM_TRAIN);
}

void leaveSpeed() {
  if (!spdOverUntil) {
    extras.beginBatch();
    pet.trainSpeed(spdHits);
    extras.endBatch(false);
    queueTrainingPersist();
  }
  spdOpen = false;
  digiReact(DIGI_ANIM_TRAIN);
}

void gameTap(int16_t x, int16_t y) {
  (void)x; (void)y;
  if (gameOverUntil) { gameOpen = false; digiReact(DIGI_ANIM_TRAIN); return; }
  uint32_t now = millis();
  // Ignore extra touches during the short result flash. This is both easier to
  // understand and prevents accidental double scoring from touch bounce.
  if (defFeedbackUntil && (int32_t)(defFeedbackUntil - now) > 0) return;
  if (defRound >= DEF_ROUNDS) return;

  int16_t nx = defenseNeedleX(now);
  defStoppedX = nx;
  int dist = abs((int)nx - CX);
  int pHalf = defensePerfectHalf();
  int gHalf = defenseGoodHalf();
  int bHalf = defenseBlockHalf();

  if (dist <= pHalf) {
    gameScore += 3;
    defPerfects++;
    defFeedback = 3;
  } else if (dist <= gHalf) {
    gameScore += 2;
    defGoods++;
    defFeedback = 2;
  } else if (dist <= bHalf) {
    gameScore += 1;
    defBlocks++;
    defFeedback = 1;
  } else {
    defFeedback = 4;
  }

  sfxPlay(defFeedback == 3 ? SFX_MEDAL : defFeedback == 2 ? SFX_LEVEL : defFeedback == 1 ? SFX_PLAY : SFX_DENY);
  defRound++;
  if (defFeedback < 4) startTrainingFx(nx, DEF_GAUGE_Y + DEF_GAUGE_H / 2, defFeedback);
  defFeedbackUntil = now + DEF_FEEDBACK_MS;
}

// Kept under the historical name because loop() already calls it. The new
// gauge game has no physics or collisions: this function only advances from a
// feedback flash to the next round, which makes it extremely cheap and stable.
static void stepDefenseGauge(uint32_t now) {
  if (gameOverUntil) return;
  if (defFeedbackUntil && (int32_t)(now - defFeedbackUntil) >= 0) {
    defFeedbackUntil = 0;
    defFeedback = 0;
    if (defRound >= DEF_ROUNDS) {
      finishDefense();
      return;
    }
    defRoundStarted = now;
  }
}

// Fast training backdrop: keeps the current Pokemon type palette but avoids the
// many tiny decorative draw calls of the full habitat. The full habitat remains
// on the home screen; training prioritizes consistent frame pacing and contrast.
static void drawTrainingBackdrop(uint8_t type, uint32_t now, float scroll, int groundY) {
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  uint16_t top, bot;
  typeSkyColors(type, night, sceneHour(), top, bot);
  gfx->fillRect(0, 0, 466, groundY / 2, top);
  gfx->fillRect(0, groundY / 2, 466, groundY - groundY / 2, bot);
  uint16_t soil = typeGroundColor(type);
  if (night) soil = lerp565(soil, C565(0x16, 0x1c, 0x30), 9, 16);
  uint16_t dark = lerp565(soil, C565(0x10, 0x18, 0x20), night ? 11 : 7, 16);
  uint16_t pale = lerp565(soil, UI_WHITE, night ? 2 : 6, 16);
  gfx->fillRect(0, groundY, 466, 466 - groundY, soil);
  gfx->fillRect(0, groundY - 5, 466, 5, dark);

  // Low-cost parallax landmarks and ground dashes communicate motion.
  int off = ((int)(scroll * 0.22f)) % 150;
  for (int i = -1; i < 4; i++) {
    int x = i * 150 - off;
    gfx->fillRoundRect(x, groundY - 56, 92, 30, 15, pale);
  }
  int goff = ((int)scroll) % 92;
  for (int i = -1; i < 7; i++) {
    int x = i * 92 - goff;
    gfx->fillRect(x, groundY + 28, 48, 5, dark);
  }
}

static void drawGaugeBackdrop(uint8_t type) {
  // Deliberately tiny draw budget: no SD sprite, no parallax, no particles.
  // The old defence game could hitch while drawing a PMD frame at the same time
  // as touch/audio work. A few solid primitives keep frame pacing predictable.
  uint16_t base = lerp565(typeColor(type), UI_WHITE, 12, 16);
  uint16_t rim  = lerp565(typeColor(type), RGB565_BLACK, 5, 16);
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, base);
  gfx->drawCircle(CX, CY, 229, rim);
  gfx->drawCircle(CX, CY, 228, rim);
}

void renderGame() {
  uint32_t now = millis();
  uint8_t type = currentSceneType();
  drawGaugeBackdrop(type);

  if (gameOverUntil) {
    gfx->fillRoundRect(62, 82, 342, 300, 24, UI_WHITE);
    gfx->drawRoundRect(62, 82, 342, 300, 24, UI_INK);
    gfx->setTextColor(UI_INK);
    uiSetTextSize(3);
    uiSetCursor(CX - uiTextHalfWidth("방어 훈련 종료!", 3), 108);
    gfx->print("방어 훈련 종료!");
    char b[64];
    snprintf(b, sizeof(b), "점수 %u / 36", (unsigned)gameScore);
    uiSetTextSize(4); uiSetCursor(CX-uiTextHalfWidth(b,4),158); gfx->print(b);
    snprintf(b, sizeof(b), "PERFECT %u · GOOD %u", (unsigned)defPerfects,
             (unsigned)defGoods);
    uiSetTextSize(2); uiSetCursor(CX-uiTextHalfWidth(b,2),216); gfx->print(b);
    snprintf(b, sizeof(b), "BLOCK %u", (unsigned)defBlocks);
    uiSetCursor(CX-uiTextHalfWidth(b,2),246); gfx->print(b);
    snprintf(b, sizeof(b), "방어 +%u", (unsigned)gameGain);
    gfx->setTextColor(UI_BAR_OK); uiSetTextSize(3);
    uiSetCursor(CX-uiTextHalfWidth(b,3),286); gfx->print(b);
    if (gameIvReward < XITEM_COUNT && gameIvRewardCount) {
      snprintf(b, sizeof(b), "훈련 보상: %s x%u", extras.itemNameKo(gameIvReward), (unsigned)gameIvRewardCount);
      gfx->setTextColor(UI_BAR_OK);
      uiDrawCenteredFit(b, CX, 306, 318, 2, 1);
    }
    if (gameShinyBerryReward) {
      snprintf(b, sizeof(b), "희귀 보상: %s x1", extras.itemNameKo(XITEM_SHINY_BERRY));
      gfx->setTextColor(UI_BAR_WARN);
      uiDrawCenteredFit(b, CX, 326, 318, 2, 1);
    }
    const char *foot = gameNewHi ? "신기록!  터치해서 돌아가기" : "터치해서 돌아가기";
    gfx->setTextColor(gameNewHi ? UI_BAR_WARN : UI_TRACK); uiSetTextSize(2);
    uiSetCursor(CX-uiTextHalfWidth(foot,2),352); gfx->print(foot);
    gfx->flush();
    return;
  }

  bool feedbackActive = defFeedbackUntil && (int32_t)(defFeedbackUntil-now)>0;

  // Header: fixed 12 attempts, so there is no timer and no sudden game-over.
  gfx->fillRoundRect(82, 28, 302, 72, 16, UI_WHITE);
  gfx->drawRoundRect(82, 28, 302, 72, 16, UI_INK);
  gfx->setTextColor(UI_INK); uiSetTextSize(3);
  uiSetCursor(CX-uiTextHalfWidth("방어 게이지",3),43); gfx->print("방어 게이지");
  char b[40];
  uint8_t shownRound = feedbackActive ? defRound : (uint8_t)(defRound < DEF_ROUNDS ? defRound + 1 : DEF_ROUNDS);
  snprintf(b, sizeof(b), "%u / %u   점수 %u", (unsigned)shownRound,
           (unsigned)DEF_ROUNDS, (unsigned)gameScore);
  gfx->setTextColor(UI_TRACK); uiSetTextSize(1);
  uiSetCursor(CX-uiTextHalfWidth(b,1),82); gfx->print(b);

  // Pixel-art shield sprite. Feedback swaps frames instead of redrawing a
  // primitive emblem, matching the visual language of the pet sprites.
  uint16_t tc = typeColor(type);
  gfx->fillCircle(CX, 154, 54, UI_WHITE);
  gfx->drawCircle(CX, 154, 54, tc);
  drawTrainingArt(feedbackActive && defFeedback >= 1 && defFeedback <= 3
                    ? ART_SHIELD_SUCCESS : ART_SHIELD_IDLE, CX - 48, 106, 2);

  int pHalf = defensePerfectHalf();
  int gHalf = defenseGoodHalf();
  int bHalf = defenseBlockHalf();

  // Gauge body and nested success zones. The zones narrow only gently as the
  // rounds progress, keeping the game accessible while still rewarding timing.
  gfx->fillRoundRect(DEF_GAUGE_X, DEF_GAUGE_Y, DEF_GAUGE_W, DEF_GAUGE_H, 13, UI_WHITE);
  gfx->drawRoundRect(DEF_GAUGE_X, DEF_GAUGE_Y, DEF_GAUGE_W, DEF_GAUGE_H, 13, UI_INK);
  uint16_t blockC = lerp565(UI_BAR_OK, UI_WHITE, 9, 16);
  uint16_t goodC  = lerp565(UI_BAR_WARN, UI_WHITE, 7, 16);
  gfx->fillRect(CX-bHalf, DEF_GAUGE_Y+5, bHalf*2, DEF_GAUGE_H-10, blockC);
  gfx->fillRect(CX-gHalf, DEF_GAUGE_Y+5, gHalf*2, DEF_GAUGE_H-10, goodC);
  gfx->fillRect(CX-pHalf, DEF_GAUGE_Y+5, pHalf*2, DEF_GAUGE_H-10, UI_BAR_WARN);
  gfx->drawFastVLine(CX, DEF_GAUGE_Y-8, DEF_GAUGE_H+16, UI_INK);

  int16_t needleX = feedbackActive ? defStoppedX : defenseNeedleX(now);
  gfx->fillRoundRect(needleX-4, DEF_GAUGE_Y-13, 8, DEF_GAUGE_H+26, 4, UI_BAR_BAD);
  gfx->drawFastVLine(needleX, DEF_GAUGE_Y-11, DEF_GAUGE_H+22, UI_WHITE);

  gfx->setTextColor(UI_TRACK); uiSetTextSize(1);
  const char *zones = "바깥 BLOCK · 안쪽 GOOD · 중앙 PERFECT";
  uiSetCursor(CX-uiTextHalfWidth(zones,1), DEF_GAUGE_Y+56);
  gfx->print(zones);

  if (feedbackActive) {
    const char *msg = defFeedback==3 ? "PERFECT! +3" : defFeedback==2 ? "GOOD! +2" :
                      defFeedback==1 ? "BLOCK! +1" : "MISS! +0";
    uint16_t c = defFeedback==3 ? UI_BAR_WARN : defFeedback==2 ? UI_BAR_OK :
                 defFeedback==1 ? typeColor(type) : UI_BAR_BAD;
    gfx->fillRoundRect(121,326,224,54,14,UI_WHITE);
    gfx->drawRoundRect(121,326,224,54,14,c);
    gfx->setTextColor(c); uiSetTextSize(3);
    uiSetCursor(CX-uiTextHalfWidth(msg,3),341); gfx->print(msg);
  } else {
    gfx->setTextColor(UI_INK); uiSetTextSize(2);
    const char *hint = "바늘이 가운데 올 때 터치!";
    uiSetCursor(CX-uiTextHalfWidth(hint,2),342); gfx->print(hint);
  }

  gfx->setTextColor(UI_TRACK); uiSetTextSize(1);
  const char *sub = "제한시간 없음 · 12번 도전 · 중앙에 가까울수록 높은 점수";
  uiSetCursor(CX-uiTextHalfWidth(sub,1),410); gfx->print(sub);
  drawTrainingFx();
  gfx->flush();
}

// ---------- saco de entrenamiento (entrena la fuerza) ----------

void startSack() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  sackOpen = true;
  sackUntil = millis() + 15000;
  sackOverUntil = 0;
  sackHits = 0;
  sackShake = 0;
  sackArtHitUntil = 0;
  sackNewHi = false;
  sackIvReward = XITEM_COUNT;
  sackIvRewardCount = 0;
  sackShinyBerryReward = false;
}

void sackTap() {
  if ((int32_t)(millis() - sackUntil) >= 0) return;  // deadline reached
  sackHits++;
  sackArtHitUntil = millis() + 110;
  sackShake = 16;  // sacude el saco
  startTrainingFx(CX + ((sackHits & 1U) ? 28 : -28), 164, (sackHits % 5 == 0) ? 3 : 1);
}

void drawGameScene();  // prototipo (definida mas abajo)

static void finishSack(uint32_t now) {
  if (!sackOpen || sackOverUntil) return;
  sackNewHi = (sackHits > pet.strHi);
  extras.beginBatch();
  sackGain = pet.trainStrength(sackHits);
  bool rewardReady = sackHits > 0;
  sackIvReward = grantTrainingIvBerry(rewardReady, sackIvRewardCount);
  sackShinyBerryReward = grantTrainingShinyBerry(rewardReady);
  extras.endBatch(false);
  queueTrainingPersist();
  sfxPlay(!sackHits ? SFX_DENY : (sackShinyBerryReward || sackIvRewardCount > 1 || sackNewHi ? SFX_MEDAL : SFX_PLAY));
  sackOverUntil = now + 3500;
}

void renderSack() {
  uint32_t now = millis();
  // v3.22: the full type habitat was expensive to redraw during rapid tapping.
  // Use the same lightweight training backdrop as speed/defence so hit input
  // remains responsive while keeping the current Pokemon's type palette.
  drawTrainingBackdrop(currentSceneType(), now, 0.0f, 376);
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  uint16_t ink = night ? UI_INK_NIGHT : UI_INK;

  // pantalla de resultado
  if (sackOverUntil) {
    char b[20];
    snprintf(b, sizeof(b), T(S_HITS_FMT), sackHits);
    gfx->setTextColor(ink);
    uiSetTextSize(4);
    uiSetCursor(CX - uiTextHalfWidth(b, 4), 150);
    gfx->print(b);
    char g[18];
    snprintf(g, sizeof(g), T(S_STR_GAIN_FMT), sackGain);
    gfx->setTextColor(UI_BAR_BAD);
    uiSetTextSize(3);
    uiSetCursor(CX - uiTextHalfWidth(g, 3), 210);
    gfx->print(g);
    uiSetTextSize(2);
    if (sackNewHi && sackHits > 0) {
      gfx->setTextColor(UI_BAR_WARN);
      uiSetCursor(CX - uiTextHalfWidth(T(S_NEW_RECORD), 2), 256);
      gfx->print(T(S_NEW_RECORD));
    } else {
      char r[18];
      snprintf(r, sizeof(r), T(S_RECORD_FMT), pet.strHi);
      gfx->setTextColor(ink);
      uiSetCursor(CX - uiTextHalfWidth(r, 2), 256);
      gfx->print(r);
    }
    if (sackIvReward < XITEM_COUNT && sackIvRewardCount) {
      char rw[72]; snprintf(rw, sizeof(rw), "훈련 보상: %s x%u", extras.itemNameKo(sackIvReward), (unsigned)sackIvRewardCount);
      gfx->setTextColor(UI_BAR_OK);
      uiDrawCenteredFit(rw, CX, 298, 390, 2, 1);
    }
    if (sackShinyBerryReward) {
      char rw[72]; snprintf(rw, sizeof(rw), "희귀 보상: %s x1", extras.itemNameKo(XITEM_SHINY_BERRY));
      gfx->setTextColor(UI_BAR_WARN);
      uiDrawCenteredFit(rw, CX, 320, 390, 2, 1);
    }
    gfx->setTextColor(ink);
    uiDrawCenteredFit("터치해서 돌아가기", CX, 354, 290, 2, 1);
    gfx->flush();
    return;
  }



  // A tap holds the supplied bent-bag frame for 110 ms, including rapid taps.
  // Shared chain anchor prevents an artificial jump between the two images.
  sackShake *= 0.84f;
  int off = (int)(sackShake * sinf(now * 0.05f));
  int sx = CX + off;
  uint8_t sackArt = uiFxActive(sackArtHitUntil, now) ? ART_SACK_HIT : ART_SACK_IDLE;
  drawTrainingArt(sackArt, sx - 72, 48, 3);

  // contador de golpes
  char buf[8];
  snprintf(buf, sizeof(buf), "%u", sackHits);
  gfx->setTextColor(ink);
  uiSetTextSize(6);
  uiSetCursor(CX - uiTextHalfWidth(buf, 6), 268);
  gfx->print(buf);

  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_HIT_FAST), 2), 322);
  gfx->print(T(S_HIT_FAST));

  // barra de tiempo
  uint32_t left = (int32_t)(sackUntil - now) > 0 ? sackUntil - now : 0;
  int bw = 280, fw = (int)((uint32_t)bw * left / 15000);
  gfx->fillRoundRect(CX - bw / 2, 350, bw, 16, 5, UI_TRACK);
  if (fw > 2) gfx->fillRoundRect(CX - bw / 2, 350, fw, 16, 5, UI_BAR_OK);

  drawTrainingFx();
  gfx->flush();
}

// fondo del minijuego: hatibat del bicho (cielo por hora + suelo del bioma)
void drawGameScene() {
  int hh = sceneHour();
  bool night = hh < 6 || hh >= 20;
  drawTypeScene(currentSceneType(), millis(), night, 376);
}

// ---------- ficha del bicho (deslizar vertical) ----------

// una fila de la ficha: etiqueta, barra, valor y (si iv != IV_NONE) el valor
// individual que fija el techo de ese stat
// (sin argumento por defecto: el generador de prototipos de Arduino los
// descarta y las llamadas que lo omitan no compilarian)
#define IV_NONE 0xFF
void drawCardStat(int y, const char *label, uint16_t val, uint16_t maxBar,
                  uint16_t color, uint8_t iv) {
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(70, y);
  gfx->print(label);
  // The bar used to start at 112, which leaves 42px for a label drawn at size 2
  // -- three characters. BOND (EN), LIEN (FR) and LACO (PT) are four, so the
  // label ran under the bar. 132 fits five, with the bar narrowed to keep the
  // number clear of it.
  int bw = 130;
  int fw = (int)val * bw / maxBar;
  if (fw > bw) fw = bw;
  gfx->fillRoundRect(132, y + 2, bw, 11, 3, UI_TRACK);
  if (fw > 2) gfx->fillRoundRect(132, y + 2, fw, 11, 3, color);
  char num[8];
  snprintf(num, sizeof(num), "%u", val);
  uiSetCursor(272, y);
  gfx->print(num);
  if (iv != IV_NONE) {
    char b[10];
    snprintf(b, sizeof(b), T(S_IV_FMT), iv);
    // IV is decision-critical information, so ordinary values use full black
    // instead of the low-contrast disabled-text grey. Prefer size 3; localized
    // labels that need more room automatically fall back to size 2.
    gfx->setTextColor(iv >= 31 ? UI_BAR_WARN : UI_INK);
    uiDrawLeftFit(b, 326, y - 4, 100, 3, 2);
  }
}

// ---------- ajuste de hora en pantalla (deslizar abajo) ----------
// El usuario pone su hora LOCAL a ojo; el firmware la usa tal cual, asi que
// no hay que gestionar zona horaria. Preserva el dia (no rompe racha/edad).

void openClock() {
  uint32_t e = pet.lastSeenEpoch ? pet.lastSeenEpoch : rtcEpoch();
  clockH = (e / 3600) % 24;
  clockM = (e / 60) % 60;
  batteryDiagOpen = false;
  clockOpen = true;
}

void applyClock() {
  uint32_t base = pet.lastSeenEpoch ? pet.lastSeenEpoch : rtcEpoch();
  uint32_t e = (base / 86400) * 86400 + (uint32_t)clockH * 3600 + (uint32_t)clockM * 60;
  rtcSetEpoch(e);
  pet.setClock(e);
  batteryDiagOpen = false;
  clockOpen = false;
}

void drawClockBtn(int x, int y, const char *l) {
  gfx->fillRoundRect(x, y, 58, 58, 12, UI_WHITE);
  gfx->drawRoundRect(x, y, 58, 58, 12, UI_INK);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(4);
  uiSetCursor(x + 17, y + 15);
  gfx->print(l);
}

#define AUDIO_TOGGLE_GAME 0
#define AUDIO_TOGGLE_BUTTON 1

// Keep the parameter as a built-in type. Arduino's .ino preprocessor may emit
// function prototypes before user-defined enum declarations, which caused the
// v3.41 GitHub build failure (AudioToggleKind has not been declared).
static void drawAudioTogglePill(int x, int y, int w, int h, bool on, uint8_t kind) {
  uint16_t fill = UI_WHITE;
  if (on) fill = (kind == AUDIO_TOGGLE_GAME) ? UI_BAR_OK : UI_BAR_WARN;
  gfx->fillRoundRect(x, y, w, h, 8, fill);
  gfx->drawRoundRect(x, y, w, h, 8, UI_INK);

  uint16_t ink = on ? UI_BG_DAY : UI_INK;
  int ix = x + 10;
  int iy = y + 6;

  if (kind == AUDIO_TOGGLE_GAME) {
    // Pixel-style music note icon.
    gfx->drawLine(ix + 9, iy + 1, ix + 9, iy + 13, ink);
    gfx->drawLine(ix + 18, iy, ix + 18, iy + 11, ink);
    gfx->drawLine(ix + 9, iy + 1, ix + 18, iy, ink);
    gfx->fillCircle(ix + 6, iy + 15, 3, ink);
    gfx->fillCircle(ix + 16, iy + 13, 3, ink);
  } else {
    // Small button + sound waves icon for UI beeps.
    gfx->fillRoundRect(ix + 1, iy + 4, 12, 10, 3, ink);
    gfx->drawLine(ix + 14, iy + 9, ix + 17, iy + 9, ink);
    gfx->drawLine(ix + 18, iy + 7, ix + 18, iy + 11, ink);
    gfx->drawLine(ix + 20, iy + 7, ix + 23, iy + 9, ink);
    gfx->drawLine(ix + 20, iy + 11, ix + 23, iy + 9, ink);
    gfx->drawLine(ix + 24, iy + 5, ix + 28, iy + 9, ink);
    gfx->drawLine(ix + 24, iy + 13, ix + 28, iy + 9, ink);
  }

  const int cx = x + w - 18;
  const int cy = y + h / 2;
  if (on) {
    uint16_t badge = (kind == AUDIO_TOGGLE_GAME) ? C565(0x28, 0x87, 0x45)
                                                  : C565(0xd2, 0x82, 0x25);
    gfx->fillCircle(cx, cy, 7, badge);
    gfx->drawLine(cx - 4, cy + 0, cx - 1, cy + 3, UI_BG_DAY);
    gfx->drawLine(cx - 1, cy + 3, cx + 4, cy - 3, UI_BG_DAY);
  } else {
    gfx->drawCircle(cx, cy, 7, UI_TRACK);
    gfx->drawLine(cx - 4, cy + 4, cx + 4, cy - 4, UI_TRACK);
  }
}

// Sound settings share the time/settings screen. Two compact rows keep game
// audio and the handheld-style button beep independently controllable.
#define GAME_SND_Y 286
#define BTN_SND_Y 324
#define SND_ROW_H 30
#define SND_TOGGLE_X 24
#define SND_TOGGLE_W 112
#define VOL_MINUS_X 148
#define VOL_PLUS_X 278
#define VOL_BTN_W 44
#define VOL_METER_X 202
#define VOL_METER_W 62
#define LANG_PILL_Y GAME_SND_Y
#define LANG_PILL_H SND_ROW_H
#define LANG_PILL_X 338
#define LANG_PILL_W 94
#define SND_TEST_X 338
#define SND_TEST_W 94
#define CLOCK_OK_Y 370
static const char *const LANG_CODES[LANG_COUNT] = { "ES", "EN", "FR", "DE", "IT", "PT", "KO" };
#define BAT_DIAG_X 338
#define BAT_DIAG_Y CLOCK_OK_Y
#define BAT_DIAG_W 94
#define BAT_DIAG_H 44

static void renderBatteryDiag() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit("AXP2101 BATTERY", CX, 38, 350, 3, 2);
  gfx->setTextColor(UI_TRACK);
  uiDrawCenteredFit("Waveshare official telemetry", CX, 74, 330, 1, 1);

  char row[64];
  const int x = 78;
  const int w = 310;
  int y = 112;
  auto line = [&](const char *text) {
    gfx->setTextColor(UI_INK);
    uiDrawLeftFit(text, x, y, w, 2, 1);
    y += 38;
  };

  snprintf(row, sizeof(row), "BATTERY  %s", batConnected() ? "CONNECTED" : "NONE"); line(row);
  int pct = batPercent();
  if (pct >= 0) snprintf(row, sizeof(row), "FUEL GAUGE  %d%%", pct);
  else snprintf(row, sizeof(row), "FUEL GAUGE  N/A");
  line(row);
  snprintf(row, sizeof(row), "VBAT  %u mV", batVoltageMv()); line(row);
  snprintf(row, sizeof(row), "VBUS  %s  %u mV", usbPresent() ? "IN" : "OFF", vbusVoltageMv()); line(row);
  snprintf(row, sizeof(row), "VSYS  %u mV", systemVoltageMv()); line(row);
  snprintf(row, sizeof(row), "CHARGE  %s%s", batChargerStatusText(), batCharging() ? " / ON" : ""); line(row);
  snprintf(row, sizeof(row), "PMU TEMP  %.1f C", pmuTemperatureC()); line(row);

  gfx->fillRoundRect(143, 401, 180, 40, 12, UI_BAR_OK);
  gfx->drawRoundRect(143, 401, 180, 40, 12, UI_INK);
  gfx->setTextColor(UI_BG_DAY);
  uiDrawCenteredFit("닫기", CX, 411, 140, 2, 1);
  gfx->flush();
}

void renderClock() {
  if (batteryDiagOpen) { renderBatteryDiag(); return; }
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(T(S_SET_TIME), 3), 44);
  gfx->print(T(S_SET_TIME));

  char t[8];
  snprintf(t, sizeof(t), "%02d:%02d", clockH, clockM);
  uiSetTextSize(7);
  // v3.42: center the large clock from Arduino_GFX's actual rendered bounds.
  // This avoids guessing the QuanPixel ASCII advance width. getTextBounds()
  // returns the real painted x-offset and width for the currently selected
  // font/scale, so the visible glyph box itself is centered on CX.
  int16_t tbx = 0, tby = 0;
  uint16_t tbw = 0, tbh = 0;
  gfx->getTextBounds(t, 0, 0, &tbx, &tby, &tbw, &tbh);
  int clockX = CX - ((int)tbx + (int)tbw / 2);
#ifndef TAMAPOKE_EMU
  if (gLang == LANG_KO) clockX -= KO_FONT_X_BIAS * gUiTextScale;
#endif
  uiSetCursor(clockX, 108);
  gfx->print(t);

  drawClockBtn(104, 190, "-");  // hora -
  drawClockBtn(170, 190, "+");  // hora +
  drawClockBtn(252, 190, "-");  // min -
  drawClockBtn(318, 190, "+");  // min +
  uiSetTextSize(2);
  gfx->setTextColor(UI_TRACK);
  uiSetCursor(120, 256);
  gfx->print(T(S_HOUR));
  uiSetCursor(276, 256);
  gfx->print(T(S_MIN));

  // Game sound row ---------------------------------------------------------
  bool snd = audioEnabled();
  drawAudioTogglePill(SND_TOGGLE_X, GAME_SND_Y, SND_TOGGLE_W, SND_ROW_H, snd,
                      AUDIO_TOGGLE_GAME);

  auto drawVolumeRow = [&](int y, uint8_t v) {
    for (int i = 0; i < 2; i++) {
      int bx = i ? VOL_PLUS_X : VOL_MINUS_X;
      bool live = i ? (v < 10) : (v > 0);
      gfx->fillRoundRect(bx, y, VOL_BTN_W, SND_ROW_H, 8, live ? UI_WHITE : UI_TRACK);
      gfx->drawRoundRect(bx, y, VOL_BTN_W, SND_ROW_H, 8, UI_INK);
      gfx->setTextColor(live ? UI_INK : 0x8410);
      uiSetTextSize(2);
      uiSetCursor(bx + VOL_BTN_W / 2 - 6, y + 8);
      gfx->print(i ? "+" : "-");
    }
    char vl[16];
    if (gLang == LANG_KO) snprintf(vl, sizeof(vl), "음량 %u", v);
    else snprintf(vl, sizeof(vl), "VOL %u", v);
    gfx->setTextColor(v ? UI_INK : UI_TRACK);
    uiSetTextSize(1);
    uiSetCursor(VOL_METER_X + (VOL_METER_W - uiTextWidth(vl, 1)) / 2, y + 3);
    gfx->print(vl);
    gfx->fillRoundRect(VOL_METER_X, y + 19, VOL_METER_W, 7, 3, UI_TRACK);
    if (v) gfx->fillRoundRect(VOL_METER_X, y + 19, VOL_METER_W * v / 10, 7, 3, UI_BAR_OK);
  };
  drawVolumeRow(GAME_SND_Y, audioVolume());

  // Button sound row: short two-note electronic beep, independently stored.
  bool btnSnd = audioButtonEnabled();
  drawAudioTogglePill(SND_TOGGLE_X, BTN_SND_Y, SND_TOGGLE_W, SND_ROW_H, btnSnd,
                      AUDIO_TOGGLE_BUTTON);
  drawVolumeRow(BTN_SND_Y, audioButtonVolume());

  // Forced audio-path diagnostic. This is intentionally independent of mute
  // toggles: if this button is silent, the issue is below the UI/settings layer.
  bool aok = audioReady();
  const char *testLbl = (gLang == LANG_KO) ? (aok ? "소리 테스트" : "오디오 오류")
                                            : (aok ? "TEST" : "AUDIO ERR");
  gfx->fillRoundRect(SND_TEST_X, BTN_SND_Y, SND_TEST_W, SND_ROW_H, 8,
                     aok ? UI_BAR_OK : UI_BAR_BAD);
  gfx->drawRoundRect(SND_TEST_X, BTN_SND_Y, SND_TEST_W, SND_ROW_H, 8, UI_INK);
  gfx->setTextColor(UI_BG_DAY);
  uiSetTextSize(1);
  uiSetCursor(SND_TEST_X + (SND_TEST_W - uiTextWidth(testLbl, 1)) / 2, BTN_SND_Y + 8);
  gfx->print(testLbl);

  // Language stays on the game-audio row so the extra button row costs no
  // additional screen depth.
  gfx->fillRoundRect(LANG_PILL_X, LANG_PILL_Y, LANG_PILL_W, LANG_PILL_H, 8, UI_WHITE);
  gfx->drawRoundRect(LANG_PILL_X, LANG_PILL_Y, LANG_PILL_W, LANG_PILL_H, 8, UI_INK);
  char lp[10];
  snprintf(lp, sizeof(lp), "%s >", LANG_CODES[gLang]);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(LANG_PILL_X + (LANG_PILL_W - uiTextWidth(lp, 2)) / 2, LANG_PILL_Y + 8);
  gfx->print(lp);

  gfx->fillRoundRect(133, CLOCK_OK_Y, 200, 44, 14, UI_BAR_OK);
  gfx->setTextColor(UI_BG_DAY);
  uiSetTextSize(3);
  uiSetCursor(CX - 18, CLOCK_OK_Y + 9);
  gfx->print("OK");

  // Official AXP2101 telemetry viewer, based on Waveshare's Arduino demo.
  gfx->fillRoundRect(BAT_DIAG_X, BAT_DIAG_Y, BAT_DIAG_W, BAT_DIAG_H, 12, UI_WHITE);
  gfx->drawRoundRect(BAT_DIAG_X, BAT_DIAG_Y, BAT_DIAG_W, BAT_DIAG_H, 12, UI_INK);
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit("BAT", BAT_DIAG_X + BAT_DIAG_W / 2, BAT_DIAG_Y + 12, BAT_DIAG_W - 16, 2, 1);

  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_CLOCK_CANCEL), 2), 420);
  gfx->print(T(S_CLOCK_CANCEL));

  // version del firmware (discreta, abajo del todo)
  char ver[20];
  snprintf(ver, sizeof(ver), "TamaPoke v%s", FW_VERSION);
  uiSetTextSize(1);
  uiSetCursor(CX - uiTextHalfWidth(ver, 1), 443);
  gfx->print(ver);
  gfx->flush();
}

void clockTap(int16_t x, int16_t y) {
  if (batteryDiagOpen) {
    if (y >= 385) { batteryDiagOpen = false; sfxPlay(SFX_TAP); }
    return;
  }
  if (x >= BAT_DIAG_X && x < BAT_DIAG_X + BAT_DIAG_W &&
      y >= BAT_DIAG_Y && y < BAT_DIAG_Y + BAT_DIAG_H) {
    batteryDiagOpen = true;
    sfxPlay(SFX_TAP);
    return;
  }
  if (y >= 190 && y <= 248) {  // hour / minute +/-
    bool changed = true;
    if (x >= 104 && x < 162) clockH = (clockH + 23) % 24;
    else if (x >= 170 && x < 228) clockH = (clockH + 1) % 24;
    else if (x >= 252 && x < 310) clockM = (clockM + 59) % 60;
    else if (x >= 318 && x < 376) clockM = (clockM + 1) % 60;
    else changed = false;
    if (changed) sfxPlay(SFX_TAP);
    return;
  }

  if (y >= GAME_SND_Y && y <= GAME_SND_Y + SND_ROW_H) {
    if (x >= SND_TOGGLE_X && x < SND_TOGGLE_X + SND_TOGGLE_W) {
      audioSetEnabled(!audioEnabled());
      // The preview is a game cue, so its new game-volume setting is audible.
      if (audioEnabled()) sfxPlay(SFX_PLAY);
      return;
    }
    if (x >= VOL_MINUS_X && x < VOL_MINUS_X + VOL_BTN_W) {
      if (audioVolume() > 0) audioSetVolume(audioVolume() - 1);
      sfxPlay(SFX_PLAY);
      return;
    }
    if (x >= VOL_PLUS_X && x < VOL_PLUS_X + VOL_BTN_W) {
      if (audioVolume() < 10) audioSetVolume(audioVolume() + 1);
      sfxPlay(SFX_PLAY);
      return;
    }
    if (x >= LANG_PILL_X && x < LANG_PILL_X + LANG_PILL_W) {
      setLang((Lang)((gLang + 1) % LANG_COUNT));
      applyLanguageFont();
      sfxPlay(SFX_TAP);
      return;
    }
  }

  if (y >= BTN_SND_Y && y <= BTN_SND_Y + SND_ROW_H) {
    if (x >= SND_TEST_X && x < SND_TEST_X + SND_TEST_W) {
      audioSelfTest();
      return;
    }
    if (x >= SND_TOGGLE_X && x < SND_TOGGLE_X + SND_TOGGLE_W) {
      audioSetButtonEnabled(!audioButtonEnabled());
      if (audioButtonEnabled()) sfxPlay(SFX_TAP);
      return;
    }
    if (x >= VOL_MINUS_X && x < VOL_MINUS_X + VOL_BTN_W) {
      if (audioButtonVolume() > 0) audioSetButtonVolume(audioButtonVolume() - 1);
      sfxPlay(SFX_TAP);
      return;
    }
    if (x >= VOL_PLUS_X && x < VOL_PLUS_X + VOL_BTN_W) {
      if (audioButtonVolume() < 10) audioSetButtonVolume(audioButtonVolume() + 1);
      sfxPlay(SFX_TAP);
      return;
    }
  }

  if (y >= CLOCK_OK_Y && y <= CLOCK_OK_Y + 44 && x >= 133 && x <= 333) {
    sfxPlay(SFX_TAP);
    applyClock();
    return;
  }
}

// llama + numero de racha arriba a la izquierda
void drawStreakBadge() {
  if (pet.streak < 1) return;
  int x = 26, y = 16;
  gfx->fillTriangle(x + 8, y, x + 1, y + 17, x + 15, y + 17, UI_BAR_BAD);
  gfx->fillTriangle(x + 8, y + 7, x + 4, y + 17, x + 12, y + 17, UI_BAR_WARN);
  char s[6];
  snprintf(s, sizeof(s), "%u", pet.streak);
  gfx->setTextColor(inkColor());
  uiSetTextSize(2);
  uiSetCursor(x + 22, y + 2);
  gfx->print(s);
}

// banner temporal: medalla nueva o hito de racha
void drawCelebration() {
  const char *l1 = nullptr, *l2 = nullptr;
  char buf[20];
  if (pet.showMedal()) {
    for (int i = 0; i < MED_COUNT; i++)
      if (pet.newMedal & (1 << i)) { l2 = medalName(i); break; }
    l1 = T(S_MEDAL_BANNER);
  } else if (pet.showMilestone()) {
    snprintf(buf, sizeof(buf), T(S_STREAK_DAYS_FMT), pet.streak);
    l1 = T(S_GREAT);
    l2 = buf;
  }
  if (!l1) return;
  gfx->fillRoundRect(73, 150, 320, 96, 16, UI_BAR_WARN);
  gfx->drawRoundRect(73, 150, 320, 96, 16, UI_INK);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(l1, 3), 176);
  gfx->print(l1);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(l2, 2), 212);
  gfx->print(l2);
}

// medallas en la ficha: badge con etiqueta, color si conseguida
void drawMedalBadge(int x, int y, int i) {
  bool got = pet.hasMedal(1 << i);
  gfx->fillRoundRect(x, y, 100, 24, 6, got ? UI_BAR_OK : UI_TRACK);
  if (!got) gfx->drawRoundRect(x, y, 100, 24, 6, UI_TRACK);
  gfx->setTextColor(got ? UI_BG_DAY : 0x9492);
  uiSetTextSize(2);
  uiSetCursor(x + (100 - uiTextWidth(medalLabel(i), 2)) / 2, y + 5);
  gfx->print(medalLabel(i));
}

// pagina 0: perfil (retrato grande, identidad, racha, vinculo, baya)
void renderCardProfile() {
  const char *nm = pet.nick[0] ? pet.nick : creatureName(pet.speciesId);
  char head[48];
  snprintf(head, sizeof(head), T(S_NAME_FMT), pet.shiny ? "*" : "", nm, pet.level());
  gfx->setTextColor(RGB565_BLACK);
  // Names on the light profile panel use one neutral color for maximum readability.
  // auto-encoge: a tamano 3 los nombres largos no caben en la franja estrecha de
  // arriba de la pantalla redonda, asi que se cortaban por el borde
  int hlen = (int)utf8GlyphCount(head);
  int hts = (hlen <= 11) ? 3 : 2;
  uiSetTextSize(hts);
  uiSetCursor(CX - uiTextHalfWidth(head, hts), hts == 3 ? 34 : 40);
  gfx->print(head);
  if (pet.nick[0]) {  // especie real bajo el apodo
    gfx->setTextColor(RGB565_BLACK);
    uiSetTextSize(2);
    const char *species = creatureName(pet.speciesId);
    uiSetCursor(CX - uiTextHalfWidth(species, 2) - uiTextHalfWidth("()", 2), 64);
    gfx->printf("(%s)", species);
  }

  // Profile/affection always shows a calm idle portrait. Digimon use frame 0
  // instead of inheriting the home-screen walk, joy, eating or discomfort state.
  if (pet.currentIsDigimon()) {
    if(!drawDigiFrameCentered(digimonIndex(pet.speciesId),digiMotionFrame(DIGI_MOTION_IDLE,millis()),CX,220,2,false,false,pet.shiny))
      drawDigiMissingGlyph(CX,220,2,false);
  } else if (pmd.loaded)
    drawPmdAct(PMD_IDLE, CX, 206, millis(), true, false, 4);

  // racha con llama
  int sx = 138, sy = 224;
  gfx->fillTriangle(sx + 8, sy, sx + 1, sy + 18, sx + 15, sy + 18, UI_BAR_BAD);
  gfx->fillTriangle(sx + 8, sy + 7, sx + 4, sy + 18, sx + 12, sy + 18, UI_BAR_WARN);
  char rl[64];
  snprintf(rl, sizeof(rl), T(S_STREAK_FMT), pet.streak, pet.bestStreak);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(sx + 24, sy + 2);
  gfx->print(rl);

  drawCardStat(258, T(S_VIN), pet.bond, 100, C565(0xd4, 0x52, 0x7e), IV_NONE);

  const char *berry = !pet.berryKnown ? T(S_BERRY_UNK)
                      : pet.lovesBerry(0) ? T(S_BERRY_RED)
                      : pet.lovesBerry(1) ? T(S_BERRY_BLUE)
                                          : T(S_BERRY_GREEN);
  char info[40];
  snprintf(info, sizeof(info), T(S_INFO_FMT), berry,
           (unsigned long)(pet.ageMinutes / 1440));
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(info, 2), 296);
  gfx->print(info);

  uint8_t pers = personalityIdFor(pet.speciesId, pet.ivAtk, pet.ivDef, pet.ivSpe, pet.ivHp);
  char ps[64]; snprintf(ps, sizeof(ps), "성격: %s · %s", personalityNameKo(pers), personalityEffectKo(pers));
  gfx->setTextColor(UI_BAR_BAD);
  uiDrawCenteredFit(ps, CX, 318, 410, 2, 1);

  gfx->setTextColor(UI_TRACK); uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_RENAME_HINT), 2), 344);
  gfx->print(T(S_RENAME_HINT));
}

// pagina 1: combate (4 barras + boton de entrenar)
void renderCardStats() {
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(T(S_BATTLE), 3), 44);
  gfx->print(T(S_BATTLE));

  // typing, in the accent colour of the species (English in every language,
  // same as the species names themselves)
  uint8_t t1=creatureType1(pet.speciesId),t2=creatureType2(pet.speciesId);
  char ty[24];
  if (t2 == T_NONE) snprintf(ty, sizeof(ty), "%s", localizedTypeName(t1));
  else snprintf(ty, sizeof(ty), "%s/%s", localizedTypeName(t1), localizedTypeName(t2));
  gfx->setTextColor(creatureAccent(pet.speciesId));
  uiSetTextSize(2);
  drawInfoTypePair(t1,t2,CX,72);

  // 360 de tope de barra: a nivel 73 (fin de ciclo) el stat mas alto de toda
  // la dex es la vitalidad de CHANSEY (355). El 260 anterior ya se desbordaba.
  drawCardStat(104, T(S_STAT_ATK), pet.atkStat(), 360, UI_BAR_BAD, pet.ivAtk);
  drawCardStat(144, T(S_STAT_DEF), pet.defStat(), 360, 0x4C98, pet.ivDef);
  drawCardStat(184, T(S_STAT_SPE), pet.speStat(), 360, UI_BAR_WARN, pet.ivSpe);
  drawCardStat(224, T(S_STAT_VIT), pet.vitStat(), 360, UI_BAR_OK, pet.ivHp);
  drawCardStat(264, T(S_STAT_WGT), pet.weight, 100, 0xB3C8, IV_NONE);

  bool normalReady=pet.canEvolveNow();
  bool jogressReady=pet.canJogressNow();
  if(normalReady && jogressReady){
    gfx->fillRoundRect(42,CARD_EVO_Y,182,CARD_EVO_H,12,UI_BAR_BAD);
    gfx->drawRoundRect(42,CARD_EVO_Y,182,CARD_EVO_H,12,UI_INK);
    gfx->setTextColor(UI_WHITE);uiDrawCenteredFit("일반 진화",133,CARD_EVO_Y+14,164,2,1);
    gfx->fillRoundRect(242,CARD_EVO_Y,182,CARD_EVO_H,12,UI_BAR_OK);
    gfx->drawRoundRect(242,CARD_EVO_Y,182,CARD_EVO_H,12,UI_INK);
    gfx->setTextColor(UI_WHITE);uiDrawCenteredFit("조그레스",333,CARD_EVO_Y+14,164,2,1);
  }else if(normalReady){
    gfx->fillRoundRect(CARD_EVO_X,CARD_EVO_Y,CARD_EVO_W,CARD_EVO_H,12,UI_BAR_BAD);
    gfx->drawRoundRect(CARD_EVO_X,CARD_EVO_Y,CARD_EVO_W,CARD_EVO_H,12,UI_INK);
    gfx->setTextColor(UI_WHITE);uiDrawCenteredFit("진화하기",CX,CARD_EVO_Y+12,CARD_EVO_W-24,3,2);
  }else if(jogressReady){
    gfx->fillRoundRect(CARD_EVO_X,CARD_EVO_Y,CARD_EVO_W,CARD_EVO_H,12,UI_BAR_OK);
    gfx->drawRoundRect(CARD_EVO_X,CARD_EVO_Y,CARD_EVO_W,CARD_EVO_H,12,UI_INK);
    gfx->setTextColor(UI_WHITE);uiDrawCenteredFit("조그레스",CX,CARD_EVO_Y+12,CARD_EVO_W-24,3,2);
  }
}

// Read-only indicators: thresholds are visual hints, not new care rules.
static void drawHomeInfoEmote() {
  if(!gInfoHomeBoundsValid || pet.isEgg() || pet.evolving() || pet.ceremony ||
     bathUntil || pet.eating() || pet.showMedal() || pet.showMilestone() ||
     feedMenuUntil || confirmUntil || choiceKind || evolveResultUntil ||
     uiFxActive(itemFxUntil,millis())) return;
  const UiInfoSprite *icons[9]={&UI_INFO_HUNGRY,&UI_INFO_TIRED,&UI_INFO_LOW_ENERGY,
    &UI_INFO_BATH,&UI_INFO_BORED,&UI_INFO_SLEEPY,&UI_INFO_HAPPY,&UI_INFO_TRAIN,&UI_INFO_EVOLVE};
  uint16_t mask=0;
  if(pet.sleeping)mask=1U<<5;
  else {
    if(pet.fullness<25)mask|=1U<<0;
    if(pet.energy>=25 && pet.energy<45)mask|=1U<<1;
    if(pet.energy<25)mask|=1U<<2;
    if(pet.hygiene<25)mask|=1U<<3;
    if(pet.joy<25)mask|=1U<<4;
    if(pet.showHeart())mask|=1U<<6;
    if(pet.energy>=70 && pet.fullness>=50 && pet.hygiene>=50 && pet.joy>=50)mask|=1U<<7;
    if(pet.wantEvolveButton())mask|=1U<<8;
  }
  static uint16_t previousMask=0;
  static int16_t previousDex=-1;
  static uint8_t previousSlot=255;
  static uint32_t started=0;
  uint32_t now=millis();
  if(mask!=previousMask || pet.speciesId!=previousDex || careSlots.active()!=previousSlot) {
    previousMask=mask;previousDex=pet.speciesId;previousSlot=careSlots.active();started=now;
  }
  uint32_t age=now-started; // unsigned subtraction remains safe over millis wrap
  if(!mask || age%5000UL>=1700UL)return;
  // Affection and evolution have a short immediate cue before cycling needs.
  uint8_t chosen=(mask&(1U<<6))?6:((age<1700 && (mask&(1U<<8)))?8:uiInfoMaskPick(mask,age/5000UL));
  UiInfoRect where;
  if(chosen<9 && uiInfoHomePosition(gInfoHomeBounds,where))drawInfoSprite(icons[chosen],where.x,where.y);
}

static int infoTypeChipWidth(uint8_t type) {
  return type<TYPE_COUNT?uiTextWidth(localizedTypeName(type),1)+30:0;
}
// Draws one move as a row: name, its type in the type's own colour, and either
// power or a STATUS marker. Shared by the moves page and the picker so a move
// looks the same wherever you meet it.
// A filled chip in the type's own colour, label in whichever of black/white
// reads on it. Returns its width so a caller can lay out beside it.
int drawTypeChip(int x, int y, uint8_t type) {
  if(type>=TYPE_COUNT)return 0;
  const char *nm=localizedTypeName(type);
  int w=infoTypeChipWidth(type);
  gfx->fillRoundRect(x,y,w,20,4,typeColor(type));
  drawInfoSprite(UI_INFO_TYPES[type],x+2,y+1);
  gfx->setTextColor(typeColorIsLight(type)?UI_INK:UI_WHITE);
  uiSetTextSize(1);uiSetCursor(x+23,y+6);gfx->print(nm);
  return w;
}
static void drawInfoTypePair(uint8_t t1,uint8_t t2,int cx,int y) {
  int a=infoTypeChipWidth(t1),b=infoTypeChipWidth(t2);
  int x=cx-(a+(b?b+6:0))/2;
  if(a)drawTypeChip(x,y,t1);
  if(b)drawTypeChip(x+a+6,y,t2);
}

void drawMoveRow(int y, uint8_t mv, bool highlight, int16_t dex) {
  gfx->fillRoundRect(70, y, 326, 50, 12, highlight ? UI_BAR_WARN : UI_BG_DAY);
  gfx->drawRoundRect(70, y, 326, 50, 12, UI_INK);
  if (mv >= MOVE_COUNT) mv = 0;  // corrupted/legacy slot: never index outside MOVE_TBL
  if (!mv) {
    gfx->setTextColor(UI_TRACK);
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(T(S_MOVE_EMPTY), 2), y + 17);
    gfx->print(T(S_MOVE_EMPTY));
    return;
  }
  const MoveEntry &m = MOVE_TBL[mv];
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(82, y + 8);
  gfx->print(localizedMoveName(mv));
  // There is no per-type palette (DexEntry.accent is per species), and inventing
  // one by hand would duplicate what gen_dex.py generates. Colouring same-type
  // moves in the species accent is more useful anyway: STAB is a 1.5x damage
  // bonus, so this marks the moves that actually hit hardest for this creature.
  // The chip carries the TYPE; STAB moved onto the power figure, where it
  // belongs -- STAB is a damage bonus, so saying it next to the damage reads
  // straight, and it leaves the type free to be its own colour.
  bool stab = (creatureType1(dex)==m.type||creatureType2(dex)==m.type) && m.cat != MC_STATUS;
  int cw = drawTypeChip(82, y + 29, m.type);
  if (stab) {
    gfx->setTextColor(creatureAccent(dex));
    uiSetTextSize(1);
    uiSetCursor(82 + cw + 6, y + 33);
    gfx->print("STAB");
  }
  char pw[16];
  if (m.cat == MC_STATUS) snprintf(pw, sizeof(pw), "%s", T(S_MOVE_STATUS));
  else snprintf(pw, sizeof(pw), T(S_MOVE_PWR), m.power);
  gfx->setTextColor(stab ? creatureAccent(dex) : UI_INK);
  uiSetTextSize(1);
  uiSetCursor(384 - uiTextWidth(pw, 1), y + 33);
  gfx->print(pw);
}

// card page 4: the four known moves. Tapping a slot opens the picker.
void renderCardMoves() {
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(T(S_MOVES), 3), 44);
  gfx->print(T(S_MOVES));
  for (int i = 0; i < MOVE_SLOTS; i++) drawMoveRow(MOVE_ROW_Y(i), pet.moves[i], false, pet.speciesId);
  gfx->setTextColor(UI_TRACK);
  uiDrawCenteredFit(T(S_MOVE_TAP), CX, 336, 390, 2, 1);
}

// Every move the species can learn by this level, so a slot can be swapped for
// anything legal -- not just the handful a level-up would have offered.
uint8_t learnableFor(int16_t dex, uint8_t lvl, uint8_t *out, uint8_t max) {
  if (isDigimonId(dex)) return digimonLearnableMoves(digimonIndex(dex), lvl, out, max);
  if (dex < 1 || dex > DEX_COUNT) return 0;
  uint8_t n = learnCount(dex), w = 0;
  if (n == 0 && DEX_NATDEX[dex] > 809)
    return fallbackMovesForDex(dex, lvl, out, max);
  for (uint8_t i = 0; i < n && w < max; i++) {
    // moveUnlockLevel(), NOT learnLevel(): a TM is stored as level 0 and would
    // otherwise clear this check at level 1. That is how a level 22 Charmeleon
    // came to be offered FIRE BLAST -- the same class of bug as the level 1
    // Squirtle with SURF, in the one path that fix did not reach.
    if (moveUnlockLevel(dex, i) > lvl) continue;
    uint8_t mv = learnMove(dex, i);
    if (!mv || mv >= MOVE_COUNT) continue;
    bool dup = false;
    for (uint8_t j = 0; j < w; j++)
      if (out[j] == mv) { dup = true; break; }
    if (!dup) out[w++] = mv;
  }
  return w;
}

// The picker targets either the live pet or a banked member. A banked one keeps
// its frozen level, so it can only relearn what it could have known back then.
uint8_t learnableList(uint8_t *out, uint8_t max) {
  if (movePickParty) {
    const PartyMon &m = party.slots[movePickParty - 1];
    return learnableFor(m.dex, (uint8_t)m.level, out, max);
  }
  return pet.isEgg() ? 0 : learnableFor(pet.speciesId, pet.level(), out, max);
}

uint8_t *pickTargetMoves() {
  return movePickParty ? party.slots[movePickParty - 1].moves : pet.moves;
}
int16_t pickTargetDex() {
  return movePickParty ? party.slots[movePickParty - 1].dex : pet.speciesId;
}

void renderMovePick() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_MOVE_PICK), 2), 40);
  gfx->print(T(S_MOVE_PICK));

  uint8_t all[64];
  uint8_t n = learnableList(all, sizeof(all));
  uint8_t pages = n ? (n + MOVE_PICK_PER_PAGE - 1) / MOVE_PICK_PER_PAGE : 1;
  if (movePickPage >= pages) movePickPage = 0;
  for (uint8_t i = 0; i < MOVE_PICK_PER_PAGE; i++) {
    uint8_t idx = movePickPage * MOVE_PICK_PER_PAGE + i;
    if (idx >= n) break;
    // the move already in this slot is highlighted, so replacing like for like
    // is obvious rather than a guess
    drawMoveRow(MOVE_PICK_Y(i), all[idx], all[idx] == pickTargetMoves()[movePickSlot], pickTargetDex());
  }
  for (uint8_t i = 0; i < pages && pages > 1; i++) {
    if (i == movePickPage) gfx->fillCircle(CX - (pages - 1) * 13 + i * 26, 380, 5, UI_INK);
    else gfx->drawCircle(CX - (pages - 1) * 13 + i * 26, 380, 4, UI_INK);
  }
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_BACK), 2), 402);
  gfx->print(T(S_BACK));
  gfx->flush();
}

// ---------- battle ----------

// Draws a battle backdrop scaled 2x. Emitted as runs of identical indices
// rather than a write per pixel: this is flat pixel art with long horizontal
// runs, and 240x112 at 2x would otherwise be 26,880 fillRect calls a frame.
// The round bezel crops the overhang physically, so nothing is clipped here.
static void drawBack(const BackScene &b, int y0) {
  const int SC = 2;
  int x0 = CX - (b.w * SC) / 2;
  for (int r = 0; r < b.h; r++) {
    const uint8_t *row = b.idx + (uint32_t)r * b.w;
    int c = 0;
    while (c < b.w) {
      uint8_t v = row[c];
      int run = 1;
      while (c + run < b.w && row[c + run] == v) run++;
      uint16_t col = b.pal[v];
      canvasFillRectFast(x0 + c * SC, y0 + r * SC, run * SC, SC, col);
      c += run;
    }
  }
}

// Which scene: the FOE's biome, since a battle happens where it lives, and the
// same day/night split the main screen already uses.
static void drawBattleBack() {
  int16_t dex = btlFoe.dex;
  if (!isCreatureId(dex)) { gfx->fillCircle(CX, CY, 231, UI_BG_DAY); return; }
  uint8_t bi = isDigimonId(dex)?0:DEX_TBL[dex].biome;
  if (bi >= BACK_BIOMES) bi = 0;
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  drawBack(BACKS[bi][night ? 1 : 0], 30);
}

// Streams a side's sprite if it is not already the one loaded. Called whenever
// a creature steps in, never per frame.
static void btlSyncSprite(uint8_t who, const Combatant &c) {
  int16_t key = c.dex * (c.shiny ? -1 : 1);
  if (btlPmdDex[who] == key && btlPmd[who].loaded) return;
  btlPmd[who].unload();
  btlPmdDex[who] = 0;
  if (c.dex < 1 || c.dex > DEX_COUNT) return;
  if (btlPmd[who].load(c.dex, c.shiny)) btlPmdDex[who] = key;   // NOT (uint8_t): Hoenn runs past 255
}

static void btlFreeSprites() {
  for (int i = 0; i < 2; i++) { btlPmd[i].unload(); btlPmdDex[i] = 0; btlDigiFor[i] = -1; btlDigiFrame[i] = -1; }
}

static void btlSay(const char *fmt, ...) {
  if (btlMsgCount >= 6) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(btlMsg[btlMsgCount], sizeof(btlMsg[0]), fmt, ap);
  va_end(ap);
  btlMsgCount++;
}

// Combatant.name is nickname-only. Canonical species names are always resolved
// from dex here, which prevents 12-byte Combatant.name from truncating Korean
// UTF-8 names in gym, adventure, tower and link battle screens.
static const char *btlDisplayName(const Combatant &c) {
  if (c.name[0]) return c.name;
  return isCreatureId(c.dex) ? creatureName(c.dex) : "?";
}

// Turns a TurnLog into narration. Everything here was already decided by the
// engine -- nothing is recomputed, so the text can never disagree with the maths.
// Picks the cue for an action from the TurnLog, so the sound can never
// disagree with what actually happened.
static void btlSfxFor(const TurnLog &lg) {
  if (lg.targetFainted) { sfxPlay(SFX_FAINT); feedbackPulse(85); return; }
  if (lg.crit) { sfxPlay(SFX_CRIT); feedbackPulse(70); return; }
  if (lg.inflicted) { sfxPlay(SFX_STATUS); return; }
  if (lg.damage && lg.effPct > 100) { sfxPlay(SFX_SUPER); feedbackPulse(45); return; }
  if (lg.damage) {
    sfxPlay(lg.move && lg.move < MOVE_COUNT && MOVE_TBL[lg.move].cat == MC_SPEC ? SFX_BEAM : SFX_HIT);
    return;
  }
  if (lg.move && lg.move < MOVE_COUNT && MOVE_TBL[lg.move].cat == MC_STATUS && !lg.missed) sfxPlay(SFX_STATUS);
}

static void btlNarrate(const Combatant &actor, const Combatant &target, const TurnLog &lg) {
  if (lg.skipped) return;
  btlSfxFor(lg);
  if (lg.hurtSelf) { btlSay(T(S_BTL_HURTSELF)); return; }
  if (lg.charged) { btlSay(T(S_BTL_USED), btlDisplayName(actor), localizedMoveName(lg.move)); return; }
  if (lg.move) btlSay(T(S_BTL_USED), btlDisplayName(actor), localizedMoveName(lg.move));
  if (lg.missed) { btlSay(T(S_BTL_MISS), btlDisplayName(actor)); return; }
  if (lg.immune) { btlSay(T(S_BTL_IMMUNE)); return; }
  if (lg.crit) btlSay(T(S_BTL_CRIT));
  if (lg.stoleStages) btlSay("상대의 능력 상승을 빼앗았다!");
  if (lg.stageDelta > 0) btlSay("능력이 올랐다!");
  else if (lg.stageDelta < 0) btlSay("상대의 능력이 떨어졌다!");
  if (lg.healed) btlSay("HP를 회복했다!");
  if (lg.damage && lg.effPct > 100) btlSay(T(S_BTL_SUPER));
  else if (lg.damage && lg.effPct < 100) btlSay(T(S_BTL_WEAK));
  if (lg.inflicted) {
    static const StrId AIL_STR[] = { S_AIL_PARA, S_AIL_PARA, S_AIL_BURN, S_AIL_POISON,
                                     S_AIL_SLEEP, S_AIL_FREEZE, S_AIL_CONFUSE };
    if (lg.inflicted < 7) btlSay(T(S_BTL_STATUS), btlDisplayName(target), T(AIL_STR[lg.inflicted]));
  }
  if (lg.targetFainted) btlSay(T(S_BTL_FAINT), btlDisplayName(target));
}


static void btlQueueDamageFx(uint8_t who, const TurnLog &lg, uint32_t delayMs = 0) {
  if (who > 1 || !lg.damage) return;
  uint32_t now = millis() + delayMs;
  BattleDamagePopup &fx = btlDamageFx[who];
  fx.amount = lg.damage;
  fx.effPct = lg.effPct;
  fx.crit = lg.crit;
  fx.started = now;
  fx.until = now + 900UL;
}

static void btlQueueRawDamageFx(uint8_t who, uint16_t amount, bool crit = false, uint16_t effPct = 100) {
  if (who > 1 || !amount) return;
  BattleDamagePopup &fx = btlDamageFx[who];
  uint32_t now = millis();
  fx.amount = amount; fx.effPct = effPct; fx.crit = crit; fx.started = now; fx.until = now + 900UL;
}

static void btlDrawDamageFx(uint8_t who, int16_t cx, int16_t cy) {
  if (who > 1) return;
  BattleDamagePopup &fx = btlDamageFx[who];
  uint32_t now = millis();
  if (!fx.until || (int32_t)(fx.until - now) <= 0 || (int32_t)(now - fx.started) < 0) return;
  uint32_t age = now - fx.started;
  int rise = (int)min<uint32_t>(32UL, age / 22UL);
  int y = cy - rise;
  char n[20]; snprintf(n, sizeof(n), "-%u", (unsigned)fx.amount);
  uint16_t col = fx.crit ? UI_BAR_WARN : (fx.effPct > 100 ? C565(0xff,0x73,0x55) : (fx.effPct < 100 ? C565(0x9f,0xb0,0xc8) : UI_WHITE));
  // Tiny dark outline keeps the number readable over every biome/weather.
  gfx->setTextColor(C565(0x16,0x1d,0x28));
  uiDrawCenteredFit(n, cx + 2, y + 2, 100, 3, 2);
  gfx->setTextColor(col);
  uiDrawCenteredFit(n, cx, y, 100, 3, 2);
  const char *tag = fx.crit ? "CRIT!" : (fx.effPct > 100 ? "SUPER" : (fx.effPct < 100 ? "RESIST" : nullptr));
  if (tag) {
    gfx->setTextColor(col);
    uiDrawCenteredFit(tag, cx, y + 28, 92, 1, 1);
  }
}

static void btlArmDexNew(int16_t dex, bool jogress, bool shiny) {
  btlDexNewDex = dex;
  btlDexNewJogress = jogress;
  btlDexNewShiny = shiny;
  btlDexNewUntil = millis() + 2800UL;
  sfxPlay(SFX_DISCOVER);
  feedbackPulse(shiny ? 130 : 85);
}

static void btlDrawDexNewCard() {
  uint32_t now = millis();
  if (!btlDexNewUntil || (int32_t)(btlDexNewUntil - now) <= 0 || !isCreatureId(btlDexNewDex)) return;
  gfx->fillRoundRect(78, 82, 310, 168, 18, C565(0x16,0x1d,0x28));
  gfx->drawRoundRect(78, 82, 310, 168, 18, btlDexNewShiny ? UI_BAR_WARN : UI_BAR_OK);
  gfx->setTextColor(btlDexNewShiny ? UI_BAR_WARN : UI_BAR_OK);
  uiDrawCenteredFit("NEW! 도감 등록", CX, 94, 260, 3, 2);
  if (isDigimonId(btlDexNewDex)) {
    drawDigiFrameCentered(digimonIndex(btlDexNewDex), digiMotionFrame(DIGI_MOTION_IDLE, now), CX, 196, 2, false, false, btlDexNewShiny);
  } else {
    const uint8_t *th = thumbs.get(btlDexNewDex);
    if (th) drawThumb(th, CX - 48, 116, 3, false);
  }
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(creatureName(btlDexNewDex), CX, 202, 250, 2, 1);
  if (btlDexNewJogress) {
    gfx->setTextColor(UI_BAR_WARN);
    uiDrawCenteredFit("조그레스 소재도 등록 완료", CX, 225, 250, 1, 1);
  } else {
    gfx->setTextColor(C565(0x93,0xa0,0xb0));
    uiDrawCenteredFit("새로운 만남이 기록되었습니다", CX, 225, 250, 1, 1);
  }
}

// Resolve trainer artwork before building the battle-only opponent.
static int16_t trainerDexWithArt(int16_t dex, uint8_t type) {
  if (dex >= 1 && dex <= DEX_COUNT && speciesHasArt(dex)) return dex;
  // A modern roster may reference a Pokemon whose PMDCollab behavior sheet is
  // temporarily missing. Keep the battle playable and animated with a stable
  // same-type classic fallback instead of showing a bare number.
  static const int16_t FALLBACK[TYPE_COUNT] = {
    143, 59, 9, 26, 3, 131, 68, 89, 112, 18, 65, 127, 76, 94, 149, 229, 208, 35
  };
  return type < TYPE_COUNT ? FALLBACK[type] : 143;
}

static void foeFromSpecies(Combatant &c, int16_t dex, uint8_t lvl, uint8_t iv) {
  combatantFromEnemy(c, dex, lvl, iv);
}


static void btlSetCurrentWeather() {
  btlWeather = extras.weatherId(pet);
}

static void btlApplyWeatherToPlayerSquad() {
  for (uint8_t i = 0; i < btlSquadN; i++) extras.applyWeatherToCombatant(btlSquad[i], btlWeather);
  if (btlSquadN) btlYou = btlSquad[btlSquadAt];
}

static uint16_t pctStat(uint16_t v, uint16_t pct) {
  uint32_t n = (uint32_t)v * pct / 100UL;
  return (uint16_t)(n > 65535UL ? 65535UL : n);
}

static const char *bossPhaseEffectKo(uint8_t type) {
  static const char *const E[TYPE_COUNT] = {
    "공격·속도 상승", "폭주: 공격 크게 상승", "재생: HP 회복·방어 상승", "과충전: 속도·공격 상승",
    "광합성: HP 회복·방어 상승", "빙벽: 방어 크게 상승", "투지: 공격 크게 상승", "독안개: 독 + 공격 상승",
    "대지갑옷: 방어·공격 상승", "질풍: 속도·공격 상승", "초능력 폭주: 공격·방어 상승", "군체: 공격·속도 상승",
    "요새화: 방어 크게 상승", "원혼: 혼란 + 공격 상승", "용의분노: 모든 능력 상승", "암습: 공격 크게 상승",
    "철벽: 방어 크게 상승", "요정의빛: HP 회복·공격 상승"
  };
  return type < TYPE_COUNT ? E[type] : "능력 상승";
}

static void triggerBossPhase2() {
  if (!btlBoss || btlBossPhase2 || btlFoe.fainted() || btlFoe.hp * 2U > btlFoe.maxHp) return;
  btlBossPhase2 = true;
  switch (btlBossType) {
    case T_NORMAL: btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],112); btlFoe.base[SI_SPE]=pctStat(btlFoe.base[SI_SPE],112); break;
    case T_FIRE: btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],118); break;
    case T_WATER: btlFoe.hp=min<uint16_t>(btlFoe.maxHp,(uint16_t)(btlFoe.hp+btlFoe.maxHp/10)); btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],113); break;
    case T_ELECTRIC: btlFoe.base[SI_SPE]=pctStat(btlFoe.base[SI_SPE],121); btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],110); break;
    case T_GRASS: btlFoe.hp=min<uint16_t>(btlFoe.maxHp,(uint16_t)(btlFoe.hp+btlFoe.maxHp/9)); btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],110); break;
    case T_ICE: btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],118); break;
    case T_FIGHTING: btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],121); btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],106); break;
    case T_POISON: if(btlYou.ailment==AIL_NONE)btlYou.ailment=AIL_POISON; btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],115); break;
    case T_GROUND: btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],116); btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],110); break;
    case T_FLYING: btlFoe.base[SI_SPE]=pctStat(btlFoe.base[SI_SPE],121); btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],107); break;
    case T_PSYCHIC: btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],118); btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],115); break;
    case T_BUG: btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],115); btlFoe.base[SI_SPE]=pctStat(btlFoe.base[SI_SPE],115); break;
    case T_ROCK: btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],124); break;
    case T_GHOST: btlYou.confuseTurns=max<uint8_t>(btlYou.confuseTurns,2); btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],115); break;
    case T_DRAGON: btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],109); btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],109); btlFoe.base[SI_SPE]=pctStat(btlFoe.base[SI_SPE],109); break;
    case T_DARK: btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],115); break;
    case T_STEEL: btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],121); break;
    case T_FAIRY: btlFoe.hp=min<uint16_t>(btlFoe.maxHp,(uint16_t)(btlFoe.hp+btlFoe.maxHp/12)); btlFoe.base[SI_ATK]=pctStat(btlFoe.base[SI_ATK],113); btlFoe.base[SI_DEF]=pctStat(btlFoe.base[SI_DEF],110); break;
  }
  btlFoe.base[SI_SPA] = btlFoe.base[SI_ATK];
  btlFoe.base[SI_SPD] = btlFoe.base[SI_DEF];
  btlHpShown[1] = btlFoe.hp;
  btlSay("보스 2페이즈!");
  btlSay("%s", bossPhaseEffectKo(btlBossType));
  sfxPlay(SFX_SUPER);
}

// Your side: the live pet first, then the banked party.
//
// Early gyms cap your level; high-level gyms use the actual
// chosen team and scales the opposing roster. Hard still caps team size.
// The caps are applied while BUILDING the
// combatants, so nothing is ever written back to the stored creature, exactly
// like ailments.
static void buildSquad(uint8_t maxLvl, uint8_t maxCount, uint64_t mask) {
  btlSquadN = 0;
  btlSquadAt = 0;
  btlPetIn = false;
  if (maxCount > TRAINER_TEAM_MAX) maxCount = TRAINER_TEAM_MAX;
  if (!pet.isEgg() && creatureHasArt(pet.speciesId) && btlSquadN < maxCount && (mask & 1UL)) {
    Pet tmp = pet;                       // a copy: the real pet is untouched
    if (maxLvl && tmp.level() > maxLvl) {
      tmp.ageMinutes = (uint32_t)(maxLvl - 1) * MINUTES_PER_LEVEL;
      tmp.levelMinutes = tmp.ageMinutes;
    }
    combatantFromPet(btlSquad[btlSquadN], tmp);
    btlSquadN++;
    btlPetIn = true;      // the training reward goes to whoever fought for it
  }
  for (int i = 0; i < PARTY_SLOTS && btlSquadN < maxCount; i++) {
    if (party.slots[i].empty() || !speciesHasArt(party.slots[i].dex) || !(mask & (1ULL << (i + 1)))) continue;
    PartyMon m = party.slots[i];
    if (maxLvl && m.level > maxLvl) m.level = maxLvl;
    combatantFromParty(btlSquad[btlSquadN++], m);
  }
  for (int i = 0; i < BOX_SLOTS && btlSquadN < maxCount; i++) {
    uint8_t bit = (uint8_t)(1 + PARTY_SLOTS + i);
    if (party.box[i].empty() || !speciesHasArt(party.box[i].dex) || !(mask & (1ULL << bit))) continue;
    PartyMon m = party.box[i];
    if (maxLvl && m.level > maxLvl) m.level = maxLvl;
    combatantFromParty(btlSquad[btlSquadN++], m);
  }
  if (btlSquadN) btlYou = btlSquad[0];
}

// Local battles use the same five raising slots shown on the home screen, then
// optional banked party/box members. This is intentionally separate from the
// legacy LAN builder above: the link packet predates care slots and keeps its
// original live-pet + party bit layout for compatibility.
static void buildLocalSquad(uint8_t maxLvl, uint8_t maxCount, uint64_t mask) {
  btlSquadN = 0;
  btlSquadAt = 0;
  btlPetIn = false;
  if (maxCount > TRAINER_TEAM_MAX) maxCount = TRAINER_TEAM_MAX;
  uint32_t nowEpoch = rtcEpoch();
  if (!nowEpoch) nowEpoch = pet.lastSeenEpoch;

  for (uint8_t i = 0; i < CARE_SLOT_COUNT && btlSquadN < maxCount; ++i) {
    uint8_t bit = (uint8_t)(PICK_CARE_BASE + i);
    if (!(mask & (1ULL << bit))) continue;
    Combatant c;
    if (!combatantFromCareSlot(i, c, nowEpoch, maxLvl)) continue;
    btlSquad[btlSquadN++] = c;
    if (i == careSlots.active()) btlPetIn = true;
  }
  for (uint8_t i = 0; i < PARTY_SLOTS && btlSquadN < maxCount; ++i) {
    uint8_t bit = (uint8_t)(PICK_PARTY_BASE + i);
    if (!(mask & (1ULL << bit)) || party.slots[i].empty() || !speciesHasArt(party.slots[i].dex)) continue;
    PartyMon m = party.slots[i];
    if (maxLvl && m.level > maxLvl) m.level = maxLvl;
    combatantFromParty(btlSquad[btlSquadN++], m);
  }
  for (uint8_t i = 0; i < BOX_SLOTS && btlSquadN < maxCount; ++i) {
    uint8_t bit = (uint8_t)(PICK_BOX_BASE + i);
    if (!(mask & (1ULL << bit)) || party.box[i].empty() || !speciesHasArt(party.box[i].dex)) continue;
    PartyMon m = party.box[i];
    if (maxLvl && m.level > maxLvl) m.level = maxLvl;
    combatantFromParty(btlSquad[btlSquadN++], m);
  }
  if (btlSquadN) btlYou = btlSquad[0];
}

// How many you may bring: the leader's own count in hard mode, six otherwise.
static uint8_t squadCapForRegion(uint8_t region, uint8_t idx, bool hard) {
  if (idx >= TRAINER_COUNT) return TRAINER_TEAM_MAX;
  const Trainer &t = TRAINER_SETS[region % GYM_REGIONS].list[idx];
  return hard ? t.count : TRAINER_TEAM_MAX;
}

uint8_t squadCap(uint8_t idx, bool hard) {
  if (idx >= TRAINER_COUNT) return TRAINER_TEAM_MAX;
  return squadCapForRegion(gymRegion, idx, hard);
}

// A fight against another device. The squads are already exchanged; the host
// owns resolution and the guest renders what it is sent.
void startLinkBattle() {
  btlTower = false; btlPetIn = false;
  btlWild = false; btlWildDex = 0;
  btlBoss = false;
  btlRival = false;
  btlBossPhase2 = false;
  btlRivalSpecial = RIVSPEC_NONE;
  if (!lan.mineN || !lan.theirsN) return;
  // Rebuilt from lan.mine, NOT from squadMask. What we fight with has to be
  // exactly what the peer was told we have -- rebuilding from the party would
  // silently diverge if anything changed between offering and starting.
  btlSquadN = 0;
  btlSquadAt = 0;
  for (uint8_t i = 0; i < lan.mineN && i < TRAINER_TEAM_MAX; i++)
    linkMonTo(btlSquad[btlSquadN++], lan.mine[i]);
  if (!btlSquadN) return;
  btlYou = btlSquad[0];
  btlLink = true;
  btlLinkHost = lan.isHost;
  btlTrainer = -1;
  btlHard = false;
  btlFoeAt = 0;
  btlFoeSquadN = 0;
  for (uint8_t i = 0; i < lan.theirsN && i < TRAINER_TEAM_MAX; i++)
    linkMonTo(btlFoeSquad[btlFoeSquadN++], lan.theirs[i]);
  btlFoe = btlFoeSquad[0];
  btlMyAct = 0;
  btlMsgCount = 0;
  btlOver = false;
  btlWon = false;
  btlMenu = 0;
  btlWinUntil = 0;
  btlSwapWho = -1;
  btlFaintUntil[0] = btlFaintUntil[1] = 0;
  btlEnterUntil[0] = btlEnterUntil[1] = 0;
  btlHpShown[0] = btlYou.maxHp;
  btlHpShown[1] = btlFoe.maxHp;
  btlSyncSprite(0, btlYou);
  btlSyncSprite(1, btlFoe);
  audioMusic(MUS_BATTLE);
  btlResetVisualFx();
  battleOpen = true;
}

void startTrainerBattle(uint8_t idx, bool hard) {
  btlLink = false; btlLinkHost = false;
  btlWild = false; btlWildDex = 0;
  btlTower = false;
  btlBoss = false;
  btlRival = false;
  btlBossPhase2 = false;
  btlRivalSpecial = RIVSPEC_NONE;
  if (idx >= TRAINER_COUNT || pet.ceremony != CER_NONE) return;
  // The region is part of the battle identity. Freeze it BEFORE any roster is
  // read so the first foe, later replacements, win screen and badge all use
  // exactly the same ladder even after the gym UI is closed.
  btlRegion = pickRegion % GYM_REGIONS;
  const Trainer &tr = BTL_TRAINERS[idx];
  uint8_t top = 0;
  for (int k = 0; k < tr.count; k++)
    if (tr.team[k].level > top) top = tr.team[k].level;
  // Discover the actual selected roster before applying the early-gym cap.
  buildLocalSquad(0, hard ? tr.count : TRAINER_TEAM_MAX, squadMask);
  if (!btlSquadN) return;
  btlTrainerBase = 1; btlTrainerTop = top;
  for (uint8_t i = 0; i < btlSquadN; ++i)
    if (btlSquad[i].level > btlTrainerBase) btlTrainerBase = btlSquad[i].level;
  btlSetCurrentWeather();
  btlApplyWeatherToPlayerSquad();
  btlTrainer = (int8_t)idx;
  btlHard = hard;
  btlFoeAt = 0;
  const Trainer &t = BTL_TRAINERS[idx];
  foeFromSpecies(btlFoe, trainerDexWithArt(t.team[0].dex, t.type), EnemyBalance::gymLevel(t.team[0].level, btlTrainerTop, btlTrainerBase, hard), hard ? HARD_IV : EASY_IV);
  extras.applyWeatherToCombatant(btlFoe, btlWeather);
  btlMsgCount = 0;
  btlOver = false;
  btlWon = false;
  btlMenu = 0;
  btlWinUntil = 0;
  btlSwapWho = -1;
  btlFaintUntil[0] = btlFaintUntil[1] = 0;
  btlEnterUntil[0] = btlEnterUntil[1] = 0;
  btlHpShown[0] = btlYou.maxHp;
  btlHpShown[1] = btlFoe.maxHp;
  btlSyncSprite(0, btlYou);
  btlSyncSprite(1, btlFoe);
  audioMusic(MUS_BATTLE);
  btlLungeUntil[0] = btlLungeUntil[1] = 0;
  btlHitUntil[0] = btlHitUntil[1] = 0;
  btlResetVisualFx();
  battleOpen = true;
}

void startBattle(int16_t dex, uint8_t lvl) {
  btlLink = false; btlLinkHost = false;
  btlWild = false; btlWildDex = 0;
  btlTower = false;
  btlBoss = false;
  btlRival = false;
  btlBossPhase2 = false;
  btlRivalSpecial = RIVSPEC_NONE;
  btlTrainer = -1;
  if (pet.ceremony != CER_NONE) return;
  if (!isCreatureId(dex)) return;
  buildLocalSquad(0, TRAINER_TEAM_MAX, squadMask);
  if (!btlSquadN) return;
  btlSetCurrentWeather();
  btlApplyWeatherToPlayerSquad();
  btlHard = false; btlFoeAt = 0; btlFoeSquadN = 0;
  foeFromSpecies(btlFoe, dex, lvl, 14);
  extras.applyWeatherToCombatant(btlFoe, btlWeather);
  btlMsgCount = 0;
  btlOver = false;
  btlWon = false;
  btlMenu = 0;
  btlWinUntil = 0;
  btlSwapWho = -1;
  btlFaintUntil[0] = btlFaintUntil[1] = 0;
  btlEnterUntil[0] = btlEnterUntil[1] = 0;
  btlHpShown[0] = btlYou.maxHp;
  btlHpShown[1] = btlFoe.maxHp;
  btlSyncSprite(0, btlYou);
  btlSyncSprite(1, btlFoe);
  audioMusic(MUS_BATTLE);
  btlLungeUntil[0] = btlLungeUntil[1] = 0;
  btlHitUntil[0] = btlHitUntil[1] = 0;
  btlResetVisualFx();
  battleOpen = true;
}

// The guest's whole turn: copy in what the host resolved and play the same
// animations the host is playing. It runs no battle logic at all -- that is the
// entire point of one side being authoritative (see link.h).
static void btlApplyResult() {
  if (lan.resultN < sizeof(LinkResult)) { lan.resultNew = false; return; }
  LinkResult r;
  memcpy(&r, lan.result, sizeof(r));
  lan.resultNew = false;

  // The wire says "host"/"guest"; here we are always the guest, so their fields
  // are the foe's and ours are ours.
  uint32_t now = millis();
  if (r.guestIdx < btlSquadN && r.guestIdx != btlSquadAt) {
    btlSquad[btlSquadAt] = btlYou;
    btlSquadAt = r.guestIdx;
    btlYou = btlSquad[btlSquadAt];
    btlSyncSprite(0, btlYou);
    btlLungeUntil[0] = btlHitUntil[0] = btlFaintUntil[0] = 0;
    btlEnterUntil[0] = now + BTL_ENTER_MS;
  }
  if (r.hostIdx != btlFoeAt && r.hostIdx < lan.theirsN) {
    btlFoeAt = r.hostIdx;
    linkMonTo(btlFoe, lan.theirs[btlFoeAt]);
    btlHpShown[1] = btlFoe.maxHp;
    btlSyncSprite(1, btlFoe);
    btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
    btlEnterUntil[1] = now + BTL_ENTER_MS;
  }
  btlYou.hp = r.guestHp > btlYou.maxHp ? btlYou.maxHp : r.guestHp;
  btlFoe.hp = r.hostHp > btlFoe.maxHp ? btlFoe.maxHp : r.hostHp;
  btlYou.ailment = r.guestAil;
  btlFoe.ailment = r.hostAil;

  btlMsgCount = 0;
  if (r.hostMove) btlSay(T(S_BTL_USED), btlDisplayName(btlFoe), localizedMoveName(r.hostMove));
  if (r.guestMove) btlSay(T(S_BTL_USED), btlDisplayName(btlYou), localizedMoveName(r.guestMove));
  if (r.guestDmg) { btlHitUntil[0] = now + BTL_HIT_MS; btlQueueRawDamageFx(0, r.guestDmg, false, 100); sfxPlay(SFX_HIT); }
  if (r.hostDmg) { btlHitUntil[1] = now + BTL_HIT_MS; btlQueueRawDamageFx(1, r.hostDmg, false, 100); sfxPlay(SFX_HIT); }
  if (btlYou.fainted()) {
    btlFaintUntil[0] = now + BTL_FAINT_MS;
    btlSay(T(S_BTL_FAINT), btlDisplayName(btlYou));
  }
  if (btlFoe.fainted()) {
    btlFaintUntil[1] = now + BTL_FAINT_MS;
    btlSay(T(S_BTL_FAINT), btlDisplayName(btlFoe));
  }
}

// Radio packets land on another task, so the guest picks them up here, once a
// frame, rather than rendering from inside an interrupt.
static void btlLinkPoll() {
  if (!btlLink) return;

  // A peer that stopped answering. Ending the fight is the only honest thing to
  // do -- there is no result coming, and pretending otherwise is the hang this
  // whole layer exists to remove.
  if (!lan.live() && !btlOver) {
    btlOver = true;
    btlWon = false;
    audioMusic(MUS_NONE);
    btlMsgCount = 0;
    btlSay("%s", T(S_LAN_GONE));
    return;
  }

  if (btlLinkHost) {
    // Our own action was latched when it was tapped; theirs arrives whenever
    // the radio manages it. Whichever is second sets the turn going.
    if (btlMyAct && lan.hasPeerAct() && !btlOver && !btlMsgCount &&
        btlSwapWho < 0) {
      uint8_t act = btlMyAct;
      btlMyAct = 0;
      if (LINK_ACT_IS_SWITCH(act)) btlSwitchTo(LINK_ACT_SLOT(act));
      else btlResolve(btlYou.moves[LINK_ACT_SLOT(act) % MOVE_SLOTS]);
    }
    return;
  }

  if (lan.resultNew) btlApplyResult();
  if (lan.state == LINK_DONE && !btlOver) {
    btlOver = true;
    btlWon = lan.youWon;
    audioMusic(MUS_NONE); // victory uses SFX_VICTORY only
    sfxPlay(btlWon ? SFX_VICTORY : SFX_DEFEAT);
    btlSay("%s", btlWon ? T(S_BTL_WIN) : T(S_BTL_LOSE));
  }
}

// Packs the outcome for the guest. Only the host ever calls this.
static void btlShipResult(uint8_t yourMove, uint8_t theirMove,
                          uint16_t hp0You, uint16_t hp0Foe) {
  LinkResult r = {};
  r.hostHp = btlYou.hp;   r.guestHp = btlFoe.hp;
  r.hostAil = btlYou.ailment; r.guestAil = btlFoe.ailment;
  r.hostMove = yourMove;  r.guestMove = theirMove;
  r.hostDmg = (hp0You > btlYou.hp) ? hp0You - btlYou.hp : 0;
  r.guestDmg = (hp0Foe > btlFoe.hp) ? hp0Foe - btlFoe.hp : 0;
  r.hostIdx = btlSquadAt; r.guestIdx = btlFoeAt;
  if (btlYou.fainted() || btlFoe.fainted()) r.flags |= 0x04;
  lan.sendResult((const uint8_t *)&r, (uint8_t)sizeof(r));
}

// One exchange: both sides act in speed order, then burn/poison chip.
static void btlResolve(uint8_t yourMove) {
  TurnLog lg;
  // Against another device the opponent's move comes off the wire, never from
  // the AI -- and the host is the only side that runs this at all.
  uint8_t foeMove;
  bool foeSwitched = false;
  uint32_t now = millis();
  if (btlLink) {
    // Off the wire, never from the AI. A switch is carried in the same message
    // as a move, and like our own switch it costs the turn: they change, we act.
    uint8_t act = lan.pendingAct;
    if (LINK_ACT_IS_SWITCH(act)) {
      uint8_t to = LINK_ACT_SLOT(act);
      if (to < btlFoeSquadN && to != btlFoeAt && !btlFoeSquad[to].fainted()) {
        btlFoeSquad[btlFoeAt] = btlFoe;     // remember how battered it was
        btlFoeAt = to;
        btlFoe = btlFoeSquad[to];
        btlHpShown[1] = btlFoe.hp;
        btlSyncSprite(1, btlFoe);
        btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
        btlEnterUntil[1] = now + BTL_ENTER_MS;
        btlSay(T(S_BTL_SENDS), lan.peerName, btlDisplayName(btlFoe));
        foeSwitched = true;
      }
      foeMove = 0;
    } else {
      foeMove = btlFoe.moves[LINK_ACT_SLOT(act) % MOVE_SLOTS];
    }
    lan.pendingAct = 0;
  } else {
    foeMove = aiChooseMove(btlFoe, btlYou, btlHard && random(100) < 65);
  }
  (void)foeSwitched;

  bool youFirst = battleMovesFirst(btlYou, yourMove, btlFoe, foeMove);
  Combatant *a = youFirst ? &btlYou : &btlFoe;
  Combatant *b = youFirst ? &btlFoe : &btlYou;
  uint8_t ma = youFirst ? yourMove : foeMove;
  uint8_t mb = youFirst ? foeMove : yourMove;

  uint16_t hp0You = btlYou.hp, hp0Foe = btlFoe.hp;
  battleAct(*a, *b, ma, lg);
  btlNarrate(*a, *b, lg);
  if (lg.damage) {
    uint8_t targetWho = lg.hurtSelf ? (a == &btlYou ? 0 : 1) : (b == &btlYou ? 0 : 1);
    btlQueueDamageFx(targetWho, lg);
  }
  if (lg.damage && !lg.hurtSelf) btlLungeUntil[a == &btlYou ? 0 : 1] = now + BTL_LUNGE_MS;
  if (!b->fainted()) {
    battleAct(*b, *a, mb, lg);
    btlNarrate(*b, *a, lg);
    if (lg.damage) {
      uint8_t targetWho = lg.hurtSelf ? (b == &btlYou ? 0 : 1) : (a == &btlYou ? 0 : 1);
      btlQueueDamageFx(targetWho, lg, 120);
    }
    if (lg.damage && !lg.hurtSelf)
      btlLungeUntil[b == &btlYou ? 0 : 1] = now + BTL_LUNGE_MS + BTL_LUNGE_MS;
  }
  // whoever actually lost health flinches, whichever side dealt it
  if (btlYou.hp < hp0You) btlHitUntil[0] = now + BTL_HIT_MS;
  if (btlFoe.hp < hp0Foe) btlHitUntil[1] = now + BTL_HIT_MS;
  if (btlLink && btlLinkHost) btlShipResult(yourMove, foeMove, hp0You, hp0Foe);
  if (!btlYou.fainted() && !btlFoe.fainted()) {
    battleEndTurn(btlYou, lg);
    if (lg.damage) { btlNarrate(btlYou, btlYou, lg); btlQueueDamageFx(0, lg); }
    battleEndTurn(btlFoe, lg);
    if (lg.damage) { btlNarrate(btlFoe, btlFoe, lg); btlQueueDamageFx(1, lg); }
  }
  triggerBossPhase2();
  // Someone went down. The replacement is NOT swapped in here -- that made the
  // change instant and read as a jump cut. Flag it, let the sprite drop out of
  // frame, and swap when the player dismisses the message.
  const bool foeDown = btlFoe.fainted(), youDown = btlYou.fainted();
  const bool foeReserve = (btlRival || btlLink) ?
      BattleUi::otherReady(btlFoeSquad, btlFoeSquadN, btlFoeAt) >= 0 :
      (btlTrainer >= 0 && btlFoeAt + 1 < BTL_TRAINERS[btlTrainer].count);
  const bool playerReserve = BattleUi::otherReady(btlSquad, btlSquadN, btlSquadAt) >= 0;
  if (foeDown && foeReserve && (!youDown || playerReserve)) {
    btlFaintUntil[1] = millis() + BTL_FAINT_MS;
    btlSwapWho = 1;
    if (!btlMsgCount) btlSay(T(S_BTL_FAINT), btlDisplayName(btlFoe));
    return;
  }
  if (youDown && playerReserve && (!foeDown || foeReserve)) {
    btlFaintUntil[0] = millis() + BTL_FAINT_MS;
    btlSwapWho = 0;
    if (!btlMsgCount) btlSay(T(S_BTL_FAINT), btlDisplayName(btlYou));
    return;
  }
  if (foeDown || youDown) {
    btlOver = true;
    btlWon = foeDown && !foeReserve;
    btlNewBadge = false;
    btlTrainGain = 0; btlExpCandy = 0;
    const uint16_t previousStreak=extras.towerStreak();
    struct RewardBatch { RewardBatch(){extras.beginBatch();} ~RewardBatch(){extras.endBatch();} } rewardBatch;
    if (!btlLink && !btlWild) extras.challengeResult(btlWon);
    if (btlWon && !btlLink && btlPetIn && !pet.isEgg()) extras.addResearch(pet.speciesId, 1);
    // Wild encounter: victory is discovery, not capture. Pokemon enter the
    // Pokedex; Digimon also unlock a separate Jogress-partner ownership bit.
    // Losing keeps the same encounter available for a retry.
    if (btlWild) {
      audioMusic(MUS_NONE); // victory uses SFX_VICTORY only
      btlMsgCount = 0;
      if (btlWon) {
        bool fresh = pet.registerWildVictory(btlWildDex);
        if (fresh) btlArmDexNew(btlWildDex, isDigimonId(btlWildDex), btlFoe.shiny);
        sfxPlay(SFX_VICTORY);
        btlSay("야생 %s 승리!", creatureName(btlWildDex));
        if (isDigimonId(btlWildDex)) btlSay(fresh ? "도감 등록 + 조그레스 소재 등록!" : "조그레스 소재로 등록됨!");
        else btlSay(fresh ? "새 도감에 등록되었다!" : "이미 등록된 포켓몬이다.");
        if (extras.itemCount(XITEM_EXP)<255 && random(100)<20) { extras.giveItem(XITEM_EXP,1); btlSay("경험치사탕 x1"); }
        wildCandidate = 0;
        wildMode = 0;wildScopeMode=0;wildScope=-1;
      } else {
        sfxPlay(SFX_DEFEAT);
        btlSay("야생 %s에게 패배했다.", creatureName(btlWildDex));
      }
      return;
    }
    // Persistent rival: no badge or tower streak. A win can award a map
    // fragment, TM or growth item; either result advances the rival's growth.
    if (btlRival) {
      audioMusic(MUS_NONE); // victory uses SFX_VICTORY only
      btlMsgCount = 0;
      extras.rivalResult(btlWon, pet);
      if (btlWon) {
        sfxPlay(SFX_VICTORY);
        char rw[80]; extraRewardLabel(rw, sizeof(rw), extras.rivalRewardKind(), extras.rivalRewardId(), extras.rivalRewardCount());
        btlSay("라이벌 승리! %s", rw);

      } else {
        sfxPlay(SFX_DEFEAT);
        btlSay("라이벌 %s에게 패배했다.", extras.rivalNameKo());

      }
      return;
    }
    // Three-member type boss. It has no gym badge and no tower streak;
    // winning grants an adventure reward and returns to the boss hub.
    if (btlBoss) {
      audioMusic(MUS_NONE); // victory uses SFX_VICTORY only
      btlMsgCount = 0;
      if (btlWon) {
        extras.bossWin(btlBossType);
        sfxPlay(SFX_VICTORY);
        char rw[80]; extraRewardLabel(rw, sizeof(rw), extras.bossRewardKind(), extras.bossRewardId(), extras.bossRewardCount());
        btlSay("보스 격파! %s", rw);
      } else {
        sfxPlay(SFX_DEFEAT);
        btlSay("타입 보스에게 패배했다.");
      }
      return;
    }
    // Battle Tower owns its streak/reward loop. It deliberately bypasses gym
    // badges and the gym victory sheet, then returns to the tower hub.
    if (btlTower) {
      audioMusic(MUS_NONE); // victory uses SFX_VICTORY only
      if (btlWon) {
        extras.towerWin(pet);
        sfxPlay(SFX_VICTORY);
        btlMsgCount = 0;
        char tw[64]; snprintf(tw, sizeof(tw), "도전 %u연승! 경험치사탕 x1", extras.towerStreak());
        btlSay("%s", tw);
      } else {
        sfxPlay(SFX_DEFEAT);
        uint16_t ended = previousStreak;
        btlMsgCount = 0;
        char tl[64]; snprintf(tl, sizeof(tl), "%u연승에서 도전 종료", ended);
        btlSay("%s", tl);
      }
      return;
    }
    if (btlWon && btlTrainer >= 0 && !pet.hasBadge(btlRegion, btlTrainer, btlHard)) {
      pet.winBadge(btlRegion, btlTrainer, btlHard);
      btlNewBadge = true;
    }
    if (btlWon && btlTrainer >= 0 && !btlLink) {
      const uint8_t before=extras.itemCount(XITEM_EXP);
      extras.giveItem(XITEM_EXP,btlNewBadge ? 2 : 1);
      btlExpCandy=extras.itemCount(XITEM_EXP)-before;
    }
    // A badge and nothing else made the ladder a one-way checklist. A win now
    // trains the creature that fought for it -- so a leader you can already
    // beat is worth returning to. It goes to the LIVE pet only: banked members
    // are frozen at the level and training they were banked with, and battling
    // already costs the live pet energy, which is what rate-limits the grind
    // without needing a cooldown.
    if (btlWon && btlTrainer >= 0 && btlPetIn) {
      // Later leaders are worth more, and hard mode is worth roughly double.
      uint8_t amt = (btlHard ? 6 + random(5) : 3 + random(3)) + btlTrainer / 3;
      btlTrainGain = pet.rewardTraining(amt, btlTrainWhich);
    }
    audioMusic(MUS_NONE); // victory uses SFX_VICTORY only
    sfxPlay(btlWon ? SFX_VICTORY : SFX_DEFEAT);
    // Tell the peer before anything else: if we stop here without sending, the
    // other device sits on a battle that will never take another turn.
    if (btlLink && btlLinkHost) lan.sendEnd(btlWon);
    if (btlLink) { btlSay("%s", btlWon ? T(S_BTL_WIN) : T(S_BTL_LOSE)); return; }
    if (btlWon && btlTrainer >= 0) { btlWinUntil = 1; return; }
    btlMsgCount = 0;
    btlSay("%s", T(S_BTL_LOSE));
  }
}

// v3.102.0 battle HUD palette. The scene keeps the creature art colourful,
// while the information layer uses a dark high-contrast game HUD so names,
// health and commands stay readable even over bright weather backgrounds.
#define BTL_HUD_DARK C565(0x16,0x1d,0x28)
#define BTL_HUD_MID C565(0x25,0x30,0x3d)
#define BTL_HUD_MUTED C565(0x93,0xa0,0xb0)
#define BTL_CMD_FIGHT C565(0xdb,0x58,0x43)
#define BTL_CMD_SWITCH C565(0x35,0x7f,0xb5)
#define BTL_CMD_RUN C565(0x53,0x5f,0x6c)

static const char *btlContextKo() {
  if (btlWild) return "야생";
  if (btlBoss) return "보스";
  if (btlRival) return "라이벌";
  if (btlTower) return "연전";
  if (btlLink) return "LAN";
  if (btlTrainer >= 0) return btlHard ? "체육관 HARD" : "체육관";
  return "배틀";
}

static uint8_t btlFoeTeamCount() {
  if (btlLink || btlRival) return btlFoeSquadN ? btlFoeSquadN : 1;
  if (btlTrainer >= 0 && btlTrainer < TRAINER_COUNT) return BTL_TRAINERS[btlTrainer].count;
  return 1;
}

static void btlDrawTopTag() {
  char tag[48];
  if (btlLink) snprintf(tag, sizeof(tag), "%s", btlContextKo());
  else snprintf(tag, sizeof(tag), "%s · %s", btlContextKo(), extras.weatherNameKo(btlWeather));
  int tw = uiTextWidth(tag, 1) + 28;
  if (tw < 88) tw = 88;
  if (tw > 178) tw = 178;
  int x = CX - tw / 2;
  gfx->fillRoundRect(x, 28, tw, 24, 8, BTL_HUD_DARK);
  gfx->drawRoundRect(x, 28, tw, 24, 8, UI_WHITE);
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(tag, CX, 35, tw - 16, 1, 1);
}

static void btlHpBar(int x, int y, int w, const Combatant &c, uint16_t shown) {
  int fw = c.maxHp ? (w - 4) * shown / c.maxHp : 0;
  uint16_t col = (shown * 2 > c.maxHp) ? UI_BAR_OK
                 : (shown * 4 > c.maxHp) ? UI_BAR_WARN : UI_BAR_BAD;
  gfx->fillRoundRect(x, y, w, 16, 5, C565(0x0c,0x10,0x16));
  if (fw > 0) gfx->fillRoundRect(x + 2, y + 2, fw, 12, 4, col);
  gfx->drawRoundRect(x, y, w, 16, 5, BTL_HUD_MUTED);
  // tiny dividers make the meter read like a game gauge without changing HP.
  for (int k = 1; k < 4; k++) {
    int dx = x + (w * k) / 4;
    gfx->drawFastVLine(dx, y + 4, 8, BTL_HUD_DARK);
  }
}

static void drawBattleInfoIcons(int x,int y,const Combatant &c) {
  const UiInfoSprite *ail=nullptr;
  switch(c.ailment) {
    case AIL_BURN:ail=&UI_INFO_BURN;break;
    case AIL_POISON:ail=&UI_INFO_POISON;break;
    case AIL_PARA:ail=&UI_INFO_PARALYSIS;break;
    case AIL_SLEEP:ail=&UI_INFO_SLEEP;break;
    case AIL_FREEZE:ail=&UI_INFO_FREEZE;break;
    case AIL_CONFUSE:ail=&UI_INFO_CONFUSION;break;
    default:break; // corrupted unknown status cannot index past a sprite table
  }
  if(ail){drawInfoSprite(ail,x,y);x+=20;}
  if(c.confuseTurns && c.ailment!=AIL_CONFUSE){drawInfoSprite(&UI_INFO_CONFUSION,x,y);x+=20;}
  const uint8_t stat[3]={SI_ATK,SI_DEF,SI_SPE};
  const UiInfoSprite *up[3]={&UI_INFO_ATK_UP,&UI_INFO_DEF_UP,&UI_INFO_SPE_UP};
  const UiInfoSprite *down[3]={&UI_INFO_ATK_DOWN,&UI_INFO_DEF_DOWN,&UI_INFO_SPE_DOWN};
  for(uint8_t i=0;i<3;++i)if(c.stage[stat[i]]) {
    drawInfoSprite(c.stage[stat[i]]>0?up[i]:down[i],x,y);x+=20;
  }
}
static void btlSide(int tx, int ty, int sx, int sy, const Combatant &c, uint8_t who) {
  int ph = (who == 0) ? 70 : 62;
  uint16_t accent = isCreatureId(c.dex) ? typeColor(creatureType1(c.dex)) : BTL_HUD_MUTED;
  gfx->fillRoundRect(tx - 8, ty - 8, 166, ph, 10, BTL_HUD_DARK);
  gfx->drawRoundRect(tx - 8, ty - 8, 166, ph, 10, accent);
  gfx->fillRoundRect(tx - 8, ty - 5, 5, ph - 6, 2, accent);

  char l[64];
  snprintf(l, sizeof(l), "%s%s Lv.%u", c.shiny ? "*" : "", btlDisplayName(c), c.level);
  gfx->setTextColor(UI_WHITE);
  uiDrawLeftFit(l, tx, ty, 116, 1, 1);

  uint8_t cur = who == 0 ? (uint8_t)(btlSquadAt + 1) : (uint8_t)(btlFoeAt + 1);
  uint8_t total = who == 0 ? (btlSquadN ? btlSquadN : 1) : btlFoeTeamCount();
  char team[10];
  snprintf(team, sizeof(team), "%u/%u", cur, total);
  gfx->setTextColor(BTL_HUD_MUTED);
  uiSetTextSize(1);
  uiSetCursor(tx + 146 - uiTextWidth(team, 1), ty);
  gfx->print(team);

  gfx->setTextColor(BTL_HUD_MUTED);
  uiSetTextSize(1);
  uiSetCursor(tx, ty + 16);
  gfx->print("HP");
  btlHpBar(tx + 20, ty + 14, 126, c, btlHpShown[who]);

  if (who == 0) {
    char hp[18];
    snprintf(hp, sizeof(hp), "%u/%u", btlHpShown[who], c.maxHp);
    gfx->setTextColor(UI_WHITE);
    uiSetTextSize(1);
    uiSetCursor(tx + 146 - uiTextWidth(hp, 1), ty + 51);
    gfx->print(hp);
  }
  drawBattleInfoIcons(tx,ty+30,c);

  // A small shadow platform anchors the sprite to the battlefield and keeps
  // large Digimon from visually floating above the backdrop.
  gfx->fillRoundRect(sx - 4, sy + 82, 104, 14, 7, C565(0x28,0x31,0x3a));
  gfx->drawRoundRect(sx - 4, sy + 82, 104, 14, 7, C565(0x6d,0x78,0x83));

  uint32_t now = millis();
  int ox = 0, oy = 0;
  bool flash = false;
  if (now < btlFaintUntil[who]) {          // sinks out of frame as it faints
    uint32_t left = btlFaintUntil[who] - now;
    oy += (int)((BTL_FAINT_MS - left) * 70 / BTL_FAINT_MS);
  } else if (c.fainted() && btlSwapWho == (int8_t)who) {
    return;                                // gone, waiting to be replaced
  }
  if (now < btlEnterUntil[who]) {          // and the next one rises into place
    uint32_t left = btlEnterUntil[who] - now;
    oy += (int)(left * 70 / BTL_ENTER_MS);
  }
  if (now < btlLungeUntil[who]) {          // lean in, then back out
    uint32_t left = btlLungeUntil[who] - now;
    int amt = (int)(left > BTL_LUNGE_MS / 2 ? BTL_LUNGE_MS - left : left) * 22 / (BTL_LUNGE_MS / 2);
    ox = who == 0 ? amt : -amt;            // you lunge right, the foe lunges left
    oy = who == 0 ? -amt / 2 : amt / 2;
  }
  if (now < btlHitUntil[who]) {
    uint32_t left = btlHitUntil[who] - now;
    ox += ((left / 50) % 2) ? 5 : -5;      // jitter
  }

  // Real PMD playback when the sprite streamed: attack while lunging, hurt
  // while flinching, idle otherwise. `has()` guards every one, because not
  // every species ships every action -- falling through to idle, and to the
  // flat thumbnail if the sprite is missing entirely (no SD).
  if (btlPmd[who].loaded) {
    uint8_t act = PMD_IDLE;
    bool loop = true;
    uint32_t t = now;
    if (now < btlHitUntil[who] && btlPmd[who].has(PMD_HURT)) {
      act = PMD_HURT; loop = false; t = now - (btlHitUntil[who] - BTL_HIT_MS);
    } else if (now < btlLungeUntil[who] && btlPmd[who].has(PMD_ATTACK)) {
      act = PMD_ATTACK; loop = false; t = now - (btlLungeUntil[who] - BTL_LUNGE_MS);
    }
    drawPmdActM(btlPmd[who], act, sx + 24 + ox, sy + 78 + oy, t, loop, false, 4);
    return;
  }
  if(isDigimonId(c.dex)){
    uint8_t df;
    if(now<btlHitUntil[who])
      df=digiMotionFrame(DIGI_MOTION_HURT,now-(btlHitUntil[who]-BTL_HIT_MS));
    else if(now<btlLungeUntil[who])
      df=digiMotionFrame(DIGI_MOTION_ATTACK,now-(btlLungeUntil[who]-BTL_LUNGE_MS));
    else
      df=digiMotionFrame(DIGI_MOTION_IDLE,now);

    if(loadBattleDigi(who,digimonIndex(c.dex),df)){
      int scale=2,dx=sx+ox,dy=sy+oy;
      // COLOR/DGI source art faces left. Player stands on the left and must
      // face right (mirrored); foe stands on the right and uses source facing.
      bool mirror=who==0;
      for(int py=0;py<48;py++)for(int px=0;px<48;px++){
        int ix=mirror?47-px:px;
        uint16_t col=btlDigiPixels[who][py*48+ix];
        if(col!=btlDigiTransparent[who]){
          if(c.shiny)col=digiShinyColor565(col,digimonIndex(c.dex));
          canvasFillRectFast(dx+px*scale,dy+py*scale,scale,scale,col);
        }
      }
      return;
    }
    drawDigiMissingGlyph(sx+48+ox,sy+96+oy,2,false);
    return;
  }
  const uint8_t *th = thumbs.get(c.dex);
  if (!th) return;
  if (now < btlHitUntil[who]) flash = ((btlHitUntil[who] - now) / 60) % 2 == 0;
  drawThumb(th, sx + ox, sy + oy, 3, flash);
}

// Bars drain rather than snap: a hit that removes half your health should be
// visible as it happens, not as a value that was already different.
static void btlEaseBars() {
  const uint16_t real[2] = { btlYou.hp, btlFoe.hp };
  for (int i = 0; i < 2; i++) {
    int diff = (int)real[i] - (int)btlHpShown[i];
    if (!diff) continue;
    int step = diff / 5;
    if (!step) step = diff > 0 ? 1 : -1;
    btlHpShown[i] = (uint16_t)((int)btlHpShown[i] + step);
  }
}

// The moment the ladder builds toward. It used to be one more line in the same
// message box as "It's super effective!", with the badge awarded silently.
static void drawBattleResultButton(const BattleResultRect &r, const char *label, uint16_t color);
void renderWin() {
  const Trainer &t = BTL_TRAINERS[btlTrainer];
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);

  gfx->setTextColor(UI_BAR_WARN);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(T(S_BTL_WIN), 3), 54);
  gfx->print(T(S_BTL_WIN));

  char l[40];
  snprintf(l, sizeof(l), T(S_BTL_BEAT), t.name);
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(l, CX, 96, 360, 2, 1);

  // the badge, large, with the hard-mode halo if that is how it was won
  if (btlTrainer < TRAINER_GYMS) {
    int by = 190;
    if (btlHard) {
      for (int r = 62; r >= 56; r--) gfx->drawCircle(CX, by, r, r % 2 ? 0xFEA0 : 0xFF60);
    }
    const BadgeArt *a = badgeArtFor(btlRegion, btlTrainer);
    if (a) {
      for (int r = 0; r < BADGE_PX; r++)
        for (int c = 0; c < BADGE_PX; c++) {
          uint8_t v = a->idx[r * BADGE_PX + c];
          if (v == 0xFF) continue;
          // 3x, so it reads as a prize rather than a list entry
          gfx->fillRect(CX - BADGE_PX * 3 / 2 + c * 3, by - BADGE_PX * 3 / 2 + r * 3,
                        3, 3, a->pal[v]);
        }
    } else if (modernBadgeRegion(btlRegion)) {
      drawModernBadge(btlRegion, btlTrainer, CX, by, 4, true);
    } else {
      // Regions without dedicated art keep the honest type-coloured medal.
      const Trainer &tr = TRAINER_SETS[btlRegion % GYM_REGIONS].list[btlTrainer];
      gfx->fillCircle(CX, by, 26, typeColor(tr.type));
      gfx->drawCircle(CX, by, 26, UI_INK);
      char n[4];
      snprintf(n, sizeof(n), "%u", (unsigned)(btlTrainer + 1));
      uiSetTextSize(3);
      gfx->setTextColor(typeColorIsLight(tr.type) ? UI_INK : UI_WHITE);
      uiSetCursor(CX - uiTextHalfWidth(n, 3), by - 11);
      gfx->print(n);
    }
    if (btlNewBadge) {
      gfx->setTextColor(UI_BAR_OK);
      uiSetTextSize(2);
      uiSetCursor(CX - uiTextHalfWidth(T(S_BTL_NEWBADGE), 2), 286);
      gfx->print(T(S_BTL_NEWBADGE));
    }
  }
  snprintf(l, sizeof(l), T(S_BADGES_FMT), pet.badgeCountIn(btlRegion, btlHard));
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(l, CX, 316, 360, 2, 1);

  if (btlExpCandy) {
    snprintf(l,sizeof(l),"경험치사탕 x%u",btlExpCandy);
    gfx->setTextColor(UI_BAR_OK); uiDrawCenteredFit(l,CX,263,300,1,1);
  }
  // what the win was worth beyond the badge
  if (btlTrainGain) {
    static const StrId NAMES[3] = { S_TR_ATK, S_TR_DEF, S_TR_SPE };
    snprintf(l, sizeof(l), T(S_WIN_TRAIN_FMT),
             T(NAMES[btlTrainWhich % 3]), btlTrainGain);
    gfx->setTextColor(UI_BAR_OK);
    uiDrawCenteredFit(l, CX, 337, 350, 2, 1);
  } else if (btlPetIn && btlTrainer >= 0) {
    gfx->setTextColor(UI_TRACK);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth(T(S_WIN_MAXED), 1), 339);
    gfx->print(T(S_WIN_MAXED));
  }

  drawBattleResultButton(BattleUi::WIN_NEXT, "다음 도전", C565(0xdb,0x58,0x43));
  drawBattleResultButton(BattleUi::WIN_HUB, "허브로", C565(0x35,0x7f,0xb5));
  gfx->flush();
}

static bool btlCanRetryNow() {
  if (!btlOver || btlLink || btlRival) return false;
  if (btlWild) return !btlWon && isCreatureId(btlWildDex);
  if (btlTower) return true;
  if (btlWon) return false;
  return btlBoss || btlTrainer >= 0;
}

static void btlLeaveResultToHub() {
  btlFreeSprites();
  audioMusic(MUS_NONE);
  battleOpen = false;
  btlWinUntil = btlDexNewUntil = 0;
  btlMsgCount = 0;
  btlSwapWho = -1;
  btlMenu = 0;
  btlBossPhase2 = false;
  btlTower = btlBoss = btlRival = btlWild = false;
  btlWildDex = 0; btlRivalSpecial = RIVSPEC_NONE;
  if (btlLink) { btlLink = false; btlLinkHost = false; lanOpen = true; return; }
  openBattleHub();
}

static void btlRetryCurrent() {
  if (!btlCanRetryNow()) { sfxPlay(SFX_DENY); return; }
  int8_t trainer = btlTrainer;
  uint8_t region = btlRegion;
  bool hard = btlHard;
  bool wild = btlWild, boss = btlBoss, tower = btlTower;
  int16_t wildDex = btlWildDex;
  uint8_t wildLv = wildCandidateLevel;
  btlLeaveResultToHub();
  if (wild) {
    wildCandidate = wildDex; wildCandidateLevel = wildLv;
    openLocalBattlePicker(PICK_WILD, 3);
    return;
  }
  if (boss) { openLocalBattlePicker(PICK_BOSS, 3); return; }
  if (tower) { openLocalBattlePicker(PICK_TOWER, TRAINER_TEAM_MAX); return; }
  if (trainer >= 0) {
    pickRegion = region;
    openLocalBattlePicker((uint8_t)trainer, squadCapForRegion(region, trainer, hard));
    pickHard = hard;
    pickUnifiedChallenge = true;
    squadMask = 0;
  }
}

static const char *btlRetryLabel() {
  if (btlTower && btlWon) return "다음 도전";
  return "재도전";
}

static void drawBattleResultButton(const BattleResultRect &r, const char *label, uint16_t color) {
  gfx->fillRoundRect(r.x, r.y, r.w, r.h, 12, color);
  gfx->drawRoundRect(r.x, r.y, r.w, r.h, 12, UI_WHITE);
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(label, r.x + r.w / 2, r.y + 13, r.w - 16, 2, 1);
}

static void drawBattleResultButtons() {
  if (btlCanRetryNow()) {
    drawBattleResultButton(BattleUi::RETRY, btlRetryLabel(), BTL_CMD_FIGHT);
    drawBattleResultButton(BattleUi::HUB, "허브로", BTL_CMD_SWITCH);
  } else drawBattleResultButton(BattleUi::HUB_ONLY, "허브로", BTL_CMD_SWITCH);
}

void renderBattle() {
  if (btlWinUntil) { renderWin(); return; }
  btlEaseBars();
  gfx->fillScreen(RGB565_BLACK);
  drawBattleBack();
  if (!btlLink) drawWeatherOverlay(btlWeather, millis(), 254);
  // v3.102.0 command dock: a dark AMOLED-friendly lower HUD gives the action
  // buttons a clear game-screen identity and separates them from the scenery.
  gfx->fillRect(0, 254, 466, 212, BTL_HUD_DARK);
  gfx->fillRect(54, 254, 358, 2, BTL_HUD_MUTED);
  btlDrawTopTag();
  if (btlBoss && btlBossPhase2) {
    const char *ph="2페이즈"; int pw=uiTextWidth(ph,1)+52;
    gfx->fillRoundRect(CX-pw/2,55,pw,22,7,UI_BAR_BAD); gfx->drawRoundRect(CX-pw/2,55,pw,22,7,UI_WHITE);
    drawUiSprite4bpp(&ITEM_CROWN,CX-pw/2+3,54,1);
    gfx->setTextColor(UI_WHITE);uiSetTextSize(1);uiSetCursor(CX-pw/2+32,61);gfx->print(ph);
  }

  // Trigger a short Shiny entrance burst whenever the active combatant changes.
  // The active squad index is part of the key, so switching into another Shiny
  // of the same species still gets its own reveal.
  int32_t shinyKey[2] = {
    ((int32_t)btlSquadAt << 18) | ((int32_t)(btlYou.shiny ? 1 : 0) << 17) | (btlYou.dex & 0x1FFFF),
    ((int32_t)btlFoeAt << 18) | ((int32_t)(btlFoe.shiny ? 1 : 0) << 17) | (btlFoe.dex & 0x1FFFF)
  };
  bool shinyCue=false;
  for (uint8_t who=0; who<2; ++who) {
    if (shinyKey[who] != btlShinyFxKey[who]) {
      btlShinyFxKey[who] = shinyKey[who];
      const Combatant &c = who ? btlFoe : btlYou;
      btlShinyFxUntil[who] = c.shiny ? millis() + 1050UL : 0;
      if(c.shiny) shinyCue=true;
    }
  }
  if(shinyCue){ sfxPlay(SFX_DISCOVER); feedbackPulse(55); }

  // x=82 not 58: at y=60 the round bezel starts around x=77, and a longer
  // name like BLASTOISE was losing its first characters off the edge
  btlSide(82, 82, 300, 40, btlFoe, 1);    // foe reads top-left, sprite top-right
  btlSide(250, 188, 76, 166, btlYou, 0);  // you read bottom-right, sprite bottom-left
  drawShinyFxAt(348, 106, btlShinyFxUntil[1]);
  drawShinyFxAt(124, 224, btlShinyFxUntil[0]);
  btlDrawDamageFx(1, 348, 126);
  btlDrawDamageFx(0, 124, 238);

  // Waiting on the other device. Without this the screen is identical to the
  // one where it is your turn, so a tap that has been sent and a tap that was
  // never registered look exactly the same.
  bool lanWait = btlLink && !btlOver &&
                 (btlLinkHost ? (btlMyAct && !lan.hasPeerAct())
                              : (lan.state == LINK_WAITING));
  if (lanWait && !btlMsgCount) {
    gfx->fillRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 8, 12, BTL_HUD_MID);
    gfx->drawRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 8, 12, BTL_CMD_SWITCH);
    gfx->setTextColor(UI_WHITE);
    const char *w = T(S_LAN_WAITFOE);
    uiDrawCenteredFit(w, CX, BTL_GRID_Y + 36, 300, 2, 1);
  } else if (btlOver) {
    const BattleResultRect &r = BattleUi::RESULT_PANEL;
    gfx->fillRoundRect(r.x, r.y, r.w, r.h, 12, BTL_HUD_MID);
    gfx->drawRoundRect(r.x, r.y, r.w, r.h, 12, btlWon ? UI_BAR_OK : UI_BAR_BAD);
    gfx->setTextColor(btlWon ? UI_BAR_OK : UI_BAR_BAD);
    uiDrawCenteredFit(btlWon ? "승리!" : "도전 종료", CX, 267, 180, 2, 1);
    gfx->setTextColor(UI_WHITE);
    uint8_t first = btlMsgCount > 3 ? btlMsgCount - 3 : 0;
    for (uint8_t i = first; i < btlMsgCount; ++i)
      uiDrawCenteredFit(btlMsg[i], CX, 289 + (i - first) * 20, 290, 2, 1);
    drawBattleResultButtons();
  } else if (btlMsgCount) {
    const BattleResultRect &r = BattleUi::RESULT_PANEL;
    gfx->fillRoundRect(r.x,r.y,r.w,r.h,12,BTL_HUD_MID);
    gfx->drawRoundRect(r.x,r.y,r.w,r.h,12,UI_WHITE);
    gfx->setTextColor(UI_WHITE);
    for (uint8_t i = 0; i < btlMsgCount && i < 6; ++i)
      uiDrawCenteredFit(btlMsg[i], CX, 266 + i * 19, 290, 2, 1);
    gfx->setTextColor(BTL_HUD_MUTED);
    uiDrawCenteredFit("터치 >", CX, 385, 100, 1, 1);
  } else if (btlMenu == 0) {
    // FIGHT across the top, then POKEMON and RUN side by side. Three full-width
    // rows do not fit: the panel is round, and at that depth the chord is only
    // ~250 px. The lower two reuse the move grid's cells, so they inherit its
    // padded hit areas -- which is what made POKEMON hard to press before.
    gfx->fillRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H, 11, BTL_CMD_FIGHT);
    gfx->drawRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H, 11, UI_WHITE);
    // simple crossed-slash icon; no external asset needed.
    gfx->drawLine(BTL_GRID_X + 24, BTL_GRID_Y + 12, BTL_GRID_X + 42, BTL_GRID_Y + 30, UI_WHITE);
    gfx->drawLine(BTL_GRID_X + 42, BTL_GRID_Y + 12, BTL_GRID_X + 24, BTL_GRID_Y + 30, UI_WHITE);
    gfx->setTextColor(UI_WHITE);
    uiDrawCenteredFit(T(S_FIGHT), CX, BTL_GRID_Y + 14, 220, 2, 1);
    const char *low[2] = { T(S_BTL_SWITCH), T(S_BTL_RUN) };
    const uint16_t lowCol[2] = { BTL_CMD_SWITCH, BTL_CMD_RUN };
    for (int i = 0; i < 2; i++) {
      int x = BTL_CELL_X(i + 2), y = BTL_CELL_Y(i + 2);
      gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 11, lowCol[i]);
      gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 11, UI_WHITE);
      gfx->setTextColor(UI_WHITE);
      uiDrawCenteredFit(low[i], x + BTL_CELL_W / 2, y + 14, BTL_CELL_W - 28, 2, 1);
    }
  } else if (btlMenu == 2) {
    drawBtlBack();
    // who to bring on instead; the current one and anything fainted is inert
    for (uint8_t i = 0; i < btlSquadN && i < TRAINER_TEAM_MAX; i++) {
      const BattleResultRect r = BattleUi::switchCell(i);
      int x = r.x, y = r.y;
      const Combatant &m = (i == btlSquadAt) ? btlYou : btlSquad[i];
      bool usable = (i != btlSquadAt) && !m.fainted();
      uint16_t edge = usable && isCreatureId(m.dex) ? typeColor(creatureType1(m.dex)) : BTL_HUD_MUTED;
      gfx->fillRoundRect(x, y, r.w, r.h, 8, usable ? BTL_HUD_MID : C565(0x1a,0x20,0x27));
      gfx->drawRoundRect(x, y, r.w, r.h, 8, edge);
      gfx->setTextColor(usable ? UI_WHITE : BTL_HUD_MUTED);
      uiDrawLeftFit(btlDisplayName(m), x + 10, y + 4,
                    r.w - 20, 1, 1);
      btlHpBar(x + 10, y + 19, r.w - 20, m, m.hp);
    }
  } else {
    drawBtlBack();
    for (int i = 0; i < MOVE_SLOTS; i++) {
      int x = BTL_CELL_X(i), y = BTL_CELL_Y(i);
      uint8_t mv = btlYou.moves[i];
      bool validMove = mv && mv < MOVE_COUNT;
      uint16_t edge = validMove ? typeColor(MOVE_TBL[mv].type) : BTL_HUD_MUTED;
      gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, validMove ? BTL_HUD_MID : C565(0x1a,0x20,0x27));
      gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, edge);
      if (!validMove) continue;
      gfx->fillRoundRect(x + 3, y + 3, 5, BTL_CELL_H - 6, 2, edge);
      gfx->setTextColor(UI_WHITE);
      uiDrawLeftFit(localizedMoveName(mv), x + 14, y + 4,
                    BTL_CELL_W - 24, 2, 1);
      int cw = drawTypeChip(x + 14, y + 26, MOVE_TBL[mv].type);
      if ((creatureType1(btlYou.dex)==MOVE_TBL[mv].type||creatureType2(btlYou.dex)==MOVE_TBL[mv].type) &&
          MOVE_TBL[mv].cat != MC_STATUS) {
        uiSetTextSize(1);
        gfx->setTextColor(creatureAccent(btlYou.dex));
        uiSetCursor(x + 14 + cw + 4, y + 30);
        gfx->print("+");
      }
    }
  }
  btlDrawDexNewCard();
  gfx->flush();
}

// Brings on the flagged replacement and starts its entrance.
static void btlDoSwap() {
  uint32_t now = millis();
  if (btlSwapWho == 1 && btlLink) {
    btlFoeSquad[btlFoeAt] = btlFoe;
    // the next one still standing, not simply the next index
    int8_t nxt = BattleUi::otherReady(btlFoeSquad,btlFoeSquadN,btlFoeAt);
    if (nxt < 0) { btlSwapWho = -1; return; }
    btlFoeAt = nxt;
    btlFoe = btlFoeSquad[btlFoeAt];
    btlHpShown[1] = btlFoe.hp;
    btlSyncSprite(1, btlFoe);
    btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
    btlEnterUntil[1] = now + BTL_ENTER_MS;
    btlSay(T(S_BTL_SENDS), lan.peerName, btlDisplayName(btlFoe));
  } else if (btlSwapWho == 1 && btlRival) {
    btlFoeSquad[btlFoeAt] = btlFoe;
    uint8_t nxt = btlFoeAt;
    while (++nxt < btlFoeSquadN && btlFoeSquad[nxt].fainted()) {}
    if (nxt >= btlFoeSquadN) { btlSwapWho = -1; return; }
    btlFoeAt = nxt;
    btlFoe = btlFoeSquad[btlFoeAt];
    btlHpShown[1] = btlFoe.hp;
    btlSyncSprite(1, btlFoe);
    btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
    btlEnterUntil[1] = now + BTL_ENTER_MS;
    btlSay(T(S_BTL_SENDS), extras.rivalNameKo(), btlDisplayName(btlFoe));
  } else if (btlSwapWho == 1) {
    const Trainer &t = BTL_TRAINERS[btlTrainer];
    btlFoeAt++;
    foeFromSpecies(btlFoe, trainerDexWithArt(t.team[btlFoeAt].dex, t.type), EnemyBalance::gymLevel(t.team[btlFoeAt].level, btlTrainerTop, btlTrainerBase, btlHard),
                   btlHard ? HARD_IV : EASY_IV);
    extras.applyWeatherToCombatant(btlFoe, btlWeather);
    btlHpShown[1] = btlFoe.maxHp;
    btlSyncSprite(1, btlFoe);
    btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
    btlEnterUntil[1] = now + BTL_ENTER_MS;
    btlSay(T(S_BTL_SENDS), t.name, btlDisplayName(btlFoe));
  } else if (btlSwapWho == 0) {
    btlSquad[btlSquadAt] = btlYou;     // remember how battered it was
    int8_t nxt = BattleUi::otherReady(btlSquad,btlSquadN,btlSquadAt);
    if (nxt < 0) { btlSwapWho = -1; return; }
    btlSquadAt = (uint8_t)nxt;
    btlYou = btlSquad[btlSquadAt];
    btlHpShown[0] = btlYou.hp;
    btlSyncSprite(0, btlYou);
    btlLungeUntil[0] = btlHitUntil[0] = btlFaintUntil[0] = 0;
    btlEnterUntil[0] = now + BTL_ENTER_MS;
    btlSay(T(S_BTL_GO), btlDisplayName(btlYou));
  }
  // Both may faint on a recoil/status turn. If both teams have reserves,
  // replace the foe first and the player after its entrance message.
  btlSwapWho = btlYou.fainted() &&
      BattleUi::otherReady(btlSquad,btlSquadN,btlSquadAt) >= 0 ? 0 : -1;
}

// Switching spends your turn: the opponent still acts. That is what stops it
// being a free look at the matchup every round.
static void btlSwitchTo(uint8_t i) {
  if (i >= btlSquadN || i == btlSquadAt || btlSquad[i].fainted()) return;
  btlSquad[btlSquadAt] = btlYou;
  btlSquadAt = i;
  btlYou = btlSquad[i];
  btlHpShown[0] = btlYou.hp;
  btlSyncSprite(0, btlYou);
  btlLungeUntil[0] = btlHitUntil[0] = btlFaintUntil[0] = 0;
  btlEnterUntil[0] = millis() + BTL_ENTER_MS;
  btlMenu = 0;
  btlSay(T(S_BTL_GO), btlDisplayName(btlYou));
  btlResolve(0);          // move 0 = no attack, so only the foe acts
}

int btlCellIndexAt(int16_t x, int16_t y) {
  for (int i = 0; i < 4; i++)
    if (btlCellHit(i, x, y)) return i;
  return -1;
}

// The way out of the move and switch screens. Without it the only exits were
// choosing something or leaving the fight entirely.
static void drawBtlBack() {
  gfx->fillRoundRect(BTL_BACK_X, BTL_BACK_Y, BTL_BACK_W, BTL_BACK_H, 11, BTL_CMD_RUN);
  gfx->drawRoundRect(BTL_BACK_X, BTL_BACK_Y, BTL_BACK_W, BTL_BACK_H, 11, UI_WHITE);
  gfx->setTextColor(UI_WHITE);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_BACK), 2), BTL_BACK_Y + 14);
  gfx->print(T(S_BACK));
}

static bool btlBackTap(int16_t x, int16_t y) {
  if (x < BTL_BACK_X || x > BTL_BACK_X + BTL_BACK_W ||
      y < BTL_BACK_Y || y > BTL_BACK_Y + BTL_BACK_H) return false;
  btlMenu = 0;
  sfxPlay(SFX_TAP);
  return true;
}

// Running. A gym leader keeps their badge and the fight simply ends; against
// another device the peer is told, so it does not sit waiting for a move that
// will never come.
static void btlRun() {
  sfxPlay(SFX_DENY);
  if (!btlLink && !btlWild) {
    extras.challengeResult(false);
    if (btlRival) extras.rivalResult(false,pet);
    btlTower=btlBoss=btlRival=false; btlRivalSpecial=RIVSPEC_NONE; openBattleHub();
  }
  if (btlWild) { btlWild = false; btlWildDex = 0; wildOpen = true; }
  btlFreeSprites();
  audioMusic(MUS_NONE);
  if (btlLink) { lanLeave(); btlLink = false; lanOpen = true; }
  battleOpen = false;
  btlMenu = 0;
}

void battleTap(int16_t x, int16_t y) {
  if (btlDexNewUntil && (int32_t)(btlDexNewUntil - millis()) > 0 && y < 255) {
    btlDexNewUntil = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  if (btlWinUntil) {
    if (BattleUi::WIN_NEXT.contains(x,y)) {
      btlLeaveResultToHub(); startUnifiedChallenge(); sfxPlay(SFX_TAP);
    } else if (BattleUi::WIN_HUB.contains(x,y)) {
      btlLeaveResultToHub(); sfxPlay(SFX_TAP);
    }
    return;
  }
  if (btlOver) {
    bool retry = btlCanRetryNow();
    if (retry && BattleUi::RETRY.contains(x,y)) {
      sfxPlay(SFX_TAP); btlRetryCurrent();
    } else if ((retry ? BattleUi::HUB : BattleUi::HUB_ONLY).contains(x,y)) {
      sfxPlay(SFX_TAP); btlLeaveResultToHub();
    }
    return;
  }
  if (btlMsgCount) {
    btlMsgCount = 0;
    if (btlSwapWho >= 0) btlDoSwap();
    return;
  }
  if (btlLink && (btlLinkHost ? (btlMyAct && !lan.hasPeerAct()) : (lan.state == LINK_WAITING))) return;
  if (btlMenu == 0) {
    if (x >= BTL_GRID_X - BTL_HIT_PAD && x <= BTL_GRID_X + 328 + BTL_HIT_PAD &&
        y >= BTL_HIT_Y0(0) && y <= BTL_HIT_Y1(0)) {
      sfxPlay(SFX_TAP);
      btlMenu = 1;                       // FIGHT
      return;
    }
    if (btlCellHit(2, x, y)) { sfxPlay(SFX_TAP); btlMenu = 2; return; }
    if (btlCellHit(3, x, y)) { btlRun(); return; }
    return;
  }
  if (btlMenu == 2) {
    if (btlBackTap(x, y)) return;
    for (uint8_t i = 0; i < btlSquadN && i < TRAINER_TEAM_MAX; i++) {
      if (!BattleUi::switchCell(i).contains(x,y)) continue;
      const Combatant &m = (i == btlSquadAt) ? btlYou : btlSquad[i];
      if (i == btlSquadAt || m.fainted()) { sfxPlay(SFX_DENY); return; }
      sfxPlay(SFX_TAP);
      if (btlLink && !btlLinkHost) {
        // The guest asks; it never switches on its own. A switch rides the same
        // message as a move, so the host spends the turn on it exactly as it
        // would for us.
        lan.sendAct(LINK_ACT_SWITCH_TO(i));
        btlMenu = 0;
        return;
      }
      if (btlLink) {            // host: latched like a move, see btlLinkPoll
        btlMyAct = LINK_ACT_SWITCH_TO(i);
        btlMenu = 0;
        if (!lan.hasPeerAct()) return;
        btlMyAct = 0;
      }
      btlSwitchTo(i);
      return;
    }
    btlMenu = 0;      // anywhere else backs out
    return;
  }
  if (btlBackTap(x, y)) return;
  for (int i = 0; i < MOVE_SLOTS; i++) {
    if (!btlYou.moves[i]) continue;
    if (!btlCellHit(i, x, y)) continue;
    sfxPlay(SFX_TAP);
    btlMenu = 0;
    if (btlLink && !btlLinkHost) {
      lan.sendAct(LINK_ACT_MOVE(i));   // the guest asks; the host decides
      return;
    }
    if (btlLink) {
      // Latched, not discarded. The host used to throw the tap away when the
      // rival had not chosen yet, so you had to keep jabbing at the move until
      // the timing happened to line up.
      btlMyAct = LINK_ACT_MOVE(i);
      if (!lan.hasPeerAct()) return;   // resolved by btlLinkPoll when it lands
      btlMyAct = 0;
    }
    btlResolve(btlYou.moves[i]);
    return;
  }
  btlMenu = 0;        // a tap off the grid goes back to FIGHT/POKEMON
}

// ---------- player card (swipe down) ----------
// Everything here is player-wide and outlives the creature: badges, the daily
// streak, the Pokedex and the party. No player sprite yet -- the SD carries
// PMD creature sprites only, so a trainer portrait needs new art.
// Page 1: who you are -- avatar, badges, totals. Tap the avatar to cycle it;
// the four sprites are hand-drawn (see species.h) because SpriteCollab has no
// trainer art and ripped sprites would be unlicensed.
static void renderPlayerBadges() {
  // the player's name if they have set one, the generic title if not; either
  // way tapping it opens the keyboard
  const char *tn = pet.trainerName[0] ? pet.trainerName : T(S_TRAINER);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(tn, 3), 40);
  gfx->print(tn);

  // Pages 1 and 2 are the other regions' ladders: name them, and drop the
  // avatar so the badges have the room. Only page 0 is "you".
  if (playerBadgeRegion != 0) {
    const char *rn = localizedRegionName(gymRegionDexRegion(playerBadgeRegion));
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(rn, 2), 120);
    gfx->print(rn);
  } else if (gShowAllAvatars) {          // emulator only: every avatar at once
    for (uint8_t i = 0; i < AVATAR_COUNT; i++)
      drawAvatar(i, 60 + (i % 4) * 88, 60 + (i / 4) * 60, 3);
  } else {
    drawAvatar(pet.avatar, CX - AVATAR_PX * 2, 72, 4);
    // the sprite alone is not always obvious at 16x16, so it is named
    const char *an = AVATARS[pet.avatar % AVATAR_COUNT].name;
    gfx->setTextColor(UI_INK);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth(an, 1), 143);
    gfx->print(an);
    gfx->setTextColor(UI_TRACK);
    uiSetCursor(CX - uiTextHalfWidth(T(S_AVATAR_HINT), 1), 154);
    gfx->print(T(S_AVATAR_HINT));
  }

  // The real badges, 2x4. Unearned ones draw as a faint outline so the shape
  // of what is missing is still visible.
  for (int i = 0; i < TRAINER_GYMS; i++) {
    int bx = 140 + (i % 4) * 62, by = 188 + (i / 4) * 62;
    bool got = pet.hasBadge(playerBadgeRegion, i, false);
    bool hard = pet.hasBadge(playerBadgeRegion, i, true);
    if (hard) {
      // Beaten on hard: a golden halo. Concentric rings, not a filled disc --
      // a disc sat behind the art and read as a gold coin rather than a glow.
      gfx->drawCircle(bx, by, 25, 0xFDE0);
      gfx->drawCircle(bx, by, 24, 0xFEA0);
      gfx->drawCircle(bx, by, 23, 0xFF60);
      gfx->drawCircle(bx, by, 22, 0xFEA0);
      gfx->drawCircle(bx, by, 21, 0xFDE0);
    }
    if (!got) {
      if (modernBadgeRegion(playerBadgeRegion)) drawModernBadge(playerBadgeRegion, i, bx, by, 2, false);
      else gfx->drawCircle(bx, by, 20, UI_TRACK);
      continue;
    }
    const BadgeArt *a = badgeArtFor(playerBadgeRegion, i);
    if (!a) {
      if (modernBadgeRegion(playerBadgeRegion)) drawModernBadge(playerBadgeRegion, i, bx, by, 2, true);
      else {
        gfx->fillCircle(bx, by, 14, typeColor(TRAINER_SETS[playerBadgeRegion % GYM_REGIONS].list[i].type));
        gfx->drawCircle(bx, by, 14, UI_INK);
      }
      continue;
    }
    for (int r = 0; r < BADGE_PX; r++)
      for (int c = 0; c < BADGE_PX; c++) {
        uint8_t v = a->idx[r * BADGE_PX + c];
        if (v == 0xFF) continue;
        gfx->fillRect(bx - BADGE_PX / 2 + c, by - BADGE_PX / 2 + r, 1, 1, a->pal[v]);
      }
  }
  char l[64];
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  snprintf(l, sizeof(l), T(S_STREAK_FMT), pet.streak, pet.bestStreak);
  uiSetCursor(CX - uiTextHalfWidth(l, 2), 286);
  gfx->print(l);
  snprintf(l, sizeof(l), T(S_POKEDEX_FMT), pet.registeredCount(), regionDexCount(REGION_ALL));
  uiSetCursor(CX - uiTextHalfWidth(l, 2), 312);
  gfx->print(l);
  snprintf(l, sizeof(l), T(S_PARTY_FMT), party.count());
  uiSetCursor(CX - uiTextHalfWidth(l, 2), 338);
  gfx->print(l);
}

// Page 2: the medals. They used to sit on the creature's card; they belong with
// the player, since totalMedals accumulates across every pet you raise.
static void renderPlayerMedals() {
  int got = 0;
  for (int i = 0; i < MED_COUNT; i++)
    if (pet.hasMedal(1 << i)) got++;
  char head[24];
  snprintf(head, sizeof(head), T(S_MEDALS_FMT), got, MED_COUNT);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(head, 3), 44);
  gfx->print(head);

  for (int i = 0; i < MED_COUNT; i++) {
    int x = 46 + (i % 2) * 190, y = 96 + (i / 2) * 58;
    bool g = pet.hasMedal(1 << i);
    gfx->fillRoundRect(x, y, 180, 48, 10, g ? UI_BAR_OK : UI_TRACK);
    gfx->drawRoundRect(x, y, 180, 48, 10, UI_INK);
    gfx->setTextColor(g ? UI_BG_DAY : UI_INK);
    uiSetTextSize(2);
    uiSetCursor(x + (180 - uiTextWidth(medalLabel(i), 2)) / 2, y + 6);
    gfx->print(medalLabel(i));
    uiSetTextSize(1);
    uiSetCursor(x + (180 - uiTextWidth(medalDesc(i), 1)) / 2, y + 30);
    gfx->print(medalDesc(i));
  }
  char tot[28];
  snprintf(tot, sizeof(tot), T(S_MEDALS_TOTAL_FMT), pet.totalMedals);
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(1);
  uiSetCursor(CX - uiTextHalfWidth(tot, 1), 344);
  gfx->print(tot);
}


static void drawCollectionProgressRow(const char *label, uint16_t cur, uint16_t total,
                                      int y, uint16_t col, const char *rightExtra=nullptr) {
  char left[64], right[48];
  snprintf(left,sizeof(left),"%s",label);
  if(rightExtra && rightExtra[0]) snprintf(right,sizeof(right),"%u/%u · %s",(unsigned)cur,(unsigned)total,rightExtra);
  else snprintf(right,sizeof(right),"%u/%u",(unsigned)cur,(unsigned)total);
  uiGameCard(54,y-8,358,58,col,false);
  gfx->setTextColor(UI_INK); uiDrawLeftFit(left,72,y,166,2,1);
  gfx->setTextColor(col); uiDrawCenteredFit(right,330,y,150,2,1);
  const int bx=72, by=y+27, bw=322, bh=12;
  gfx->fillRoundRect(bx,by,bw,bh,6,C565(0xd7,0xdc,0xe3));
  int fill=total ? (int)((uint32_t)bw*cur/total) : 0;
  if(fill>0) gfx->fillRoundRect(bx,by,fill,bh,6,col);
  gfx->drawRoundRect(bx,by,bw,bh,6,UI_TRACK);
}

static uint16_t nextCollectionGoal(uint16_t cur,uint16_t total) {
  if(cur>=total)return total;
  uint16_t step=(uint16_t)max<int>(1,(int)((total+9)/10));
  uint32_t g=((uint32_t)cur/step+1U)*step;
  return (uint16_t)min<uint32_t>(g,total);
}

static void renderCollectionProgress() {
  const uint16_t poke=pet.registeredCount();
  const uint16_t pokeTotal=regionDexCount(REGION_ALL);
  const uint16_t digi=pet.digiRegisteredCount();
  const uint16_t shinyP=pet.shinyRegisteredCount();
  const uint16_t shinyD=pet.digiShinyRegisteredCount();
  const uint16_t mats=pet.digiWildMaterialCount();
  // Player card already owns the circular base; use the same compact game
  // header language as battle/wild pages without repainting the whole screen.
  gfx->fillRoundRect(142,22,182,44,13,C565(0x18,0x20,0x2c));
  gfx->drawRoundRect(142,22,182,44,13,C565(0x9c,0x72,0xe8));
  gfx->fillRoundRect(150,30,5,28,2,C565(0x9c,0x72,0xe8));
  gfx->setTextColor(UI_WHITE); uiDrawCenteredFit("수집 진행",CX+4,31,154,2,1);
  gfx->setTextColor(UI_TRACK); uiDrawCenteredFit("도감 · Shiny · 조그레스 소재",CX,72,300,1,1);
  drawCollectionProgressRow("포켓몬 도감",poke,pokeTotal,104,UI_BAR_OK);
  drawCollectionProgressRow("디지몬 도감",digi,DIGI_SPECIES_COUNT,165,C565(0x56,0x73,0xb8));
  char shinyExtra[32]; snprintf(shinyExtra,sizeof(shinyExtra),"P%u D%u",(unsigned)shinyP,(unsigned)shinyD);
  drawCollectionProgressRow("Shiny 발견",(uint16_t)(shinyP+shinyD),(uint16_t)(pokeTotal+DIGI_SPECIES_COUNT),226,UI_BAR_WARN,shinyExtra);
  drawCollectionProgressRow("야생 Jogress 소재",mats,DIGI_SPECIES_COUNT,287,C565(0x9c,0x72,0xe8));
  char goal[96];
  if(poke>=pokeTotal && digi>=DIGI_SPECIES_COUNT) snprintf(goal,sizeof(goal),"도감 수집 완료!  Shiny %u종",(unsigned)(shinyP+shinyD));
  else snprintf(goal,sizeof(goal),"다음 목표  포켓몬 %u · 디지몬 %u",(unsigned)nextCollectionGoal(poke,pokeTotal),(unsigned)nextCollectionGoal(digi,DIGI_SPECIES_COUNT));
  gfx->fillRoundRect(60,339,346,22,8,C565(0xee,0xf0,0xf5));
  gfx->setTextColor(UI_INK); uiDrawCenteredFit(goal,CX,344,328,1,1);
}

static uint8_t careSummaryLevel(const CareSnapshot &cs, uint32_t nowEpoch) {
  uint32_t prog = cs.levelMinutes == LEVEL_MINUTES_UNSET
                    ? Pet::migrateLegacyLevelMinutes(cs.ageMinutes) : cs.levelMinutes;
  uint8_t fraction = GrowthClock::decode(cs.sleepLevelRemainder);
  if (!cs.frozen && !cs.starterPick && nowEpoch && cs.parkedEpoch && nowEpoch > cs.parkedEpoch) {
    uint32_t elapsed = (nowEpoch - cs.parkedEpoch) / 60UL;
    if (elapsed > GROWTH_OFFLINE_LIMIT) elapsed = GROWTH_OFFLINE_LIMIT;
    if (cs.speciesId == -1) {
      uint32_t hatchWait = cs.ageMinutes < 3 ? 3 - cs.ageMinutes : 1;
      elapsed = elapsed > hatchWait ? elapsed - hatchWait : 0;
    }
    GrowthClock::advance(prog, fraction, elapsed, cs.sleeping);
  }
  uint32_t lv = 1 + prog / MINUTES_PER_LEVEL;
  return lv > MAX_LEVEL ? MAX_LEVEL : (uint8_t)lv;
}

static const char *careSummaryStatus(uint8_t full, uint8_t ene, uint8_t hyg,
                                     uint8_t poops, bool sleeping) {
  if (sleeping) return "수면 중";
  if (full < 25) return "배고픔";
  if (hyg < 25 || poops >= 2) return "청소 필요";
  if (ene < 25) return "기력 낮음";
  return "정상";
}

static void renderCareSummary() {
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiDrawCenteredFit("육성 슬롯 요약", CX, 40, 330, 3, 2);
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(1);
  uiDrawCenteredFit("전체 돌봄 · 알 제외", CX, 73, 320, 1, 1);

  const uint32_t nowEpoch = rtcEpoch();
  for (uint8_t i = 0; i < CARE_SLOT_COUNT; ++i) {
    const bool active = i == careSlots.active();
    const CareSnapshot *cs = active ? nullptr : careSlots.snapshot(i);
    int16_t dex = active ? pet.speciesId : (cs ? cs->speciesId : -1);
    const int y = 88 + i * 45;
    uint16_t fill = active ? lerp565(UI_BAR_OK, UI_WHITE, 11, 16) : UI_WHITE;
    gfx->fillRoundRect(45, y, 376, 42, 10, fill);
    gfx->drawRoundRect(45, y, 376, 42, 10, active ? UI_BAR_OK : UI_TRACK);

    char left[72], right[48];
    const bool eggSlot = (active && pet.isEgg()) || (!active && cs && cs->speciesId < 0 && cs->eggTarget >= 0);
    if (eggSlot) {
      uint8_t cracks = active ? pet.eggCracks() : (cs ? (uint8_t)min((int)cs->eggTaps, 3) : 0);
      snprintf(left, sizeof(left), "%u  알%s", (unsigned)(i + 1), active ? " · 현재" : "");
      snprintf(right, sizeof(right), "균열 %u/3", (unsigned)cracks);
    } else if (dex < 0) {
      snprintf(left, sizeof(left), "%u  비어 있음", (unsigned)(i + 1));
      right[0] = 0;
    } else if (isCreatureId(dex)) {
      uint8_t lv = active ? pet.level() : (cs ? careSummaryLevel(*cs, nowEpoch) : 1);
      const char *nm = creatureName(dex);
      snprintf(left, sizeof(left), "%u  %s%s", (unsigned)(i + 1), nm, active ? " · 현재" : "");
      const char *st = (active?pet.frozen:cs->frozen)?"동결":active
        ? careSummaryStatus(pet.fullness, pet.energy, pet.hygiene, pet.poops, pet.sleeping)
        : careSummaryStatus(cs->fullness, cs->energy, cs->hygiene, cs->poops, cs->sleeping != 0);
      snprintf(right, sizeof(right), "Lv.%u · %s", (unsigned)lv, st);
    } else {
      snprintf(left, sizeof(left), "%u  데이터 없음", (unsigned)(i + 1));
      right[0] = 0;
    }

    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    uiDrawLeftFit(left, 62, y + 7, 226, 2, 1);
    gfx->setTextColor(active ? UI_BAR_OK : UI_TRACK);
    uiSetTextSize(1);
    if (right[0]) uiDrawLeftFit(right, 292, y + 14, 112, 1, 1);
  }
  static const char *const bulkLabels[]={"청소","수면","기상","동결","해제"};
  for(uint8_t i=0;i<5;++i){int x=54+i*72;gfx->fillRoundRect(x,319,68,36,8,UI_WHITE);gfx->drawRoundRect(x,319,68,36,8,UI_INK);uiDrawCenteredFit(bulkLabels[i],x+34,328,60,2,1); }
}

void renderPlayer() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  if (playerPage < GYM_REGIONS) renderPlayerBadges();
  else if (playerPage == GYM_REGIONS) renderPlayerMedals();
  else if (playerPage == GYM_REGIONS + 1) renderCollectionProgress();
  else renderCareSummary();

  for (uint8_t i = 0; i < PLAYER_PAGES; i++) {
    int dx = CX - (PLAYER_PAGES - 1) * 13 + i * 26;
    if (i == playerPage) gfx->fillCircle(dx, 366, 5, UI_INK);
    else gfx->drawCircle(dx, 366, 4, UI_INK);
  }
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_BACK), 2), 392);
  gfx->print(T(S_BACK));
  gfx->flush();
}

// ---------- lightning target (trains SPEED) ----------
// A short reaction game for the round screen: tap the lightning target before
// it vanishes. Consecutive hits build a combo, while an occasional golden
// target is worth two points. Missing a target only resets the combo; there is
// no fiddly movement control, so the game stays quick and readable.
#define SPD_MS 20000UL       // 20-second session
#define SPD_LIFE0 1200       // first target's window, ms
#define SPD_LIFE_MIN 430
#define SPD_R 43             // target radius

void spdSpawn() {
  // Keep the whole target inside the round bezel. Golden targets become a bit
  // more common after the player has settled into a streak.
  int ang = random(360);
  int rad = random(148);
  float a = ang * 3.14159f / 180.0f;
  spdX = CX + (int)(cosf(a) * rad);
  spdY = CY + (int)(sinf(a) * rad);
  spdGold = random(100) < (spdCombo >= 6 ? 20 : 12);
  spdBorn = millis();
}

void startSpeedGame() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  spdOpen = true;
  spdUntil = millis() + SPD_MS;
  spdOverUntil = 0;
  spdHits = 0;
  spdMisses = 0;
  spdCombo = 0;
  spdBestCombo = 0;
  spdGain = 0;
  spdNewHi = false;
  spdIvReward = XITEM_COUNT;
  spdIvRewardCount = 0;
  spdShinyBerryReward = false;
  spdGold = false;
  spdSpawn();
}

static uint16_t spdLife() {
  int life = SPD_LIFE0 - (int)spdHits * 24;
  if (spdGold) life -= 90;  // bonus target asks for a slightly faster reaction
  return life < SPD_LIFE_MIN ? SPD_LIFE_MIN : life;
}

void spdTap(int16_t x, int16_t y) {
  if (spdOverUntil) { spdOpen = false; digiReact(DIGI_ANIM_TRAIN); return; }
  int dx = x - spdX, dy = y - spdY;
  if (dx * dx + dy * dy <= (SPD_R + 14) * (SPD_R + 14)) {
    spdHits += spdGold ? 2 : 1;
    spdCombo++;
    if (spdCombo > spdBestCombo) spdBestCombo = spdCombo;
    startTrainingFx(spdX, spdY, spdGold ? 3 : 2);
    sfxPlay(spdGold ? SFX_MEDAL : SFX_TAP);
    spdSpawn();
  }
}

static void drawLightningBolt(int cx, int cy, int scale, uint16_t color) {
  // Two filled triangles make a crisp bolt without depending on a Unicode glyph.
  gfx->fillTriangle(cx - 4*scale, cy - 14*scale,
                    cx + 7*scale, cy - 14*scale,
                    cx + 1*scale, cy - 1*scale, color);
  gfx->fillTriangle(cx - 1*scale, cy - 1*scale,
                    cx + 7*scale, cy - 1*scale,
                    cx - 7*scale, cy + 15*scale, color);
}

static void finishSpeed(uint32_t now) {
  if (!spdOpen || spdOverUntil) return;
  spdNewHi = (spdHits > pet.spdHi);
  extras.beginBatch();
  spdGain = pet.trainSpeed(spdHits);
  bool rewardReady = spdHits > 0;
  spdIvReward = grantTrainingIvBerry(rewardReady, spdIvRewardCount);
  spdShinyBerryReward = grantTrainingShinyBerry(rewardReady);
  extras.endBatch(false);
  queueTrainingPersist();
  sfxPlay(!spdHits ? SFX_DENY : (spdShinyBerryReward || spdIvRewardCount > 1 || spdNewHi ? SFX_MEDAL : SFX_PLAY));
  spdOverUntil = now + 3500;
}

void renderSpeed() {
  uint32_t now = millis();
  drawTrainingBackdrop(currentSceneType(), now, 0.0f, 376);
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  uint16_t ink = night ? UI_INK_NIGHT : UI_INK;

  if (spdOverUntil) {
    char b[32];
    snprintf(b, sizeof(b), "점수 %u", spdHits);
    gfx->setTextColor(ink);
    uiSetTextSize(4);
    uiSetCursor(CX - uiTextHalfWidth(b, 4), 138);
    gfx->print(b);
    char g[24];
    snprintf(g, sizeof(g), T(S_SPD_GAIN_FMT), spdGain);
    gfx->setTextColor(UI_BAR_WARN);
    uiSetTextSize(3);
    uiSetCursor(CX - uiTextHalfWidth(g, 3), 202);
    gfx->print(g);
    char c[28];
    snprintf(c, sizeof(c), "최고 콤보 %u", spdBestCombo);
    gfx->setTextColor(ink);
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(c, 2), 250);
    gfx->print(c);
    if (spdNewHi && spdHits > 0) {
      gfx->setTextColor(UI_BAR_WARN);
      uiSetCursor(CX - uiTextHalfWidth(T(S_NEW_RECORD), 2), 286);
      gfx->print(T(S_NEW_RECORD));
    } else {
      char r[20];
      snprintf(r, sizeof(r), T(S_RECORD_FMT), pet.spdHi);
      gfx->setTextColor(ink);
      uiSetCursor(CX - uiTextHalfWidth(r, 2), 286);
      gfx->print(r);
    }
    if (spdIvReward < XITEM_COUNT && spdIvRewardCount) {
      char rw[72]; snprintf(rw, sizeof(rw), "훈련 보상: %s x%u", extras.itemNameKo(spdIvReward), (unsigned)spdIvRewardCount);
      gfx->setTextColor(UI_BAR_OK);
      uiDrawCenteredFit(rw, CX, 312, 390, 2, 1);
    }
    if (spdShinyBerryReward) {
      char rw[72]; snprintf(rw, sizeof(rw), "희귀 보상: %s x1", extras.itemNameKo(XITEM_SHINY_BERRY));
      gfx->setTextColor(UI_BAR_WARN);
      uiDrawCenteredFit(rw, CX, 334, 390, 2, 1);
    }
    gfx->setTextColor(ink);
    uiDrawCenteredFit("터치해서 돌아가기", CX, 354, 290, 2, 1);
    gfx->flush();
    return;
  }



  if (now - spdBorn > spdLife()) {
    spdMisses++;
    spdCombo = 0;
    spdSpawn();
  }

  uint32_t age = now - spdBorn;
  int life = spdLife();
  int r = SPD_R - (int)((uint32_t)SPD_R * age / (life ? life : 1) / 3);
  if (r < 18) r = 18;
  uint16_t outer = spdGold ? UI_BAR_WARN : UI_BAR_BAD;
  gfx->fillCircle(spdX, spdY, r + 6, outer);
  gfx->fillCircle(spdX, spdY, r, UI_WHITE);
  gfx->drawCircle(spdX, spdY, r - 3, outer);
  int boltScale = r >= 34 ? 2 : 1;
  const UiSprite4bpp *boltSpr = ((now / 110) & 1) ? &TRAIN_BOLT_A : &TRAIN_BOLT_B;
  if (boltScale == 2) drawTrainingArt(ART_BOLT, spdX - 24, spdY - 24, 1);
  else drawUiSprite4bpp(boltSpr, spdX - 12, spdY - 12, 1);

  char b[24];
  snprintf(b, sizeof(b), "점수 %u", spdHits);
  gfx->setTextColor(ink);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(b, 3), 26);
  gfx->print(b);

  uint32_t left = (spdUntil > now) ? (spdUntil - now + 999) / 1000 : 0;
  snprintf(b, sizeof(b), "%us", (unsigned)left);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(b, 2), 66);
  gfx->print(b);

  if (spdCombo >= 2) {
    snprintf(b, sizeof(b), "콤보 x%u", spdCombo);
    gfx->setTextColor(spdGold ? UI_BAR_WARN : UI_BAR_OK);
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(b, 2), 94);
    gfx->print(b);
  }
  if (spdGold) {
    gfx->setTextColor(UI_BAR_WARN);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth("황금 번개 +2", 1), 116);
    gfx->print("황금 번개 +2");
  }
  drawTrainingFx();
  gfx->flush();
}

// ---------- team select ----------
// Which creatures come to this fight. It exists because hard mode caps your
// team to the leader's size, so the difference between a sweep and a wipe is
// bringing the right type -- and the squad used to be simply whoever sat first
// in the party.

// Local candidate n: 0..4 = raising slots 1..5, then party, then box.
// LAN intentionally keeps its legacy candidate mapping (0 = current pet,
// 1..PARTY_SLOTS = party) because its wire packet predates care slots.
uint8_t pickCandidateLimit() {
  return pickTrainer == PICK_LAN ? PARTY_SLOTS : (uint8_t)(PICK_LOCAL_COUNT - 1);
}

static bool localPickExists(uint8_t n) {
  if (n < CARE_SLOT_COUNT) return careSlotDex(n) >= 1;
  if (n < PICK_BOX_BASE) {
    uint8_t p = (uint8_t)(n - PICK_PARTY_BASE);
    return p < PARTY_SLOTS && !party.slots[p].empty() && speciesHasArt(party.slots[p].dex);
  }
  uint8_t b = (uint8_t)(n - PICK_BOX_BASE);
  return b < BOX_SLOTS && !party.box[b].empty() && speciesHasArt(party.box[b].dex);
}

bool pickExists(uint8_t n) {
  if (pickTrainer != PICK_LAN) return localPickExists(n);
  if (n == 0) return !pet.isEgg() && creatureHasArt(pet.speciesId);
  return n <= PARTY_SLOTS && !party.slots[n - 1].empty() && speciesHasArt(party.slots[n - 1].dex);
}

bool pickVisible(uint8_t n) {
  if (!pickExists(n)) return false;
  if (pickTrainer == PICK_LAN) return n <= PARTY_SLOTS;
  if (pickSourceTab == 0) return n < CARE_SLOT_COUNT;
  if (pickSourceTab == 1) return n >= PICK_PARTY_BASE && n < PICK_BOX_BASE;
  return n >= PICK_BOX_BASE;
}

uint8_t pickChosen() {
  uint8_t c = 0;
  for (uint8_t n = 0; n <= pickCandidateLimit(); n++)
    if (pickExists(n) && (squadMask & (1ULL << n))) c++;
  return c;
}

uint8_t pickCandidates() {
  uint8_t c = 0;
  for (uint8_t n = 0; n <= pickCandidateLimit(); n++)
    if (pickVisible(n)) c++;
  return c;
}

static uint8_t localRosterAvailable() {
  uint8_t c = 0;
  for (uint8_t n = 0; n < PICK_LOCAL_COUNT; ++n) if (localPickExists(n)) ++c;
  return c;
}

static uint8_t pickCap() {
  if (pickTrainer == PICK_BOSS || pickTrainer == PICK_WILD || pickTrainer == PICK_RIVAL) return 3;
  if (pickTrainer == PICK_LAN || pickTrainer == PICK_TOWER) return TRAINER_TEAM_MAX;
  return squadCapForRegion(pickRegion, pickTrainer, pickHard);
}

// Every battle entry resets the previous selection. This includes retries/next
// tower floors so stale cached squads never skip the explicit picker.
void pickDefault(uint8_t cap) {
  squadMask = 0;
  uint8_t taken = 0;
  for (uint8_t n = 0; n <= pickCandidateLimit() && taken < cap; n++)
    if (pickExists(n)) { squadMask |= (1ULL << n); taken++; }
}

static void openLocalBattlePicker(uint8_t mode, uint8_t cap) {
  pickTrainer = mode;
  pickUnifiedChallenge = false;
  pickHard = false;
  pickPage = 0;
  pickSourceTab = 0;  // raising slots first; all five fit on one page
  pickDefault(cap);
  partyOpen = false; boxOpen = false; gymOpen = false; bossOpen = false;
  towerOpen = false; rivalOpen = false; wildOpen = false;
  lanOpen = false; menuOpen = false;
  battleHubOpen = false;
  pickOpen = true;
}

static void drawPickCell(uint8_t n, int x, int y, uint8_t capLvl, uint8_t visibleSlot) {
  bool on = (squadMask & (1ULL << n)) != 0;
  int16_t dex = -1; uint16_t lvl = 1; const char *nm = ""; bool shiny = false;
  char source[16] = "";

  if (pickTrainer == PICK_LAN) {
    if (n == 0) {
      dex = pet.speciesId; lvl = pet.level(); shiny = pet.shiny;
      nm = pet.nick[0] ? pet.nick : creatureName(dex);
      snprintf(source, sizeof(source), "현재");
    } else {
      const PartyMon &m = party.slots[n - 1];
      dex = m.dex; lvl = m.level; shiny = m.shiny;
      nm = m.nick[0] ? m.nick : creatureName(dex);
      snprintf(source, sizeof(source), "파티");
    }
  } else if (n < CARE_SLOT_COUNT) {
    const uint8_t slot = n;
    dex = careSlotDex(slot);
    if (slot == careSlots.active()) {
      lvl = pet.level(); shiny = pet.shiny;
      nm = pet.nick[0] ? pet.nick : creatureName(dex);
    } else {
      const CareSnapshot *cs = careSlots.snapshot(slot);
      if (cs) {
        uint32_t e = rtcEpoch(); if (!e) e = pet.lastSeenEpoch;
        lvl = careSnapshotLevel(*cs, e); shiny = cs->shiny != 0;
        nm = cs->nick[0] ? cs->nick : creatureName(dex);
      }
    }
    snprintf(source, sizeof(source), "육성%u", (unsigned)(slot + 1));
  } else if (n < PICK_BOX_BASE) {
    const PartyMon &m = party.slots[n - PICK_PARTY_BASE];
    dex = m.dex; lvl = m.level; shiny = m.shiny;
    nm = m.nick[0] ? m.nick : creatureName(dex);
    snprintf(source, sizeof(source), "파티");
  } else {
    const PartyMon &m = party.box[n - PICK_BOX_BASE];
    dex = m.dex; lvl = m.level; shiny = m.shiny;
    nm = m.nick[0] ? m.nick : creatureName(dex);
    snprintf(source, sizeof(source), "박스");
  }

  if (capLvl && lvl > capLvl) lvl = capLvl;
  gfx->fillRoundRect(x, y, PICK_CELL_W, PICK_CELL_H, 10, on ? UI_BG_DAY : UI_TRACK);
  gfx->drawRoundRect(x, y, PICK_CELL_W, PICK_CELL_H, 10, on ? UI_INK : 0x8410);
  if (isDigimonId(dex)) drawDigiListIcon(dex, shiny, visibleSlot, x+12, y+10);
  else if (!drawPartyPokemonIcon(dex, x + 5, y + 5, 46, 46, !on)) {
    gfx->setTextColor(UI_INK); uiDrawCenteredFit("?",x+28,y+20,34,2,1);
  }
  gfx->setTextColor(on ? UI_BAR_OK : 0x8410);
  uiSetTextSize(1);
  uiSetCursor(x + 6, y + PICK_CELL_H - 13);
  gfx->print(source);
  gfx->setTextColor(on ? UI_INK : 0x8410);
  uiDrawLeftFit(nm, x + 54, y + 12, PICK_CELL_W - 76, 1, 1);
  char l[16];
  snprintf(l, sizeof(l), "Lv.%u%s", (unsigned)lvl, shiny ? " *" : "");
  uiSetCursor(x + 54, y + 30);
  gfx->print(l);
  uint8_t t1=creatureType1(dex),t2=creatureType2(dex);
  gfx->setTextColor(on ? creatureAccent(dex) : 0x8410);
  uiSetCursor(x + 54, y + 48);
  gfx->print(localizedTypeName(t1));
  if (t2 != T_NONE) {
    uiSetCursor(x + 54, y + 60);
    gfx->print(localizedTypeName(t2));
  }
  if (on) {
    gfx->fillCircle(x + PICK_CELL_W - 16, y + 16, 9, UI_BAR_OK);
    gfx->setTextColor(UI_BG_DAY);
    uiSetCursor(x + PICK_CELL_W - 19, y + 13);
    gfx->print("*");
  }
}

static uint8_t selectedLocalHighest() {
  uint8_t highest = 1;
  uint32_t epoch = rtcEpoch(); if (!epoch) epoch = pet.lastSeenEpoch;
  for (uint8_t n = 0; n < PICK_LOCAL_COUNT; ++n) {
    if (!(squadMask & (1ULL << n)) || !localPickExists(n)) continue;
    uint16_t level = 1;
    if (n < CARE_SLOT_COUNT) {
      if (n == careSlots.active()) level = pet.level();
      else { const CareSnapshot *cs = careSlots.snapshot(n); if (cs) level = careSnapshotLevel(*cs, epoch); }
    } else if (n < PICK_BOX_BASE) level = party.slots[n - PICK_PARTY_BASE].level;
    else level = party.box[n - PICK_BOX_BASE].level;
    if (level > highest) highest = (uint8_t)min<uint16_t>(level, MAX_LEVEL);
  }
  return highest;
}

void renderPick() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  uint8_t cap = pickCap();
  const uint8_t pagesNow = (pickCandidates() + PICK_PER_PAGE - 1) / PICK_PER_PAGE;
  if (!pagesNow) pickPage = 0;
  else if (pickPage >= pagesNow) pickPage = pagesNow - 1;
  uint8_t top = 0;
  char head[48];
  if (pickTrainer == PICK_BOSS) snprintf(head, sizeof(head), "타입 보스 출전 멤버");
  else if (pickTrainer == PICK_WILD) snprintf(head, sizeof(head), "야생 대면 출전 멤버");
  else if (pickTrainer == PICK_TOWER) snprintf(head, sizeof(head), "배틀 타워 출전 멤버");
  else if (pickTrainer == PICK_RIVAL) snprintf(head, sizeof(head), "라이벌 출전 멤버");
  else if (pickTrainer == PICK_LAN) {
    snprintf(head, sizeof(head), "%s: %s", T(S_LAN), lanWantHost ? T(S_LAN_HOST) : T(S_LAN_JOIN));
  } else {
    const Trainer &t = TRAINER_SETS[pickRegion % GYM_REGIONS].list[pickTrainer];
    for (int k = 0; k < t.count; k++) if (t.team[k].level > top) top = t.team[k].level;
    uint8_t base = selectedLocalHighest();
    const uint8_t enemyTop = EnemyBalance::gymLevel(top, top, base, pickHard);
    snprintf(head, sizeof(head), "%s  Lv.%u x%u", t.name, enemyTop, t.count);
    top = 0; // selected members retain their actual levels
  }
  if (pickTrainer == PICK_BOSS || pickTrainer == PICK_WILD || pickTrainer == PICK_TOWER || pickTrainer == PICK_RIVAL) {
    uint8_t base = selectedLocalHighest();
    if (pickTrainer == PICK_BOSS) snprintf(head,sizeof(head),"타입 보스 Lv.%u",EnemyBalance::bossLevel(base));
    else if (pickTrainer == PICK_WILD) snprintf(head,sizeof(head),"야생 대면 Lv.%u",EnemyBalance::rebaseWild(wildCandidateLevel,wildCandidateBase,base,wildCandidateRarity));
    else if (pickTrainer == PICK_TOWER) snprintf(head,sizeof(head),"배틀 타워 Lv.%u",EnemyBalance::towerLevel(base,extras.towerStreak()));
    else snprintf(head,sizeof(head),"라이벌 Lv.%u",EnemyBalance::rivalLevel(base,extras.rivalStage(pet),0));
  }
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiDrawCenteredFit(head, CX, 30, 350, 2, 1);
  char sub[28];
  if (!pickChosen()) snprintf(sub, sizeof(sub), "멤버를 선택하세요");
  else snprintf(sub, sizeof(sub), T(S_PICK_FMT), pickChosen(), cap);
  uiSetTextSize(1);
  gfx->setTextColor(pickChosen() > cap ? UI_BAR_BAD : UI_TRACK);
  uiSetCursor(CX - uiTextHalfWidth(sub, 1), 54);
  gfx->print(sub);

  if (pickTrainer != PICK_LAN) {
    const char *tabs[3] = { "육성", "파티", "박스" };
    for (uint8_t i = 0; i < 3; i++) {
      bool active = pickSourceTab == i;
      int tx = PICK_TAB_X(i);
      gfx->fillRoundRect(tx, PICK_TAB_Y, PICK_TAB_W, PICK_TAB_H, 9, active ? UI_BAR_OK : UI_WHITE);
      gfx->drawRoundRect(tx, PICK_TAB_Y, PICK_TAB_W, PICK_TAB_H, 9, UI_INK);
      gfx->setTextColor(active ? UI_WHITE : UI_INK);
      uiSetTextSize(2);
      uiSetCursor(tx + (PICK_TAB_W - uiTextWidth(tabs[i], 2)) / 2, PICK_TAB_Y + 7);
      gfx->print(tabs[i]);
    }
  }

  uint8_t seen = 0, drawn = 0;
  for (uint8_t n = 0; n <= pickCandidateLimit(); n++) {
    if (!pickVisible(n)) continue;
    if (seen++ < pickPage * PICK_PER_PAGE) continue;
    if (drawn >= PICK_PER_PAGE) break;
    drawPickCell(n, PICK_X(drawn), PICK_Y(drawn), top, drawn);
    drawn++;
  }
  if (!drawn) { gfx->setTextColor(UI_INK); uiDrawCenteredFit("이 탭에는 출전 가능한 멤버가 없습니다", CX, 204, 300, 1, 1); }
  uint8_t pages = (pickCandidates() + PICK_PER_PAGE - 1) / PICK_PER_PAGE;
  if (!pages) pages = 1;
  for (uint8_t i = 0; i < pages && pages > 1; i++) {
    int dx = CX - (pages - 1) * 13 + i * 26;
    if (i == pickPage) gfx->fillCircle(dx, 338, 5, UI_INK);
    else gfx->drawCircle(dx, 338, 4, UI_INK);
  }

  bool ok = pickTrainer == PICK_BOSS ? pickChosen() == 3 : (pickChosen() > 0 && pickChosen() <= cap);
  gfx->fillRoundRect(PICK_BACK_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12, UI_TRACK);
  gfx->drawRoundRect(PICK_BACK_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12, UI_INK);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(PICK_BACK_X + (PICK_BTN_W - uiTextWidth(T(S_BACK), 2)) / 2, PICK_GO_Y + 14);
  gfx->print(T(S_BACK));
  gfx->fillRoundRect(PICK_GO_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12, ok ? UI_BAR_OK : UI_TRACK);
  gfx->drawRoundRect(PICK_GO_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12, UI_INK);
  gfx->setTextColor(ok ? UI_BG_DAY : 0x8410);
  uiSetTextSize(2);
  uiSetCursor(PICK_GO_X + (PICK_BTN_W - uiTextWidth(T(S_FIGHT), 2)) / 2, PICK_GO_Y + 14);
  gfx->print(T(S_FIGHT));
  gfx->flush();
}

static void returnFromPicker() {
  pickOpen = false;
  if (pickTrainer == PICK_LAN) lanOpen = true;
  else if (pickTrainer == PICK_WILD) wildOpen = true;
  else if (pickTrainer < TRAINER_COUNT && !pickUnifiedChallenge) {
    gymRegion = pickRegion; gymHard = pickHard; gymOpen = true; gymPick = false;
  } else openBattleHub();
  pickUnifiedChallenge = false;
}

void pickTap(int16_t x, int16_t y) {
  if (pickTrainer != PICK_LAN && y >= PICK_TAB_Y && y <= PICK_TAB_Y + PICK_TAB_H) {
    for (uint8_t i = 0; i < 3; i++) {
      int tx = PICK_TAB_X(i);
      if (x < tx || x > tx + PICK_TAB_W) continue;
      pickSourceTab = i;
      pickPage = 0;
      sfxPlay(SFX_TAP);
      return;
    }
  }
  if (y >= PICK_GO_Y && y <= PICK_GO_Y + PICK_BTN_H && x >= PICK_BACK_X && x <= PICK_BACK_X + PICK_BTN_W) {
    sfxPlay(SFX_TAP);
    returnFromPicker();
    return;
  }
  if (y >= PICK_GO_Y && y <= PICK_GO_Y + PICK_BTN_H && x >= PICK_GO_X && x <= PICK_GO_X + PICK_BTN_W) {
    uint8_t cap = pickCap();
    if ((pickTrainer == PICK_BOSS && pickChosen() != 3) ||
        (pickTrainer != PICK_BOSS && (pickChosen() == 0 || pickChosen() > cap))) return;
    sfxPlay(SFX_TAP);
    pickOpen = false;
    if (pickTrainer == PICK_BOSS) startBossBattle();
    else if (pickTrainer == PICK_WILD) startWildBattle(wildCandidate, wildCandidateLevel);
    else if (pickTrainer == PICK_TOWER) startTowerBattle();
    else if (pickTrainer == PICK_RIVAL) {
      if (pickUnifiedChallenge && extras.rivalReady(pet) && pet.ceremony == CER_NONE) {
        if (extras.rivalSpecial() == RIVSPEC_GIFT) extras.claimRivalGift();
        else if (extras.rivalSpecial() != RIVSPEC_TREASURE_RACE) extras.dismissRivalSpecial();
      }
      startRivalBattle();
    }
    else if (pickTrainer == PICK_LAN) {
      lanOffer(lanWantHost);
      lanOpen = true;
      return;
    } else startTrainerBattle(pickTrainer, pickHard);
    if (!battleOpen) { pickOpen = true; sfxPlay(SFX_DENY); }
    else pickUnifiedChallenge = false;
    return;
  }
  uint8_t seen = 0, drawn = 0;
  for (uint8_t n = 0; n <= pickCandidateLimit(); n++) {
    if (!pickVisible(n)) continue;
    if (seen++ < pickPage * PICK_PER_PAGE) continue;
    if (drawn >= PICK_PER_PAGE) break;
    int cx0 = PICK_X(drawn), cy0 = PICK_Y(drawn);
    drawn++;
    if (x < cx0 || x > cx0 + PICK_CELL_W || y < cy0 || y > cy0 + PICK_CELL_H) continue;
    if (!(squadMask & (1ULL << n)) && pickChosen() >= pickCap()) { sfxPlay(SFX_DENY); return; }
    squadMask ^= (1ULL << n);
    sfxPlay(SFX_TAP);
    return;
  }
}

// ---------- LAN battle ----------
// Pairing on a touch-only screen: one device hosts, the other joins, and the
// protocol does the rest. There is no MAC entry because there is no keyboard
// worth typing one on.
void renderLan() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_LAN), 2), 44);
  gfx->print(T(S_LAN));

  const char *msg = T(S_LAN_PICK);
  switch (lan.state) {
    case LINK_HANDSHAKE:
    case LINK_LISTENING: msg = T(S_LAN_WAIT); break;
    case LINK_SQUADS:    msg = T(S_LAN_WAIT); break;
    case LINK_READY:     msg = T(S_LAN_READY); break;
    case LINK_REFUSED:   msg = T(S_LAN_REFUSED); break;
    case LINK_LOST:      msg = T(S_LAN_GONE); break;
    case LINK_DONE:      msg = lan.youWon ? T(S_BTL_WIN) : T(S_BTL_LOSE); break;
    default: break;
  }
  gfx->setTextColor((lan.state == LINK_REFUSED || lan.state == LINK_LOST)
                      ? UI_BAR_BAD : UI_TRACK);
  uiSetTextSize(1);
  uiSetCursor(CX - uiTextHalfWidth(msg, 1), 76);
  gfx->print(msg);

  if (lan.state == LINK_OFF || lan.state == LINK_REFUSED ||
      lan.state == LINK_LOST) {
    const char *lab[2] = { T(S_LAN_HOST), T(S_LAN_JOIN) };
    for (int i = 0; i < 2; i++) {
      int y = 120 + i * 70;
      gfx->fillRoundRect(90, y, 286, 56, 12, UI_BG_DAY);
      gfx->drawRoundRect(90, y, 286, 56, 12, UI_INK);
      gfx->setTextColor(UI_INK);
      uiSetTextSize(2);
      uiSetCursor(CX - uiTextHalfWidth(lab[i], 2), y + 20);
      gfx->print(lab[i]);
    }
  } else if (lan.state == LINK_READY) {
    char l[40];
    if (lan.peerName[0]) {
      gfx->setTextColor(UI_INK);
      uiSetTextSize(2);
      uiSetCursor(CX - uiTextHalfWidth(lan.peerName, 2), 130);
      gfx->print(lan.peerName);
    }
    snprintf(l, sizeof(l), T(S_LAN_VS), lan.theirsN);
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(l, 2), 150);
    gfx->print(l);
    gfx->fillRoundRect(120, 220, 226, 56, 12, UI_BAR_OK);
    gfx->drawRoundRect(120, 220, 226, 56, 12, UI_INK);
    gfx->setTextColor(UI_BG_DAY);
    uiSetCursor(CX - uiTextHalfWidth(T(S_FIGHT), 2), 240);
    gfx->print(T(S_FIGHT));
  } else if (lan.state == LINK_DONE) {
    // Both squads are still in hand on both devices, so going again costs one
    // packet -- there is nothing to re-exchange.
    if (lan.peerName[0]) {
      gfx->setTextColor(UI_INK);
      uiSetTextSize(2);
      uiSetCursor(CX - uiTextHalfWidth(lan.peerName, 2), 140);
      gfx->print(lan.peerName);
    }
    gfx->fillRoundRect(120, 220, 226, 56, 12, UI_BG_DAY);
    gfx->drawRoundRect(120, 220, 226, 56, 12, UI_INK);
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(T(S_LAN_REMATCH), 2), 240);
    gfx->print(T(S_LAN_REMATCH));
  }
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_BACK), 2), 392);
  gfx->print(T(S_BACK));
  gfx->flush();
}

// Hands our chosen squad to the link, then announces.
// Leaving deliberately: tell the peer so it reports at once instead of sitting
// out the timeout, then free the radio -- it costs real current.
void lanLeave() {
  if (lan.live()) lan.sendBye();
  linkNowEnd();
  lan.state = LINK_OFF;
}

static void lanOffer(bool host) {
  // The squad is built BEFORE the radio is touched. What we advertise has to be
  // exactly what the player just chose in the picker, and that does not depend
  // on whether the radio comes up -- doing it the other way round meant a
  // failed radio skipped the squad entirely and left nothing to inspect.
  lan.begin(host, pet.trainerName);
  snprintf(lan.peerName, sizeof(lan.peerName), "%s", pet.trainerName);
  buildSquad(0, TRAINER_TEAM_MAX, squadMask);
  for (uint8_t i = 0; i < btlSquadN; i++) {
    LinkMon m;
    linkMonFrom(m, btlSquad[i]);
    lan.addMon(m);
  }
  if (!linkNowBegin(&lan)) {          // no radio: say so rather than hanging
    lan.state = LINK_REFUSED;
    return;
  }
  // BOTH sides announce. Which of them ends up hosting is settled by id inside
  // the hello, so the buttons are only a preference -- two players who both tap
  // HOST still get a working fight instead of two authorities, and two who both
  // tap JOIN still get one instead of mutual silence.
  lan.start();
}

void lanTap(int16_t x, int16_t y) {
  if (lan.state == LINK_OFF || lan.state == LINK_REFUSED ||
      lan.state == LINK_LOST) {
    for (int i = 0; i < 2; i++) {
      int by = 120 + i * 70;
      if (x < 90 || x > 376 || y < by || y > by + 56) continue;
      sfxPlay(SFX_TAP);
      lanWantHost = (i == 0);
      lanOpen = false;
      pickTrainer = PICK_LAN;
      pickHard = false;
      pickPage = 0;
      pickSourceTab = 0;
      pickDefault(squadCap(PICK_LAN, false));
      partyOpen = false; boxOpen = false; bossOpen = false; battleHubOpen = false; gymOpen = false;
      if(pickChosen()){pickOpen=false;lanOffer(lanWantHost);lanOpen=true;}else pickOpen=true;
      return;
    }
  } else if (lan.state == LINK_READY) {
    if (x >= 120 && x <= 346 && y >= 220 && y <= 276) {
      sfxPlay(SFX_TAP);
      lanOpen = false;
      startLinkBattle();
      return;
    }
  } else if (lan.state == LINK_DONE) {
    if (x >= 120 && x <= 346 && y >= 220 && y <= 276) {
      sfxPlay(SFX_TAP);
      lan.sendRematch();      // both sides go back to READY and tap FIGHT
      return;
    }
  }
  if (y > 370) { lanLeave(); lanOpen = false; openBattleHub(); }
}

// ---------- gym list ----------
void renderGyms() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  // The ladder's own region in the title, since a vertical swipe moves between
  // three of them and "GYMS" alone would not say which you are looking at.
  char title[28];
  snprintf(title, sizeof(title), "%s %s", localizedRegionName(gymRegionDexRegion(gymRegion)),
           T(S_GYMS));
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(title, 2), 42);
  gfx->print(title);
  // The badge count used to sit here, directly behind the difficulty pill. The
  // region chooser already shows it per region, which is where you are choosing
  // from, so it was both redundant and in the way.
  // Normal scales foes for Lv.90+ teams, Hard for Lv.70+; picker shows the exact level.
  const char *dif = T(gymHard ? S_HARD : S_EASY);
  int dw = uiTextWidth(dif, 2) + 48;      // wider as well as taller
  if (dw < 120) dw = 120;
  gfx->fillRoundRect(CX - dw / 2, GYMDIF_Y, dw, GYMDIF_H, 12,
                     gymHard ? UI_BAR_BAD : UI_TRACK);
  gfx->setTextColor(gymHard ? UI_BG_DAY : UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(dif, 2), GYMDIF_Y + 14);
  gfx->print(dif);

  for (int i = 0; i < GYM_ROWS; i++) {
    uint8_t idx = gymPage * GYM_ROWS + i;
    if (idx >= TRAINER_COUNT) break;
    const Trainer &t = TRAINERS[idx];
    int y = GYM_ROW_Y(i);
    bool done = pet.hasBadge(gymRegion, idx, gymHard);
    bool open_ = gymUnlocked(idx, gymHard);
    gfx->fillRoundRect(70, y, 326, 44, 10, done ? UI_TRACK : UI_BG_DAY);
    gfx->drawRoundRect(70, y, 326, 44, 10, open_ ? UI_INK : UI_TRACK);
    gfx->setTextColor(open_ ? UI_INK : UI_TRACK);
    uiSetTextSize(2);
    uiSetCursor(84, y + 8);
    gfx->print(t.name);
    uiSetTextSize(1);
    gfx->setTextColor(UI_TRACK);
    uiSetCursor(84, y + 28);
    gfx->print(open_ ? t.place : T(S_LOCKED));
    // the level of the strongest creature: the honest measure of the wall
    uint8_t top = 0;
    for (int k = 0; k < t.count; k++)
      if (t.team[k].level > top) top = t.team[k].level;
    char lv[16];
    snprintf(lv, sizeof(lv), "Lv.%u+ x%u", top, t.count);
    gfx->setTextColor(done ? UI_BAR_OK : (open_ ? UI_INK : UI_TRACK));
    uiSetCursor(384 - uiTextWidth(lv, 1), y + 28);
    gfx->print(lv);
    if (done) {
      gfx->setTextColor(UI_BAR_OK);
      uiSetCursor(370, y + 8);
      gfx->print("*");
    }
  }
  uint8_t pages = (TRAINER_COUNT + GYM_ROWS - 1) / GYM_ROWS;
  for (uint8_t i = 0; i < pages; i++) {
    int dx = CX - (pages - 1) * 13 + i * 26;
    if (i == gymPage) gfx->fillCircle(dx, 366, 5, UI_INK);
    else gfx->drawCircle(dx, 366, 4, UI_INK);
  }
  // All battle modes now live in one hub; this returns without duplicating LAN here.
  gfx->fillRoundRect(148, 380, 170, 32, 9, UI_BG_DAY);
  gfx->drawRoundRect(148, 380, 170, 32, 9, UI_INK);
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit("모험으로", CX, 388, 150, 2, 1);
  gfx->flush();
}

// The region pill under a waiting egg. Tapping it cycles; Pet::setRegion swaps
// the egg to that region's creature, keeping the rarity it was granted and
// remembering each region's answer so flipping back and forth is not a re-roll.
#define EGGREG_X 133
#define EGGREG_Y 374
#define EGGREG_W 200
#define EGGREG_H 34
// The hit area is BIGGER than the pill, like the BOX button and the battle
// grid, and for the same reason: a 34 px target is under UI_TAP_MIN and a
// finger is not a stylus.
//
// The guard band matters more than the padding. Missing this pill fell through
// to pet.eggTap(), and THREE taps hatch the egg -- so fumbling at the region
// selector hatched the very egg you were trying to re-aim. A near miss now
// does nothing at all, which is the correct answer for a control whose
// neighbour is irreversible.
#define EGGREG_PAD 16
#define EGGREG_GUARD 14

// Short labels are used only in the compact egg/source UI.  Keep the full
// device names in digimonDeviceLabel() for data/debug screens, but abbreviate
// the long English Pendulum names here so they never escape the round display.
static const char *digimonDeviceUiLabel(uint8_t v) {
  static const char*const pendShort[]={
    "P0 Virus B.", "P1 Nature S.", "P2 Deep S.",
    "P3 Nightmare", "P4 Wind G.", "P5 Metal E."
  };
  if(v>=10&&v<=15)return pendShort[v-10];
  if(v>=1&&v<=5){
    static const char*const dmcShort[]={"DMC V1","DMC V2","DMC V3","DMC V4","DMC V5"};
    return dmcShort[v-1];
  }
  if(v==16)return "DMUL Dragon";
  if(v==17)return "DMUL Dark";
  if(v==18)return "DMUL Deep";
  if(v==19)return "DMUL Nature";
  if(v==20)return "DMUL Night";
  if(v==21)return "DMUL Secret";
  if(v==22)return "DMUL Imper.";
  return digimonDeviceLabel(v);
}

static void drawEggRegion() {
  char l[32];
  if(pet.eggSource>=REGION_COUNT){uint8_t slot=pet.eggSource-REGION_COUNT,ver=digimonVersionFromSlot(slot);snprintf(l,sizeof(l),"%s >",digimonDeviceUiLabel(ver));}
  else snprintf(l, sizeof(l), "%s >", localizedRegionName(pet.region));
  gfx->fillRoundRect(EGGREG_X, EGGREG_Y, EGGREG_W, EGGREG_H, 10, UI_WHITE);
  gfx->drawRoundRect(EGGREG_X, EGGREG_Y, EGGREG_W, EGGREG_H, 10, UI_INK);
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(l, CX, EGGREG_Y + 9, EGGREG_W - 20, 2, 1);
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(1);
  uiSetCursor(CX - uiTextHalfWidth(T(S_EGG_REGION), 1), EGGREG_Y + EGGREG_H + 6);
  gfx->print(T(S_EGG_REGION));
}

// True if the tap was on the region pill, so the egg does not also get cracked.
// The egg's region pill: its graphic, and the area that actually accepts a tap.
// Exposed so a test can prove the second is bigger than the first and that a
// near miss does not reach pet.eggTap().
void uiEggPillRect(int *x, int *y, int *w, int *h, bool hitArea) {
  int pad = hitArea ? EGGREG_PAD : 0;
  if (x) *x = EGGREG_X - pad;
  if (y) *y = EGGREG_Y - pad;
  if (w) *w = EGGREG_W + 2 * pad;
  if (h) *h = EGGREG_H + 2 * pad;
}

// 1 = cycled the region, -1 = a near miss that must NOT reach the egg, 0 = not
// ours at all.
static int eggRegionTap(int16_t x, int16_t y) {
  if (!pet.isEgg()) return 0;
  int inset = EGGREG_PAD, guard = EGGREG_PAD + EGGREG_GUARD;
  bool hit = x >= EGGREG_X - inset && x <= EGGREG_X + EGGREG_W + inset &&
             y >= EGGREG_Y - inset && y <= EGGREG_Y + EGGREG_H + inset;
  if (hit) {
    eggChooseOpen=true;rpickPage=0;eggCategoryOpen=true;
    uiEggTapValid = false;
    sfxPlay(SFX_TAP);
    return 1;
  }
  bool near = x >= EGGREG_X - guard && x <= EGGREG_X + EGGREG_W + guard &&
              y >= EGGREG_Y - guard && y <= EGGREG_Y + EGGREG_H + guard;
  if (near) { sfxPlay(SFX_DENY); return -1; }
  return 0;
}

// The region chooser used by the Pokedex and the gym ladder. Each row carries
// its own progress, so the screen answers "where am I up to" as well as "where
// do I want to go".
#define RPICK_X 74
#define RPICK_W 318
#define RPICK_H 62
#define RPICK_Y(i) (108 + (i) * 72)
// Page dots stay below the last region row. LAN was moved to the unified battle
// hub in v3.100.0, so the chooser no longer owns an extra bottom action button.
#define RPICK_DOTS_Y 325
#define RPICK_DOT_R 5
static_assert(RPICK_DOTS_Y - RPICK_DOT_R > RPICK_Y(RPICK_PER_PAGE - 1) + RPICK_H,
              "the region-chooser page dots overlap the last region row");

// How many regions this mode lists. Gyms genuinely only exist for three
// (GYM_REGIONS); the Pokedex and the starter screen list every REAL region,
// which is GAL_REGIONS -- REGION_COUNT minus the ALL pseudo-region.
//
// This used to be GYM_REGIONS for ALL THREE MODES, with the names read out of
// TRAINER_SETS -- a trainer table driving the Pokedex chooser. So the moment
// Sinnoh landed it had no row, while the gallery's vertical swipe cycled it
// happily: built, reachable, and looking absent. That is the exact failure the
// chooser was added to prevent.
static const char*const monFamilies[]={"전체","포켓몬","디지털몬스터 컬러","펜들럼 컬러","DMUL","디지몬 X","콜라보레이션"};
static bool deviceFamilyMatch(uint8_t family,uint8_t v){
  switch(family){case 0:return true;case 2:return v>=1&&v<=5;case 3:return (v>=10&&v<=15)||v==27||v==28;case 4:return isDmulVersion(v);case 5:return isDmxVersion(v);case 6:return v>=29&&v<=30;default:return false;}
}
static bool eggCategoryMatch(uint8_t idx) {
  if(!eggCategory)return true;
  if(idx<GAL_REGIONS)return eggCategory==1;
  return deviceFamilyMatch(eggCategory,digimonVersionFromSlot(digimonMenuSlot(idx-GAL_REGIONS)));
}
// All chooser rows are deliberately inside the circular display, and each has
// one matching hit rectangle. No cycling or hidden gestures are required.
static void chooseBase(const char* title){gfx->fillScreen(RGB565_BLACK);gfx->fillCircle(CX,CY,231,UI_BG_DAY);gfx->setTextColor(UI_INK);uiDrawCenteredFit(title,CX,38,240,3,1);}
static void chooseRow(uint8_t i,const char* label){int y=78+43*i;gfx->fillRoundRect(104,y,258,37,9,UI_WHITE);gfx->drawRoundRect(104,y,258,37,9,UI_INK);gfx->setTextColor(UI_INK);uiDrawCenteredFit(label,CX,y+9,240,2,1);}
static int chooseRowAt(int x,int y,uint8_t count){if(x<104||x>362||y<78)return -1;int i=(y-78)/43;return i<count&&(y-78)%43<=37?i:-1;}
static void chooseFoot(const char* label){gfx->setTextColor(UI_INK);uiDrawCenteredFit(label,CX,408,156,2,1);}
static void choosePager(uint8_t page,uint8_t pages,int y){gfx->setTextColor(UI_INK);char b[16];snprintf(b,sizeof(b),"%u/%u",page+1,pages);uiDrawCenteredFit(b,CX,y+6,72,2,1);if(pages>1){gfx->drawRoundRect(102,y,52,29,7,UI_INK);gfx->drawRoundRect(312,y,52,29,7,UI_INK);uiDrawCenteredFit("<",128,y+6,44,2,1);uiDrawCenteredFit(">",338,y+6,44,2,1);}}
static int choosePageTap(int x,int y,int top,uint8_t page,uint8_t pages){if(y<top||y>top+29||pages<2)return -1;if(x>=102&&x<=154)return (page+pages-1)%pages;if(x>=312&&x<=364)return (page+1)%pages;return -1;}

static uint8_t eggCategoryAt(uint8_t ordinal) {
  for(uint8_t i=0;i<GAL_REGIONS+DIGI_DEVICE_SLOT_COUNT;++i)if(eggCategoryMatch(i)){if(!ordinal)return i;--ordinal;}
  return 0xFF;
}
uint8_t rpickRegions(uint8_t mode) {
  if(mode==RPICK_FOR_START){uint8_t n=0;for(uint8_t i=0;i<GAL_REGIONS+DIGI_DEVICE_SLOT_COUNT;++i)if(eggCategoryMatch(i))++n;return n;}
  return (mode == RPICK_FOR_GYMS) ? (uint8_t)GYM_REGIONS :
         (mode == RPICK_FOR_START ? (uint8_t)(GAL_REGIONS+DIGI_DEVICE_SLOT_COUNT) : (uint8_t)GAL_REGIONS);
}

uint8_t rpickPageCount(uint8_t mode) {
  uint8_t n = rpickRegions(mode);
  uint8_t p = (uint8_t)((n + RPICK_PER_PAGE - 1) / RPICK_PER_PAGE);
  return p ? p : 1;
}

// The chooser WRAPS rather than closing off the end, unlike the other paged
// screens. It is the root of its own screen, and at first boot there is
// nowhere to go back to at all -- exiting would strand the player before they
// have chosen anything.
// Which chooser is on the panel, or 0xFF for none. THE single answer: the
// swipe handler and swipe_test both ask this rather than each deciding.
uint8_t rpickModeNow() {
  switch (uiCurrentScreen()) {
    case SCR_REGION:  return RPICK_FOR_START;
    case SCR_DEXPICK: return RPICK_FOR_DEX;
    case SCR_GYMPICK: return RPICK_FOR_GYMS;
    default: return 0xFF;
  }
}

static bool rpickSwipe(int dir) {
  uint8_t mode = rpickModeNow();
  if (mode == 0xFF) return false;
  if(mode==RPICK_FOR_START&&eggCategoryOpen)return true;
  uint8_t pages = rpickPageCount(mode);
  int p = (int)rpickPage + (dir > 0 ? -1 : 1);
  if (p < 0) p = pages - 1;
  if (p >= pages) p = 0;
  rpickPage = (uint8_t)p;
  sfxPlay(SFX_TAP);
  return true;
}

static void renderRegionPick(uint8_t mode) {
  if(mode==RPICK_FOR_START&&eggCategoryOpen){chooseBase("알 그룹 선택");for(uint8_t i=0;i<7;i++)chooseRow(i,monFamilies[i]);if(eggChooseOpen)chooseFoot("닫기");gfx->flush();return;}
  bool forGyms = (mode == RPICK_FOR_GYMS);
  uint8_t nreg = rpickRegions(mode);
  uint8_t pages = rpickPageCount(mode);
  if (rpickPage >= pages) rpickPage = 0;
  uint8_t first = (uint8_t)(rpickPage * RPICK_PER_PAGE);
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  char ttl[40];
  if (mode == RPICK_FOR_START) snprintf(ttl, sizeof(ttl), "%s", monFamilies[eggCategory]);
  else if (forGyms) snprintf(ttl, sizeof(ttl), "%s", T(S_GYMS));
  else snprintf(ttl, sizeof(ttl), T(S_POKEDEX_FMT), pet.registeredCount(), regionDexCount(REGION_ALL));
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(ttl, 2), 48);
  gfx->print(ttl);

  for (uint8_t row = 0; row < RPICK_PER_PAGE; row++) {
    uint8_t i = (uint8_t)(first + row);
    if (i >= nreg) break;
    if(mode==RPICK_FOR_START)i=eggCategoryAt(i);
    int y = RPICK_Y(row);
    // The sprite pack is the gate. A region without it is drawn GREYED with a
    // reason rather than dropped from the list: hiding it would say "this
    // region does not exist" when what we mean is "download its pack".
    bool digiChoice = mode==RPICK_FOR_START && i>=GAL_REGIONS;
    bool open = digiChoice || forGyms || mode==RPICK_FOR_DEX || regionAvailable(i);
    gfx->fillRoundRect(RPICK_X, y, RPICK_W, RPICK_H, 12, open ? UI_WHITE : UI_BG_DAY);
    gfx->drawRoundRect(RPICK_X, y, RPICK_W, RPICK_H, 12, open ? UI_INK : UI_TRACK);
    char digiNm[32]; if(digiChoice){uint8_t slot=digimonMenuSlot(i-GAL_REGIONS),ver=digimonVersionFromSlot(slot);snprintf(digiNm,sizeof(digiNm),"%s",digimonDeviceUiLabel(ver));}
    const char *nm = digiChoice ? digiNm : localizedRegionName(forGyms ? gymRegionDexRegion(i) : i);
    gfx->setTextColor(open ? UI_INK : UI_TRACK);
    // Fit every row to the card instead of assuming a size-3 English label
    // will fit. This also protects future translated region/device names.
    uiDrawLeftFit(nm, RPICK_X + 18, y + 12, RPICK_W - 36, 3, 1);
    // At first boot there is no subtitle: naming the starter here would give
    // away the next screen, and the counts the other two modes show would all
    // read zero on a new save anyway.
    char sub[28];
    sub[0] = 0;
    if (!open)
      snprintf(sub, sizeof(sub), "%s", T(S_NEED_PACK));
    else if (mode == RPICK_FOR_GYMS)
      snprintf(sub, sizeof(sub), T(S_BADGES_FMT), pet.badgeCountIn(i, gymHard));
    else if (mode == RPICK_FOR_DEX)
      snprintf(sub, sizeof(sub), "%u/%u",
               pet.registeredCountRegion(i),
               (unsigned)regionDexCount(i));
    if (sub[0]) {
      gfx->setTextColor(UI_TRACK);
      uiSetTextSize(2);
      uiSetCursor(RPICK_X + RPICK_W - 18 - uiTextWidth(sub, 2), y + 22);
      gfx->print(sub);
    }
  }
  choosePager(rpickPage,pages,318);
  if(mode==RPICK_FOR_START){gfx->fillRoundRect(124,350,218,36,9,UI_WHITE);gfx->drawRoundRect(124,350,218,36,9,UI_INK);uiDrawCenteredFit("그룹 다시 선택",CX,358,200,2,1);}
  if(mode!=RPICK_FOR_START||eggChooseOpen)chooseFoot(mode==RPICK_FOR_START?"뒤로":"닫기");
  gfx->flush();
}

// Returns the region tapped, or -1. Takes the mode because the row on screen is
// an offset into the current page, not the region index -- and because a region
// whose sprite pack is missing must not be selectable, which is the whole point
// of the gate. The chooser still SHOWS it, greyed, saying why.
static int regionPickTap(int16_t x, int16_t y, uint8_t mode) {
  if(mode==RPICK_FOR_START&&eggCategoryOpen){int i=chooseRowAt(x,y,7);if(i>=0){eggCategory=i;eggCategoryOpen=false;rpickPage=0;sfxPlay(SFX_TAP);}return -1;}
  if(mode==RPICK_FOR_START&&x>=124&&x<=342&&y>=350&&y<=386){eggCategoryOpen=true;rpickPage=0;sfxPlay(SFX_TAP);return -1;}
  int page=choosePageTap(x,y,318,rpickPage,rpickPageCount(mode));if(page>=0){rpickPage=page;sfxPlay(SFX_TAP);return -1;}
  if (x < RPICK_X || x > RPICK_X + RPICK_W) return -1;
  uint8_t nreg = rpickRegions(mode);
  for (uint8_t row = 0; row < RPICK_PER_PAGE; row++) {
    uint8_t i = (uint8_t)(rpickPage * RPICK_PER_PAGE + row);
    if (i >= nreg) break;
    if (y >= RPICK_Y(row) && y <= RPICK_Y(row) + RPICK_H) {
      if(mode==RPICK_FOR_START)i=eggCategoryAt(i);
      if (mode == RPICK_FOR_START && i<GAL_REGIONS && !regionAvailable(i)) {
        sfxPlay(SFX_DENY);      // locked: say no out loud rather than do nothing
        return -1;
      }
      return i;
    }
  }
  return -1;
}

// ---------- level-up learn prompt ----------
void renderLearn() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  uint8_t mv = pet.learnOffer();
  char head[80];
  const char *nm = pet.nick[0] ? pet.nick : creatureName(pet.speciesId);
  snprintf(head, sizeof(head), T(S_LEARN_Q), nm);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(1);
  uiSetCursor(CX - uiTextHalfWidth(head, 1), 48);
  gfx->print(head);
  gfx->setTextColor(creatureAccent(pet.speciesId));
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(localizedMoveName(mv), 3), 66);
  gfx->print(localizedMoveName(mv));

  for (int i = 0; i < MOVE_SLOTS; i++) drawMoveRow(LEARN_ROW_Y(i), pet.moves[i], false, pet.speciesId);

  gfx->fillRoundRect(70, LEARN_SKIP_Y, 326, 44, 12, UI_TRACK);
  gfx->drawRoundRect(70, LEARN_SKIP_Y, 326, 44, 12, UI_INK);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_LEARN_SKIP), 2), LEARN_SKIP_Y + 14);
  gfx->print(T(S_LEARN_SKIP));
  gfx->flush();
}

// pagina 2: medallas con etiqueta descriptiva
void renderCardMedals() {
  int got = 0;
  for (int i = 0; i < MED_COUNT; i++)
    if (pet.hasMedal(1 << i)) got++;
  char head[20];
  snprintf(head, sizeof(head), T(S_MEDALS_FMT), got, MED_COUNT);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(head, 3), 48);
  gfx->print(head);

  for (int i = 0; i < MED_COUNT; i++) {
    int x = 28 + (i % 2) * 206, y = 104 + (i / 2) * 54;
    bool g = pet.hasMedal(1 << i);
    gfx->fillRoundRect(x, y, 196, 44, 10, g ? UI_BAR_OK : UI_TRACK);
    if (g) {  // marca de conseguida
      gfx->fillCircle(x + 22, y + 22, 11, UI_BG_DAY);
      gfx->setTextColor(UI_BAR_OK);
      uiSetTextSize(2);
      uiSetCursor(x + 16, y + 13);
      gfx->print("v");
    }
    gfx->setTextColor(g ? UI_BG_DAY : 0x8410);
    uiSetTextSize(2);
    uiSetCursor(x + 44, y + 14);
    gfx->print(medalDesc(i));
  }
}

// Compact, always-visible Digimon evolution guidance for the small round display.
// It intentionally uses short Korean display names and at most four lines.
static uint8_t digiTrainingSumNeed(uint16_t id){
 if(id>=DIGI_SPECIES_COUNT)return 0;
 static const uint8_t tr[]={0,0,4,8,12,0};
 uint8_t st=DIGI_SPECIES[id].stage;return st<6?tr[st]:0;
}
static void digiJogressQuickLine(uint16_t id,char*out,size_t n){
 if(!out||!n){return;}out[0]=0;if(id>=DIGI_SPECIES_COUNT)return;
 const uint16_t dmxPartner = digimonDmxJogressPartner(id);
 if (dmxPartner != DIGI_NO_FUSION) {
   const uint8_t level = digimonJogressLevel(id);
   snprintf(out,n,"조그 L%u + X%c %s L%u → 오메가몬 X",level,digimonDmxEdition(DIGI_SPECIES[dmxPartner].version),digimonNameKoShort(dmxPartner),level);
   return;
 }
 const char*k=DIGI_SPECIES[id].name;
 #define JQ(src,txt) if(!strcmp(k,src)){snprintf(out,n,"%s",txt);return;}
 JQ("BlitzGreymon","조그 L55 + 크레스가루몬L55 → 오메가몬S")
 JQ("CresGarurumon","조그 L55 + 블리츠그레이몬L55 → 오메가몬S")
 JQ("BanchoLeomon","조그 L55 + 다크드라몬L55 → 카오스몬")
 JQ("Darkdramon","조그 L55 + 반쵸레오몬L55 → 카오스몬")
 JQ("Chimairamon","조그 L55 + 파워드라몬L55 → 밀레니엄몬")
 JQ("Mugendramon","조그 L55 + 키메라몬L55 → 밀레니엄몬")
 JQ("Alphamon","조그 L55 + 오류우몬L55 → 알파몬 왕룡검")
 JQ("Ouryumon","조그 L55 + 알파몬L55 → 알파몬 왕룡검")
 JQ("Slayerdramon","조그 L55 + 브레이크드라몬L55 → 엑자몬")
 JQ("Breakdramon","조그 L55 + 슬레이어드라몬L55 → 엑자몬")
 JQ("Dianamon","조그 L55 + 아폴로몬L55 → 그레이스노바몬")
 JQ("Apollomon","조그 L55 + 디아나몬L55 → 그레이스노바몬")
 JQ("Jesmon","조그 L60 + 간쿠몬L55 → 제스몬 GX")
 JQ("ExVeemon","조그 L25 + 스나이몬L25 → 파일드라몬")
 JQ("Snimon","조그 L25 + 엑스브이몬L25 → 다이노몬")
 JQ("Aquilamon","조그 L25 + 가트몬L25 → 실피드몬")
 JQ("Ankylomon","조그 L25 + 엔젤몬L25 → 토우몬")
 if(!strcmp(k,"Angewomon")){snprintf(out,n,"조그 L55 + 레이디데블몬L55 → 마스테몬");return;}
 if(!strcmp(k,"LadyDevimon")){snprintf(out,n,"조그 L55 + 엔젤우몬L55 → 마스테몬");return;}
 if(!strcmp(k,"SaberLeomon")){snprintf(out,n,"조그 L55 + 엘도라/메탈에테몬 → 틀랄록몬");return;}
 if(!strcmp(k,"ElDoradimon")||!strcmp(k,"MetalEtemon")){snprintf(out,n,"조그 L55 + 샤벨레오몬L55 → 틀랄록몬");return;}
 if(!strcmp(k,"Plesiomon")){snprintf(out,n,"조그 L55 + 메탈시드라몬L55 → 이지스드라몬");return;}
 if(!strcmp(k,"MetalSeadramon")){snprintf(out,n,"조그 L55 + 플레시오몬L55 → 이지스드라몬");return;}
 if(!strcmp(k,"MarinAngemon")){snprintf(out,n,"조그 L55 + 호우오우몬L55 → 미타마몬");return;}
 if(!strcmp(k,"Hououmon")){snprintf(out,n,"조그 L55 + 마린엔젤몬L55 → 미타마몬");return;}
 if(!strcmp(k,"Vamdemon")){snprintf(out,n,"조그 L55 + 피에몬L55 → 볼토바우타몬");return;}
 if(!strcmp(k,"Piemon")){snprintf(out,n,"조그 L55 + 묘티스몬L55 → 볼토바우타몬");return;}
 if(!strcmp(k,"Griffomon")||!strcmp(k,"Pinochimon")||!strcmp(k,"Hydramon")){snprintf(out,n,"조그 L55 + 같은 P4 궁극체 기록 → 케르누몬");return;}
 if(!strcmp(k,"WarGreymon")){snprintf(out,n,"조그 L55 + 메탈가루몬L55 → 오메가몬");return;}
 if(!strcmp(k,"MetalGarurumon")){snprintf(out,n,"조그 L55 + 워그레이몬L55 → 오메가몬");return;}
 if(!strcmp(k,"HiAndromon")){snprintf(out,n,"조그 L55 + 파워드라몬L55 → 카오스드라몬");return;}
 if(!strcmp(k,"Siriusmon")){snprintf(out,n,"조그 L55 + 아크투루스몬L55 → 프로시마몬");return;}
 if(!strcmp(k,"Arcturusmon")){snprintf(out,n,"조그 L55 + 시리우스몬L55 → 프로시마몬");return;}
 snprintf(out,n,"조그 L%u + 상대 육성 기록",digimonJogressLevel(id));
 #undef JQ
}
static uint8_t digiEvolutionQuickLines(uint16_t id,char lines[4][92]){
 for(uint8_t i=0;i<4;i++)lines[i][0]=0;
 if(id>=DIGI_SPECIES_COUNT)return 0;
 uint8_t used=0;const char*k=DIGI_SPECIES[id].name;
 const bool np=digimonHasNormalEvolutionPotential(id),jp=digimonHasJogressPotential(id);
 if(!np&&!jp){snprintf(lines[used++],92,"최종 형태 · 추가 진화 없음");return used;}
 if (DIGI_SPECIES[id].version>=27 && np) {
   const uint8_t level=digimonEvolutionLevel(id);
   uint16_t next=digimonEvolutionTarget(id,max(pet.level(),level),pet.trAtk,pet.trDef,pet.trSpe,pet.trHp,pet.digiBest);
   snprintf(lines[used++],92,"일반 L%u · 우세 훈련",level);
   snprintf(lines[used++],92,"→ %s",digimonNameKoShort(next));
   if(id==703)snprintf(lines[used++],92,"우세 훈련 8 이상: 다른 4종");
   return used;
 }
 if (isDmxVersion(DIGI_SPECIES[id].version) && np) {
   const uint8_t level = digimonEvolutionLevel(id);
   const uint16_t next = digimonEvolutionTarget(id,max(pet.level(),level),pet.trAtk,pet.trDef,pet.trSpe,pet.trHp,pet.digiBest);
   snprintf(lines[used++],92,"일반 L%u · 현재 훈련 기준",level);
   snprintf(lines[used++],92,"→ %s",digimonNameKoShort(next));
   if (digimonDmxBranchCount(id) > 4) snprintf(lines[used++],92,"네 훈련치 1 이상 동률 → 균형 분기");
   else if (digimonDmxBranchCount(id) > 1) snprintf(lines[used++],92,"우세 훈련에 따라 분기");
   return used;
 }
 if(np){
   // Special normal/mode evolutions get their exact requirement instead of a generic level hint.
   if(id==83){snprintf(lines[used++],92,"일반 L60 · 공80 방60 → 카오스드라몬");}
   else if(!strcmp(k,"Dukemon")){snprintf(lines[used++],92,"일반 L60 · 공+속80 → 듀크몬 CM");}
   else if(!strcmp(k,"Diablomon")){snprintf(lines[used++],92,"일반 L60 · 공80 + 쿠라몬 기록 → 아마게몬");}
   else if(!strcmp(k,"MirageGaogamon")){snprintf(lines[used++],92,"일반 L60 · 공+속90 → 미라쥬가오가몬 BM");}
   else if(!strcmp(k,"Beelzebumon")){snprintf(lines[used++],92,"일반 L60 · 공+속90 + 바알몬L45 기록");if(used<4)snprintf(lines[used++],92,"→ 베르제브몬 BM");}
   else if(!strcmp(k,"Lucemon")){snprintf(lines[used++],92,"일반 L45 · 훈련합70 → 루체몬 FD");}
   else if(!strcmp(k,"Lucemon Falldown Mode")){snprintf(lines[used++],92,"일반 L60 · 공+체90 → 루체몬 SM");}
   else if(!strcmp(k,"Paildramon")||!strcmp(k,"Dinobeemon")){snprintf(lines[used++],92,"일반 L45 → 황제드라몬 DM");}
   else if(!strcmp(k,"Imperialdramon Dragon Mode")){snprintf(lines[used++],92,"일반 L55 · 공+속60 → 황제드라몬 FM");}
   else if(!strcmp(k,"Imperialdramon Fighter Mode")){snprintf(lines[used++],92,"일반 L60 + 오메가몬L55 → 황제드라몬 PM");}
   else if(!strcmp(k,"Imperialdramon Paladin Mode")){snprintf(lines[used++],92,"일반 L70 · 공+속100 → 황제드라몬 OX");}
   else {
     uint16_t b[4];uint8_t bc=digimonEvolutionBranches(id,b);uint8_t need=digimonEvolutionLevel(id),sum=digiTrainingSumNeed(id);
     if(sum)snprintf(lines[used++],92,"일반 L%u · 훈련합 %u",need,sum);else snprintf(lines[used++],92,"일반 L%u",need);
     if(bc&&used<4){
       bool same=(b[0]==b[1]&&b[1]==b[2]&&b[2]==b[3]);
       if(same)snprintf(lines[used++],92,"→ %s",digimonNameKoShort(b[0]));
       else {
         snprintf(lines[used++],92,"공→%s · 방→%s",digimonNameKoShort(b[0]),digimonNameKoShort(b[1]));
         if(used<4)snprintf(lines[used++],92,"속→%s · 체→%s",digimonNameKoShort(b[2]),digimonNameKoShort(b[3]));
       }
     }
     if(!strcmp(k,"Moonmon")&&used<4)snprintf(lines[used++],92,"균형 훈련 → 펜몬");
     else if(!strcmp(k,"Pokomon")&&used<4)snprintf(lines[used++],92,"균형 훈련 → 파스코몬");
     else if(!strcmp(k,"Koromon")&&DIGI_SPECIES[id].version==21&&used<4)snprintf(lines[used++],92,"특수: 공=속 우세→코로나몬 / 균형→파닥몬");
   }
 }
 if(jp&&used<4){char j[92];digiJogressQuickLine(id,j,sizeof(j));snprintf(lines[used++],92,"%s",j);}
 return used;
}

// pagina 3: progreso (nivel, evolucion, descuidos) — saca a la luz mecanicas
// que antes eran invisibles (cuanto falta para subir/evolucionar y por que)
void renderCardProgress() {
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(T(S_PROGRESS), 3), 44);
  gfx->print(T(S_PROGRESS));

  // Keep the growth level prominent, but not so oversized that it pushes the
  // evolution information into the lower edge of the round display. v3.97.1
  // deliberately trades one text-size step for a much larger readable
  // evolution-condition area.
  char lv[10];
  snprintf(lv, sizeof(lv), T(S_LVL_FMT), pet.level());
  uiSetTextSize(4);
  uiSetCursor(CX - uiTextHalfWidth(lv, 4), 76);
  gfx->print(lv);

  // Use the same growth clock as live, offline and inactive-slot growth.
  const uint16_t fineInto = GrowthClock::intoLevel(pet.levelClockMinutes(), pet.sleepLevelRemainder);
  int bx = 93, bw = 280, by = 132, bh = 20;
  gfx->fillRoundRect(bx, by, bw, bh, 6, UI_TRACK);
  int fw = (bw - 4) * fineInto / GrowthClock::perLevel;
  if (fw > 0) gfx->fillRoundRect(bx + 2, by + 2, fw, bh - 4, 5, UI_BAR_OK);
  char nx[40];
  if (pet.level() >= MAX_LEVEL) snprintf(nx, sizeof(nx), "%s", "MAX Lv.100");
  else if (pet.frozen) snprintf(nx, sizeof(nx), "%s", "성장 동결");
  else {
    unsigned remain = GrowthClock::minutesRemaining(pet.levelClockMinutes(), pet.sleepLevelRemainder, pet.sleeping);
    snprintf(nx, sizeof(nx), T(S_NEXT_LVL_FMT), remain, (unsigned)pet.level() + 1);
  }
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(nx, 2), 160);
  gfx->print(nx);

  // Evolution summary is moved upward so the exact route conditions below can
  // stay at text-size 2 instead of shrinking to the barely-readable size 1.
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_EVO_LABEL), 2), 194);
  gfx->print(T(S_EVO_LABEL));
  char evoBuf[56];
  const char *evo;
  uint16_t evoCol = UI_INK;
  const bool isDigi = pet.currentIsDigimon();
  const uint16_t digiId = isDigi ? digimonIndex(pet.speciesId) : 0;
  const bool normalPotential = isDigi ? digimonHasNormalEvolutionPotential(digiId) : dexHasEvolution(pet.speciesId);
  const bool jogressPotential = isDigi ? digimonHasJogressPotential(digiId) : false;
  const bool hasEvolution = normalPotential || jogressPotential;
  if (!hasEvolution) {
    evo = T(S_FINAL_FORM);
  } else if (isDigi) {
    // Digimon normal evolution and Jogress are independent player choices.
    // Never reuse the Pokemon "all care stats >=40" message for a Digimon:
    // DMUL uses training values and Jogress uses level + raising history.
    const bool normalReady = pet.canEvolveNow();
    const bool jogressReady = pet.canJogressNow();
    if (normalReady && jogressReady) { evo = "일반 진화 / 조그레스 가능"; evoCol = UI_BAR_OK; }
    else if (normalReady) { evo = "일반 진화 가능"; evoCol = UI_BAR_OK; }
    else if (jogressReady) { evo = "조그레스 가능"; evoCol = UI_BAR_OK; }
    else if (normalPotential) {
      const uint8_t needed = digimonEvolutionLevel(digiId);
      if (pet.level() < needed) {
        if (jogressPotential) {
          const uint8_t jneed = digimonJogressLevel(digiId);
          snprintf(evoBuf, sizeof(evoBuf), "일반 Lv.%u / 조그레스 Lv.%u", needed, jneed);
        } else snprintf(evoBuf, sizeof(evoBuf), "일반 진화 Lv.%u부터", needed);
        evo = evoBuf;
      } else {
        evo = jogressPotential ? "일반/조그레스 조건 확인" : "훈련/특수 진화 조건 확인";
        evoCol = UI_BAR_WARN;
      }
    } else {
      const uint8_t needed = digimonJogressLevel(digiId);
      if (needed && pet.level() < needed) snprintf(evoBuf, sizeof(evoBuf), "조그레스 Lv.%u + 상대 기록", needed);
      else snprintf(evoBuf, sizeof(evoBuf), "조그레스 상대 육성 기록 필요");
      evo = evoBuf;
      evoCol = UI_BAR_WARN;
    }
  } else {
    // Pokemon keeps the original care-stat/evolution-delay rules.
    const int needed = effectiveEvolutionLevel(pet.speciesId, pet.careMistakes, pet.evoPenalty());
    if (pet.level() >= needed) {
      if (pet.lowestStat() >= 40) { evo = T(S_EVO_READY); evoCol = UI_BAR_OK; }
      else { evo = T(S_EVO_BLOCKED); evoCol = UI_BAR_BAD; }
    } else {
      snprintf(evoBuf, sizeof(evoBuf), T(S_EVO_IN_FMT), needed - pet.level());
      evo = evoBuf;
    }
  }
  gfx->setTextColor(evoCol);
  uiSetCursor(CX - uiTextHalfWidth(evo, 2), 218);
  gfx->print(evo);

  // On Digimon, show the actual next-route conditions right on the progress card.
  // v3.97.2 treats one logical condition as a readability-first block: short
  // conditions use 4x text, while long "condition -> result" strings are
  // wrapped around the arrow so neither half has to collapse to 2x.
  if (isDigi) {
    char ql[4][92];uint8_t qn=digiEvolutionQuickLines(digiId,ql);
    const int16_t qx=36,qy=244,qw=408,qh=104;
    gfx->fillRoundRect(qx,qy,qw,qh,12,UI_WHITE);
    gfx->drawRoundRect(qx,qy,qw,qh,12,UI_TRACK);
    gfx->setTextColor(UI_TRACK);uiDrawCenteredFit("다음 진화 조건",CX,249,390,2,2);
    if(qn==1){
      const uint16_t qcol=!strncmp(ql[0],"조그",strlen("조그"))?UI_BAR_WARN:UI_INK;
      gfx->setTextColor(qcol);
      if(uiTextWidth(ql[0],4)<=396){
        uiDrawCenteredFit(ql[0],CX,286,396,4,4);
      }else{
        const char *arrow=strstr(ql[0],"→");
        if(arrow){
          char lhs[92]={0},rhs[92]={0};
          size_t ll=(size_t)(arrow-ql[0]);
          while(ll&&ql[0][ll-1]==' ')--ll;
          if(ll>=sizeof(lhs))ll=sizeof(lhs)-1;
          memcpy(lhs,ql[0],ll);lhs[ll]=0;
          const char *after=arrow+strlen("→");while(*after==' ')++after;
          snprintf(rhs,sizeof(rhs),"→ %s",after);

          if(uiTextWidth(lhs,3)<=396){
            uiDrawCenteredFit(lhs,CX,272,396,3,3);
            uiDrawCenteredFit(rhs,CX,306,396,4,3);
          }else{
            // A few history-heavy routes (for example P4 or Armagemon) still
            // exceed 3x before the arrow. Split once more at the + condition
            // instead of shrinking the whole message back to 2x.
            const char *plus=strstr(lhs," + ");
            if(plus){
              char l1[92]={0},l2[92]={0};
              size_t l1n=(size_t)(plus-lhs);
              while(l1n&&lhs[l1n-1]==' ')--l1n;
              if(l1n>=sizeof(l1))l1n=sizeof(l1)-1;
              memcpy(l1,lhs,l1n);l1[l1n]=0;
              const char *p2=plus;while(*p2==' ')++p2;
              snprintf(l2,sizeof(l2),"%s",p2);
              uiDrawCenteredFit(l1,CX,264,396,3,3);
              uiDrawCenteredFit(l2,CX,290,396,3,3);
              uiDrawCenteredFit(rhs,CX,316,396,4,3);
            }else{
              uiDrawCenteredFit(lhs,CX,272,396,3,2);
              uiDrawCenteredFit(rhs,CX,306,396,4,3);
            }
          }
        }else{
          uiDrawCenteredFit(ql[0],CX,286,396,3,2);
        }
      }
    }else{
      int16_t qStart = qn>=4 ? 270 : (qn==3 ? 274 : 278);
      int16_t qStep  = qn>=4 ? 20  : (qn==3 ? 24  : 34);
      uint8_t qPreferred = qn==2 ? 3 : 2;
      for(uint8_t qi=0;qi<qn&&qi<4;qi++){
        gfx->setTextColor(!strncmp(ql[qi],"조그",strlen("조그"))?UI_BAR_WARN:UI_INK);
        uiDrawCenteredFit(ql[qi],CX,qStart+qi*qStep,396,qPreferred,2);
      }
    }
  }

  // Early-retirement delay, said out loud -- otherwise this creature simply
  // evolves later and the player has no way to know why. v3.61.9 keeps this
  // debt bounded so the displayed gate never runs past Lv.100.
  if (pet.evoPenalty()) {
    uiSetTextSize(1);
    gfx->setTextColor(UI_BAR_WARN);
    uiSetCursor(CX - uiTextHalfWidth(T(S_EVO_SLOW), 1), isDigi ? 350 : 286);
    gfx->print(T(S_EVO_SLOW));
    uiSetTextSize(2);
  }

  // Care mistakes still exist as a care record, but since v3.94.2 they do
  // NOT participate in Digimon evolution. Make that explicit instead of using
  // the red Pokemon evolution-warning styling on a Digimon card.
  char ms[44];
  if (pet.currentIsDigimon()) {
    // The lower edge is intentionally reserved for one low-priority note only.
    // If an evolution delay exists, that warning wins; care mistakes are already
    // evolution-neutral for Digimon and do not need to compete for the same pixels.
    if (!pet.evoPenalty()) {
      snprintf(ms, sizeof(ms), "돌봄 실수 %u · 진화 무관", pet.careMistakes);
      gfx->setTextColor(UI_TRACK);
      uiDrawCenteredFit(ms, CX, 351, 360, 1, 1);
    }
  } else {
    snprintf(ms, sizeof(ms), T(S_MISTAKES_FMT), pet.careMistakes);
    gfx->setTextColor(pet.careMistakes > 0 ? UI_BAR_BAD : UI_INK);
    uiSetCursor(CX - uiTextHalfWidth(ms, 2), 312);
    gfx->print(ms);
  }
}

void renderCard() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  if (cardPage == 0) renderCardProfile();
  else if (cardPage == 1) renderCardStats();
  else if (cardPage == 2) renderCardMoves();
  else renderCardProgress();

  if (choiceKind == 1 || choiceKind == 4 || choiceKind == 5) {
    if (millis() > choiceUntil) choiceKind = 0;
    else {
      drawChoiceDialog();
      gfx->flush();
      return;
    }
  }

  // indicador de paginas + ayuda
  for (int i = 0; i < CARD_PAGES; i++) {
    int dx = CX - (CARD_PAGES - 1) * 13 + i * 26;
    if (i == cardPage) gfx->fillCircle(dx, 374, 5, UI_INK);
    else gfx->drawCircle(dx, 374, 4, UI_INK);
  }
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_BACK), 2), 398);
  gfx->print(T(S_BACK));
  gfx->flush();
}


// ---------- v3.17 Korean game extras ----------

#define BAG_ROW_X 68
#define BAG_ROW_W 330
#define BAG_ROW_H 54
#define BAG_ROW_Y(i) (126 + (i) * 56)
#define BAG_UI_X_NUDGE 6

static void extraRewardLabel(char *out, size_t n, uint8_t kind, uint8_t id, uint8_t count) {
  if (!out || !n) return;
  if (kind == REWARD_TM) {
    snprintf(out, n, "기술머신 x%u", count);
  } else if (kind == REWARD_MAP) {
    snprintf(out, n, "경험치사탕 x%u", count);
  } else {
    snprintf(out, n, "%s x%u", extras.itemNameKo(id), count);
  }
}

static void drawPageNav(uint8_t page, uint8_t pages) {
  // Active page navigator: centered and visually separate from disabled rows.
  const int16_t x = 116 + BAG_UI_X_NUDGE / 2, y = 344, w = 234, h = 40;
  gfx->fillRoundRect(x, y, w, h, 10, UI_WHITE);
  gfx->drawRoundRect(x, y, w, h, 10, RGB565_BLACK);
  gfx->setTextColor(RGB565_BLACK);
  uiSetTextSize(2);
  char p[18];
  snprintf(p, sizeof(p), "<  %u/%u  >", (unsigned)(page + 1), (unsigned)pages);
  uiSetCursor((x + w / 2) - uiTextHalfWidth(p, 2), 355);
  gfx->print(p);
}

static const UiSprite4bpp *itemUiSprite(uint8_t id) {
  switch (id) {
    case XITEM_EXP: return &ITEM_TRAIN; // reuse existing candy art until UI redesign
    case XITEM_TRAIN: return &ITEM_TRAIN;
    case XITEM_CARE: return &ITEM_CARE;
    case XITEM_IV: return &ITEM_IV;
    case XITEM_GOLD_CROWN: return &ITEM_CROWN;
    case XITEM_SHINY: return &ITEM_CHARM;
    case XITEM_SHINY_BERRY: return &ITEM_SHINY_BERRY;
    default: return nullptr;
  }
}

static void drawItemUseFx(int16_t cx, int16_t cy) {
  uint32_t now = millis();
  if (!uiFxActive(itemFxUntil, now) || itemFxId >= XITEM_COUNT) return;
  uint32_t left = itemFxUntil - now;
  const UiSprite4bpp *ring = ((left / 100U) & 1U) ? &FX_ITEM_RING_A : &FX_ITEM_RING_B;
  uint8_t rs = left > 540 ? 4 : 3;
  drawUiSprite4bpp(ring, cx - 12 * rs, cy - 12 * rs, rs);
  const UiSprite4bpp *icon = itemUiSprite(itemFxId);
  if (icon) {
    uint8_t is = ((left / 120U) & 1U) ? 3 : 2;
    drawUiSprite4bpp(icon, cx - 12 * is, cy - 12 * is, is);
  }
  if (itemFxId == XITEM_SHINY_BERRY || itemFxId == XITEM_GOLD_CROWN || itemFxId == XITEM_SHINY) {
    const UiSprite4bpp *spark = ((left / 80U) & 1U) ? &FX_SHINY_A : &FX_SHINY_B;
    drawUiSprite4bpp(spark, cx - 72, cy - 64, 2);
    drawUiSprite4bpp(spark, cx + 24, cy - 30, 2);
  } else if (itemFxOption < 4 && (itemFxId == XITEM_TRAIN || itemFxId == XITEM_IV)) {
    const UiSprite4bpp *ok = ((left / 90U) & 1U) ? &FX_SUCCESS_A : &FX_SUCCESS_B;
    drawUiSprite4bpp(ok, cx + 26, cy - 58, 2);
  }
}


static int bagRowBaseX() { return BAG_ROW_X + BAG_UI_X_NUDGE; }
static int bagRowQtyX(const char *cnt) { return bagRowBaseX() + BAG_ROW_W - 18 - uiTextWidth(cnt, 2); }
static int bagRowTextX() { return bagRowBaseX() + 18; }

static uint8_t bagTmCount(){uint8_t n=0;if(pet.isEgg()||!extras.totalTmCount())return 0;for(uint8_t t=0;t<TYPE_COUNT;t++)if(extras.bestTmMove(pet,t))++n;return n;}
static uint8_t bagTmPages(){return max<uint8_t>(1,(bagTmCount()+3)/4);}
static uint8_t bagTmAt(uint8_t n){if(pet.isEgg()||!extras.totalTmCount())return TYPE_COUNT;for(uint8_t t=0;t<TYPE_COUNT;t++)if(extras.bestTmMove(pet,t)){if(!n)return t;--n;}return TYPE_COUNT;}
void renderBag() {
  char tmTitle[48]; snprintf(tmTitle,sizeof(tmTitle),"기술머신 x%u",extras.totalTmCount());
  const char *title = bagTab == 0 ? "육성 아이템" : tmTitle;
  uiGamePageBase(title, nullptr, bagTab == 0 ? C565(0x58,0x9f,0x72) : C565(0x62,0x8f,0xdc));

  if (bagCompactChoice==3) {
    gfx->setTextColor(UI_INK);uiDrawCenteredFit(extras.itemNameKo(bagBulkId),CX,94,300,2,1);
    const char *const names[]={"1개 사용","5개 사용","최대 사용"};
    for(uint8_t i=0;i<3;++i)uiGameButton(90,132+i*69,286,52,names[i],UI_BAR_OK,true,2);
    uiGameBackHint("취소");gfx->flush();return;
  }
  if (bagCompactChoice) {
    const bool iv = bagCompactChoice == 2;
    gfx->setTextColor(UI_TRACK);
    uiDrawCenteredFit(iv ? "올릴 개체값을 선택하세요" : "올릴 훈련치를 선택하세요", CX, 88, 300, 1, 1);
    static const char *const N[4] = { "공격", "방어", "스피드", "체력" };
    for (int i=0;i<4;i++) {
      int y=BAG_ROW_Y(i)-20;
      gfx->fillRoundRect(bagRowBaseX(),y,BAG_ROW_W,BAG_ROW_H,11,UI_WHITE);
      gfx->drawRoundRect(bagRowBaseX(),y,BAG_ROW_W,BAG_ROW_H,11,iv?UI_BAR_WARN:UI_BAR_OK);
      gfx->setTextColor(UI_INK); uiDrawLeftFit(N[i],bagRowTextX(),y+8,130,2,1);
      char v[40];
      if (iv) {
        uint8_t a[4]={pet.ivAtk,pet.ivDef,pet.ivSpe,pet.ivHp};
        snprintf(v,sizeof(v),"IV %u/31",a[i]);
      } else {
        uint8_t a[4]={pet.trAtk,pet.trDef,pet.trSpe,pet.trHp};
        uint8_t cap[4]={pet.trMaxAtk(),pet.trMaxDef(),pet.trMaxSpe(),pet.trMaxHp()};
        snprintf(v,sizeof(v),"훈련 %u/%u",a[i],cap[i]);
      }
      gfx->setTextColor(UI_TRACK); uiDrawLeftFit(v,245,y+12,125,1,1);
    }
    gfx->setTextColor(UI_TRACK); uiDrawCenteredFit("뒤로",CX,402,100,2,1);
    drawItemUseFx(CX,106);
    gfx->flush();
    return;
  }

  if (tmPendingMove) {
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    char head[72];
    snprintf(head, sizeof(head), "%s을(를) 배운다", localizedMoveName(tmPendingMove));
    uiSetCursor(CX - uiTextHalfWidth(head, 2), 104);
    gfx->print(head);
    gfx->setTextColor(UI_TRACK);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth("교체할 기술을 선택하세요", 1), 132);
    gfx->print("교체할 기술을 선택하세요");
    for (int i = 0; i < MOVE_SLOTS; i++) {
      int y = 158 + i * 52;
      uint8_t known = pet.moves[i] < MOVE_COUNT ? pet.moves[i] : 0;
      gfx->fillRoundRect(76, y, 314, 44, 10, UI_BG_DAY);
      gfx->drawRoundRect(76, y, 314, 44, 10, typeColor(known ? MOVE_TBL[known].type : T_NORMAL));
      gfx->setTextColor(UI_INK); uiSetTextSize(2); uiSetCursor(94, y + 12);
      gfx->print(localizedMoveName(known));
    }
    gfx->setTextColor(UI_TRACK);
    uiSetTextSize(2); uiSetCursor(CX - uiTextHalfWidth("취소", 2), 390); gfx->print("취소");
    gfx->flush();
    return;
  }

  if (bagTab == 0) {
    // v3.100.0 compact inventory: six useful consumables across two pages.
    const uint8_t page0[4] = { XITEM_TRAIN, XITEM_CARE, XITEM_IV, XITEM_GOLD_CROWN };
    const uint8_t page1[4] = { XITEM_SHINY, XITEM_SHINY_BERRY, XITEM_EXP, XITEM_COUNT };
    const uint8_t *ids = bagPage == 0 ? page0 : page1;
    for (uint8_t i=0;i<4;i++) {
      uint8_t id=ids[i];
      if (id>=XITEM_COUNT) continue;
      int y=BAG_ROW_Y(i)-20;
      bool have=extras.itemCount(id)>0;
      uint16_t edge=(id==XITEM_SHINY||id==XITEM_GOLD_CROWN||id==XITEM_SHINY_BERRY)?UI_BAR_WARN:UI_BAR_OK;
      const int rx=bagRowBaseX();
      gfx->fillRoundRect(rx,y,BAG_ROW_W,BAG_ROW_H,11,have?UI_WHITE:UI_BG_DAY);
      gfx->drawRoundRect(rx,y,BAG_ROW_W,BAG_ROW_H,11,have?edge:UI_TRACK);
      gfx->setTextColor(have?UI_INK:UI_TRACK);
      const UiSprite4bpp *ispr = itemUiSprite(id);
      if (ispr) {
        drawUiSprite4bpp(ispr, rx+7, y+3, 2, !have);
      }
      const int itx = rx + 68;
      uiDrawLeftFit(extras.itemNameKo(id),itx,y+5,BAG_ROW_W-136,2,1);
      uiDrawLeftFit(extras.itemEffectKo(id),itx,y+31,BAG_ROW_W-136,1,1);
      char cnt[8];snprintf(cnt,sizeof(cnt),"x%u",extras.itemCount(id));
      uiSetTextSize(2);uiSetCursor(bagRowQtyX(cnt),y+16);gfx->print(cnt);
    }
    if (bagPage==1 && extras.shinyBoostArmed()) {
      gfx->setTextColor(UI_BAR_OK);uiDrawCenteredFit("다음 알: 반짝부적 적용 중",CX,92,280,1,1);
    }
    drawPageNav(bagPage,2);
  } else {
    uint8_t first = bagPage * 4;
    for (int i = 0; i < 4; i++) {
      uint8_t t = bagTmAt(first + i);
      if (t >= TYPE_COUNT) break;
      int y = BAG_ROW_Y(i) - 20;
      bool have = extras.tmCount(t) > 0;
      uint16_t col = typeColor(t);
      const int rx = bagRowBaseX();
      gfx->fillRoundRect(rx, y, BAG_ROW_W, BAG_ROW_H, 11, have ? UI_WHITE : UI_BG_DAY);
      gfx->drawRoundRect(rx, y, BAG_ROW_W, BAG_ROW_H, 11, have ? col : UI_TRACK);
      drawInfoSprite(&UI_EXTRA_TM_DISC,rx+8,y+10);
      drawInfoSprite(UI_INFO_TYPES[t],rx+26,y+27);
      char nm[64]; snprintf(nm, sizeof(nm), "%s 기술 선택", localizedTypeName(t));
      gfx->setTextColor(have ? UI_INK : UI_TRACK);
      uiDrawLeftFit(nm, bagRowTextX()+32, y + 6, BAG_ROW_W - 118, 2, 1);
      uint8_t mv = extras.bestTmMove(pet, t);
      char tmEffect[80];
      if (mv) snprintf(tmEffect, sizeof(tmEffect), "가르칠 기술: %s", localizedMoveName(mv));
      else snprintf(tmEffect, sizeof(tmEffect), "현재 배울 수 있는 기술 없음");
      uiDrawLeftFit(tmEffect, bagRowTextX()+32, y + 28, BAG_ROW_W - 118, 2, 1);

    }
    if(!bagTmCount())uiDrawCenteredFit("현재 배울 수 있는 기술 없음",CX,205,300,2,1);
    drawPageNav(bagPage, bagTmPages());
  }

  drawItemUseFx(CX,112);
  gfx->fillRoundRect(CX - 76 + BAG_UI_X_NUDGE / 2, 392, 152, 38, 10, RGB565_BLACK);
  gfx->setTextColor(UI_WHITE); uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth("닫기", 2) + BAG_UI_X_NUDGE / 2, 402); gfx->print("닫기");
  gfx->flush();
}

void bagTap(int16_t x, int16_t y) {
  if(bagCompactChoice==3){
    for(uint8_t i=0;i<3;++i)if(x>=90&&x<=376&&y>=132+i*69&&y<=184+i*69){
      const uint8_t limits[]={1,5,255};
      if(!extras.useItems(bagBulkId,pet,bagBulkOption,limits[i])){sfxPlay(SFX_DENY);return;}
      bagOpen=false;bagCompactChoice=0;pet.itemEatReaction();sfxPlay(SFX_EAT);return;
    }
    if(y>382){bagCompactChoice=0;sfxPlay(SFX_TAP);}return;
  }
  if (bagCompactChoice) {
    for(int i=0;i<4;i++) {
      int ry=BAG_ROW_Y(i)-20;
      if(x<bagRowBaseX()||x>bagRowBaseX()+BAG_ROW_W||y<ry||y>ry+BAG_ROW_H) continue;
      uint8_t id=bagCompactChoice==1?XITEM_TRAIN:XITEM_IV;
      bagBulkId=id;bagBulkOption=(uint8_t)i;bagCompactChoice=3;sfxPlay(SFX_TAP);return;

    }
    if(y>382){bagCompactChoice=0;sfxPlay(SFX_TAP);} return;
  }

  if (tmPendingMove) {
    for (int i = 0; i < MOVE_SLOTS; i++) {
      int ry = 158 + i * 52;
      if (x < 76 || x > 390 || y < ry || y > ry + 44) continue;
      if (!extras.consumeTm(tmPendingType)) { sfxPlay(SFX_DENY); return; }
      pet.moves[i] = tmPendingMove; pet.saveNow();
      tmPendingMove = 0; tmPendingType = T_NONE; bagOpen = false;
      sfxPlay(SFX_MEDAL); return;
    }
    if (y > 378) { tmPendingMove = 0; tmPendingType = T_NONE; sfxPlay(SFX_TAP); }
    return;
  }

  for (int i = 0; i < 4; i++) {
    int ry = BAG_ROW_Y(i) - 20; const int rx = bagRowBaseX();
    if (x < rx || x > rx + BAG_ROW_W || y < ry || y > ry + BAG_ROW_H) continue;
    if (bagTab == 0) {
      const uint8_t page0[4]={XITEM_TRAIN,XITEM_CARE,XITEM_IV,XITEM_GOLD_CROWN};
      const uint8_t page1[4]={XITEM_SHINY,XITEM_SHINY_BERRY,XITEM_EXP,XITEM_COUNT};
      uint8_t id=(bagPage==0?page0:page1)[i];
      if(id>=XITEM_COUNT||!extras.itemCount(id)){sfxPlay(SFX_DENY);return;}
      if(id==XITEM_TRAIN){bagCompactChoice=1;sfxPlay(SFX_TAP);return;}
      if(id==XITEM_IV){bagCompactChoice=2;sfxPlay(SFX_TAP);return;}
      if(id==XITEM_EXP||id==XITEM_CARE||id==XITEM_GOLD_CROWN){bagBulkId=id;bagBulkOption=0xff;bagCompactChoice=3;sfxPlay(SFX_TAP);return;}
      if(!extras.useItem(id,pet)){sfxPlay(SFX_DENY);return;}
      if(id==XITEM_SHINY) {
        // The shiny charm is not eaten; keep its short special confirmation FX.
        startItemFx(id,0);
        sfxPlay(SFX_MEDAL);
      } else {
        // v3.108.17: recovery candy, gold crown and shiny berry are all edible
        // nurture items, so use the normal berry-eating presentation only.
        itemFxUntil = 0; itemFxId = XITEM_COUNT;
        pet.itemEatReaction();
        sfxPlay(SFX_EAT);
      }
      bagOpen=false; bagCompactChoice=0;
      return;
    }

    uint8_t type = bagTmAt(bagPage * 4 + i);
    if (type >= TYPE_COUNT || !extras.tmCount(type) || pet.isEgg()) { sfxPlay(SFX_DENY); return; }
    uint8_t mv = extras.bestTmMove(pet, type);
    if (!mv) { sfxPlay(SFX_DENY); return; }
    int freeSlot = -1;
    for (int k = 0; k < MOVE_SLOTS; k++) if (!pet.moves[k]) { freeSlot = k; break; }
    if (freeSlot >= 0) {
      if (!extras.consumeTm(type)) { sfxPlay(SFX_DENY); return; }
      pet.moves[freeSlot] = mv; pet.saveNow(); bagOpen = false; sfxPlay(SFX_MEDAL);
    } else { tmPendingType = type; tmPendingMove = mv; sfxPlay(SFX_TAP); }
    return;
  }

  if (y >= 344 && y <= 386) {
    uint8_t pages = bagTab == 0 ? 2 : bagTmPages();
    if (x < CX) bagPage = (uint8_t)((bagPage + pages - 1) % pages);
    else bagPage = (uint8_t)((bagPage + 1) % pages);
    sfxPlay(SFX_TAP); return;
  }
  if (y > 390) { bagOpen = false; bagCompactChoice=0; sfxPlay(SFX_TAP); }
}

static const UiSprite4bpp *eventSpriteFor(uint8_t id) {
  switch (id) {
    case 1: return &EVENT_CHEST;
    case 2: return &EVENT_GIFT;
    case 3: return &EVENT_STAR;
    case 4: return &EVENT_BERRY;
    case 5: return &EVENT_TOOL;
    case 6: return &EVENT_MACHINE;
    case 7: return &EVENT_MAP;
    case 8: return &EVENT_KIT;
    default: return &EVENT_STAR;
  }
}

static uint16_t eventSpriteColor(uint8_t id) {
  switch (id) {
    case 1: return C565(0xb8,0x74,0x35);
    case 2: return C565(0xd7,0x4d,0x69);
    case 3: return UI_BAR_WARN;
    case 4: return C565(0x7a,0xb8,0x52);
    case 5: return C565(0x76,0x86,0x9e);
    case 6: return C565(0x67,0x7e,0xc7);
    case 7: return C565(0xd9,0xb7,0x74);
    case 8: return C565(0x66,0xa8,0xb4);
    default: return UI_BAR_WARN;
  }
}

void renderRandomEvent() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  gfx->fillRoundRect(56, 64, 354, 332, 20, UI_WHITE);
  gfx->drawRoundRect(56, 64, 354, 332, 20, UI_BAR_WARN);
  gfx->setTextColor(UI_BAR_WARN);
  uiDrawCenteredFit(extras.eventTitleKo(), CX, 88, 306, 3, 1);

  const uint8_t eid = extras.eventId();
  // Icon-only slot: title ends at 112; sprite stays in 130..182; body starts at 202.
  int propBob = ((millis() / 220) & 1) ? -2 : 2;
  drawUiSprite4bpp(eventSpriteFor(eid), CX - 24, 132 + propBob, 2);

  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(extras.eventTextKo(), CX, 202, 310, 2, 1);
  gfx->setTextColor(UI_TRACK);
  char reward[80]; extraRewardLabel(reward,sizeof(reward),extras.eventRewardKind(),extras.eventRewardId(),extras.eventRewardCount());
  uiDrawCenteredFit(reward,CX,242,280,1,1);

  const char *a = extras.eventChoiceKo(0);
  gfx->fillRoundRect(92,270,282,44,12,UI_BAR_OK);
  gfx->setTextColor(UI_WHITE); uiDrawCenteredFit(a,CX,282,250,2,1);

  gfx->flush();
}

// ---------- v3.23 adventure hub / exploration / boss ----------

static int careSlotDex(uint8_t slot) {
  if (slot >= CARE_SLOT_COUNT) return -1;
  int16_t d = -1;
  if (slot == careSlots.active()) d = pet.speciesId;
  else {
    const CareSnapshot *cs = careSlots.snapshot(slot);
    d = cs ? cs->speciesId : -1;
  }
  return creatureHasArt(d) ? d : -1;
}

static uint8_t careSnapshotLevel(const CareSnapshot &cs, uint32_t nowEpoch) {
  return careSummaryLevel(cs, nowEpoch);
}

static uint16_t careCalcStat(uint8_t base, uint8_t iv, uint8_t lvl, uint8_t tr) {
  return (uint16_t)base + lvl + (uint16_t)iv * lvl / 100 + tr;
}

static bool combatantFromCareSlot(uint8_t slot, Combatant &c, uint32_t nowEpoch, uint8_t capLvl) {
  if (slot >= CARE_SLOT_COUNT) return false;
  if (slot == careSlots.active()) {
    if (pet.isEgg() || !creatureHasArt(pet.speciesId)) return false;
    Pet tmp = pet;
    if (capLvl && tmp.level() > capLvl) {
      tmp.ageMinutes = (uint32_t)(capLvl - 1) * MINUTES_PER_LEVEL;
      tmp.levelMinutes = tmp.ageMinutes;
    }
    combatantFromPet(c, tmp);
    return true;
  }
  const CareSnapshot *ps = careSlots.snapshot(slot);
  if (!ps || !isCreatureId(ps->speciesId) || !creatureHasArt(ps->speciesId)) return false;
  const CareSnapshot &m = *ps;
  uint8_t lvl = careSnapshotLevel(m, nowEpoch);
  if (capLvl && lvl > capLvl) lvl = capLvl;
  uint8_t pers = personalityIdFor(m.speciesId, m.ivAtk, m.ivDef, m.ivSpe, m.ivHp);
  c = Combatant();
  c.dex = m.speciesId;
  c.level = lvl;
  c.maxHp = personalityApply(careCalcStat(creatureBaseHp(m.speciesId), m.ivHp, lvl, (uint8_t)(10 + m.trHp)), pers, PST_HP);
  c.hp = c.maxHp;
  c.base[SI_ATK] = personalityApply(careCalcStat(creatureBaseAtk(m.speciesId), m.ivAtk, lvl, m.trAtk), pers, PST_ATK);
  c.base[SI_DEF] = personalityApply(careCalcStat(creatureBaseDef(m.speciesId), m.ivDef, lvl, m.trDef), pers, PST_DEF);
  c.base[SI_SPA] = c.base[SI_ATK];
  c.base[SI_SPD] = c.base[SI_DEF];
  c.base[SI_SPE] = personalityApply(careCalcStat(creatureBaseSpe(m.speciesId), m.ivSpe, lvl, m.trSpe), pers, PST_SPE);
  memcpy(c.moves, m.moves, sizeof(c.moves));
  c.shiny = m.shiny != 0;
  // Combatant.name is a tiny nickname field. Never copy the localized species
  // name here: Korean UTF-8 can be cut mid-codepoint. Empty means display the
  // canonical species name from dex at render time.
  if (m.nick[0]) snprintf(c.name, sizeof(c.name), "%s", m.nick);
  else c.name[0] = 0;
  return true;
}

static uint8_t bossReadyCount() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < CARE_SLOT_COUNT; i++) if (careSlotDex(i) >= 1) n++;
  return n;
}

static int16_t pickBossDex(uint8_t type) {
  int16_t fallback = 0;
  for (int d = 1; d <= DEX_COUNT; d++) {
    if (DEX_TBL[d].type1 != type || !speciesHasArt(d)) continue;
    uint8_t rg = regionOfDex(d);
    if (rg < REGION_COUNT - 1 && !regionAvailable(rg)) continue;
    fallback = d;
    if (!dexHasEvolution(d) && random(4) == 0) return d;
  }
  return fallback ? fallback : pet.speciesId;
}

void startBossBattle() {
  btlLink = false; btlLinkHost = false;
  btlWild = false; btlWildDex = 0;
  if (pet.ceremony != CER_NONE) { sfxPlay(SFX_DENY); return; }
  // The boss now uses the same explicit roster selection as gyms. Nothing is
  // withdrawn from or reordered in party/box storage; battle uses copies.
  buildLocalSquad(0, 3, squadMask);
  if (btlSquadN != 3) { sfxPlay(SFX_DENY); return; }
  uint8_t maxLv = 1;
  for (uint8_t i = 0; i < btlSquadN; i++)
    if (btlSquad[i].level > maxLv) maxLv = btlSquad[i].level;
  btlSetCurrentWeather();
  btlApplyWeatherToPlayerSquad();
  btlYou = btlSquad[0];
  btlBossType = extras.bossType(pet);
  int16_t dex = pickBossDex(btlBossType);
  uint8_t lvl = EnemyBalance::bossLevel(maxLv);
  foeFromSpecies(btlFoe, dex, lvl, 20);
  // One large boss against three companions: sturdier than a normal foe but
  // not three full teams' worth of HP, so switching and type coverage matter.
  btlFoe.maxHp = (uint16_t)min<uint32_t>(65535UL, (uint32_t)btlFoe.maxHp * 165UL / 100UL);
  btlFoe.hp = btlFoe.maxHp;
  for (uint8_t i = 0; i < SI_COUNT; i++)
    btlFoe.base[i] = (uint16_t)min<uint32_t>(65535UL, (uint32_t)btlFoe.base[i] * 104UL / 100UL);
  extras.applyWeatherToCombatant(btlFoe, btlWeather);
  btlTrainer = -1; btlTower = false; btlBoss = true; btlRival = false; btlHard = true;
  btlBossPhase2 = false; btlRivalSpecial = RIVSPEC_NONE;
  btlFoeAt = 0; btlMsgCount = 0; btlOver = false; btlWon = false; btlMenu = 0;
  btlWinUntil = 0; btlSwapWho = -1;
  btlFaintUntil[0] = btlFaintUntil[1] = 0;
  btlEnterUntil[0] = btlEnterUntil[1] = 0;
  btlHpShown[0] = btlYou.maxHp; btlHpShown[1] = btlFoe.maxHp;
  btlSyncSprite(0, btlYou); btlSyncSprite(1, btlFoe);
  audioMusic(MUS_BATTLE);
  btlLungeUntil[0] = btlLungeUntil[1] = 0;
  btlHitUntil[0] = btlHitUntil[1] = 0;
  btlResetVisualFx();
  battleOpen = true; bossOpen = false;
}

struct AdventureButton {
  int x, y, w, h;

  bool contains(int16_t tapX, int16_t tapY) const {
    return tapX >= x && tapX < x + w && tapY >= y && tapY < y + h;
  }

  void draw(const char *label, uint16_t accent, bool enabled = true) const {
    uiGameButton(x, y, w, h, label, accent, enabled, 2);
  }
};

enum AdventureAction : uint8_t {
  ADVENTURE_WILD, ADVENTURE_EXPLORE, ADVENTURE_CHALLENGES
};

struct AdventureEntry {
  AdventureAction action;
  const char *label;
  const UiInfoSprite *icon;
  uint16_t accent;
};

static constexpr uint16_t ADVENTURE_ACCENT = C565(0x62, 0x8f, 0xdc);
static constexpr AdventureButton ADVENTURE_BACK = {128, 386, 210, 42};
static const AdventureEntry ADVENTURE_MAIN[] = {
  {ADVENTURE_WILD, "일반 배틀", &UI_INFO_HUB_WILD, UI_BAR_OK},
  {ADVENTURE_CHALLENGES, "도전 배틀", &UI_INFO_HUB_GYM, ADVENTURE_ACCENT},
  {ADVENTURE_EXPLORE, "탐험", nullptr, UI_BAR_OK}
};
static uint8_t adventureEntryCount() { return sizeof(ADVENTURE_MAIN)/sizeof(ADVENTURE_MAIN[0]); }

struct ChallengeRoute { uint8_t mode, region, trainer; bool hard; };
static ChallengeRoute nextChallenge();
static ChallengeRoute nextChallenge() {
  const uint32_t stage=(uint32_t)extras.challengeStage()+1;
  if(stage%5==0 && localRosterAvailable()>=3) return {PICK_BOSS,0,0,false};
  if(stage%3==0 && extras.rivalReady(pet) && localRosterAvailable()) return {PICK_RIVAL,0,0,false};
  for(uint8_t hard=0;hard<2;++hard)
    for(uint8_t region=0;region<GYM_REGIONS;++region)
      for(uint8_t trainer=0;trainer<TRAINER_COUNT;++trainer)
        if(!pet.hasBadge(region,trainer,hard!=0)) return {trainer,region,trainer,hard!=0};
  return {PICK_TOWER,0,0,false};
}
static void startUnifiedChallenge() {
  if (!localRosterAvailable() || pet.ceremony != CER_NONE) { sfxPlay(SFX_DENY); openBattleHub(); return; }
  ChallengeRoute c = nextChallenge();
  uint8_t cap = c.mode == PICK_BOSS || c.mode == PICK_RIVAL ? 3 :
                c.mode == PICK_TOWER ? TRAINER_TEAM_MAX : squadCapForRegion(c.region,c.trainer,c.hard);
  pickRegion = c.region; gymRegion = c.region; gymHard = c.hard;
  openLocalBattlePicker(c.mode, cap);
  pickHard = c.hard;
  pickUnifiedChallenge = true;
  squadMask = 0;  // wait for the player to choose and press Fight
}

static AdventureButton adventureEntryButton(uint8_t row);
static AdventureButton adventureEntryButton(uint8_t row) {
  return {62, 94 + 67 * row, 342, 56};
}

static void openBattleHub(bool challenges) {
  pickOpen = gymOpen = gymPick = bossOpen = towerOpen = rivalOpen = wildOpen = exploreOpen = lanOpen = false;
  menuOpen = false;
  battleHubOpen = true;
  (void)challenges; battleHubChallenges = false;
}

static void backBattleHub() {
  battleHubOpen = false; battleHubChallenges = false;
}

void renderBattleHub() {
  uiGamePageBase("모험", nullptr, ADVENTURE_ACCENT);
  const AdventureEntry *entries = ADVENTURE_MAIN;
  for (uint8_t i = 0; i < adventureEntryCount(); ++i) {
    const AdventureEntry &entry = entries[i];
    const AdventureButton card = adventureEntryButton(i);
    uiGameCard(card.x, card.y, card.w, card.h, entry.accent, false);
    if (entry.icon) drawInfoSprite(entry.icon, card.x + 16, card.y + 12);
    else drawUiSprite4bpp(&EVENT_MAP, card.x + 20, card.y + 16, 1);
    gfx->setTextColor(UI_INK);
    uiDrawLeftFit(entry.label, card.x + 58, card.y + 17, 176, 2, 1);

    char detail[48] = {};
    switch (entry.action) {
      case ADVENTURE_CHALLENGES: {
        ChallengeRoute c=nextChallenge();
        const char *kind=c.mode==PICK_BOSS?"보스":c.mode==PICK_RIVAL?"라이벌":c.mode==PICK_TOWER?"연전":"체육관";
        snprintf(detail,sizeof(detail),"%lu단계 %s",(unsigned long)extras.challengeStage()+1,kind);
        break;
      }
      case ADVENTURE_EXPLORE:
        if (extras.explorationReady())
          snprintf(detail, sizeof(detail), "보상 받기");
        else if (extras.explorationActive())
          snprintf(detail, sizeof(detail), "탐험 중");
        break;
      default:
        break;
    }
    gfx->setTextColor(UI_INK);
    uiDrawLeftFit(detail, card.x + 225, card.y + 21, 105, 1, 1);
  }
  gfx->setTextColor(UI_INK); char streak[64]; snprintf(streak,sizeof(streak),"현재 %u연승 · 최고 %u연승",extras.towerStreak(),extras.towerBest());
  uiDrawCenteredFit(streak,CX,325,290,1,1);
  ADVENTURE_BACK.draw("닫기", ADVENTURE_ACCENT);
  gfx->flush();
}

void battleHubTap(int16_t x, int16_t y) {
  if (ADVENTURE_BACK.contains(x, y)) {
    backBattleHub();
    sfxPlay(SFX_TAP);
    return;
  }
  const AdventureEntry *entries = ADVENTURE_MAIN;
  for (uint8_t i = 0; i < adventureEntryCount(); ++i) {
    if (!adventureEntryButton(i).contains(x, y)) continue;
    battleHubOpen = false;
    switch (entries[i].action) {
      case ADVENTURE_WILD:
        wildOpen = true;
        wildMode = 0;wildScopeMode=0;wildScope=-1;
        break;
      case ADVENTURE_EXPLORE:
        exploreOpen = true;
        exploreChoosingType = false;
        explorePage = 0;
        break;
      case ADVENTURE_CHALLENGES:
        startUnifiedChallenge();
        break;
    }
    sfxPlay(SFX_TAP);
    return;
  }
}

static bool wildScopeMatches(int16_t d){if(wildScope<0)return true;return isDigimonId(d)?DIGI_SPECIES[digimonIndex(d)].version==wildScope:regionOfDex(d)==wildScope;}
static uint16_t wildRemainingPokemon() {
  uint16_t n=0; for(int16_t d=1; d<=DEX_COUNT; d++) if(speciesHasArt(d) && !pet.isRegistered(d)) n++; return n;
}
static uint16_t wildRemainingDigimon() {
  uint16_t n=0; for(uint16_t d=0; d<DIGI_SPECIES_COUNT; d++) if(!pet.isDigiRegistered(d)) n++; return n;
}

enum WildRarityTier : uint8_t { WILD_COMMON=0, WILD_RARE=1, WILD_VERY_RARE=2 };
static uint8_t wildRarityForDex(int16_t dex) {
  if (isDigimonId(dex)) {
    uint8_t st = DIGI_SPECIES[digimonIndex(dex)].stage;
    if (st >= DIGI_ULTIMATE) return WILD_VERY_RARE;
    if (st >= DIGI_ADULT) return WILD_RARE;
    return WILD_COMMON;
  }
  if (dex < 1 || dex > DEX_COUNT) return WILD_COMMON;
  uint8_t r = DEX_TBL[dex].rarity;
  if (r == R_LEGENDARIO) return WILD_VERY_RARE;
  if (r == R_RARO || r == R_EVO) return WILD_RARE;
  return WILD_COMMON;
}
static const char *wildRarityName(uint8_t tier) {
  return tier == WILD_VERY_RARE ? "매우 희귀" : tier == WILD_RARE ? "희귀" : "일반";
}
static uint16_t wildRarityColor(uint8_t tier) {
  return tier == WILD_VERY_RARE ? C565(0xf2,0xb9,0x45)
       : tier == WILD_RARE ? C565(0x9c,0x72,0xe8) : UI_BAR_OK;
}
static int16_t pickWildUnregisteredTier(uint8_t mode, uint8_t tier) {
  int16_t chosen=0; uint32_t seen=0;
  if(mode==1){
    for(int16_t d=1; d<=DEX_COUNT; d++) if(speciesHasArt(d) && !pet.isRegistered(d) && wildScopeMatches(d) && wildRarityForDex(d)==tier){
      seen++; if(random((long)seen)==0) chosen=d;
    }
  } else if(mode==2){
    for(uint16_t d=0; d<DIGI_SPECIES_COUNT; d++) {
      int16_t id=makeDigimonId(d);
      if(!pet.isDigiRegistered(d) && wildScopeMatches(id) && wildRarityForDex(id)==tier){
        seen++; if(random((long)seen)==0) chosen=id;
      }
    }
  }
  return chosen;
}
static int16_t pickWildUnregistered(uint8_t mode) {
  // Fixed encounter tiers make rarity meaningful even if one catalog contains
  // far more high-stage species than another. Fallback order only matters when
  // the requested tier has no unregistered candidates left.
  uint8_t roll=(uint8_t)random(100);
  uint8_t wanted = roll < 72 ? WILD_COMMON : roll < 95 ? WILD_RARE : WILD_VERY_RARE;
  static const uint8_t order[3][3] = {
    {WILD_COMMON, WILD_RARE, WILD_VERY_RARE},
    {WILD_RARE, WILD_COMMON, WILD_VERY_RARE},
    {WILD_VERY_RARE, WILD_RARE, WILD_COMMON}
  };
  for(uint8_t i=0;i<3;i++){
    int16_t d=pickWildUnregisteredTier(mode,order[wanted][i]);
    if(isCreatureId(d)){ wildCandidateRarity=wildRarityForDex(d); return d; }
  }
  wildCandidateRarity=WILD_COMMON;
  return 0;
}
static uint8_t wildBattleBaseLevel() {
  return !pet.isEgg() && creatureHasArt(pet.speciesId) ? pet.level() : 1;
}
static uint8_t rollWildLevel(int16_t dex) {
  uint8_t tier = wildRarityForDex(dex), stageBonus = 0;
  wildCandidateBase = wildBattleBaseLevel();
  if (isDigimonId(dex)) {
    uint8_t st = DIGI_SPECIES[digimonIndex(dex)].stage;
    if (st >= DIGI_PERFECT) ++stageBonus;
    if (st >= DIGI_ULTIMATE) ++stageBonus;
  }
  return EnemyBalance::wildLevel(wildCandidateBase, tier, (int8_t)random(-2,4), stageBonus);
}

static uint8_t wildScopeCount(){return wildScopeMode==1?REGION_COUNT:DIGI_DEVICE_SLOT_COUNT+2;}
static int16_t wildScopeAt(uint8_t i){if(!i)return -1;if(wildScopeMode==1)return i-1;if(i>DIGI_DEVICE_SLOT_COUNT)return 0;return digimonVersionFromSlot(digimonMenuSlot(i-1));}
void renderWildEncounter() {
  if(wildScopeMode){chooseBase("야생 출현 범위");uint8_t total=wildScopeCount(),pages=(total+5)/6;for(uint8_t i=0;i<6;i++){uint8_t index=wildScopePage*6+i;if(index>=total)break;int16_t v=wildScopeAt(index);chooseRow(i,v<0?"전체":wildScopeMode==1?localizedRegionName(v):v==0?"공통·특수 진화":digimonDeviceUiLabel(v));}choosePager(wildScopePage,pages,347);chooseFoot("뒤로");gfx->flush();return;}

  uiGamePageBase("야생 대면", "미등록 종을 발견하고 배틀로 도감에 등록", C565(0x5b,0xa8,0x73));
  uint32_t now = millis();
  if(wildMode==0 || !isCreatureId(wildCandidate)){
    if (galleryPmd.loaded) galleryPmd.unload();
    wildRevealStarted = wildRevealUntil = 0;
    wildPresentedDex = -32768; wildPresentedMode = 0xFF; wildPresentedReveal = false;
    uint16_t p=wildRemainingPokemon(), d=wildRemainingDigimon();
    gfx->setTextColor(C565(0x7b,0x62,0xa8)); uiDrawCenteredFit("일반 72% · 희귀 23% · 매우 희귀 5%",CX,91,330,1,1);
    uiGameCard(72,118,322,92,UI_BAR_OK,true);
    gfx->setTextColor(UI_INK); uiDrawCenteredFit("야생 포켓몬 찾기",CX,140,270,3,2);
    char a[48]; snprintf(a,sizeof(a),"미등록 %u종",p); gfx->setTextColor(UI_INK); uiDrawCenteredFit(a,CX,181,200,1,1);
    uiGameCard(72,236,322,92,C565(0x66,0x7a,0xbf),true);
    gfx->setTextColor(UI_INK); uiDrawCenteredFit("야생 디지몬 찾기",CX,258,270,3,2);
    char b[64]; snprintf(b,sizeof(b),"미등록 %u종 · 승리 시 조그레스 소재",d); gfx->setTextColor(UI_INK); uiDrawCenteredFit(b,CX,299,280,1,1);
    if(!p&&!d){gfx->setTextColor(UI_BAR_OK);uiDrawCenteredFit("모든 야생 도감 등록 완료!",CX,350,290,2,1);}
    uiGameBackHint("모험으로");
    gfx->flush(); return;
  }

  bool digi=isDigimonId(wildCandidate);
  uint16_t rarityCol=wildRarityColor(wildCandidateRarity);
  bool revealing = wildRevealUntil && (int32_t)(wildRevealUntil - now) > 0;
  uint32_t revealAge = revealing ? now - wildRevealStarted : 9999UL;
  gfx->setTextColor(digi?C565(0x56,0x73,0xb8):UI_BAR_OK);
  uiDrawCenteredFit(revealing && revealAge < 420 ? "야생의 기척이 느껴진다…" :
                    (digi?"야생 디지몬이 나타났다!":"야생 포켓몬이 나타났다!"),CX,88,320,2,1);
  int chipW=uiTextWidth(wildRarityName(wildCandidateRarity),1)+30;
  gfx->fillRoundRect(CX-chipW/2,112,chipW,24,8,C565(0x18,0x20,0x2c));
  gfx->drawRoundRect(CX-chipW/2,112,chipW,24,8,rarityCol);
  gfx->setTextColor(rarityCol); uiDrawCenteredFit(wildRarityName(wildCandidateRarity),CX,119,chipW-12,1,1);

  bool silhouette = revealing && revealAge < 760UL;
  int bob = (revealing && revealAge < 420UL) ? (((now/70U)&1U)?-5:5) : 0;
  // Early reveal uses concentric scan rings and a small rustle. No extra image
  // assets or SD reads are needed, and the silhouette works for PMD and DGI.
  if (revealing) {
    int rr = 34 + (int)min<uint32_t>(82U, revealAge / 5U);
    gfx->drawCircle(CX, 220, rr, rarityCol);
    if (revealAge > 160) gfx->drawCircle(CX, 220, max(18, rr-24), lerp565(rarityCol,UI_WHITE,6,16));
    for(int i=0;i<6;i++){
      int sx=150+i*34+((i&1)?bob:-bob);
      gfx->drawLine(sx,302,sx+8,286,UI_BAR_OK);
      gfx->drawLine(sx+8,302,sx+15,284,UI_BAR_OK);
    }
  }

  if(digi){
    if (galleryPmd.loaded) galleryPmd.unload();
    drawDigiFrameCentered(digimonIndex(wildCandidate),digiMotionFrame(DIGI_MOTION_IDLE,now),CX+bob,252,2,false,silhouette,false);
  } else {
    if (!galleryPmd.loaded || galleryPmd.dex != wildCandidate) { galleryPmd.unload(); galleryPmd.load(wildCandidate, false); }
    if (galleryPmd.loaded && galleryPmd.has(PMD_IDLE)) drawPmdActM(galleryPmd, PMD_IDLE, CX+bob, 244, now, true, silhouette, 5);
    else { const uint8_t*t=thumbs.get(wildCandidate); if(t) drawThumb(t,CX-32+bob,146,4,silhouette); }
  }

  bool revealNames = !revealing || revealAge >= 620UL;
  gfx->setTextColor(revealNames ? UI_INK : UI_TRACK);
  uiDrawCenteredFit(revealNames ? creatureName(wildCandidate) : "???",CX,264,330,3,1);
  char lv[40]; snprintf(lv,sizeof(lv),"Lv.%u",wildCandidateLevel); gfx->setTextColor(UI_INK); uiDrawCenteredFit(revealNames?lv:"분석 중…",CX,302,120,2,1);
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(digi?"승리: 도감 + 조그레스 소재 등록":"승리: 새 도감 등록",CX,330,310,1,1);
  uiGameButton(115,356,236,48,revealing?"등장 중…":"대전 시작",rarityCol,!revealing,3);
  uiGameBackHint("뒤로");

  // Animated wild previews redraw the full Canvas but normally transfer only
  // the moving middle band. A full transfer is forced on entry and when the
  // reveal finishes so static button/text state can never become stale.
  bool fullPresent = wildPresentedDex != wildCandidate || wildPresentedMode != wildMode ||
                     wildPresentedReveal != revealing;
  wildPresentedDex = wildCandidate; wildPresentedMode = wildMode; wildPresentedReveal = revealing;
  if (fullPresent) gfx->flush(); else canvasPresentBand(82, 326);
}

void wildEncounterTap(int16_t x,int16_t y){
  if(wildScopeMode){if(y>=391){wildScopeMode=0;return;}int pg=choosePageTap(x,y,347,wildScopePage,(wildScopeCount()+5)/6);if(pg>=0){wildScopePage=pg;return;}int row=chooseRowAt(x,y,6);if(row<0)return;uint8_t ord=wildScopePage*6+row;if(ord>=wildScopeCount())return;wildScope=wildScopeAt(ord);uint8_t mode=wildScopeMode;int16_t d=pickWildUnregistered(mode);if(!isCreatureId(d)){sfxPlay(SFX_DENY);return;}wildScopeMode=0;wildMode=mode;wildCandidate=d;wildCandidateLevel=rollWildLevel(d);wildRevealStarted=millis();wildRevealUntil=wildRevealStarted+1250UL;wildPresentedDex=-32768;if(wildCandidateRarity){ sfxPlay(SFX_DISCOVER);feedbackPulse(55); }else sfxPlay(SFX_TAP);return;}
  if(wildMode==0 || !isCreatureId(wildCandidate)){
    if(x>=72&&x<=394&&y>=118&&y<=210){if(!wildRemainingPokemon()){sfxPlay(SFX_DENY);return;}wildScopeMode=1;wildScopePage=0;sfxPlay(SFX_TAP);return;}
    if(x>=72&&x<=394&&y>=236&&y<=328){if(!wildRemainingDigimon()){sfxPlay(SFX_DENY);return;}wildScopeMode=2;wildScopePage=0;sfxPlay(SFX_TAP);return;}
    if(y>390){galleryPmd.unload();wildOpen=false;openBattleHub();sfxPlay(SFX_TAP);}return;
  }
  if(x>=115&&x<=351&&y>=356&&y<=404){
    if(wildRevealUntil && (int32_t)(wildRevealUntil-millis())>0){sfxPlay(SFX_DENY);return;}
    if(!localRosterAvailable()){sfxPlay(SFX_DENY);return;}
    if (!pet.isEgg() && creatureHasArt(pet.speciesId)) {
      squadMask = 1ULL << careSlots.active();
      startWildBattle(wildCandidate,wildCandidateLevel);
    } else openLocalBattlePicker(PICK_WILD,3);
    sfxPlay(SFX_TAP);return;
  }
  if(y>408){galleryPmd.unload();wildMode=0;wildCandidate=0;wildCandidateRarity=0;wildRevealUntil=0;wildPresentedDex=-32768;sfxPlay(SFX_TAP);}
}

void startWildBattle(int16_t dex,uint8_t lvl){
  btlLink = false; btlLinkHost = false;
  if(!isCreatureId(dex)||pet.ceremony!=CER_NONE)return;
  wildCandidateRarity=wildRarityForDex(dex);
  buildLocalSquad(0,3,squadMask); if(!btlSquadN)return;
  // Preserve the encounter's rarity/random offset but use the actual selected roster level.
  uint8_t base=1;
  for (uint8_t i=0;i<btlSquadN;++i) base=max<uint8_t>(base,btlSquad[i].level);
  lvl=EnemyBalance::rebaseWild(lvl,wildCandidateBase,base,wildCandidateRarity);
  btlSetCurrentWeather(); btlApplyWeatherToPlayerSquad();
  btlTower=false;btlBoss=false;btlRival=false;btlBossPhase2=false;btlRivalSpecial=RIVSPEC_NONE;btlTrainer=-1;
  btlWild=true;btlWildDex=dex;btlHard=(lvl>=110&&wildCandidateRarity==2);btlFoeAt=0;btlFoeSquadN=0;
  foeFromSpecies(btlFoe,dex,lvl,12); extras.applyWeatherToCombatant(btlFoe,btlWeather);
  btlMsgCount=0;btlOver=false;btlWon=false;btlMenu=0;btlWinUntil=0;btlSwapWho=-1;
  btlFaintUntil[0]=btlFaintUntil[1]=0;btlEnterUntil[0]=btlEnterUntil[1]=0;
  btlHpShown[0]=btlYou.maxHp;btlHpShown[1]=btlFoe.maxHp;
  galleryPmd.unload();
  btlSyncSprite(0,btlYou);btlSyncSprite(1,btlFoe);audioMusic(MUS_BATTLE);
  btlLungeUntil[0]=btlLungeUntil[1]=0;btlHitUntil[0]=btlHitUntil[1]=0;
  btlResetVisualFx();
  battleOpen=true;wildOpen=false;
}

static constexpr AdventureButton EXPLORE_COLLECT = {119, 204, 228, 43};

static void backExplore() {
  exploreChoosingType=false; exploreOpen=false; openBattleHub();
}

static AdventureButton exploreRegionButton(uint8_t row);
static AdventureButton exploreRegionButton(uint8_t row) { return {62,94+67*row,342,56}; }
static void renderExploreTypes() {
  uiGamePageBase("탐험 지역",nullptr,UI_BAR_OK);
  static const char *const labels[]={"숲 · 15분", "동굴 · 30분", "유적 · 60분"};
  for(uint8_t i=0;i<3;++i) exploreRegionButton(i).draw(labels[i],UI_BAR_OK);
  gfx->setTextColor(UI_INK); uiDrawCenteredFit("경험치사탕 1~3개 + 추가 보상 기회",CX,326,310,1,1);
  ADVENTURE_BACK.draw("모험으로",UI_BAR_OK); gfx->flush();
}
void renderExplore() {
  if (!extras.explorationReady() && !extras.explorationActive() && isCreatureId(pet.speciesId)) {renderExploreTypes();return;}
  uiGamePageBase("탐험",nullptr,UI_BAR_OK);
  uiGameCard(62,86,342,200,UI_BAR_OK,false); gfx->setTextColor(UI_INK);
  char detail[96];
  if(extras.explorationReady()) {
    extraRewardLabel(detail,sizeof(detail),extras.explorationRewardKind(),extras.explorationRewardId(),extras.explorationRewardCount());
    uiDrawCenteredFit(detail,CX,125,290,2,1);
    if(extras.explorationRewardKind()!=REWARD_ITEM || extras.explorationRewardId()!=XITEM_EXP) {
      snprintf(detail,sizeof(detail),"경험치사탕 +%u",1+extras.explorationType());
      uiDrawCenteredFit(detail,CX,158,290,1,1);
    }
    EXPLORE_COLLECT.draw("보상 받기",UI_BAR_OK);
  } else if(extras.explorationActive()) {
    snprintf(detail,sizeof(detail),"%s 탐험 · 약 %u분 남음",extras.explorationRegionKo(extras.explorationType()),extras.explorationMinutesLeft(pet));
    uiDrawCenteredFit(detail,CX,146,296,2,1);
    uiDrawCenteredFit("다른 육성을 계속할 수 있어요",CX,205,290,1,1);
  } else uiDrawCenteredFit("부화 후 탐험할 수 있어요",CX,146,296,2,1);
  ADVENTURE_BACK.draw("모험으로",UI_BAR_OK); gfx->flush();
}
void exploreTap(int16_t x,int16_t y) {
  if(ADVENTURE_BACK.contains(x,y)) {backExplore();sfxPlay(SFX_TAP);return;}
  extras.updateExploration(pet);
  if(extras.explorationReady()) {
    if(EXPLORE_COLLECT.contains(x,y)) sfxPlay(extras.claimExploration(pet)?SFX_MEDAL:SFX_DENY);
    return;
  }
  if(extras.explorationActive()) return;
  for(uint8_t i=0;i<3;++i) if(exploreRegionButton(i).contains(x,y)) {
    bool ok=extras.startExploration(i,pet); sfxPlay(ok?SFX_TAP:SFX_DENY);
    if(ok) {exploreOpen=false;exploreChoosingType=false;battleHubOpen=false;}
    return;
  }
}

void renderBoss() {
  uint8_t t=extras.bossType(pet);
  uint8_t available=localRosterAvailable();
  uiGamePageBase("3마리 타입 보스", nullptr, typeColor(t));
  drawInfoSprite(&UI_INFO_HUB_BOSS,110,48);
  gfx->fillRoundRect(72,96,322,92,18,lerp565(typeColor(t),UI_WHITE,6,8)); gfx->drawRoundRect(72,96,322,92,18,typeColor(t));
  if(t<TYPE_COUNT)drawInfoSprite(UI_INFO_TYPES[t],CX-9,91);
  char bn[48]; snprintf(bn,sizeof(bn),"오늘의 보스: %s",localizedTypeName(t)); gfx->setTextColor(typeColor(t)); uiDrawCenteredFit(bn,CX,118,300,3,1);
  gfx->setTextColor(UI_INK); const char* done=extras.bossDefeated(t)?"오늘 타입은 격파 기록 있음":"첫 격파는 타입 기술머신 확정"; uiDrawCenteredFit(done,CX,154,300,1,1);
  char bp[96];snprintf(bp,sizeof(bp),"HP 50%%↓ 2페이즈: %s",bossPhaseEffectKo(t));gfx->setTextColor(UI_BAR_BAD);uiDrawCenteredFit(bp,CX,174,300,1,1);
  char bw[48];snprintf(bw,sizeof(bw),"현재 날씨: %s",extras.weatherNameKo(extras.weatherId(pet)));drawWeatherText(extras.weatherId(pet),bw,CX,194,UI_INK);
  gfx->fillRoundRect(72,214,322,62,12,UI_WHITE);gfx->drawRoundRect(72,214,322,62,12,UI_INK);
  char pool[64];snprintf(pool,sizeof(pool),"육성·파티·박스에서 선택 가능: %u마리",available);gfx->setTextColor(UI_INK);uiDrawCenteredFit(pool,CX,226,300,2,1);
  gfx->setTextColor(UI_INK);uiSetTextSize(1);uiSetCursor(CX-uiTextHalfWidth("도전을 누른 뒤 출전할 3마리를 고르세요",1),254);gfx->print("도전을 누른 뒤 출전할 3마리를 고르세요");
  gfx->fillRoundRect(104,302,258,62,16,available>=3?UI_BAR_BAD:UI_TRACK);gfx->setTextColor(UI_WHITE);uiSetTextSize(3);const char* go=available>=3?"멤버 선택":"3마리 필요";uiSetCursor(CX-uiTextHalfWidth(go,3),321);gfx->print(go);
  gfx->setTextColor(UI_INK);uiSetTextSize(2);uiSetCursor(CX-uiTextHalfWidth("뒤로",2),405);gfx->print("뒤로");gfx->flush();
}

void bossTap(int16_t x,int16_t y){
  if(x>=104&&x<=362&&y>=302&&y<=364){
    uint8_t available=localRosterAvailable();
    if(available<3){sfxPlay(SFX_DENY);return;}
    openLocalBattlePicker(PICK_BOSS,3);
    sfxPlay(SFX_TAP);return;
  }
  if (y > 390) { bossOpen = false; openBattleHub(true); }
}

void startTowerBattle() {
  btlWild = false; btlWildDex = 0;
  if (pet.ceremony != CER_NONE) { sfxPlay(SFX_DENY); return; }
  buildLocalSquad(0,TRAINER_TEAM_MAX,squadMask);if(!btlSquadN){sfxPlay(SFX_DENY);return;}
  int16_t dex = 0;
  for (int tries = 0; tries < 160; tries++) {
    int16_t d = (int16_t)random(1, DEX_COUNT + 1);
    if (!speciesHasArt(d)) continue;
    uint8_t rg = regionOfDex(d);
    if (rg < REGION_COUNT - 1 && !regionAvailable(rg)) continue;
    dex = d; break;
  }
  if (!dex || isDigimonId(btlSquad[0].dex)) {
    if(isDigimonId(btlSquad[0].dex))dex=makeDigimonId((uint16_t)random(DIGI_SPECIES_COUNT));
    else dex=btlSquad[0].dex;
  }
  uint16_t highest=1;for(uint8_t i=0;i<btlSquadN;++i)highest=max<uint16_t>(highest,btlSquad[i].level);
  uint8_t lvl = EnemyBalance::towerLevel((uint8_t)highest, extras.towerStreak());
  startBattle(dex, (uint8_t)lvl);
  if (!battleOpen) return;
  // render() gives towerOpen priority over battleOpen. Leaving this true meant
  // the battle DID start internally but the tower hub stayed painted on top,
  // while taps were already routed to battleTap(). Close the hub only after a
  // successful battle start so failures still leave the player on the tower.
  towerOpen = false;
  for (uint8_t i = 0; i < btlSquadN; i++) extras.applyTowerBuffs(btlSquad[i]);
  btlYou = btlSquad[btlSquadAt];
  btlHpShown[0] = btlYou.maxHp;
  btlTrainer = -1;
  btlTower = true;
  btlBoss = false;
  btlRival = false;
  btlHard = extras.towerStreak() >= 8 || lvl > 110;
}

void renderTower() {
  uiGamePageBase("배틀 타워", nullptr, C565(0x72,0x68,0xc9));
  char cur[48], best[48];
  snprintf(cur, sizeof(cur), "현재 %u연승", extras.towerStreak());
  snprintf(best, sizeof(best), "최고 %u연승", extras.towerBest());
  gfx->setTextColor(UI_BAR_BAD); uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(cur, 3), 92); gfx->print(cur);
  gfx->setTextColor(UI_INK); uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(best, 2), 128); gfx->print(best);

  if (extras.towerBuffPending()) {
    gfx->setTextColor(UI_BAR_WARN); uiSetTextSize(2);
    uiSetCursor(CX-uiTextHalfWidth("승리 보너스 1개를 선택하세요",2),162); gfx->print("승리 보너스 1개를 선택하세요");
    for (uint8_t i=0;i<3;i++) {
      uint8_t id=extras.towerBuffChoice(i); int y=198+i*58;
      gfx->fillRoundRect(76,y,314,50,13,lerp565(typeColor((id*3)%TYPE_COUNT),UI_WHITE,7,8));
      gfx->drawRoundRect(76,y,314,50,13,UI_INK);
      drawTowerBuffIcon(id,88,y+12);
      gfx->setTextColor(UI_INK);uiDrawLeftFit(extras.towerBuffNameKo(id),122,y+6,250,2,1);
      char ef[64];snprintf(ef,sizeof(ef),"%s  Lv.%u",extras.towerBuffEffectKo(id),extras.towerBuffLevel(id));
      gfx->setTextColor(UI_INK);uiSetTextSize(1);uiSetCursor(122,y+29);gfx->print(ef);
    }
  } else {
    gfx->setTextColor(UI_INK); uiSetTextSize(1);
    uiSetCursor(CX-uiTextHalfWidth("연승 중 선택한 강화는 패배할 때까지 유지",1),160); gfx->print("연승 중 선택한 강화는 패배할 때까지 유지");
    static const char *const K[5]={"공","방","속","체","균"};
    for(uint8_t i=0;i<TBUFF_COUNT;i++){
      int x=72+i*65; char b[12];snprintf(b,sizeof(b),"%s%u",K[i],extras.towerBuffLevel(i));
      gfx->fillRoundRect(x,190,56,34,9,UI_WHITE);gfx->drawRoundRect(x,190,56,34,9,UI_TRACK);
      drawTowerBuffIcon(i,x+3,195);
      gfx->setTextColor(UI_INK);uiDrawLeftFit(b,x+29,201,25,1,1);
    }
    gfx->fillRoundRect(96, 266, 274, 68, 16, UI_BAR_BAD);
    gfx->drawRoundRect(96, 266, 274, 68, 16, UI_INK);
    gfx->setTextColor(UI_WHITE); uiSetTextSize(3);
    const char *go = extras.towerStreak() ? "다음 층 도전" : "도전 시작";
    uiSetCursor(CX - uiTextHalfWidth(go, 3), 288); gfx->print(go);
    gfx->setTextColor(UI_INK);uiSetTextSize(1);
    uiSetCursor(CX-uiTextHalfWidth("3연승 아이템 · 5연승 타입 기술머신",1),350);gfx->print("3연승 아이템 · 5연승 타입 기술머신");
  }
  gfx->setTextColor(UI_INK); uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth("뒤로", 2), 402); gfx->print("뒤로");
  gfx->flush();
}

void towerTap(int16_t x, int16_t y) {
  if (extras.towerBuffPending()) {
    if (x>=76 && x<=390) for(uint8_t i=0;i<3;i++){int ry=198+i*58;if(y>=ry&&y<=ry+50){if(extras.chooseTowerBuff(i))sfxPlay(SFX_MEDAL);else sfxPlay(SFX_DENY);return;}}
  } else if (x >= 96 && x <= 370 && y >= 266 && y <= 334) {
    if(!localRosterAvailable()){sfxPlay(SFX_DENY);return;}
    sfxPlay(SFX_TAP); openLocalBattlePicker(PICK_TOWER,TRAINER_TEAM_MAX); return;
  }
  if (y > 382) { towerOpen = false; openBattleHub(true); sfxPlay(SFX_TAP); }
}

// ---------- v3.24 persistent rival ----------

static int16_t rivalDexFor(uint8_t slot, uint8_t stage) {
  static const int16_t LINE[3][3] = { {1,2,3}, {4,5,6}, {7,8,9} };
  uint8_t tier = stage >= 6 ? 2 : (stage >= 3 ? 1 : 0);
  if (slot >= 3) slot = 0;
  int16_t d = LINE[slot][tier];
  if (d >= 1 && d <= DEX_COUNT && speciesHasArt(d)) return d;
  // Defensive fallback for sprite packs that omit one species.
  for (int i=0;i<DEX_COUNT;i++) {
    int16_t q = (int16_t)(1 + ((d + i - 1) % DEX_COUNT));
    if (speciesHasArt(q)) return q;
  }
  return pet.speciesId;
}

void startRivalBattle() {
  btlLink = false; btlLinkHost = false;
  btlWild = false; btlWildDex = 0;
  if (!extras.rivalReady(pet) || pet.ceremony != CER_NONE) { sfxPlay(SFX_DENY); return; }
  if (extras.rivalHasSpecial() && extras.rivalSpecial() != RIVSPEC_TREASURE_RACE) { sfxPlay(SFX_DENY); return; }
  buildLocalSquad(0,3,squadMask);
  if(!btlSquadN){sfxPlay(SFX_DENY);return;}
  uint8_t maxLv=1;
  for(uint8_t i=0;i<btlSquadN;i++) if(btlSquad[i].level>maxLv)maxLv=btlSquad[i].level;
  btlSetCurrentWeather();
  btlApplyWeatherToPlayerSquad();
  btlYou=btlSquad[0];
  uint8_t stage=extras.rivalStage(pet);
  uint8_t foeN=btlSquadN>3?3:btlSquadN;
  btlFoeSquadN=0; btlFoeAt=0;
  uint8_t iv=(uint8_t)min<int>(24,12+stage);
  for(uint8_t i=0;i<foeN;i++){
    foeFromSpecies(btlFoeSquad[btlFoeSquadN],rivalDexFor(i,stage),EnemyBalance::rivalLevel(maxLv,stage,i),iv);
    extras.applyWeatherToCombatant(btlFoeSquad[btlFoeSquadN], btlWeather);
    btlFoeSquadN++;
  }
  btlFoe=btlFoeSquad[0];
  btlTrainer=-1; btlTower=false; btlBoss=false; btlRival=true; btlHard=stage>=5 || btlFoe.level>110;
  btlBossPhase2=false; btlRivalSpecial=extras.rivalSpecial();
  btlMsgCount=0;btlOver=false;btlWon=false;btlMenu=0;btlWinUntil=0;btlSwapWho=-1;
  btlFaintUntil[0]=btlFaintUntil[1]=0;btlEnterUntil[0]=btlEnterUntil[1]=0;
  btlHpShown[0]=btlYou.maxHp;btlHpShown[1]=btlFoe.maxHp;
  btlSyncSprite(0,btlYou);btlSyncSprite(1,btlFoe);
  audioMusic(MUS_BATTLE);btlLungeUntil[0]=btlLungeUntil[1]=0;btlHitUntil[0]=btlHitUntil[1]=0;
  btlResetVisualFx();
  battleOpen=true;rivalOpen=false;
}

void renderRival() {
  extras.ensureRivalSpecial(pet);
  uint8_t stage=extras.rivalStage(pet); uint8_t ready=bossReadyCount(); uint16_t wait=extras.rivalMinutesLeft(pet);
  uiGamePageBase("라이벌 트레이너", nullptr, C565(0x65,0x7c,0xc5));
  gfx->fillRoundRect(72,84,322,86,18,C565(0xe8,0xee,0xff));gfx->drawRoundRect(72,84,322,86,18,C565(0x65,0x7c,0xc5));
  drawInfoSprite(&UI_INFO_HUB_RIVAL,86,97);
  gfx->setTextColor(C565(0x45,0x5e,0xb0));uiDrawLeftFit(extras.rivalNameKo(),128,98,246,3,1);
  char rec[72];snprintf(rec,sizeof(rec),"내 기록 %u승 %u패 · 성장 단계 %u",extras.rivalWins(),extras.rivalLosses(),stage+1);
  gfx->setTextColor(UI_INK);uiSetTextSize(1);uiSetCursor(92,142);gfx->print(rec);
  char wl[48];snprintf(wl,sizeof(wl),"날씨: %s",extras.weatherNameKo(extras.weatherId(pet)));drawWeatherText(extras.weatherId(pet),wl,CX,158,UI_INK);

  if (extras.rivalHasSpecial() && !wait) {
    uint8_t sp=extras.rivalSpecial();
    gfx->fillRoundRect(70,188,326,150,18,C565(0xff,0xf5,0xd9));gfx->drawRoundRect(70,188,326,150,18,UI_BAR_WARN);
    const char *ttl=extras.rivalSpecialTitleKo();gfx->setTextColor(UI_BAR_WARN);uiDrawCenteredFit(ttl,CX,202,300,3,1);
    const char *tx=extras.rivalSpecialTextKo();gfx->setTextColor(UI_INK);uiDrawCenteredFit(tx,CX,246,300,1,1);
    if (sp==RIVSPEC_TRADE) {
      char tr[96];snprintf(tr,sizeof(tr),"내 %s TM 1개 → %s TM 1개",localizedTypeName(extras.rivalTradeWantType()),localizedTypeName(extras.rivalTradeGiveType()));
      gfx->setTextColor(UI_INK);uiDrawCenteredFit(tr,CX,270,300,1,1);
      char own[48];snprintf(own,sizeof(own),"보유 %u개",extras.tmCount(extras.rivalTradeWantType()));gfx->setTextColor(UI_INK);uiSetCursor(CX-uiTextHalfWidth(own,1),288);gfx->print(own);
    } else if (sp==RIVSPEC_TREASURE_RACE) {
      gfx->setTextColor(UI_BAR_OK);uiSetTextSize(1);uiSetCursor(CX-uiTextHalfWidth("승리하면 지도 조각 +1 추가 보상",1),274);gfx->print("승리하면 지도 조각 +1 추가 보상");
    }
    gfx->fillRoundRect(92,350,190,48,13,sp==RIVSPEC_TRADE&&extras.tmCount(extras.rivalTradeWantType())==0?UI_TRACK:UI_BAR_OK);
    gfx->setTextColor(UI_WHITE);uiSetTextSize(2);const char *ok=sp==RIVSPEC_GIFT?"선물 받기":sp==RIVSPEC_TRADE?"교환하기":"경쟁 시작";uiSetCursor(187-uiTextHalfWidth(ok,2),362);gfx->print(ok);
    gfx->fillRoundRect(292,350,82,48,13,UI_TRACK);gfx->setTextColor(UI_WHITE);uiSetTextSize(1);uiSetCursor(333-uiTextHalfWidth("나중에",1),366);gfx->print("나중에");
  } else {
    gfx->setTextColor(UI_INK);uiSetTextSize(1);uiSetCursor(78,188);gfx->print("예상 라이벌 팀");
    for(uint8_t i=0;i<3;i++){
      int x=70+i*110;int d=rivalDexFor(i,stage);uint16_t col=typeColor(DEX_TBL[d].type1);
      gfx->fillRoundRect(x,206,96,58,12,UI_WHITE);gfx->drawRoundRect(x,206,96,58,12,col);
      gfx->setTextColor(RGB565_BLACK);uiSetTextSize(1);uiSetCursor(x+8,218);gfx->print(localizedSpeciesName(d));
      char sl[16];snprintf(sl,sizeof(sl),"내 슬롯 %u",i+1);gfx->setTextColor(UI_INK);uiSetCursor(x+8,240);gfx->print(sl);
    }
    bool can=ready>0 && !wait;
    gfx->fillRoundRect(104,294,258,62,16,can?C565(0x5e,0x76,0xc8):UI_TRACK);gfx->setTextColor(UI_WHITE);uiSetTextSize(3);
    char go[48]; if(wait)snprintf(go,sizeof(go),"약 %u분 후 재대결",wait); else snprintf(go,sizeof(go),"라이벌 도전");
    uiDrawCenteredFit(go,CX,313,230,3,1);
    gfx->setTextColor(UI_INK);uiSetTextSize(1);const char *tip=ready>=3?"도전 후 출전 멤버를 선택합니다":"준비된 멤버 중 출전 멤버를 선택합니다";
    uiDrawCenteredFit(tip,CX,368,300,1,1);
  }
  gfx->setTextColor(UI_INK);uiSetTextSize(2);uiSetCursor(CX-uiTextHalfWidth("뒤로",2),410);gfx->print("뒤로");gfx->flush();
}

void rivalTap(int16_t x,int16_t y){
  extras.ensureRivalSpecial(pet);
  if(extras.rivalHasSpecial() && extras.rivalReady(pet)){
    if(x>=92&&x<=282&&y>=350&&y<=398){
      uint8_t sp=extras.rivalSpecial();
      bool ok=false;
      if(sp==RIVSPEC_GIFT)ok=extras.claimRivalGift();
      else if(sp==RIVSPEC_TRADE)ok=extras.acceptRivalTrade();
      else if(sp==RIVSPEC_TREASURE_RACE){if(!localRosterAvailable()){sfxPlay(SFX_DENY);return;}sfxPlay(SFX_TAP);openLocalBattlePicker(PICK_RIVAL,3);return;}
      sfxPlay(ok?SFX_MEDAL:SFX_DENY);return;
    }
    if(x>=292&&x<=374&&y>=350&&y<=398){extras.dismissRivalSpecial();sfxPlay(SFX_TAP);return;}
  } else if(x>=104&&x<=362&&y>=294&&y<=356){
    if(extras.rivalReady(pet)&&bossReadyCount()>0&&localRosterAvailable()){sfxPlay(SFX_TAP);openLocalBattlePicker(PICK_RIVAL,3);}else sfxPlay(SFX_DENY);return;
  }
  if (y > 398) { rivalOpen = false; openBattleHub(true); sfxPlay(SFX_TAP); }
}

// ---------- Digital Monster COLOR companion ----------
// DGI1 has three frames. DGI2 adds fifteen 48x48 animation frames while this
// streaming loader keeps RAM use to one frame. Both older DGI1 sizes remain.
static const uint8_t DIGI_FRAME_MAX = 48;
static uint16_t digiPixels[DIGI_FRAME_MAX * DIGI_FRAME_MAX];
static uint8_t digiSpriteW = 0, digiSpriteH = 0;
static int16_t digiLoaded = -1;
static int8_t digiLoadedFrame = -1;
static uint8_t digiFrameCount = 0;
static bool digiAnimated = false;
static uint16_t digiTransparent = 0;

// v3.99.0 algorithmic Digimon Shiny palette. DGI packs do not ship alternate
// art, so rare variants are generated from the existing RGB565 pixels at draw
// time. Near-black outlines and near-white highlights are preserved; saturated
// colors rotate between RGB channels, while neutral midtones receive a subtle
// warm/cool tint so mostly metallic Digimon still look visibly different.
// The mapping is deterministic per species and requires no extra SD storage.
static uint16_t digiShinyColor565(uint16_t c,uint16_t spriteId){
  uint8_t r5=(uint8_t)((c>>11)&31),g6=(uint8_t)((c>>5)&63),b5=(uint8_t)(c&31);
  uint8_t r6=(uint8_t)((r5<<1)|(r5>>4));
  uint8_t b6=(uint8_t)((b5<<1)|(b5>>4));
  uint8_t hi=max(r6,max(g6,b6)),lo=min(r6,min(g6,b6));
  if(hi<=8||lo>=55)return c; // keep ink/outline and bright white details stable
  bool alt=((spriteId^(spriteId>>3))&1)!=0;
  uint8_t nr,ng,nb;
  if((uint8_t)(hi-lo)<6){
    // Grey/metal midtones would not change under a pure hue rotation.
    if(!alt){nr=(uint8_t)min(63,(int)r6+10);ng=(uint8_t)min(63,(int)g6+4);nb=b6>4?(uint8_t)(b6-4):0;}
    else{nr=r6>4?(uint8_t)(r6-4):0;ng=(uint8_t)min(63,(int)g6+5);nb=(uint8_t)min(63,(int)b6+10);}
  }else if(!alt){
    nr=g6;ng=b6;nb=r6;
  }else{
    nr=b6;ng=r6;nb=g6;
  }
  nr=(uint8_t)min(63,(int)nr+2);
  ng=(uint8_t)min(63,(int)ng+2);
  nb=(uint8_t)min(63,(int)nb+2);
  return (uint16_t)(((uint16_t)(nr>>1)<<11)|((uint16_t)ng<<5)|(uint16_t)(nb>>1));
}
// Three bounded PSRAM entries: home and both battle actors. When PSRAM
// allocation fails, use the existing single-frame buffer without crashing.
struct DigiSpriteCacheEntry {
  int16_t id=-1;
  uint32_t used=0,retryAt=0;
  bool valid=false;
  DigiSpriteHeader header;
  uint8_t *data=nullptr;
};
static DigiSpriteCacheEntry digiCache[3];
static uint32_t digiCacheUse=0;
static DigiSpriteCacheEntry &digiCacheFor(uint16_t id);
static DigiSpriteCacheEntry &digiCacheFor(uint16_t id){
  for(auto &e:digiCache)if(e.id==(int16_t)id){e.used=++digiCacheUse;return e;}
  DigiSpriteCacheEntry *e=&digiCache[0];
  for(auto &x:digiCache)if(x.id<0 || (e->id>=0 && x.used<e->used))e=&x;
  free(e->data);e->data=nullptr;e->id=id;e->used=++digiCacheUse;e->valid=false;e->retryAt=millis();return *e;
}
static bool loadDigiSprite(uint16_t id,uint8_t wantedFrame) {
  if(id>=DIGI_SPECIES_COUNT)return false;
  if (digiLoaded == id && digiLoadedFrame == wantedFrame) return true;
  digiLoaded=-1;digiSpriteW=digiSpriteH=digiFrameCount=0;
  auto &e=digiCacheFor(id);
  uint32_t now=millis();
  if(!e.valid && (int32_t)(now-e.retryAt)<0)return false;
  if(!e.valid || !e.data){
    // Failed or missing files are retried at most once per five seconds.
    e.valid=false;e.retryAt=now+5000UL;
    char path[32];snprintf(path,sizeof(path),"/digimon/d%03u.dgi",id);
    File f=SD_MMC.open(path,FILE_READ);
    if(!f)return false;
    uint8_t h[11];size_t n=f.read(h,sizeof(h));
    const auto &species=DIGI_SPECIES[id];
    if(!parseDigiSpriteHeader(h,n,f.size(),id,species.version,species.stage,e.header)){f.close();return false;}
    size_t bytes=e.header.frameBytes();size_t total=bytes*e.header.frames;
    if(!f.seek(e.header.offset)){f.close();return false;}
    e.data=(uint8_t*)ps_malloc(total);
    if(e.data && f.read(e.data,total)!=total){free(e.data);e.data=nullptr;f.close();return false;}
    if(!e.data){
      uint8_t frame=digiResolveFrame(wantedFrame,e.header.frames);
      if(!f.seek(e.header.offset+frame*bytes)||f.read((uint8_t*)digiPixels,bytes)!=bytes){f.close();return false;}
    }
    f.close();e.valid=true;
  }
  const auto &h=e.header;
  if(e.data)memcpy(digiPixels,e.data+digiResolveFrame(wantedFrame,h.frames)*h.frameBytes(),h.frameBytes());
  digiSpriteW=h.w;digiSpriteH=h.h;digiFrameCount=h.frames;digiAnimated=h.frames==15;
  digiTransparent=h.transparent;digiLoaded=id;digiLoadedFrame=wantedFrame;return true;
}
static void drawDigiMissingGlyph(int centerX,int groundY,int scale,bool label){
  // Shared no-sprite fallback used by profile, battle, ceremony and evolution.
  // Missing/invalid SD art must never turn a Digimon into an invisible actor.
  int sc=scale>0?scale:2;
  int w=28*sc,h=30*sc,x=centerX-w/2,y=groundY-h;
  gfx->fillRoundRect(x,y,w,h,6*sc,UI_TRACK);
  gfx->drawRoundRect(x,y,w,h,6*sc,UI_INK);
  gfx->fillCircle(centerX,y+9*sc,6*sc,UI_INK);
  gfx->fillRoundRect(centerX-8*sc,y+15*sc,16*sc,10*sc,3*sc,UI_INK);
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit("?",centerX,y+7*sc,10*sc,2,1);
  if(label){
    gfx->setTextColor(UI_INK);
    uiDrawCenteredFit("SD 도트 없음",centerX,groundY+4,120,1,1);
  }
}

static bool drawDigiFrameCentered(uint16_t spriteId,uint8_t frame,int centerX,
                                  int groundY,int scale,bool flip,bool silhouette,bool shiny){
  if(!loadDigiSprite(spriteId,frame))return false;
  int sc=scale>0?scale:(digiSpriteW==16?8:2);
  int drawW=digiSpriteW*sc,drawH=digiSpriteH*sc,x=centerX-drawW/2,y=groundY-drawH;
  for(int py=0;py<digiSpriteH;py++)for(int px=0;px<digiSpriteW;px++){
    int sx=flip?digiSpriteW-1-px:px;uint16_t c=digiPixels[py*digiSpriteW+sx];
    if(c!=digiTransparent){
      uint16_t out=silhouette?UI_WHITE:(shiny?digiShinyColor565(c,spriteId):c);
      canvasFillRectFast(x+px*sc,y+py*sc,sc,sc,out);
    }
  }
  return true;
}
// Six visible box/party slots: 12 KiB pixel cache, no allocation and no
// repeated SD reads on a stable page. Missing art retries once per five seconds.
struct DigiThumbCacheEntry {
  uint16_t id = 0;
  uint32_t retryAt = 0;
  bool ready = false;
  bool attempted = false;
  uint16_t pixels[32*32];
};
static DigiThumbCacheEntry digiThumbCache[6];
static void drawDigiListIcon(uint16_t dex, bool shiny, uint8_t slot, int x, int y) {
  if(slot>=6 || !isDigimonId(dex))return;
  uint16_t id=digimonIndex(dex);
  DigiThumbCacheEntry &entry=digiThumbCache[slot];
  uint32_t now=millis();
  if(!entry.attempted || entry.id!=id || (!entry.ready && (int32_t)(now-entry.retryAt)>=0)) {
    entry.attempted=true;entry.id=id;entry.ready=false;entry.retryAt=now+5000UL;
    if(loadDigiSprite(id,0))
      entry.ready=makeDigiThumbnail(digiPixels,digiSpriteW,digiSpriteH,digiTransparent,entry.pixels);
  }
  if(!entry.ready){drawDigiMissingGlyph(x+16,y+32,1,false);return;}
  for(int py=0;py<32;++py)for(int px=0;px<32;){
    uint16_t c=entry.pixels[py*32+px];int run=1;
    while(px+run<32 && entry.pixels[py*32+px+run]==c)++run;
    if(c!=0x0001)canvasFillRectFast(x+px,y+py,run,1,shiny?digiShinyColor565(c,id):c);
    px+=run;
  }
}

static void invalidateDigiSpriteCaches(){
  for(auto &e:digiCache){free(e.data);e.data=nullptr;e.id=-1;e.valid=false;}
  digiLoaded=-1;digiLoadedFrame=-1;
  for(auto &e:digiThumbCache)e.attempted=false;
  for(int i=0;i<2;++i){btlDigiFor[i]=-1;btlDigiFrame[i]=-1;}
}
static bool loadBattleDigi(uint8_t who,uint16_t id,uint8_t wantedFrame){
  if(who>1)return false;
  if(btlDigiFor[who]==id&&btlDigiFrame[who]==(int8_t)wantedFrame)return true;
  if(!loadDigiSprite(id,wantedFrame))return false;
  // Legacy 16x16 sources are nearest-neighbor expanded into the existing
  // 48x48 battle buffer; the AMOLED layout and draw scale do not change.
  for(int y=0;y<48;++y)for(int x=0;x<48;++x)
    btlDigiPixels[who][y*48+x]=digiPixels[(y*digiSpriteH/48)*digiSpriteW+x*digiSpriteW/48];
  btlDigiFor[who]=id;btlDigiFrame[who]=wantedFrame;
  btlDigiTransparent[who]=digiTransparent;return true;
}
static const char *digiStageName(uint8_t s){static const char*const n[]={"유년기 I","유년기 II","성장기","성숙기","완전체","궁극체"};return s<6?n[s]:"?";}
static uint16_t digiLocalIndex(uint16_t id){uint16_t n=0;if(id>=DIGI_SPECIES_COUNT)return 0;for(uint16_t i=0;i<id;i++)if(DIGI_SPECIES[i].version==DIGI_SPECIES[id].version)n++;return n+1;}
static void digiDexNumber(uint16_t id,char*out,size_t n){
  if(id==DIGI_OMNIMON_ALTER_S)snprintf(out,n,"DF-001");
  else if(id==DIGI_CHAOSMON)snprintf(out,n,"DF-002");
  else if(id==DIGI_MILLENNIUMMON)snprintf(out,n,"DF-003");
  else if(id==DIGI_CHAOSDRAMON)snprintf(out,n,"DX-001");
  else if(DIGI_SPECIES[id].version>=27)snprintf(out,n,"E%u-%02u",DIGI_SPECIES[id].version-26,digiLocalIndex(id)-1);
  else if(isDmxVersion(DIGI_SPECIES[id].version))snprintf(out,n,"X%c-%02u",digimonDmxEdition(DIGI_SPECIES[id].version),digimonDmxDexNumber(id));
  else if(isDmulVersion(DIGI_SPECIES[id].version))snprintf(out,n,"U%u-%02u",DIGI_SPECIES[id].version-16,digiLocalIndex(id));
  else if(DIGI_SPECIES[id].version>=10)snprintf(out,n,"P%u-%02u",DIGI_SPECIES[id].version-10,digiLocalIndex(id));
  else snprintf(out,n,"D%02u-%02u",DIGI_SPECIES[id].version,digiLocalIndex(id));
}
static const char*digiDexRule(uint16_t id){
  if(DIGI_SPECIES[id].version>=27)return digimonHasNormalEvolutionPotential(id)?"레벨·훈련 분기는 성장 카드에서 확인":"최종 형태";
  if (isDmxVersion(DIGI_SPECIES[id].version)) {
    if (digimonDmxJogressPartner(id) != DIGI_NO_FUSION) return "Lv.55 · 상대 육성 기록 또는 야생 재료";
    if (digimonDmxBranchCount(id)) return "레벨과 훈련 분기는 성장 카드에서 확인";
    return "최종 형태";
  }
  if(id==DIGI_OMNIMON_ALTER_S)return "블리츠그레이몬 Lv.55 + 크레스가루루몬 Lv.55";
  if(id==DIGI_CHAOSMON)return "반쵸레오몬 Lv.55 + 다크드라몬 Lv.55";
  if(id==DIGI_MILLENNIUMMON)return "키메라몬 Lv.55 + 파워드라몬 Lv.55";
  if(id==DIGI_CHAOSDRAMON)return "파워드라몬 Lv.60 + 공격 80 + 방어 60";
  {
    const char*n=DIGI_SPECIES[id].name;
    if(!strcmp(n,"Alphamon Ouryuken"))return "알파몬 + 오류우몬 각 Lv.55 조그레스";
    if(!strcmp(n,"Dukemon Crimson Mode"))return "듀크몬 Lv.60 + 공격/스피드 합 80";
    if(!strcmp(n,"Examon"))return "슬레이어드라몬 + 브레이크드라몬 각 Lv.55 조그레스";
    if(!strcmp(n,"Armagemon"))return "디아블로몬 Lv.60 + 공격 80 + 쿠라몬 육성 기록";
    if(!strcmp(n,"GraceNovamon"))return "디아나몬 + 아폴로몬 각 Lv.55 조그레스";
    if(!strcmp(n,"MirageGaogamon Burst Mode"))return "미라쥬가오가몬 Lv.60 + 공격/스피드 합 90";
    if(!strcmp(n,"Beelzebumon Blast Mode"))return "베르제브몬 Lv.60 + 공격/스피드 합 90 + 바알몬 Lv.45 기록";
    if(!strcmp(n,"JESmon GX"))return "제스몬 Lv.60 + 간쿠몬 Lv.55 육성 기록";
    if(!strcmp(n,"Lucemon Falldown Mode"))return "루체몬 Lv.45 + 총 훈련 70";
    if(!strcmp(n,"Lucemon Satan Mode"))return "루체몬 폴다운 Lv.60 + 공격/체력 합 90";
    if(!strcmp(n,"Paildramon"))return "엑스브이몬 Lv.25 + 스나이몬 Lv.25 기록";
    if(!strcmp(n,"Dinobeemon"))return "스나이몬 Lv.25 + 엑스브이몬 Lv.25 기록";
    if(!strcmp(n,"Silphymon"))return "아큐라몬 Lv.25 + 가트몬 Lv.25 기록";
    if(!strcmp(n,"Shakkoumon"))return "황금아르마몬 Lv.25 + 엔젤몬 Lv.25 기록";
    if(!strcmp(n,"Imperialdramon Dragon Mode"))return "파일드라몬/다이노몬 Lv.45 특수진화";
    if(!strcmp(n,"Imperialdramon Fighter Mode"))return "황제드라몬 DM Lv.55 + 공격/스피드 합 60";
    if(!strcmp(n,"Imperialdramon Paladin Mode"))return "황제드라몬 FM Lv.60 + 오메가몬 Lv.55 기록";
    if(!strcmp(n,"Imperialdramon OmegaX"))return "황제드라몬 PM Lv.70 + 공격/스피드 합 100";
  }
  if(isDmulVersion(DIGI_SPECIES[id].version))return "DMUL: ATK/DEF/SPE/HP 우세 훈련으로 진화 분기";
  if(isPendulumFusionSpecies(id)){
    uint8_t v=DIGI_SPECIES[id].version;const char*n=DIGI_SPECIES[id].name;
    if(!strcmp(n,"Omegamon"))return "워그레이몬 + 메탈가루몬 각 Lv.55 (P0/P5 교차 가능)";
    if(!strcmp(n,"Mastemon"))return "엔젤우몬 + 레이디데블몬 각 Lv.55 (버전 교차)";
    if(!strcmp(n,"Proximamon"))return "시리우스몬 + 아크투루스몬 각 Lv.55";
    if(!strcmp(n,"Mitamamon"))return "마린엔젤몬(P2) + 호우오우몬(P4) 각 Lv.55";
    if(!strcmp(n,"Aegisdramon"))return "플레시오몬 + 메탈시드라몬 각 Lv.55";
    if(!strcmp(n,"Chaosdramon"))return "파워드라몬 + 하이안드로몬 각 Lv.55";
    if(!strcmp(n,"Voltobautamon"))return "묘티스몬 + 피에몬 각 Lv.55";
    if(!strcmp(n,"Cernumon"))return "그리포몬/피노키몬/히드라몬 중 2종 Lv.55";
    if(!strcmp(n,"Tlalocmon"))return "샤벨레오몬 + 엘도라디몬/메탈에테몬 Lv.55";
    (void)v;
  }
  return "레벨과 네 종류 훈련 기록에 따라 진화 분기";
}
static void drawDigiSprite() {
  uint32_t now=millis();
  uint8_t frame=0;
  bool flip=beh.faceRight;
  int16_t x=(int16_t)beh.x;
  PetMood mood=pet.mood();

  // Pokemon-style priority: sleep/eat/hurt state overrides ambient behavior.
  if(mood==MOOD_SLEEPING){
    homeRest(now);
    frame=digiMotionFrame(DIGI_MOTION_SLEEP,now);
  }else if(mood==MOOD_EATING){
    homeRest(now);
    frame=digiMotionFrame(DIGI_MOTION_EAT,now);
  }else if(mood==MOOD_SAD){
    // Same source sprites as Hurt (13/14), but this is the calm home "Sick"
    // state: no battle jitter and a slower cadence like the other care loops.
    // Pet::mood() reaches MOOD_SAD when ANY of fullness/joy/energy/hygiene
    // falls below the existing care threshold (lowestStat() < 25).
    homeRest(now);
    frame=digiMotionFrame(DIGI_MOTION_SICK,now);
  }else if((int32_t)(digiActionUntil-now)>0){
    // Touch and post-training reactions use the same expressive role that
    // Pokemon uses for a short pose/gesture rather than inventing a new action.
    homeRest(now);
    frame=digiMotionFrame(DIGI_MOTION_POSE,now);
  }else{
    if((int32_t)(now-beh.until)>=0)digiBehNext();

    if(beh.mode==1){
      bool walking=homeWalkStep(now);
      x=(int16_t)beh.x;
      bool movingRight=beh.faceRight;
      flip=movingRight;
      frame=digiMotionFrame(walking?DIGI_MOTION_WALK:DIGI_MOTION_IDLE,now-beh.t0);
    }else if(beh.mode==2){
      frame=digiMotionFrame(DIGI_MOTION_POSE,now-beh.t0);
    }else{
      frame=digiMotionFrame(DIGI_MOTION_IDLE,now);
    }
  }

  uint16_t spriteId=digimonIndex(pet.speciesId);
  bool spriteShiny=pet.shiny;
  if(!loadDigiSprite(spriteId,frame)){
    gfx->fillRoundRect(153,116,160,142,18,UI_TRACK);
    drawDigiMissingGlyph(CX,208,2,false);
    gfx->setTextColor(UI_INK);
    uiDrawCenteredFit("SD 도트 없음",CX,228,150,1,1);
    return;
  }

  // Legacy 3-frame DGI1/DGI3 packs remain readable. Their old simple looping
  // fallback is preserved rather than forcing 15-frame action numbers on them.
  if(digiFrameCount<15){
    frame=(mood==MOOD_SLEEPING || mood==MOOD_EATING || mood==MOOD_SAD) ? 0 : frame%3;
    if(!loadDigiSprite(spriteId,frame))return;
    if(beh.mode!=1){x=(int16_t)beh.x;flip=beh.faceRight;}
  }

  int sc=digiSpriteW==16?8:2;
  int drawW=digiSpriteW*sc,drawH=digiSpriteH*sc;
  int drawX=x-drawW/2,drawY=PET_GROUND-drawH;
  infoHomeBounds(drawX,drawY,drawW,drawH);
  for(int py=0;py<digiSpriteH;py++)for(int px=0;px<digiSpriteW;px++){
    int sx=flip?digiSpriteW-1-px:px;
    uint16_t c=digiPixels[py*digiSpriteW+sx];
    if(c!=digiTransparent){
      if(spriteShiny)c=digiShinyColor565(c,spriteId);
      c=homePetNightColor(c);
      canvasFillRectFast(drawX+px*sc,drawY+py*sc,sc,sc,c);
    }
  }

  if(pet.showHeart() && !gInfoCaptureHome)
    drawMap(SPR_HEART,32,x+50,PET_GROUND-190,2,false);
}
static void openDigiDex(){digiDexOpen=true;digiDexPage=0;digiDexDetail=-1;digiDexChooser=1;digiDexFamily=0;digiDexGroup=0;digiDexFilter=0;digiDexChoosePage=0;}
static uint8_t digiChooseCount(){uint8_t n=0;for(uint8_t i=0;i<DIGI_DEVICE_SLOT_COUNT;i++)if(deviceFamilyMatch(digiDexFamily,digimonVersionFromSlot(digimonMenuSlot(i))))n++;return n;}
static int digiChooseAt(uint8_t n){for(uint8_t i=0;i<DIGI_DEVICE_SLOT_COUNT;i++)if(deviceFamilyMatch(digiDexFamily,digimonVersionFromSlot(digimonMenuSlot(i)))){if(!n)return i+1;--n;}return -1;}
static const char*const dexFilters[]={"전체","미등록","이로치","직접 육성"};
static void renderDigiChooser(){
  if(digiDexChooser==1){chooseBase("디지몬 도감 분류");chooseRow(0,"모든 기기");for(uint8_t i=2;i<=6;i++)chooseRow(i-1,monFamilies[i]);chooseRow(6,"공통·특수 진화");chooseFoot("닫기");}
  else if(digiDexChooser==2){chooseBase(monFamilies[digiDexFamily]);uint8_t n=digiChooseCount();uint8_t pages=(n+5)/6;for(uint8_t i=0;i<6;i++){int g=digiChooseAt(digiDexChoosePage*6+i);if(g<0)break;chooseRow(i,digimonDeviceUiLabel(digimonVersionFromSlot(digimonMenuSlot(g-1))));}choosePager(digiDexChoosePage,pages,347);chooseFoot("분류로");}
  else{chooseBase("표시 조건 선택");for(uint8_t i=0;i<4;i++)chooseRow(i,dexFilters[i]);chooseFoot("목록으로");}gfx->flush();
}
static bool digiDexChooserTap(int16_t x,int16_t y){if(!digiDexChooser)return false;
  if(y>=391){if(digiDexChooser==3)digiDexChooser=0;else if(digiDexChooser==2)digiDexChooser=1;else digiDexOpen=false;return true;}
  if(digiDexChooser==1){int row=chooseRowAt(x,y,7);if(row==6){digiDexGroup=DIGI_DEVICE_SLOT_COUNT+1;digiDexChooser=0;digiDexPage=0;}else if(row==0){digiDexGroup=0;digiDexChooser=0;digiDexPage=0;}else if(row>0){digiDexFamily=row+1;digiDexChoosePage=0;digiDexChooser=2;}return true;}
  if(digiDexChooser==2){int page=choosePageTap(x,y,347,digiDexChoosePage,(digiChooseCount()+5)/6);if(page>=0){digiDexChoosePage=page;return true;}int row=chooseRowAt(x,y,6);if(row>=0){int g=digiChooseAt(digiDexChoosePage*6+row);if(g>0){digiDexGroup=g;digiDexPage=0;digiDexChooser=0;}}return true;}
  int row=chooseRowAt(x,y,4);if(row>=0){digiDexFilter=row;digiDexPage=0;digiDexChooser=0;}return true;
}
static bool digiDexMatches(uint16_t id) {
  if (digiDexGroup && DIGI_SPECIES[id].version != (digiDexGroup==DIGI_DEVICE_SLOT_COUNT+1?0:digimonVersionFromSlot(digimonMenuSlot(digiDexGroup-1)))) return false;
  if (digiDexFilter == 1) return !pet.isDigiRegistered(id);
  if (digiDexFilter == 2) return pet.isDigiShinyRegistered(id);
  if (digiDexFilter == 3) return pet.digiBest[id] > 0;
  return true;
}
static int16_t digiDexFilteredAt(uint16_t ordinal) {
  for (uint16_t i=0;i<DIGI_SPECIES_COUNT;++i) if (digiDexMatches(i)) { if (!ordinal) return (int16_t)i; --ordinal; }
  return -1;
}
static uint8_t digiDexPages() {
  uint16_t n=0; for (uint16_t i=0;i<DIGI_SPECIES_COUNT;++i) if(digiDexMatches(i)) ++n;
  return (uint8_t)max(1,(int)(n+5)/6);
}
static int16_t digiGoalFindNext(uint16_t from,uint16_t to) {
  if(DIGI_SPECIES_COUNT>DIGI_SPECIES_CAP||from>=DIGI_SPECIES_COUNT||to>=DIGI_SPECIES_COUNT)return -1;
  if(from==to)return from;
  static int16_t first[DIGI_SPECIES_CAP];static uint16_t queue[DIGI_SPECIES_CAP];
  for(uint16_t i=0;i<DIGI_SPECIES_COUNT;++i)first[i]=-1;
  uint16_t head=0,tail=0;first[from]=from;queue[tail++]=from;
  while(head<tail){uint16_t cur=queue[head++];DigiGoalEdge edges[16];uint8_t count=digimonGoalEdges(cur,edges,16);
    for(uint8_t k=0;k<count;k++){uint16_t n=edges[k].target;if(n>=DIGI_SPECIES_COUNT||first[n]>=0)continue;
      first[n]=cur==from?n:first[cur];if(n==to)return first[n];queue[tail++]=n;}
  }return -1;
}
static int16_t digiGoalNext(uint16_t from,uint16_t to){
  static uint16_t lastFrom=0xffff,lastTo=0xffff;static int16_t next=-1;
  if(from!=lastFrom||to!=lastTo){next=digiGoalFindNext(from,to);lastFrom=from;lastTo=to;}return next;
}
static void digiGoalHint(uint16_t cur,uint16_t target,char *line,size_t size,char *detail,size_t ds){
  int16_t next=digiGoalNext(cur,target);if(next<0){snprintf(line,size,"현재 개체에서 이어지는 경로 없음");detail[0]=0;return;}
  if(next==cur){snprintf(line,size,"목표 달성");detail[0]=0;return;}
  DigiGoalEdge e[16];uint8_t n=digimonGoalEdges(cur,e,16);
  for(uint8_t i=0;i<n;i++)if(e[i].target==next){auto &a=e[i];snprintf(line,size,"다음 %s · Lv.%u/%u",digimonNameKoShort(next),pet.level(),a.level);
    uint16_t now=digimonEvolutionTarget(cur,pet.level(),pet.trAtk,pet.trDef,pet.trSpe,pet.trHp,pet.digiBest);
    if(a.jogress)snprintf(detail,ds,"조그레스: %s",pet.jogressTarget()==next?"조건 충족":digiDexRule(next));
    else if(now==next)snprintf(detail,ds,"진화 조건 충족");
    else if(a.history)snprintf(detail,ds,"%s",digiDexRule(next));
    else snprintf(detail,ds,"훈련 예시 A%u D%u S%u H%u",a.train[0],a.train[1],a.train[2],a.train[3]);
    return;}
  snprintf(line,size,"다음 %s",digimonNameKoShort(next));detail[0]=0;
}
void renderDigiDex(){
  if(digiDexChooser){renderDigiChooser();return;}
  gfx->fillScreen(RGB565_BLACK);gfx->fillCircle(CX,CY,231,0xDFFF);gfx->setTextColor(UI_INK);
  char head[48];snprintf(head,sizeof(head),"디지몬 도감 %u/%u",pet.digiRegisteredCount(),DIGI_SPECIES_COUNT);uiDrawCenteredFit(head,CX,29,230,2,1);
  if(digiDexDetail>=0&&digiDexDetail<DIGI_SPECIES_COUNT){
    uint16_t id=(uint16_t)digiDexDetail;char no[16];digiDexNumber(id,no,sizeof(no));bool seen=pet.isDigiRegistered(id);
    gfx->fillRoundRect(70,72,326,318,18,UI_WHITE);gfx->drawRoundRect(70,72,326,318,18,UI_INK);
    uiDrawCenteredFit(no,CX,92,350,2,1);
    char digiName[72];
    snprintf(digiName,sizeof(digiName),"%s%s",pet.isDigiShinyRegistered(id)?"*":"",digimonNameKoShort(id));
    uiDrawCenteredFit(digiName,CX,132,350,3,2);
    uiDrawCenteredFit(isDigiFusionSpecies(id)?"융합체":(id==DIGI_CHAOSDRAMON?"상위 진화체":digiStageName(DIGI_SPECIES[id].stage)),CX,180,350,2,1);
    if(seen)drawInfoTypePair(creatureType1(makeDigimonId(id)),creatureType2(makeDigimonId(id)),CX,202);
    gfx->setTextColor(UI_TRACK);uiDrawCenteredFit("진화 조건",CX,228,330,2,1);gfx->setTextColor(UI_INK);uiDrawCenteredFit(digiDexRule(id),CX,264,350,2,1);
    if(isDigiExtraSpecies(id)){char lv[64];snprintf(lv,sizeof(lv),"현재 최고기록 %u",pet.digiBest[id]);uiDrawCenteredFit(lv,CX,324,330,1,1);}
    if(pet.digiGoal==id && pet.currentIsDigimon()) {
      char hint[112],cond[160];digiGoalHint(digimonIndex(pet.speciesId),id,hint,sizeof hint,cond,sizeof cond);
      uiDrawCenteredFit(hint,CX,293,326,1,1);uiDrawCenteredFit(cond,CX,318,326,1,1);
    }
    gfx->fillRoundRect(128,346,210,34,9,UI_BG_DAY);
    uiDrawCenteredFit(pet.digiGoal==id?"목표 해제":"진화 목표 지정",CX,354,190,2,1);
    uiDrawCenteredFit("목록으로",CX,410,140,2,1);gfx->flush();return;
  }
  const uint8_t per=6;uint8_t pages=digiDexPages();
  if(digiDexPage>=pages)digiDexPage=0;
  
  gfx->fillRoundRect(88,57,188,34,8,UI_WHITE);gfx->drawRoundRect(88,57,188,34,8,UI_INK);
  gfx->fillRoundRect(284,57,94,34,8,UI_WHITE);gfx->drawRoundRect(284,57,94,34,8,UI_INK);
  uiDrawCenteredFit(digiDexGroup==DIGI_DEVICE_SLOT_COUNT+1?"공통·특수 진화":digiDexGroup?digimonDeviceUiLabel(digimonVersionFromSlot(digimonMenuSlot(digiDexGroup-1))):"모든 기기",176,66,182,2,1);
  uiDrawCenteredFit(dexFilters[digiDexFilter],331,66,88,2,1);
  if(digiDexFilteredAt(0)<0)uiDrawCenteredFit("해당 항목 없음",CX,220,240,2,1);
  for(uint8_t row=0;row<per;row++){
    int16_t found=digiDexFilteredAt((uint16_t)digiDexPage*per+row);if(found<0)break;uint16_t id=(uint16_t)found;int y=100+row*43;bool seen=pet.isDigiRegistered(id);
    gfx->fillRoundRect(52,y,362,36,8,seen?UI_WHITE:UI_TRACK);gfx->drawRoundRect(52,y,362,36,8,seen?typeColor(creatureType1(makeDigimonId(id))):UI_INK);
    char no[16];digiDexNumber(id,no,sizeof(no));uiDrawLeftFit(no,64,y+10,76,1,1);
    char digiRowName[72];
    if(seen||isDigiExtraSpecies(id))snprintf(digiRowName,sizeof(digiRowName),"%s%s",pet.isDigiShinyRegistered(id)?"*":"",digimonNameKoShort(id));
    else snprintf(digiRowName,sizeof(digiRowName),"???");
    uiDrawLeftFit(digiRowName,145,y+8,158,2,1);uiDrawLeftFit(seen?(isDigiFusionSpecies(id)?"융합체":digiStageName(DIGI_SPECIES[id].stage)):"미등록",310,y+10,94,1,1);
  }
  choosePager(digiDexPage,pages,367);chooseFoot("분류로");gfx->flush();
}
void digiDexTap(int16_t x,int16_t y){
  if(digiDexChooserTap(x,y))return;
  if(digiDexDetail>=0){
    if(y>=346&&y<=380&&x>=128&&x<=338){sfxPlay(pet.setDigiGoal(pet.digiGoal==digiDexDetail?-1:digiDexDetail)?SFX_TAP:SFX_DENY);return;}
    if(y>390){digiDexDetail=-1;sfxPlay(SFX_TAP);}return;
  }
  if(y>=57&&y<=91){
    if(x>=88&&x<=276){digiDexChooser=1;sfxPlay(SFX_TAP);return;}
    if(x>=284&&x<=378){digiDexChooser=3;sfxPlay(SFX_TAP);return;}
  }
  if(x>=52&&x<=414&&y>=100&&y<358&&(y-100)%43<=36){uint8_t row=(y-100)/43;int16_t id=digiDexFilteredAt((uint16_t)digiDexPage*6+row);if(id>=0){digiDexDetail=id;sfxPlay(SFX_TAP);return;}}
  int page=choosePageTap(x,y,367,digiDexPage,digiDexPages());if(page>=0){digiDexPage=page;return;}
  if(y>405){digiDexChooser=1;sfxPlay(SFX_TAP);}
}

// ---------- menu overlay ----------

// Row labels are built fresh each frame because two of them carry live counts.
static void menuRowLabel(int i, char *out, size_t n) {
  switch (i) {
    case 0: snprintf(out, n, "상태·능력치"); break;
    case 1: snprintf(out, n, "도감 %u/%u", pet.registeredCount(), regionDexCount(REGION_ALL)); break;
    case 2: snprintf(out, n, "모험"); break;
    case 3: snprintf(out, n, "설정·시계"); break;
    case 4: snprintf(out, n, "디지몬 도감"); break;
    case 5: snprintf(out, n, "좋은 이별"); break;
    default: snprintf(out, n, "닫기"); break;
  }
}

void drawMenu() {
  // dim the game behind the panel so the overlay reads as modal, and so it is
  // obvious that tapping the darkened area is a way out
  for (int y = 0; y < 466; y += 2)
    gfx->drawFastHLine(0, y, 466, gNight ? 0x0000 : 0x2104);

  gfx->fillRoundRect(MENU_X, MENU_Y, MENU_W, MENU_H, 18, UI_WHITE);
  gfx->drawRoundRect(MENU_X, MENU_Y, MENU_W, MENU_H, 18, UI_INK);

  for (int i = 0; i < MENU_ROWS; i++) {
    int y = MENU_ROW_Y(i);
    bool close = (i == MENU_ROWS - 1);
    bool dead = (i == 5 && !pet.canRetireNow());   // an egg or a companion
    gfx->fillRoundRect(MENU_X + 18, y, MENU_W - 36, MENU_ROW_H, 12,
                       close || dead ? UI_TRACK : UI_BG_DAY);
    gfx->drawRoundRect(MENU_X + 18, y, MENU_W - 36, MENU_ROW_H, 12, UI_INK);
    char lbl[28];
    menuRowLabel(i, lbl, sizeof(lbl));
    gfx->setTextColor(UI_INK);
    // Menu labels are the primary navigation: prefer size 3 and shrink only
    // when a live count or translation cannot fit the padded row.
    uint8_t mts = uiFitTextSize(lbl, 3, 2, MENU_W - 64);
    uiDrawCenteredFit(lbl, CX, y + (mts == 3 ? 6 : 10),
                      MENU_W - 64, 3, 2);
  }
}

// ---------- 체력 훈련: 심장 고리 타이밍 ----------

static int vitalityRingRadius(uint32_t now) {
  uint32_t t = (now - hpRoundStarted) % 1800UL;
  if (t > 900) t = 1800 - t;
  return 42 + (int)(t * 88UL / 900UL);
}

static void finishVitality() {
  if (hpOverUntil) return;
  extras.beginBatch();
  hpGain = pet.trainVitality(hpScore);
  bool rewardReady = hpRound >= HP_ROUNDS;
  hpIvReward = grantTrainingIvBerry(rewardReady, hpIvRewardCount);
  hpShinyBerryReward = grantTrainingShinyBerry(rewardReady);
  extras.endBatch(false);
  queueTrainingPersist();
  sfxPlay(!hpScore ? SFX_DENY : (hpShinyBerryReward || hpIvRewardCount > 1 ? SFX_MEDAL : SFX_LEVEL));
  hpOverUntil = millis() + 3500UL;
}

void startVitalityGame() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  hpOpen = true;
  hpRoundStarted = millis();
  hpFeedbackUntil = hpOverUntil = 0;
  hpRound = hpFeedback = hpGain = 0;
  hpScore = 0;
  hpIvReward = XITEM_COUNT;
  hpIvRewardCount = 0;
  hpShinyBerryReward = false;
}

void leaveVitality() {
  if (hpOpen && !hpOverUntil) finishVitality();
  hpOpen = false;
  digiReact(DIGI_ANIM_TRAIN);
}

void vitalityTap(int16_t x, int16_t y) {
  (void)x; (void)y;
  if (hpOverUntil) { hpOpen = false; digiReact(DIGI_ANIM_TRAIN); return; }
  uint32_t now = millis();
  if (hpFeedbackUntil && (int32_t)(hpFeedbackUntil - now) > 0) return;
  int r = vitalityRingRadius(now);
  int dist = abs(r - 92);
  hpFeedback = dist <= 7 ? 3 : (dist <= 17 ? 2 : (dist <= 30 ? 1 : 4));
  if (hpFeedback < 4) {
    hpScore += hpFeedback;
    startTrainingFx(CX, CY, hpFeedback);
  }
  sfxPlay(hpFeedback == 3 ? SFX_MEDAL : hpFeedback == 2 ? SFX_LEVEL : hpFeedback == 1 ? SFX_PLAY : SFX_DENY);
  hpRound++;
  hpFeedbackUntil = now + 480UL;
  hpRoundStarted = now;
  if (hpRound >= HP_ROUNDS) finishVitality();
}

void renderVitality() {
  uint32_t now = millis();
  drawGaugeBackdrop(currentSceneType());
  if (hpOverUntil) {
    gfx->fillRoundRect(62, 82, 342, 300, 24, UI_WHITE);
    gfx->drawRoundRect(62, 82, 342, 300, 24, UI_INK);
    gfx->setTextColor(UI_INK); uiSetTextSize(3);
    uiSetCursor(CX-uiTextHalfWidth("체력 훈련 종료!",3),108); gfx->print("체력 훈련 종료!");
    char b[72]; snprintf(b,sizeof(b),"점수 %u / 36",(unsigned)hpScore);
    uiSetTextSize(4); uiSetCursor(CX-uiTextHalfWidth(b,4),164); gfx->print(b);
    snprintf(b,sizeof(b),"체력 +%u",(unsigned)hpGain);
    gfx->setTextColor(UI_BAR_OK); uiSetTextSize(3); uiSetCursor(CX-uiTextHalfWidth(b,3),224); gfx->print(b);
    if (hpIvReward < XITEM_COUNT && hpIvRewardCount) {
      snprintf(b,sizeof(b),"훈련 보상: %s x%u",extras.itemNameKo(hpIvReward),(unsigned)hpIvRewardCount);
      uiDrawCenteredFit(b,CX,274,318,2,1);
    }
    if (hpShinyBerryReward) {
      snprintf(b,sizeof(b),"희귀 보상: %s x1",extras.itemNameKo(XITEM_SHINY_BERRY));
      gfx->setTextColor(UI_BAR_WARN); uiDrawCenteredFit(b,CX,304,318,2,1);
    }
    gfx->setTextColor(UI_INK); uiDrawCenteredFit("터치해서 돌아가기",CX,344,300,2,1);
    gfx->flush(); return;
  }
  if (hpFeedbackUntil && (int32_t)(now - hpFeedbackUntil) >= 0) {
    hpFeedbackUntil = 0;
    hpFeedback = 0;
    hpRoundStarted = now;
  }
  int r = vitalityRingRadius(now);
  gfx->setTextColor(UI_INK); uiSetTextSize(3);
  uiSetCursor(CX-uiTextHalfWidth("체력 훈련",3),54); gfx->print("체력 훈련");
  gfx->fillCircle(CX,CY,101,UI_BAR_OK);
  gfx->fillCircle(CX,CY,81,UI_BG_DAY);
  gfx->drawCircle(CX,CY,r,UI_BAR_BAD);
  gfx->drawCircle(CX,CY,r+2,UI_BAR_BAD);
  drawTrainingArt(ART_HEART, CX - 48, CY - 48, 2);
  char b[32]; snprintf(b,sizeof(b),"%u/%u  점수 %u",(unsigned)hpRound,(unsigned)HP_ROUNDS,(unsigned)hpScore);
  gfx->setTextColor(UI_INK); uiSetTextSize(2); uiSetCursor(CX-uiTextHalfWidth(b,2),350); gfx->print(b);
  const char *hint = hpFeedback == 3 ? "PERFECT!" : hpFeedback == 2 ? "GOOD!" : hpFeedback == 1 ? "OK!" : hpFeedback == 4 ? "MISS" : "초록 고리에 맞춰 터치!";
  uiDrawCenteredFit(hint,CX,388,360,2,1);
  drawTrainingFx();
  gfx->flush();
}

// Gameplay completion is independent of rendering (including screen-off).
static void updateTrainingState(uint32_t now) {
  if (gameOpen && !gameOverUntil) stepDefenseGauge(now);
  if (sackOpen && !sackOverUntil && (int32_t)(now - sackUntil) >= 0) finishSack(now);
  if (spdOpen && !spdOverUntil && (int32_t)(now - spdUntil) >= 0) finishSpeed(now);
}

// ---------- training submenu (5th icon) ----------

// Bars here show progress toward the IV-capped ceiling, not a raw stat: 100%
// means this individual cannot train the stat any higher, which is the whole
// point of trMaxFor() gating training by IV.
static uint8_t trainPct(uint8_t cur, uint8_t cap) {
  return cap ? (uint8_t)((uint16_t)cur * 100 / cap) : 0;
}

void renderTrain() {
  for (int y = 0; y < 466; y += 2)
    gfx->drawFastHLine(0, y, 466, gNight ? 0x0000 : 0x2104);

  gfx->fillRoundRect(TRAIN_X, TRAIN_Y, TRAIN_W, TRAIN_H, 18, UI_WHITE);
  gfx->drawRoundRect(TRAIN_X, TRAIN_Y, TRAIN_W, TRAIN_H, 18, UI_INK);

  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_TRAIN), 2), TRAIN_Y + 20);
  gfx->print(T(S_TRAIN));

  const char *lbl[4] = { T(S_TR_ATK), T(S_TR_SPE), T(S_TR_DEF), "체력 훈련" };
  uint8_t cur[4] = { pet.trAtk, pet.trSpe, pet.trDef, pet.trHp };
  uint8_t cap[4] = { pet.trMaxAtk(), pet.trMaxSpe(), pet.trMaxDef(), pet.trMaxHp() };
  const UiSprite4bpp *trainIcon[4] = {
    &TRAIN_SACK_IDLE, &TRAIN_BOLT_A, &TRAIN_SHIELD_IDLE, &TRAIN_HEART_IDLE
  };

  for (int i = 0; i < 4; i++) {
    int y = TRAIN_ROW_Y(i);
    bool passive = false;      // every row opens a game now, DEF included
    gfx->fillRoundRect(TRAIN_X + 18, y, TRAIN_W - 36, TRAIN_ROW_H, 12,
                       passive ? UI_TRACK : UI_BG_DAY);
    gfx->drawRoundRect(TRAIN_X + 18, y, TRAIN_W - 36, TRAIN_ROW_H, 12, UI_INK);
    // Use the same embedded art as the actual minigame so the selector and
    // gameplay communicate the same training type at a glance.
    drawUiSprite4bpp(trainIcon[i], TRAIN_X + 24, y + 4, 2);
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    uiSetCursor(TRAIN_X + 78, y + 9);
    gfx->print(lbl[i]);

    uint8_t pct = trainPct(cur[i], cap[i]);
    int bx = TRAIN_X + 78, bw = TRAIN_W - 112, bh = 12, by = y + 34;
    gfx->fillRoundRect(bx, by, bw, bh, 4, UI_TRACK);
    int fw = (bw - 4) * pct / 100;
    if (fw > 0)
      gfx->fillRoundRect(bx + 2, by + 2, fw, bh - 4, 3, pct >= 100 ? UI_BAR_OK : UI_BAR_WARN);
  }

  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(T(S_TR_DEF_HINT), CX, TRAIN_Y + TRAIN_H - 25,
                    TRAIN_W - 48, 2, 1);
  gfx->flush();   // without this the panel never updates and the screen freezes
}

// ---------- the box ----------
static const char *boxFilterKo(uint8_t f) {
  static const char *const N[5] = { "전체", "포켓몬", "디지몬", "Shiny", "즐겨찾기" };
  return N[f < 5 ? f : 0];
}
static uint8_t boxEffectiveFilter() { return boxSwapFrom ? 0 : (boxFilter < 5 ? boxFilter : 0); }
static bool boxFilterMatch(const PartyMon &m, uint8_t f) {
  if (m.empty()) return boxSwapFrom && f==0;
  if (f == 0) return true;
  if (f == 1) return !isDigimonId(m.dex);
  if (f == 2) return isDigimonId(m.dex);
  if (f == 3) return m.shiny != 0;
  return m.favorite();
}
static uint16_t boxFilteredCount() {
  uint16_t n=0;for(uint16_t i=0;i<party.storageCapacity();i++)if(boxFilterMatch(party.storageAt(i),boxEffectiveFilter()))n++;return n;
}
static int boxVisibleIndex(uint16_t displayIndex) {
  uint16_t n=0;for(uint16_t i=0;i<party.storageCapacity();i++)if(boxFilterMatch(party.storageAt(i),boxEffectiveFilter())){if(n++==displayIndex)return i;}return -1;
}
static uint16_t boxPageCount() {
  uint16_t pages=(boxFilteredCount()+BOX_PER_PAGE-1)/BOX_PER_PAGE;return pages?pages:1;
}

// Storage past the six that fight. A creature is moved by picking a party slot
// and then a box slot, which swaps them -- so one gesture covers deposit,
// withdraw and exchange rather than needing three.
void renderBox() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  char head[32];
  snprintf(head, sizeof(head), "보관소 %u/%u", party.storageCount(), party.storageCapacity());
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(head, 2), 40);
  gfx->print(head);
  if (boxSwapFrom) {
    const PartyMon &p = party.slots[boxSwapFrom - 1];
    char sub[80];
    snprintf(sub, sizeof(sub), T(S_BOX_SWAP),
             p.empty() ? "-" : (p.nick[0] ? p.nick : creatureName(p.dex)));
    gfx->setTextColor(UI_BAR_WARN);
    uiDrawCenteredFit(sub, CX, 62, 390, 2, 1);
  } else {
    char fl[40]; snprintf(fl,sizeof(fl),"필터: %s",boxFilterKo(boxFilter));
    gfx->fillRoundRect(148,58,170,28,9,UI_WHITE); gfx->drawRoundRect(148,58,170,28,9,UI_INK);
    gfx->setTextColor(UI_INK); uiDrawCenteredFit(fl,CX,65,148,1,1);
  }
  uint16_t shownCount = boxFilteredCount();
  if (boxPage >= boxPageCount()) boxPage = 0;
  for (uint8_t i = 0; i < BOX_PER_PAGE; i++) {
    uint16_t displayIdx = boxPage * BOX_PER_PAGE + i;
    int actual = boxVisibleIndex(displayIdx);
    if (actual < 0) break;
    uint16_t idx = (uint16_t)actual;
    const PartyMon &m = party.storageAt(idx);
    int x = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int y = 96 + (i / 2) * (PARTY_CELL_H + 8);
    gfx->fillRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10,
                       m.empty() ? UI_TRACK : UI_WHITE);
    gfx->drawRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10, UI_INK);
    if (m.empty()) {
      gfx->setTextColor(0x8410);
      uiDrawCenteredFit(T(S_PARTY_EMPTY), x + PARTY_CELL_W / 2,
                        y + PARTY_CELL_H / 2 - 8, PARTY_CELL_W - 16, 2, 1);
      continue;
    }
    if (isDigimonId(m.dex)) drawDigiListIcon(m.dex,m.shiny,i,x+10,y+19);
    else if (!drawPartyPokemonIcon(m.dex, x + 5, y + 7, 56, 56)) {
      gfx->setTextColor(UI_TRACK); uiDrawCenteredFit("?", x + 33, y + 26, 38, 2, 1);
    }
    gfx->setTextColor(UI_INK);
    const char *boxName = m.nick[0] ? m.nick : creatureName(m.dex);
    uiDrawLeftFit(boxName, x + 65, y + 13, PARTY_CELL_W - 86, 2, 1);
    char l[16];
    snprintf(l, sizeof(l), "Lv.%u%s", (unsigned)m.level, m.shiny ? " *" : "");
    uiDrawLeftFit(l, x + 65, y + 36, PARTY_CELL_W - 73, 2, 1);
    if (idx<PARTY_SLOTS) uiDrawLeftFit("팀",x+65,y+55,35,1,1);
    if (m.favorite()) { gfx->fillCircle(x + PARTY_CELL_W - 12, y + 12, 7, UI_BAR_WARN); gfx->drawCircle(x + PARTY_CELL_W - 12, y + 12, 7, UI_INK); }
  }
  if(!party.storageWritable())uiDrawCenteredFit("SD 보관소 확인 필요 · 읽기 전용",CX,334,320,1,1);
  if (shownCount == 0) { gfx->setTextColor(UI_TRACK); uiDrawCenteredFit("조건에 맞는 개체가 없습니다",CX,218,280,2,1); }
  uint16_t pages = boxPageCount();
  char pageLabel[24];snprintf(pageLabel,sizeof(pageLabel),"%u / %u",boxPage+1,pages);
  uiDrawCenteredFit(pageLabel,CX,361,140,2,1);
  uiGameButton(78,350,55,36,"<",UI_TRACK,true,2);uiGameButton(333,350,55,36,">",UI_TRACK,true,2);
  gfx->setTextColor(UI_TRACK);
  uiSetTextSize(2);
  uiDrawCenteredFit("배틀팀 관리",CX,392,240,2,1);
  gfx->flush();
}

void boxTap(int16_t x, int16_t y) {
  // The sheet is checked first and is modal in the same way the party's is.
  if (boxDetail) {
    if (releaseConfirm) { monSheetConfirmTap(x, y, true); return; }
    if(x>=90&&x<=154&&y>=41&&y<=75){sfxPlay(party.storageToggleFavorite(boxDetail-1)?SFX_TAP:SFX_DENY);return;}
    if(monLockHit(x,y)){PartyMon&m=party.storageAt(boxDetail-1);m.flags^=PMON_LOCKED;if(!party.save()){m.flags^=PMON_LOCKED;sfxPlay(SFX_DENY);}else sfxPlay(SFX_TAP);return;}
    if (monSheetBtn(x, y, true)) {          // TO PARTY
      if(!party.storageWritable()){sfxPlay(SFX_DENY);return;}
      uint16_t idx=boxDetail-1;
      if(pet.isEgg()&&!pet.awaitingStarter()){PartyMon m=party.storageAt(idx);if(m.locked()){sfxPlay(SFX_DENY);return;}pet.reviveFrom(m);if(!party.storageRelease(idx)){sfxPlay(SFX_DENY);}partyOpen=false;boxOpen=false;boxDetail=0;sfxPlay(SFX_HATCH);return;}
      if(idx<PARTY_SLOTS){sfxPlay(SFX_DENY);return;}
      int free = party.firstFree();
      if (free < 0) {boxSel=boxDetail;boxDetail=0;boxOpen=false;sfxPlay(SFX_TAP);return;}
      if(!party.storageSwapTeam((uint8_t)free, idx)){sfxPlay(SFX_DENY);return;}
      boxDetail = 0;
      boxSel = 0;
      sfxPlay(SFX_MEDAL);
      return;
    }
    if (monSheetBtn(x, y, false)) {         // RELEASE -- locked favourites refuse it
      if (party.storageAt(boxDetail - 1).locked()) { sfxPlay(SFX_DENY); return; }
      releaseConfirm = true;
      sfxPlay(SFX_TAP);
      return;
    }
    boxDetail = 0;                          // anywhere else backs out
    releaseConfirm = false;
    sfxPlay(SFX_TAP);
    return;
  }
  if(y>=350&&y<=386){uint16_t pages=boxPageCount();if(x<150)boxPage=(boxPage+pages-1)%pages;else if(x>316)boxPage=(boxPage+1)%pages;sfxPlay(SFX_TAP);return;}
  if (!boxSwapFrom && x >= 138 && x <= 328 && y >= 52 && y <= 92) {
    boxFilter = (uint8_t)((boxFilter + 1) % 5); boxPage = 0; sfxPlay(SFX_TAP); return;
  }
  for (uint8_t i = 0; i < BOX_PER_PAGE; i++) {
    uint16_t displayIdx = boxPage * BOX_PER_PAGE + i;
    int actual = boxVisibleIndex(displayIdx);
    if (actual < 0) break;
    uint16_t idx = (uint16_t)actual;
    int cx0 = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int cy0 = 96 + (i / 2) * (PARTY_CELL_H + 8);
    if (x < cx0 || x > cx0 + PARTY_CELL_W || y < cy0 || y > cy0 + PARTY_CELL_H) continue;
    if (boxSwapFrom) {           // a party slot is waiting: complete the trade
      if (party.slots[boxSwapFrom - 1].empty() && party.storageAt(idx).empty()) {
        sfxPlay(SFX_DENY);
        return;
      }
      if(!party.storageSwapTeam(boxSwapFrom - 1, idx)){sfxPlay(SFX_DENY);return;}
      boxSwapFrom = 0;
      boxSel = 0;
      sfxPlay(SFX_MEDAL);
      return;
    }
    // Otherwise open its SHEET. It used to go straight to the party, which is a
    // lot to happen from one tap and left nowhere to put RELEASE; the sheet
    // offers TO PARTY explicitly and shows what you are about to move.
    if (party.storageAt(idx).empty()) { sfxPlay(SFX_DENY); return; }

    boxDetail = idx + 1;
    releaseConfirm = false;
    sfxPlay(SFX_TAP);
    return;
  }
  boxOpen = false;               // anywhere else backs out
  boxSwapFrom = 0;
  boxDetail = 0;
  releaseConfirm = false;
}

// ---------- party ----------

void drawPartySlot(int i, int x, int y) {
  const PartyMon &m = party.slots[i];
  gfx->fillRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10,
                     m.empty() ? UI_TRACK : UI_WHITE);
  gfx->drawRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10, UI_INK);
  if (m.empty()) {
    gfx->setTextColor(0x8410);
    uiSetTextSize(2);
    uiSetCursor(x + (PARTY_CELL_W - uiTextWidth(T(S_PARTY_EMPTY), 2)) / 2,
                   y + PARTY_CELL_H / 2 - 8);
    gfx->print(T(S_PARTY_EMPTY));
    return;
  }
  if (isDigimonId(m.dex)) drawDigiListIcon(m.dex,m.shiny,(uint8_t)i,x+14,y+19);
  else if (!drawPartyPokemonIcon(m.dex, x + 5, y + 7, 56, 56)) {
    gfx->setTextColor(UI_TRACK); uiDrawCenteredFit("?", x + 33, y + 26, 38, 2, 1);
  }
  const char *nm = m.nick[0] ? m.nick : creatureName(m.dex);
  gfx->setTextColor(RGB565_BLACK);
  uiDrawLeftFit(nm, x + 65, y + 17, PARTY_CELL_W - 86, 2, 1);
  if (m.locked()) {
    gfx->fillCircle(x + PARTY_CELL_W - 12, y + 12, 7, UI_BAR_WARN);
    gfx->drawCircle(x + PARTY_CELL_W - 12, y + 12, 7, UI_INK);
  }
  char lv[16];
  snprintf(lv, sizeof(lv), "Lv.%u%s", (unsigned)m.level, m.shiny ? " *" : "");
  gfx->setTextColor(UI_INK);
  uiDrawLeftFit(lv, x + 65, y + 36, PARTY_CELL_W - 73, 2, 1);
}

void renderParty() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);

  char head[24];
  snprintf(head, sizeof(head), T(S_PARTY_FMT), party.count());
  gfx->setTextColor(UI_INK);
  uiSetTextSize(3);
  uiSetCursor(CX - uiTextHalfWidth(head, 3), 42);
  gfx->print(head);

  // the box lives behind this button; it also shows how full it is, so the
  // player knows there is anything in there without opening it
  if (!partyPick) {
    char bl[24];
    snprintf(bl, sizeof(bl), "보관소 %u/%u", party.storageCount(), party.storageCapacity());
    bool armed = boxSwapFrom != 0;
    gfx->fillRoundRect(BOXBTN_X, BOXBTN_Y, BOXBTN_W, BOXBTN_H, 10,
                       armed ? UI_BAR_WARN : UI_BG_DAY);
    gfx->drawRoundRect(BOXBTN_X, BOXBTN_Y, BOXBTN_W, BOXBTN_H, 10, UI_INK);
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    uiSetCursor(CX - uiTextHalfWidth(bl, 2), BOXBTN_Y + 12);
    gfx->print(bl);
  }

  if (boxSel) {
    const PartyMon &b = party.storageAt(boxSel - 1);
    char sw[80];
    snprintf(sw, sizeof(sw), T(S_BOX_SWAP),
             b.nick[0] ? b.nick : creatureName(b.dex));
    gfx->setTextColor(UI_BAR_WARN);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth(sw, 1), 72);
    gfx->print(sw);
  }

  // when a newcomer is waiting, say so instead of the usual hint
  if (partyPick) {
    gfx->setTextColor(UI_BAR_BAD);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth(T(S_PARTY_FULL), 1), 74);
    gfx->print(T(S_PARTY_FULL));
  }

  for (int i = 0; i < PARTY_SLOTS; i++) {
    int x = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int y = PARTY_GRID_Y + (i / 2) * (PARTY_CELL_H + 8);
    drawPartySlot(i, x, y);
  }

  // exit: an explicit button, always in the same place
  const char *ex = partyPick ? T(S_PARTY_LETGO) : T(S_CLOSE);
  gfx->fillRoundRect(PARTYCLOSE_X, PARTYCLOSE_Y, PARTYCLOSE_W, PARTYCLOSE_H, 12,
                     partyPick ? UI_BAR_BAD : UI_TRACK);
  gfx->drawRoundRect(PARTYCLOSE_X, PARTYCLOSE_Y, PARTYCLOSE_W, PARTYCLOSE_H, 12, UI_INK);
  gfx->setTextColor(partyPick ? UI_WHITE : UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(ex, 2), PARTYCLOSE_Y + 14);
  gfx->print(ex);
  gfx->flush();
}

// ---------- teclado para renombrar ----------

static const char KB_KEYS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ.-";  // 28 + DEL + OK = 30
#define KB_COLS 6
#define KB_X 40
#define KB_Y 150
#define KB_W 64
#define KB_H 52

// The keyboard is shared, so it has to be told what it is naming. It used to
// hardcode pet.rename() on commit, which is why a second caller needed this.
void openKeyboardFor(uint8_t target) {
  kbTarget = target;
  kbOpen = true;
  const char *cur = (target == KB_TRAINER) ? pet.trainerName : pet.nick;
  strncpy(nameBuf, cur, sizeof(nameBuf) - 1);
  nameBuf[sizeof(nameBuf) - 1] = 0;
  nameLen = strlen(nameBuf);
}
void openKeyboard() { openKeyboardFor(KB_PET); }

void renderKeyboard() {
  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(T(S_NAME), 2), 56);
  gfx->print(T(S_NAME));
  // buffer actual
  gfx->fillRoundRect(83, 84, 300, 40, 8, UI_WHITE);
  gfx->drawRoundRect(83, 84, 300, 40, 8, UI_INK);
  uiSetTextSize(3);
  uiSetCursor(95, 94);
  gfx->print(nameLen ? nameBuf : "_");

  for (int i = 0; i < 30; i++) {
    int x = KB_X + (i % KB_COLS) * KB_W, y = KB_Y + (i / KB_COLS) * KB_H;
    bool special = (i >= 28);
    gfx->fillRoundRect(x, y, KB_W - 6, KB_H - 6, 6, special ? UI_BAR_WARN : UI_WHITE);
    gfx->drawRoundRect(x, y, KB_W - 6, KB_H - 6, 6, UI_INK);
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    if (i < 28) {
      uiSetCursor(x + KB_W / 2 - 9, y + KB_H / 2 - 10);
      gfx->print(KB_KEYS[i]);
    } else {
      const char *lab = (i == 28) ? "<-" : "OK";
      uiSetCursor(x + KB_W / 2 - 15, y + KB_H / 2 - 10);
      gfx->print(lab);
    }
  }
  gfx->flush();
}

void keyboardTap(int16_t x, int16_t y) {
  int col = (x - KB_X) / KB_W, row = (y - KB_Y) / KB_H;
  if (col < 0 || col >= KB_COLS || row < 0 || row >= 5) return;
  int i = row * KB_COLS + col;
  if (i >= 30) return;
  if (i == 28) {  // borrar
    if (nameLen) nameBuf[--nameLen] = 0;
  } else if (i == 29) {  // OK
    if (kbTarget == KB_TRAINER) pet.renameTrainer(nameBuf);
    else pet.rename(nameBuf);
    kbOpen = false;
  } else if (nameLen < sizeof(nameBuf) - 1) {
    nameBuf[nameLen++] = KB_KEYS[i];
    nameBuf[nameLen] = 0;
  }
}

// ---------- galeria pokedex ----------

#define GAL_X 113
#define GAL_Y 112
#define GAL_CELL 80
// v3.57.3 Pokedex Search button in detail view.
#define HUNT_BTN_X 123
#define HUNT_BTN_Y 334
#define HUNT_BTN_W 220
#define HUNT_BTN_H 34

// dibuja una miniatura centrada en su celda; sil=true la pinta en tinta
void drawThumb(const uint8_t *b, int x, int y, int s, bool sil) {
  uint8_t w = b[0], h = b[1], n = b[2];
  const uint8_t *pal = b + 3;
  const uint8_t *d = pal + n * 2;
  int ox = x + (GAL_CELL - w * s) / 2;
  int oy = y + (GAL_CELL - h * s) / 2;
  for (int r = 0; r < h; r++) {
    const uint8_t *row = d + r * w;
    int c = 0;
    while (c < w) {
      uint8_t idx = row[c];
      int run = 1;
      while (c + run < w && row[c + run] == idx) run++;
      if (idx != 0xFF) {
        uint16_t col = sil ? INK_K : (uint16_t)(pal[idx * 2] | (pal[idx * 2 + 1] << 8));
        gfx->fillRect(ox + c * s, oy + r * s, run * s, s, col);
      }
      c += run;
    }
  }
}

static bool galleryMatches(int16_t d){if(d<1||!speciesHasArt(d)||regionOfDex(d)!=galleryRegion)return false;if(galleryFilter==1)return !pet.isRegistered(d);if(galleryFilter==2)return pet.isShinyRegistered(d);if(galleryFilter==3)return pet.isRegistered(d);return true;}
static uint16_t galleryFilteredCount(){uint16_t n=0;for(int16_t i=1;i<=DEX_COUNT;i++)if(galleryMatches(i))n++;return n;}
static int16_t galleryFilteredAt(uint16_t ordinal){for(int16_t d=1;d<=DEX_COUNT;d++){if(galleryMatches(d)){if(!ordinal)return d;--ordinal;}}return -1;}
static int16_t pokeGoalFindNext(int16_t from,int16_t to){
  if(from<1||from>DEX_COUNT||to<1||to>DEX_COUNT)return -1;if(from==to)return from;
  static int16_t first[DEX_COUNT+1],queue[DEX_COUNT+1];
  for(int16_t i=0;i<=DEX_COUNT;i++)first[i]=-1;
  uint16_t head=0,tail=0;first[from]=from;queue[tail++]=from;
  while(head<tail){int16_t cur=queue[head++],opts[MAX_EVO_OPTIONS];uint8_t n=pet.evolutionOptions(cur,opts,MAX_EVO_OPTIONS);for(uint8_t k=0;k<n;k++){int16_t t=opts[k];if(t<1||t>DEX_COUNT||first[t]>=0)continue;first[t]=cur==from?t:first[cur];if(t==to)return first[t];queue[tail++]=t;}}return -1;
}
static int16_t pokeGoalNext(int16_t f,int16_t t){static int16_t a=-1,b=-1,n=-1;if(f!=a||t!=b){a=f;b=t;n=pokeGoalFindNext(f,t);}return n;}
static const char*const pokeFilters[]={"전체","미등록","이로치","등록"};
void renderGallery() {
  if(galleryFilterOpen){chooseBase("포켓몬 도감 필터");for(uint8_t i=0;i<4;i++)chooseRow(i,pokeFilters[i]);chooseFoot("목록으로");gfx->flush();return;}
  if (galleryDetail) {  // vista detalle: se redibuja siempre (animada)
    gfx->fillScreen(RGB565_BLACK);
    gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
    const DexEntry &d = DEX_TBL[galleryDetail];
    bool reg = pet.isRegistered(galleryDetail);
    char head[48];
    snprintf(head, sizeof(head), "N.%03d %s%s", galleryDetail,
             pet.isShinyRegistered(galleryDetail) ? "*" : "",
             reg ? localizedSpeciesName(galleryDetail) : "???");
    gfx->setTextColor(RGB565_BLACK);
    int glen = (int)utf8GlyphCount(head);
    int gts = (glen <= 13) ? 3 : 2;  // auto-encoge nombres largos (no caben a t3)
    uiSetTextSize(gts);
    uiSetCursor(CX - uiTextHalfWidth(head, gts), gts == 3 ? 56 : 60);
    gfx->print(head);
    if (galleryPmd.loaded) {
      // animado y a color si esta registrado; silueta estatica si no (estilo "?")
      drawPmdActM(galleryPmd, PMD_IDLE, CX, 300, reg ? millis() : 0, true, !reg, 6);
    } else {
      const uint8_t *t = thumbs.get(galleryDetail);
      if (t) drawThumb(t, CX - GAL_CELL, 135, 4, !reg);
    }
    if(reg)drawInfoTypePair(creatureType1(galleryDetail),creatureType2(galleryDetail),CX,306);
    // Pokedex Search: selectable even for an unseen silhouette, so it can
    // actually help fill the dex. Unavailable-art entries stay disabled.
    bool canHunt = pet.huntCanTarget(galleryDetail);
    bool huntingThis = pet.huntTargetDex() == galleryDetail;
    uint16_t hb = huntingThis ? C565(0xff, 0xe5, 0x92) : UI_WHITE;
    uint16_t he = (canHunt || huntingThis) ? UI_INK : UI_TRACK;
    gfx->fillRoundRect(HUNT_BTN_X, HUNT_BTN_Y, HUNT_BTN_W, HUNT_BTN_H, 10, hb);
    gfx->drawRoundRect(HUNT_BTN_X, HUNT_BTN_Y, HUNT_BTN_W, HUNT_BTN_H, 10, he);
    char hs[40];
    if (huntingThis && !canHunt) snprintf(hs, sizeof(hs), "찾기 해제 - 지역팩 확인");
    else if (!canHunt) snprintf(hs, sizeof(hs), "탐색 불가");
    else if (huntingThis && pet.huntMisses() >= 5) snprintf(hs, sizeof(hs), "찾는 중 - 다음 확정");
    else if (huntingThis) snprintf(hs, sizeof(hs), "찾는 중 %u/6 - 누르면 해제", pet.huntMisses());
    else snprintf(hs, sizeof(hs), pet.huntTargetDex() ? "찾기 대상으로 변경" : "찾기 대상으로 지정");
    gfx->setTextColor(he);
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth(hs, 1), HUNT_BTN_Y + 12);
    gfx->print(hs);

    gfx->setTextColor(UI_INK);
    uiSetTextSize(1);
    if (pet.huntTargetDex() >= 1) {
      char curHunt[64];
      int16_t hd = pet.huntTargetDex();
      if (pet.isRegistered(hd))
        snprintf(curHunt, sizeof(curHunt), "현재 찾기: N.%03d %s  %u/6", hd, localizedSpeciesName(hd), pet.huntMisses());
      else
        snprintf(curHunt, sizeof(curHunt), "현재 찾기: N.%03d  %u/6", hd, pet.huntMisses());
      uiDrawCenteredFit(curHunt, CX, 362, 420, 1, 1);
    }

    if(pet.pokeGoal==galleryDetail&&!pet.isEgg()&&!pet.currentIsDigimon()){
      char g[112];int16_t next=pokeGoalNext(pet.speciesId,galleryDetail);if(next==pet.speciesId)snprintf(g,sizeof g,"목표 달성");else if(next<1)snprintf(g,sizeof g,"현재 개체에서 이어지는 경로 없음");else snprintf(g,sizeof g,"다음 %s · Lv.%u/%u · 돌봄 40 이상",localizedSpeciesName(next),pet.level(),pet.goalEvolutionLevel(pet.speciesId,next));uiDrawCenteredFit(g,CX,373,310,1,1);
    }
    uiGameButton(120,387,226,29,pet.pokeGoal==galleryDetail?"진화 목표 해제":"진화 목표 지정",UI_BAR_OK,true,1);
    gfx->setTextColor(UI_TRACK);
    uiSetCursor(CX - uiTextHalfWidth(T(S_DETAIL_BACK), 2), 418);
    gfx->print(T(S_DETAIL_BACK));
    // First frame (or any hunt-state change) sends the complete detail page.
    // Subsequent registered-Pokemon frames only transfer the animated sprite
    // band; header/buttons/research text are static. An unseen silhouette is
    // completely static, so after its first full present no panel traffic is
    // needed until the user taps.
    if (gGalleryPanelDex != galleryDetail) {
      gfx->flush();
      gGalleryPanelDex = galleryDetail;
    } else if (reg && galleryPmd.loaded) {
      canvasPresentBand(32, 300);
    }
    return;
  }

  if (!galleryDirty) return;  // la rejilla es estatica
  galleryDirty = false;
  gGalleryPanelDex = -1;

  gfx->fillScreen(RGB565_BLACK);
  gfx->fillCircle(CX, CY, 231, UI_BG_DAY);
  // the region's own name and its own tally: "how much of Johto have I seen"
  // is the question you are actually asking here
  char head[32];
  const RegionInfo &grg = REGIONS[galleryRegion % GAL_REGIONS];
  snprintf(head, sizeof(head), "%s %u/%u", localizedRegionName(galleryRegion % GAL_REGIONS),
           pet.registeredCountRegion(galleryRegion % GAL_REGIONS), (unsigned)regionDexCount(galleryRegion));
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit(head,CX,36,245,2,1);
  gfx->drawRoundRect(92,65,140,34,8,UI_INK);gfx->drawRoundRect(242,65,132,34,8,UI_INK);uiDrawCenteredFit("지역 선택",162,74,126,2,1);uiDrawCenteredFit(pokeFilters[galleryFilter],308,74,118,2,1);
  if(!GAL_SPAN)uiDrawCenteredFit("해당 항목 없음",CX,220,230,2,1);
  for (int r = 0; r < 3; r++) {
    for (int c = 0; c < 3; c++) {
      uint16_t ord = (uint16_t)galleryPage * GAL_PER_PAGE + r * 3 + c;
      int16_t dex = galleryFilteredAt(ord);
      if (dex < 1) break;
      int x = GAL_X + c * GAL_CELL, y = GAL_Y + r * GAL_CELL;
      const uint8_t *t = thumbs.get(dex);
      if (t) {
        drawThumb(t, x, y, 2, !pet.isRegistered(dex));
        if (pet.isShinyRegistered(dex)) {
          gfx->setTextColor(UI_BAR_WARN);
          uiSetTextSize(2);
          uiSetCursor(x + 62, y + 4);
          gfx->print("*");
        }
      } else {
        char num[6];
        snprintf(num, sizeof(num), "%d", dex);
        gfx->drawRoundRect(x+3,y+3,GAL_CELL-6,GAL_CELL-6,8,UI_INK);
        gfx->setTextColor(UI_INK);uiDrawCenteredFit(num,x+GAL_CELL/2,y+20,68,2,1);
        uiDrawCenteredFit("SD 없음",x+GAL_CELL/2,y+42,68,1,1);
      }
      if (pet.huntTargetDex() == dex) {
        // High-contrast hunt marker: the old 1px pale-yellow text disappeared
        // on the bright round-panel background of the physical AMOLED.
        gfx->drawRoundRect(x + 1, y + 1, GAL_CELL - 2, GAL_CELL - 2, 8, UI_BAR_WARN);
        gfx->drawRoundRect(x + 2, y + 2, GAL_CELL - 4, GAL_CELL - 4, 7, UI_BAR_WARN);
        gfx->fillRoundRect(x + 8, y + 57, GAL_CELL - 16, 19, 5, UI_BAR_WARN);
        gfx->setTextColor(UI_INK);
        uiDrawCenteredFit("찾는 중", x + GAL_CELL/2, y + 62, GAL_CELL - 20, 1, 1);
      }
    }
  }
  if(pet.huntTargetDex()>=1){char huntFoot[64];int16_t hd=pet.huntTargetDex();
    if(pet.isRegistered(hd))snprintf(huntFoot,sizeof(huntFoot),"찾는 포켓몬: %s  %u/6",localizedSpeciesName(hd),pet.huntMisses());
    else snprintf(huntFoot,sizeof(huntFoot),"찾는 포켓몬: N.%03d  %u/6",hd,pet.huntMisses());
    gfx->fillRoundRect(96,352,274,15,6,UI_BAR_WARN);gfx->setTextColor(UI_INK);uiDrawCenteredFit(huntFoot,CX,354,258,1,1);
  }
  choosePager(galleryPage,GAL_PAGES,367);chooseFoot("닫기");
  gfx->flush();
}

void galleryTap(int16_t x, int16_t y) {
  if(galleryFilterOpen){int i=chooseRowAt(x,y,4);if(i>=0){galleryFilter=i;galleryPage=0;galleryFilterOpen=false;galleryDirty=true;}else if(y>=391){galleryFilterOpen=false;galleryDirty=true;}return;}
  if (galleryDetail) {
    if(x>=120&&x<=346&&y>=387&&y<=416){sfxPlay(pet.setPokeGoal(pet.pokeGoal==galleryDetail?0:galleryDetail)?SFX_TAP:SFX_DENY);gGalleryPanelDex=-1;return;}
    if (x >= HUNT_BTN_X && x <= HUNT_BTN_X + HUNT_BTN_W &&
        y >= HUNT_BTN_Y && y <= HUNT_BTN_Y + HUNT_BTN_H) {
      if (pet.huntTargetDex() == galleryDetail || pet.huntCanTarget(galleryDetail)) {
        pet.toggleHuntTarget(galleryDetail);
        gGalleryPanelDex = -1;
        sfxPlay(SFX_TAP);
      } else {
        sfxPlay(SFX_DENY);
      }
      return;
    }
    // Any other tap keeps the original detail-view behavior: back to grid.
    galleryDetail = 0;
    galleryPmd.unload();
    galleryDirty = true;
    return;
  }
  if(y>=65&&y<=99){if(x>=92&&x<=232){galleryPick=true;galleryPickFromList=true;rpickPage=0;}else if(x>=242&&x<=374){galleryFilterOpen=true;}return;}
  int page=choosePageTap(x,y,367,galleryPage,GAL_PAGES);if(page>=0){galleryPage=page;galleryDirty=true;return;}
  if(y>=405){galleryOpen=false;galleryPmd.unload();return;}
  if(x<GAL_X||y<GAL_Y||x>=GAL_X+3*GAL_CELL||y>=GAL_Y+3*GAL_CELL)return;
  int c=(x-GAL_X)/GAL_CELL,r=(y-GAL_Y)/GAL_CELL;
  uint16_t ord=(uint16_t)galleryPage*GAL_PER_PAGE+r*3+c;
  int16_t dex=galleryFilteredAt(ord);
  if (dex < 1 || dex > DEX_COUNT) return;
  galleryDetail = dex;
  galleryPmd.load(dex, pet.isShinyRegistered(dex));
}

static void uiTintBand(int x, int y, int w, int h, int r,
                       uint16_t tint, uint8_t mixNum, uint8_t mixDen) {
  if (w <= 0 || h <= 0) return;
  if (r < 0) r = 0;
  if (r > w / 2) r = w / 2;
  if (r > h / 2) r = h / 2;
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) {
    gfx->fillRoundRect(x, y, w, h, r, lerp565(UI_BG_DAY, tint, mixNum, mixDen));
    return;
  }
  const int rr = r * r;
  for (int yy = 0; yy < h; ++yy) {
    int inset = 0;
    if (r > 0 && yy < r) {
      int dy = r - 1 - yy;
      inset = r - (int)sqrtf((float)(rr - dy * dy));
    } else if (r > 0 && yy >= h - r) {
      int dy = yy - (h - r);
      inset = r - (int)sqrtf((float)(rr - dy * dy));
    }
    int xs = x + inset;
    int xe = x + w - inset;
    if (xs < 0) xs = 0;
    if (xe > LCD_WIDTH) xe = LCD_WIDTH;
    if (xs >= xe) continue;
    uint16_t *row = fb + (uint32_t)(y + yy) * LCD_WIDTH + xs;
    for (int xx = xs; xx < xe; ++xx) {
      *row = lerp565(*row, tint, mixNum, mixDen);
      ++row;
    }
  }
}

static void drawTopHudBand() {
  // v3.108.12: edge-to-edge header HUD. The previous rounded 430px band left
  // small strips of biome visible at the panel edge. Tint the whole top chord
  // instead, with only a modest extra darkening for text/battery readability.
  uiTintBand(0, 0, LCD_WIDTH, 112, 0, C565(0x0c, 0x12, 0x28), 5, 16);
}

static void drawBottomHudBand() {
  // v3.108.12: begin exactly at the cached lower-panel boundary and continue
  // to the last display row. This prevents both side/bottom gaps and the old
  // 304..311 strip from being repainted by partial HOME frames.
  uiTintBand(0, 312, LCD_WIDTH, LCD_HEIGHT - 312, 0,
             C565(0x0c, 0x12, 0x28), 5, 16);
}

void drawBattery() {
  int pc = batPercent();
  if (pc < 0) return;  // no battery connected
  uint16_t mv = batVoltageMv();
  bool charging = batCharging();

  // v3.57.2: show both a stable percentage and the real cell voltage.  The
  // icon/percentage group is centered in the top chord of the round display.
  int w = 24, h = 11;
  int x = CX - 32, y = 10;
  uint16_t col = charging ? UI_BAR_OK
                 : (pc >= 35) ? inkColor()
                 : (pc >= 15) ? UI_BAR_WARN
                              : UI_BAR_BAD;

  gfx->drawRoundRect(x, y, w, h, 2, col);
  gfx->fillRect(x + w, y + 3, 3, 5, col);
  int fw = (w - 4) * pc / 100;
  if (fw > 0) gfx->fillRect(x + 2, y + 2, fw, h - 4, col);

  if (charging) {
    uint16_t bolt = C565(0xff, 0xd9, 0x4a);
    int bx = x + w / 2;
    gfx->fillTriangle(bx + 3, y + 1, bx - 4, y + 6, bx + 1, y + 6, bolt);
    gfx->fillTriangle(bx - 1, y + 5, bx + 4, y + 5, bx - 3, y + 10, bolt);
  }

  char pct[8];
  snprintf(pct, sizeof(pct), "%d%%", pc);
  gfx->setTextColor(col);
  uiSetTextSize(1);
  uiSetCursor(x + w + 8, y + 1);
  gfx->print(pct);

  if (mv) {
    char volts[10];
    snprintf(volts, sizeof(volts), "%u.%02uV", mv / 1000U, (mv % 1000U) / 10U);
    gfx->setTextColor(inkColor());
    uiSetTextSize(1);
    uiSetCursor(CX - uiTextHalfWidth(volts, 1), 26);
    gfx->print(volts);
  }
}

// v3.108.16: main HUD text uses a true 1 px white outline instead of the
// old single down-right shadow. Four orthogonal passes keep the glyph edge
// readable over bright/complex habitats without the cost of an 8-pass stroke.
static void uiDrawCenteredFitShadowed(const char *s, int16_t centerX, int16_t y,
                                      int16_t maxWidth, uint8_t preferred,
                                      uint8_t minimum, uint16_t fg) {
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(s, centerX - 1, y,     maxWidth, preferred, minimum);
  uiDrawCenteredFit(s, centerX + 1, y,     maxWidth, preferred, minimum);
  uiDrawCenteredFit(s, centerX,     y - 1, maxWidth, preferred, minimum);
  uiDrawCenteredFit(s, centerX,     y + 1, maxWidth, preferred, minimum);
  gfx->setTextColor(fg);
  uiDrawCenteredFit(s, centerX, y, maxWidth, preferred, minimum);
}

static void uiPrintShadowed(const char *s, int16_t x, int16_t y,
                            uint8_t size, uint16_t fg) {
  uiSetTextSize(size);
  gfx->setTextColor(UI_WHITE);
  uiSetCursor(x - 1, y); gfx->print(s);
  uiSetCursor(x + 1, y); gfx->print(s);
  uiSetCursor(x, y - 1); gfx->print(s);
  uiSetCursor(x, y + 1); gfx->print(s);
  gfx->setTextColor(fg);
  uiSetCursor(x, y); gfx->print(s);
}

void drawHeader(const char *name, uint16_t nameColor, const char *msg) {
  drawBattery();

  // v3.108.10: keep the habitat visible, but restore a very light
  // darkened band behind the header so the user-provided biome art still shows.
  // v3.108.15: lift both header lines by 4 px so the status text no longer
  // crowds the care-slot boxes that begin at y=112.
  constexpr int HEADER_NAME_Y = 55;
  constexpr int HEADER_STATUS_Y = 84;

  // v3.108.20: keep the main HUD deliberately simple and high-contrast.
  // The top band is already darkened, so solid white text reads more cleanly
  // than the previous black glyph + white outline treatment.
  (void)nameColor;
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(name, CX, HEADER_NAME_Y, 390, 3, 2);

  // Status is read constantly during play. Prefer the larger scale, but keep
  // long Korean status messages on one line instead of clipping them.
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(msg, CX, HEADER_STATUS_Y, 410, 3, 2);
}

static void drawDigiCeremony(){
  uint32_t now=millis();float t=pet.ceremonyT();bool panic=pet.ceremony==CER_RUNAWAY;
  uint16_t id=digimonIndex(pet.speciesId);int x=CX;uint8_t frame=0;bool flip=false,silhouette=false;
  if(panic){
    for(int i=0;i<46;i++){
      int rx=(i*47+now/3)%466,ry=(i*91+now/2)%470;
      gfx->drawLine(rx,ry,rx-3,ry+12,C565(0x6a,0x84,0xb0));
    }
    if(t<0.30f){
      frame=digiMotionFrame(DIGI_MOTION_HURT,now);
      x=CX+(int)(4*sinf(now*0.04f));
    }else{
      x=CX-(int)(((t-0.30f)/0.70f)*(CX+120));
      frame=digiMotionFrame(DIGI_MOTION_WALK,now);
      // Walking left: source art already faces left, so do not mirror.
      flip=false;
      silhouette=t>0.6f&&((now/160)%2==0);
    }
    if(!drawDigiFrameCentered(id,frame,x,PET_GROUND,0,flip,silhouette,pet.shiny))
      drawDigiMissingGlyph(x,PET_GROUND,2,false);
    return;
  }
  int gcy=PET_GROUND-96;
  for(int k=0;k<4;k++){
    int r=60+k*34+(int)(10*sinf(now*0.02f));
    gfx->drawCircle(CX,gcy,r,C565(0xff,0xdf,0x8a));
  }
  for(int i=0;i<16;i++){
    int px=(i*71+28)%466,py=410-(int)((now/8+i*70)%360);if(py<30)continue;
    if(i%4==0)drawMap(SPR_HEART,32,px-8,py-8,1,false);
    else gfx->fillRect(px,py,4,4,(i%2)?C565(0xff,0xe7,0x9f):C565(0xff,0x9a,0xc0));
  }
  if(t<0.45f)frame=digiMotionFrame(DIGI_MOTION_POSE,now);
  else{
    x=CX+(int)(((t-0.45f)/0.55f)*(CX+140));
    frame=digiMotionFrame(DIGI_MOTION_WALK,now);
    // Walking right: mirror the left-facing source art.
    flip=true;
  }
  if(!drawDigiFrameCentered(id,frame,x,PET_GROUND,0,flip,false,pet.shiny))
    drawDigiMissingGlyph(x,PET_GROUND,2,false);
  if(pet.showHeart())drawMap(SPR_HEART,32,x+50,PET_GROUND-190,2,false);
}

// animacion de la ceremonia (10s): despedida = reverencia con corazones y se
// aleja caminando; escapada = se asusta y sale corriendo. Sustituye al idle.
void drawCeremony() {
  if(pet.currentIsDigimon()){drawDigiCeremony();return;}
  if (!pmd.loaded) { drawPet(); return; }  // respaldo si no hay sprite PMD
  uint32_t now = millis();
  float t = pet.ceremonyT();               // 0..1 a lo largo de los 10s
  bool panic = (pet.ceremony == CER_RUNAWAY);
  int x = CX, y = PET_GROUND;
  uint8_t act = PMD_IDLE;

  if (panic) {
    // final triste: penumbra azulada + lluvia
    for (int i = 0; i < 46; i++) {
      int rx = (i * 47 + now / 3) % 466;
      int ry = (i * 91 + now / 2) % 470;
      gfx->drawLine(rx, ry, rx - 3, ry + 12, C565(0x6a, 0x84, 0xb0));
    }
    bool fade = false;
    if (t < 0.30f) {                       // cabizbajo, temblando
      act = pmd.has(PMD_HURT) ? PMD_HURT : PMD_IDLE;
      x = CX + (int)(4 * sinf(now * 0.04f));
    } else {                               // se aleja despacio y se desvanece
      act = pmd.has(PMD_WALKL) ? PMD_WALKL : PMD_IDLE;
      x = CX - (int)(((t - 0.30f) / 0.70f) * (CX + 120));
      fade = (t > 0.6f) && ((now / 160) % 2 == 0);  // parpadea hacia la silueta
    }
    drawPmdAct(act, x, y, now, true, fade, 5);  // fade=silueta: se difumina al irse
    // lagrima cayendo del bicho
    if (t < 0.55f) {
      int ty = y - 150 + (int)((now / 6) % 40);
      gfx->fillRect(x + 6, ty, 3, 6, C565(0x9a, 0xc4, 0xe8));
    }
    return;
  }

  // despedida epica: halo dorado pulsante + chispas y corazones que ascienden
  int gcy = PET_GROUND - 96;
  for (int k = 0; k < 4; k++) {
    int r = 60 + k * 34 + (int)(10 * sinf(now * 0.02f));
    gfx->drawCircle(CX, gcy, r, C565(0xff, 0xdf, 0x8a));
  }
  for (int i = 0; i < 16; i++) {
    int px = (i * 71 + 28) % 466;
    int py = 410 - (int)((now / 8 + i * 70) % 360);   // suben y reaparecen abajo
    if (py < 30) continue;
    if (i % 4 == 0) drawMap(SPR_HEART, 32, px - 8, py - 8, 1, false);  // corazoncito
    else gfx->fillRect(px, py, 4, 4, (i % 2) ? C565(0xff, 0xe7, 0x9f) : C565(0xff, 0x9a, 0xc0));
  }

  if (t < 0.45f) {                         // reverencia / pose de despedida
    act = pmd.has(PMD_POSE) ? PMD_POSE : (pmd.has(PMD_NOD) ? PMD_NOD : PMD_IDLE);
  } else {                                 // se aleja por la derecha
    act = pmd.has(PMD_WALKR) ? PMD_WALKR : PMD_IDLE;
    x = CX + (int)(((t - 0.45f) / 0.55f) * (CX + 140));
  }
  drawPmdAct(act, x, y, now, true, false, 5);
  if (pet.showHeart())                     // corazon grande siguiendo al bicho
    drawMap(SPR_HEART, 32, x + 50, y - 190, 2, false);
}

// dialogo de decision (2 botones apilados): evolucionar/mantener o despedirse/quedaros
// The two confirm buttons' hit areas, so a test can hold them to UI_TAP_MIN and
// prove they do not overlap without restating the numbers.
void uiConfirmRects(int *b1Top, int *b1Bot, int *b2Top, int *b2Bot) {
  *b1Top = CONFIRM_B1_Y;
  *b1Bot = CONFIRM_B1_Y + CONFIRM_BTN_H;
  *b2Top = CONFIRM_B2_Y;
  *b2Bot = CONFIRM_B2_Y + CONFIRM_BTN_H;
}

// Draws the panel and its two buttons. sub1/sub2 are optional lines between the
// question and the buttons -- what the choice COSTS, which for anything
// irreversible has to be on screen before the tap, not after it.
void drawConfirmPanel(const char *q, const char *sub1, const char *sub2,
                      uint16_t subCol, const char *o1, uint16_t c1, uint16_t t1,
                      const char *o2, uint16_t c2, uint16_t t2) {
  gfx->fillRoundRect(CONFIRM_X, CONFIRM_Y, CONFIRM_W, CONFIRM_H, 16, UI_WHITE);
  gfx->drawRoundRect(CONFIRM_X, CONFIRM_Y, CONFIRM_W, CONFIRM_H, 16, UI_INK);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(q, 2), 176);
  gfx->print(q);
  if (sub1 || sub2) {
    uiSetTextSize(1);
    gfx->setTextColor(subCol);
    if (sub1) {
      uiSetCursor(CX - uiTextHalfWidth(sub1, 1), sub2 ? 188 : 194);
      gfx->print(sub1);
    }
    if (sub2) {
      uiSetCursor(CX - uiTextHalfWidth(sub2, 1), 197);
      gfx->print(sub2);
    }
    uiSetTextSize(2);
    gfx->setTextColor(UI_INK);
  }
  gfx->fillRoundRect(CONFIRM_BTN_X, CONFIRM_B1_Y, CONFIRM_BTN_W, CONFIRM_BTN_H, 12, c1);
  gfx->setTextColor(t1);
  uiSetCursor(CX - uiTextHalfWidth(o1, 2), CONFIRM_B1_Y + 18);
  gfx->print(o1);
  gfx->fillRoundRect(CONFIRM_BTN_X, CONFIRM_B2_Y, CONFIRM_BTN_W, CONFIRM_BTN_H, 12, c2);
  gfx->setTextColor(t2);
  uiSetCursor(CX - uiTextHalfWidth(o2, 2), CONFIRM_B2_Y + 18);
  gfx->print(o2);
}


static void drawJogressPreviewPanel() {
  const uint16_t src = digimonIndex(pet.speciesId);
  const uint16_t jt = pet.jogressTarget();
  const bool valid = src < DIGI_SPECIES_COUNT && jt < DIGI_SPECIES_COUNT && jt != DIGI_NO_FUSION;
  const bool seen = valid && pet.isDigiRegistered(jt);

  // Keep the established confirm hit boxes unchanged; the preview simply
  // extends the visual card upward into otherwise-unused screen space.
  gfx->fillRoundRect(58, 84, 350, 260, 18, UI_WHITE);
  gfx->drawRoundRect(58, 84, 350, 260, 18, UI_INK);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiDrawCenteredFit("조그레스 미리보기", CX, 96, 300, 2, 1);

  if (valid) {
    bool srcDrawn = drawDigiFrameCentered(src, digiMotionFrame(DIGI_MOTION_IDLE, millis()), 135, 187, 1, false, false, pet.shiny);
    bool dstDrawn = drawDigiFrameCentered(jt, 2, 331, 187, 1, false, !seen, pet.shiny && seen);
    if (!srcDrawn) {
      gfx->fillCircle(135, 162, 22, UI_TRACK); gfx->drawCircle(135, 162, 22, UI_INK);
      gfx->setTextColor(UI_WHITE); uiDrawCenteredFit("?", 135, 151, 28, 2, 1);
    }
    if (!dstDrawn) {
      gfx->fillCircle(331, 162, 22, seen ? UI_TRACK : UI_INK); gfx->drawCircle(331, 162, 22, UI_INK);
      gfx->setTextColor(UI_WHITE); uiDrawCenteredFit("?", 331, 151, 28, 2, 1);
    }
    gfx->setTextColor(UI_INK);
    uiSetTextSize(1);
    uiDrawCenteredFit(digimonNameKoShort(src), 135, 188, 116, 1, 1);
    uiDrawCenteredFit(seen ? digimonNameKoShort(jt) : "???", 331, 188, 116, 1, 1);

    char quick[92];
    digiJogressQuickLine(src, quick, sizeof(quick));
    gfx->setTextColor(UI_BAR_OK);
    uiSetTextSize(1);
    if (quick[0]) uiDrawCenteredFit(quick, CX, 119, 300, 1, 1);
    else uiDrawCenteredFit("소재 조건 충족", CX, 119, 220, 1, 1);
    gfx->setTextColor(UI_BAR_WARN);
    uiDrawCenteredFit("+", CX, 154, 40, 3, 2);
  } else {
    gfx->setTextColor(UI_TRACK);
    uiSetTextSize(2);
    uiDrawCenteredFit("조그레스 조건을 확인해 주세요", CX, 150, 300, 2, 1);
  }

  gfx->fillRoundRect(CONFIRM_BTN_X, CONFIRM_B1_Y, CONFIRM_BTN_W, CONFIRM_BTN_H, 12, UI_BAR_OK);
  gfx->setTextColor(UI_WHITE);
  uiSetTextSize(2);
  uiDrawCenteredFit("조그레스", CX, CONFIRM_B1_Y + 18, 240, 2, 1);
  gfx->fillRoundRect(CONFIRM_BTN_X, CONFIRM_B2_Y, CONFIRM_BTN_W, CONFIRM_BTN_H, 12, UI_TRACK);
  gfx->setTextColor(UI_INK);
  uiDrawCenteredFit("취소", CX, CONFIRM_B2_Y + 18, 240, 2, 1);
}

static void openNormalEvolutionDialog() {
  // Digimon normal evolution has its own deterministic route resolver.
  // v3.109.3's Pokemon branch picker called eligibleEvolutionOptions(), which
  // intentionally returns 0 for Digimon, so a ready Digimon could show the
  // evolution CTA but tapping it opened no confirmation dialog. Keep Digimon
  // on the established Pet::evolve() path and reserve the picker for Pokemon.
  evoPickCount = 0;
  evoPickPage = 0;
  evoPickTarget = -1;
  evoPickConfirm = false;
  if (pet.currentIsDigimon()) {
    choiceKind = pet.canEvolveNow() ? 1 : 0;
    return;
  }
  evoPickCount = pet.eligibleEvolutionOptions(evoPickOpts, MAX_EVO_OPTIONS);
  choiceKind = evoPickCount > 1 ? 5 : (evoPickCount == 1 ? 1 : 0);
}

static void drawEvolutionPickerPanel() {
  if (evoPickCount == 0) { choiceKind = 0; return; }
  if (evoPickConfirm && evoPickTarget >= 1) {
    char q[96];
    snprintf(q, sizeof(q), "%s로 진화할까요?", creatureName(evoPickTarget));
    drawConfirmPanel(q, nullptr, nullptr, UI_INK,
                     "진화", UI_BAR_BAD, UI_WHITE,
                     "뒤로", UI_TRACK, UI_INK);
    return;
  }

  gfx->fillRoundRect(48, 42, 370, 374, 20, UI_WHITE);
  gfx->drawRoundRect(48, 42, 370, 374, 20, UI_INK);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiDrawCenteredFit("진화 선택", CX, 56, 250, 2, 1);

  const uint8_t perPage = 4;
  const uint8_t pages = (uint8_t)((evoPickCount + perPage - 1) / perPage);
  if (evoPickPage >= pages) evoPickPage = pages - 1;
  const uint8_t start = evoPickPage * perPage;
  for (uint8_t row = 0; row < perPage; row++) {
    uint8_t idx = start + row;
    if (idx >= evoPickCount) break;
    const int y = 84 + row * 68;
    const int16_t target = evoPickOpts[idx];
    gfx->fillRoundRect(68, y, 330, 64, 12, C565(0xf3,0xf5,0xf7));
    gfx->drawRoundRect(68, y, 330, 64, 12, UI_INK);
    const uint8_t *th = thumbs.get(target);
    if (th) drawThumb(th, 82, y, 2, false);
    else {
      gfx->fillCircle(114, y + 30, 22, UI_TRACK);
      gfx->setTextColor(UI_WHITE); uiDrawCenteredFit("?", 114, y + 20, 30, 2, 1);
    }
    gfx->setTextColor(UI_INK);
    uiSetTextSize(2);
    uiDrawCenteredFit(creatureName(target), 262, y + 20, 230, 2, 1);
    uiSetTextSize(1);
    gfx->setTextColor(pet.isRegistered(target) ? UI_BAR_OK : UI_TRACK);
    uint8_t it1=creatureType1(target),it2=creatureType2(target);
    if(it1<TYPE_COUNT)drawInfoSprite(UI_INFO_TYPES[it1],158,y+40);
    if(it2<TYPE_COUNT)drawInfoSprite(UI_INFO_TYPES[it2],180,y+40);
    uiDrawCenteredFit(pet.isRegistered(target) ? "도감 등록" : "미등록", 286, y + 44, 130, 1, 1);
  }

  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  if (pages > 1) {
    if (evoPickPage > 0) uiDrawCenteredFit("<", 100, 371, 60, 3, 2);
    char pg[24]; snprintf(pg, sizeof(pg), "%u / %u", (unsigned)evoPickPage + 1, (unsigned)pages);
    uiDrawCenteredFit(pg, CX, 378, 100, 1, 1);
    if (evoPickPage + 1 < pages) uiDrawCenteredFit(">", 366, 371, 60, 3, 2);
  }
  gfx->setTextColor(UI_TRACK);
  uiDrawCenteredFit("취소", CX, 400, 120, 2, 1);
}

static bool evolutionPickerTap(int16_t x, int16_t y) {
  if (choiceKind != 5) return false;
  choiceUntil = millis() + 30000UL;
  if (evoPickConfirm) {
    int c1t, c1b, c2t, c2b;
    uiConfirmRects(&c1t, &c1b, &c2t, &c2b);
    const bool inX = x >= CONFIRM_BTN_X && x <= CONFIRM_BTN_X + CONFIRM_BTN_W;
    if (inX && y >= c1t && y <= c1b) {
      int16_t old = pet.speciesId;
      if (pet.evolveTo(evoPickTarget)) {
        evoPmd.load(old, pet.shiny);
        cardOpen = false;
      }
      choiceKind = 0;
      evoPickConfirm = false;
      sfxPlay(SFX_TAP);
      return true;
    }
    if (inX && y >= c2t && y <= c2b) {
      evoPickConfirm = false;
      evoPickTarget = -1;
      sfxPlay(SFX_TAP);
      return true;
    }
    return true;
  }

  const uint8_t perPage = 4;
  const uint8_t pages = (uint8_t)((evoPickCount + perPage - 1) / perPage);
  const uint8_t start = evoPickPage * perPage;
  if (x >= 68 && x <= 398) {
    for (uint8_t row = 0; row < perPage; row++) {
      const int yy = 84 + row * 68;
      uint8_t idx = start + row;
      if (idx < evoPickCount && y >= yy && y <= yy + 64) {
        evoPickTarget = evoPickOpts[idx];
        evoPickConfirm = true;
        sfxPlay(SFX_TAP);
        return true;
      }
    }
  }
  if (pages > 1 && y >= 356 && y <= 398) {
    if (x <= 160 && evoPickPage > 0) { evoPickPage--; sfxPlay(SFX_TAP); return true; }
    if (x >= 306 && evoPickPage + 1 < pages) { evoPickPage++; sfxPlay(SFX_TAP); return true; }
  }
  if (y >= 390 && x >= 160 && x <= 306) {
    choiceKind = 0;
    evoPickTarget = -1;
    evoPickConfirm = false;
    sfxPlay(SFX_TAP);
    return true;
  }
  return true;
}

void drawChoiceDialog() {
  if (choiceKind == 5) {
    drawEvolutionPickerPanel();
    return;
  }
  if (choiceKind == 4) {
    drawJogressPreviewPanel();
    return;
  }
  const char *q, *o1, *o2;
  const char *sub1 = nullptr, *sub2 = nullptr;
  uint16_t c1, c2, t1, t2;
  if (choiceKind == 1) {  // normal evolution
    q = T(S_EVO_Q); o1 = T(S_EVO_TAP); o2 = T(S_EVO_KEEP);
    c1 = UI_BAR_BAD; t1 = UI_WHITE; c2 = UI_TRACK; t2 = UI_INK;
  } else if (choiceKind == 3) {   // voluntary ending, opened only from menu
    q = T(S_FAR_Q);
    o1 = T(S_FAR_GO); o2 = T(S_FAR_STAY);
    c1 = UI_BAR_WARN; t1 = UI_INK; c2 = UI_BAR_OK; t2 = UI_WHITE;
  } else {                // despedida
    q = T(S_FAR_Q); o1 = T(S_FAR_GO); o2 = T(S_FAR_STAY);
    c1 = UI_BAR_WARN; t1 = UI_INK; c2 = UI_BAR_OK; t2 = UI_WHITE;
  }
  drawConfirmPanel(q, sub1, sub2, UI_BAR_BAD, o1, c1, t1, o2, c2, t2);
}

// boton-CTA rojo y grande para evolucionar (pulsa para llamar la atencion)
void drawEvolveButton() {
  uint32_t now = millis();
  int p = (int)(5 * sinf(now * 0.006f));  // late: -5..5
  int x = EVO_BTN_X - p, y = EVO_BTN_Y - p, w = EVO_BTN_W + 2 * p, h = EVO_BTN_H + 2 * p;
  gfx->fillRoundRect(x, y, w, h, 18, UI_BAR_BAD);
  gfx->drawRoundRect(x, y, w, h, 18, UI_WHITE);
  gfx->drawRoundRect(x + 2, y + 2, w - 4, h - 4, 16, UI_WHITE);
  gfx->setTextColor(UI_WHITE);
  uiSetTextSize(3);
  const char *t = T(S_EVO_TAP);
  uiSetCursor(CX - uiTextHalfWidth(t, 3), y + h / 2 - 11);
  gfx->print(t);
}

// boton-CTA dorado de despedida: "<nombre> quiere decirte algo..."
void drawFarewellButton() {
  uint32_t now = millis();
  int p = (int)(4 * sinf(now * 0.005f));
  int x = FAR_BTN_X - p, y = FAR_BTN_Y - p, w = FAR_BTN_W + 2 * p, h = FAR_BTN_H + 2 * p;
  gfx->fillRoundRect(x, y, w, h, 16, UI_BAR_WARN);
  gfx->drawRoundRect(x, y, w, h, 16, UI_INK);
  char buf[96];
  const char *nm = pet.nick[0] ? pet.nick : creatureName(pet.speciesId);
  snprintf(buf, sizeof(buf), T(S_FAREWELL_BTN), nm);
  gfx->setTextColor(UI_INK);
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(buf, 2), y + h / 2 - 8);
  gfx->print(buf);
}

// boton-CTA sombrio de escapada por abandono: "<nombre> se siente abandonado..."
// (final triste: azul-gris oscuro, latido lento y apagado)
void drawRunawayButton() {
  uint32_t now = millis();
  int p = (int)(3 * sinf(now * 0.003f));
  int x = FAR_BTN_X - p, y = FAR_BTN_Y - p, w = FAR_BTN_W + 2 * p, h = FAR_BTN_H + 2 * p;
  gfx->fillRoundRect(x, y, w, h, 16, C565(0x3a, 0x44, 0x5a));
  gfx->drawRoundRect(x, y, w, h, 16, C565(0x70, 0x80, 0x98));
  char buf[96];
  const char *nm = pet.nick[0] ? pet.nick : creatureName(pet.speciesId);
  snprintf(buf, sizeof(buf), T(S_RUNAWAY_BTN), nm);
  gfx->setTextColor(C565(0xc8, 0xd2, 0xe0));
  uiSetTextSize(2);
  uiSetCursor(CX - uiTextHalfWidth(buf, 2), y + h / 2 - 8);
  gfx->print(buf);
}

// v3.107.0: evolution and Jogress share the same timing, but no longer look
// identical. Normal evolution gets warm data motes and a tightening ring;
// Jogress uses two coloured data streams that visibly merge into one core.
static void drawEvolutionTransitionOverlay(uint32_t now, bool jogress) {
  float t=pet.evolveT();
  int cx=CX, cy=PET_GROUND-96;
  uint16_t a=jogress?C565(0x43,0xd7,0xff):C565(0xff,0xc8,0x4a);
  uint16_t b=jogress?C565(0xeb,0x62,0xd8):C565(0x73,0xb8,0xff);

  // Data ring closes toward the new form. Three offset arcs keep the effect
  // readable on the round AMOLED without filling the entire screen white.
  int ring=152-(int)(82*t)+(int)(5*sinf(now*0.018f));
  for(int k=0;k<3;k++){
    int r=ring+k*8;
    if(r>10) gfx->drawCircle(cx,cy,r,(k&1)?a:b);
  }

  if(jogress){
    int sep=(int)(118*(1.0f-t));
    if(sep<8) sep=8;
    int lx=cx-sep, rx=cx+sep;
    gfx->drawCircle(lx,cy,18+(int)(5*sinf(now*0.02f)),a);
    gfx->drawCircle(rx,cy,18+(int)(5*cosf(now*0.02f)),b);
    // Two streams converge from left/right. Their deterministic phase avoids
    // RAM particle state and therefore cannot leak across an interrupted save.
    for(int i=0;i<14;i++){
      float q=(float)((now/24+i*17)%100)/100.0f;
      float m=t*1.35f+q*0.35f;
      if(m>1.0f) m=1.0f;
      int yoff=(int)(sinf(i*1.7f+now*0.01f)*34*(1.0f-m));
      int x1=lx+(int)((cx-lx)*m), x2=rx+(int)((cx-rx)*m);
      gfx->fillRect(x1-2,cy+yoff-2,5,5,(i&1)?UI_WHITE:a);
      gfx->fillRect(x2-2,cy-yoff-2,5,5,(i&1)?UI_WHITE:b);
    }
    if(t>0.55f){
      gfx->setTextColor((now/120)&1?a:b);
      uiDrawCenteredFit("JOGRESS",CX,72,190,2,1);
    }
  } else {
    // Ordinary evolution: rising code-like motes, warmer and less busy than
    // the fusion path so the two ceremonies are distinguishable immediately.
    for(int i=0;i<12;i++){
      int px=cx-126+((i*47+(int)(now/9))%252);
      int py=cy+108-((int)(now/13+i*29)%190);
      int sz=(i%3)+2;
      gfx->fillRect(px,py,sz,sz,(i&1)?a:b);
    }
    if(t>0.68f){
      gfx->setTextColor(a);
      uiDrawCenteredFit("EVOLUTION",CX,72,190,2,1);
    }
  }

  // A coloured cross precedes the existing white final flash and gives the
  // reveal a clear anticipation frame without adding image assets.
  if(t>0.82f && t<0.93f){
    int len=40+(int)((t-0.82f)*650.0f);
    gfx->drawLine(cx-len,cy,cx+len,cy,a);
    gfx->drawLine(cx,cy-len,cx,cy+len,b);
  }
}

// animacion epica de evolucion: halo radial + rayos giratorios + parpadeo del
// sprite acelerando + chispas que salen disparadas + fogonazo final
void drawEvolveFX(uint32_t now) {
  float t = pet.evolveT();          // 0..1
  int cx = CX, cy = PET_GROUND - 96;

  // halo radial que crece y pulsa
  int halo = 36 + (int)(t * 150) + (int)(8 * sinf(now * 0.02f));
  for (int k = 0; k < 4; k++) {
    int r = halo - k * 7;
    if (r > 0) gfx->drawCircle(cx, cy, r, UI_WHITE);
  }
  // rayos giratorios desde el centro del bicho
  float base = now * 0.004f;
  for (int i = 0; i < 12; i++) {
    float a = base + i * (float)(PI / 6);
    int len = 90 + (int)(70 * (0.5f + 0.5f * sinf(now * 0.012f + i)));
    gfx->drawLine(cx, cy, cx + (int)(cosf(a) * len), cy + (int)(sinf(a) * len), UI_WHITE);
  }
  drawEvolutionTransitionOverlay(now, false);
  // parpadeo entre la forma ANTERIOR y la NUEVA (siluetas), acelerando; al
  // final (t>0.9) se queda fija en la nueva para el fogonazo de revelado
  int period = 60 + (int)(220 * (1.0f - t));
  bool showOld = t < 0.9f && evoPmd.loaded && ((now / period) % 2) == 0;
  if (showOld) drawPmdActM(evoPmd, PMD_IDLE, cx, PET_GROUND, 0, true, true, 5);
  else drawPmdAct(PMD_IDLE, cx, PET_GROUND, 0, true, true, 5);
  // chispas que salen disparadas
  for (int i = 0; i < 10; i++) {
    float a = i * (float)(PI / 5) + t * 4.0f;
    int d = (int)((now / 14 + i * 33) % 200);
    int sx = cx + (int)(cosf(a) * d), sy = cy + (int)(sinf(a) * d);
    gfx->fillRect(sx - 2, sy - 2, 5, 5, (i & 1) ? C565(0xff, 0xe0, 0x70) : UI_WHITE);
  }
  // fogonazo final antes de revelar la forma nueva
  if (t > 0.9f) gfx->fillCircle(cx, cy, (int)(300 * (t - 0.9f) / 0.1f), UI_WHITE);
}

// Digimon keep the same halo/rays/sparks/timing as Pokemon evolution, but
// the creature sprite itself stays on DGI frame 2 for the whole transformation.
// This removes the visible 1<->2 wobble while old/new silhouettes alternate.
static bool drawDigiEvolutionForm(uint16_t spriteId, bool silhouette) {
  return drawDigiFrameCentered(spriteId,2,CX,PET_GROUND,0,false,silhouette,pet.shiny);
}

static void drawDigiEvolveFX(uint32_t now) {
  float t=pet.evolveT();
  int cx=CX,cy=PET_GROUND-96;
  int halo=36+(int)(t*150)+(int)(8*sinf(now*0.02f));
  for(int k=0;k<4;k++){int r=halo-k*7;if(r>0)gfx->drawCircle(cx,cy,r,UI_WHITE);}
  float base=now*0.004f;
  for(int i=0;i<12;i++){
    float a=base+i*(float)(PI/6);
    int len=90+(int)(70*(0.5f+0.5f*sinf(now*0.012f+i)));
    gfx->drawLine(cx,cy,cx+(int)(cosf(a)*len),cy+(int)(sinf(a)*len),UI_WHITE);
  }
  drawEvolutionTransitionOverlay(now, pet.evolvingJogress());
  uint16_t current=digimonIndex(pet.speciesId);
  uint16_t previous=isDigimonId(pet.prevSpeciesId)?digimonIndex(pet.prevSpeciesId):current;
  int period=60+(int)(220*(1.0f-t));
  bool showOld=t<0.9f&&((now/period)%2)==0;
  bool silhouette=t<0.82f;
  bool digiDrawn=drawDigiEvolutionForm(showOld?previous:current,silhouette);
  if(!digiDrawn&&showOld)digiDrawn=drawDigiEvolutionForm(current,silhouette);
  if(!digiDrawn)drawDigiMissingGlyph(CX,PET_GROUND,2,false);
  for(int i=0;i<10;i++){
    float a=i*(float)(PI/5)+t*4.0f;int d=(int)((now/14+i*33)%200);
    int sx=cx+(int)(cosf(a)*d),sy=cy+(int)(sinf(a)*d);
    gfx->fillRect(sx-2,sy-2,5,5,(i&1)?C565(0xff,0xe0,0x70):UI_WHITE);
  }
  if(t>0.9f){
    uint16_t flash=pet.evolvingJogress()?((now/70)&1?UI_WHITE:C565(0xb9,0xf5,0xff)):UI_WHITE;
    gfx->fillCircle(cx,cy,(int)(300*(t-0.9f)/0.1f),flash);
  }
}

static void drawEvolutionResultCard() {
  uint32_t now=millis();
  if(!evolveResultUntil || (int32_t)(evolveResultUntil-now)<=0){ evolveResultUntil=0; return; }
  uint16_t accent=evolveResultJogress?C565(0x76,0xd8,0xd0):C565(0xf0,0xc6,0x56);
  gfx->fillRoundRect(48,128,370,190,18,C565(0x18,0x20,0x2c));
  gfx->drawRoundRect(48,128,370,190,18,accent);
  gfx->fillRoundRect(60,140,6,166,3,accent);
  gfx->setTextColor(accent);
  uiDrawCenteredFit(evolveResultJogress?"JOGRESS COMPLETE":"EVOLUTION COMPLETE",CX,143,320,2,1);

  const char *from=isCreatureId(evolveResultFromDex)?creatureName(evolveResultFromDex):"?";
  const char *to=isCreatureId(evolveResultToDex)?creatureName(evolveResultToDex):creatureName(pet.speciesId);
  if(isCreatureId(evolveResultFromDex)){
    if(isDigimonId(evolveResultFromDex)) drawDigiFrameCentered(digimonIndex(evolveResultFromDex),0,133,231,1,false,false,false);
    else {const uint8_t*t=thumbs.get(evolveResultFromDex);if(t)drawThumb(t,101,167,2,false);}
  }
  if(isCreatureId(evolveResultToDex)){
    if(isDigimonId(evolveResultToDex)) drawDigiFrameCentered(digimonIndex(evolveResultToDex),2,333,231,1,false,false,evolveResultShiny);
    else {const uint8_t*t=thumbs.get(evolveResultToDex);if(t)drawThumb(t,301,167,2,false);}
  }
  gfx->setTextColor(UI_WHITE);
  uiDrawCenteredFit(from,133,238,130,1,1);
  uiDrawCenteredFit(to,333,238,130,1,1);
  gfx->setTextColor(accent); uiDrawCenteredFit("→",CX,202,40,3,2);
  char info[72];
  snprintf(info,sizeof(info),"Lv.%u%s",(unsigned)pet.level(),evolveResultShiny?" · SHINY":"");
  gfx->setTextColor(C565(0xd8,0xde,0xe8)); uiDrawCenteredFit(info,CX,274,240,2,1);
  gfx->setTextColor(UI_TRACK); uiDrawCenteredFit("화면을 누르면 닫기",CX,296,240,1,1);
}

void drawPet() {
  if (pet.currentIsDigimon()) {
    uint32_t now=millis();
    if (pet.evolving()) {
      digiWasEvolving=true;
      drawDigiEvolveFX(now);
    } else {
      if (digiWasEvolving) {
        digiWasEvolving=false;
        digiEvolveCelebrateUntil=now+1800;
      }
      if ((int32_t)(digiEvolveCelebrateUntil-now)>0) {
        // Existing Evolution completion motion: Pose 1<->2 on the new form.
        if(!drawDigiFrameCentered(digimonIndex(pet.speciesId),
                                  digiMotionFrame(DIGI_MOTION_POSE,now),
                                  CX,PET_GROUND,0,false,false,pet.shiny))
          drawDigiMissingGlyph(CX,PET_GROUND,2,false);
      } else {
        gHomePetNightTint = true;
        drawDigiSprite();
        gHomePetNightTint = false;
      }
    }
    return;
  }
  if (pmd.loaded) {
    gHomePetNightTint = true;
    drawPetPMD();
    gHomePetNightTint = false;
    return;
  }
  if (mon.loaded) {
    gHomePetNightTint = true;
    drawPetSD();
    gHomePetNightTint = false;
    return;
  }
  // Flash-resident fallback sprites use drawMap(); enable the same gentle
  // HOME night tint for them too.
  gHomePetNightTint = true;
  int fi = flashIdxForDex(pet.speciesId);
  if (fi < 0) {
    // sin SD y sin sprite de flash: aviso claro de que faltan sprites
    gfx->setTextColor(inkColor());
    uiSetTextSize(6);
    uiSetCursor(CX - 18, PET_CY - 80);
    gfx->print("?");
    uiSetTextSize(2);
    const char *l1 = T(S_NO_SPRITES);
    uiSetCursor(CX - uiTextHalfWidth(l1, 2), PET_CY - 4);
    gfx->print(l1);
    const char *l2 = T(S_LOAD_SPRITES);
    uiSetCursor(CX - uiTextHalfWidth(l2, 2), PET_CY + 20);
    gfx->print(l2);
    gHomePetNightTint = false;
    return;
  }
  const Species &sp = SPECIES[fi];
  int s = sp.scale;
  homeFallbackMotion(millis(), pet.mood()==MOOD_HAPPY && !pet.evolving());
  int x = (int)beh.x - 16 * s;
  int y = PET_GROUND - 32 * s;

  // animacion de evolucion: alterna la silueta de la forma anterior y la nueva
  if (pet.evolving()) {
    drawEvolutionTransitionOverlay(millis(), false);
    bool flash = (millis() / 300) % 2;
    int16_t showDex = (flash && pet.prevSpeciesId >= 0) ? pet.prevSpeciesId : pet.speciesId;
    int sfi = flashIdxForDex(showDex);
    if (sfi >= 0) {
      const Species &show = SPECIES[sfi];
      drawMap(show.sprite, SPRITE_H, CX - 16 * show.scale, PET_CY - 16 * show.scale, show.scale, flash);
    }
    gHomePetNightTint = false;
    return;
  }

  PetMood m = pet.mood();
  // Static fallback art strolls horizontally; no synthetic vertical bouncing.

  infoHomeBounds(x,y,32*s,32*s);
  drawMap(sp.sprite, SPRITE_H, x, y, s, false);

  // expresiones superpuestas usando las anclas de la especie
  bool blink = (millis() % 3500 < 300);
  if (m == MOOD_SLEEPING || blink) {
    overlayEye(sp, x, y, s, sp.eyeColL);
    overlayEye(sp, x, y, s, sp.eyeColR);
  }
  if (m == MOOD_EATING) overlayMouth(sp, x, y, s, true);
  else if (m == MOOD_SAD) overlayMouth(sp, x, y, s, false);

  if (pet.showHeart() && !gInfoCaptureHome) drawMap(SPR_HEART, 32, x + 20 * s, y - 2 * s, 2, false);
  gHomePetNightTint = false;
}

// ---------- escena de bano ----------

void startBath() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony || bathUntil) return;
  bathUntil = millis() + 3000;
  bathPending = true;
  int cx = (int)beh.x;
  for (auto &b : bubbles) {
    b.x = cx - 70 + random(140);
    b.y = PET_GROUND - random(150);
    b.r = 8 + random(16);
    b.ph = random(64);
  }
}

void drawBath() {
  uint32_t now = millis();
  if (now > bathUntil) {
    bathUntil = 0;
    if (bathPending) {
      bathPending = false;
      pet.clean();
      // pose de alegria al quedar limpio
      if (pet.currentIsDigimon()) {
        digiReact(DIGI_ANIM_TOUCH, 1800);
      } else if (pmd.has(PMD_POSE)) {
        beh.mode = 2;
        beh.act = PMD_POSE;
        beh.t0 = now;
        beh.until = now + pmdActTotalMs(pmd.acts[PMD_POSE]) * 2;
      }
    }
    return;
  }
  uint32_t left = bathUntil - now;
  if (left > 800) {
    // espuma: pompas meciendose y subiendo poco a poco
    float t = now / 220.0f;
    for (auto &b : bubbles) {
      int bx = b.x + (int)(sinf(t + b.ph) * 6);
      int by = b.y - (int)((3000 - left) / 90);
      gfx->fillCircle(bx, by, b.r, UI_WHITE);
      gfx->drawCircle(bx, by, b.r, 0x7E3D);
      gfx->fillCircle(bx - b.r / 3, by - b.r / 3, b.r / 4, UI_BG_DAY);
    }
  } else {
    // las pompas revientan: destellos
    for (int i = 0; i < 8; i++) {
      auto &b = bubbles[i];
      int sx = b.x + (i % 3) * 6 - 6, sy = b.y - 18;
      uint16_t col = (i % 2) ? UI_BAR_WARN : UI_WHITE;
      gfx->fillRect(sx - 6, sy - 1, 13, 3, col);
      gfx->fillRect(sx - 1, sy - 6, 3, 13, col);
    }
  }
}

// ---------- mascota PMD: comportamiento ----------

static uint16_t pmdSafeFrameMs(const PmdAct &a, uint8_t i) {
  // A few community PMD packs contain 0-ms frame timings. The old selector did
  // `while (t >= 0)` forever when such an action (notably HOP) was used. Treat
  // zero as a normal short animation frame instead of trusting malformed data.
  if (i >= a.frames) return 80;
  return a.ms[i] ? a.ms[i] : 80;
}

uint32_t pmdActTotalMs(const PmdAct &a) {
  // v3.61.2: parsed once at load time. Re-summing up to 24 durations for every
  // screen frame was small on the original catalog but wasteful with several
  // simultaneous PMD actors in battle/gallery.
  if (a.totalMs) return a.totalMs;
  uint32_t t = 0;
  for (uint8_t i = 0; i < a.frames; i++) t += pmdSafeFrameMs(a, i);
  return t ? t : 100;
}

uint8_t pmdFrameAt(const PmdAct &a, uint32_t t, bool loop) {
  if (!a.frames) return 0;
  uint32_t total = pmdActTotalMs(a);
  if (!loop && t >= total) return a.frames - 1;
  t %= total;
  // Bounded by frame count: even corrupt timing data can never spin forever.
  for (uint8_t i = 0; i < a.frames; i++) {
    uint16_t ms = pmdSafeFrameMs(a, i);
    if (t < ms) return i;
    t -= ms;
  }
  return a.frames - 1;
}

static uint8_t pmdVisibleW(const PmdAct &a) {
  return (a.visR > a.visL) ? (uint8_t)(a.visR - a.visL) : a.w;
}

static uint8_t pmdVisibleH(const PmdAct &a) {
  return (a.base > a.visT) ? (uint8_t)(a.base - a.visT) : a.h;
}

// Draw a PMD action anchored by its visible feet. v3.57 deliberately scales
// from non-transparent content rather than the raw PMD canvas. This normalizes
// padded large-bodied sheets (Dragonite, etc.) toward the same on-screen body
// size as a well-packed Venusaur sheet without maintaining species-by-species
// exceptions.
static void drawPmdActImpl(PmdMon &m, uint8_t actId, int cx, int groundY, uint32_t t, bool loop, bool sil, uint8_t maxS, bool mirror, bool homeGround) {
  const PmdAct &a = m.acts[actId];
  if (!a.frames) return;

  const PmdAct &idle = m.acts[PMD_IDLE].frames ? m.acts[PMD_IDLE] : a;
  uint8_t idleVisH = pmdVisibleH(idle);
  uint8_t idleVisW = pmdVisibleW(idle);

  // About 170 visible pixels is the established Venusaur-like home-screen
  // target. The important change is that the divisor is the *visible body*,
  // not the padded canvas. Keep floor-based integer zoom so a 1-step jump does
  // not suddenly make a bulky species much larger than Venusaur.
  uint8_t sBase = idleVisH ? (uint8_t)(170u / idleVisH) : maxS;
  if (sBase < 2) sBase = 2;
  if (sBase > maxS) sBase = maxS;

  // Keep very wide bodies inside the usable scene. Battle calls use maxS=4,
  // so their width cap is tighter; home/gallery/evolution keep the larger cap.
  uint16_t idleWidthCap = (maxS <= 4) ? 176 : 224;
  while (sBase > 2 && (uint16_t)idleVisW * sBase > idleWidthCap) sBase--;

  // Integer zoom has coarse steps. If the floor result is still visibly tiny,
  // allow one extra step only when it stays within a Venusaur-like safe band.
  if ((uint16_t)idleVisH * sBase < 145 && sBase < maxS) {
    uint8_t next = sBase + 1;
    if ((uint16_t)idleVisH * next <= 190 &&
        (uint16_t)idleVisW * next <= idleWidthCap) sBase = next;
  }

  uint8_t s = sBase;
  uint8_t actVisH = pmdVisibleH(a);
  uint8_t actVisW = pmdVisibleW(a);
  uint16_t actionHeightCap = (maxS <= 4) ? 205 : 250;
  uint16_t actionWidthCap  = (maxS <= 4) ? 188 : 270;
  while (s > 2 && ((uint16_t)actVisH * s > actionHeightCap ||
                   (uint16_t)actVisW * s > actionWidthCap)) s--;

  uint8_t fi = pmdFrameAt(a, t, loop);
  const uint8_t *fr = a.data + (uint32_t)fi * a.w * a.h;

  // Center the visible body rather than the padded canvas. Vertical anchoring
  // continues to use the lowest visible row so Eat/Hurt/Attack do not float.
  int visCenter2 = (int)a.visL + (int)(a.visR ? a.visR : a.w);
  int x0 = cx - visCenter2 * s / 2;
  int y0 = groundY - (a.base ? a.base : a.h) * s;
  // Scan only the cached visible union. Some PMDCollab sheets have enormous
  // transparent margins; walking those empty pixels every frame was pure CPU
  // work and became noticeable after the full catalog expansion.
  // v3.61.3: per-frame bounds come directly from TPK3 for generated catalog
  // sprites (legacy TPK2 computes them once while loading). Walking/attack
  // sheets often move within a larger action canvas, so scanning the exact
  // current frame removes additional transparent work without changing pixels.
  const int r0 = (a.frameT[fi] < a.h) ? a.frameT[fi] : ((a.visT < a.h) ? a.visT : 0);
  const int r1 = (a.frameB[fi] > r0 && a.frameB[fi] <= a.h) ? a.frameB[fi] :
                 ((a.base > r0 && a.base <= a.h) ? a.base : a.h);
  const int c0 = (a.frameL[fi] < a.w) ? a.frameL[fi] : ((a.visL < a.w) ? a.visL : 0);
  const int c1 = (a.frameR[fi] > c0 && a.frameR[fi] <= a.w) ? a.frameR[fi] :
                 ((a.visR > c0 && a.visR <= a.w) ? a.visR : a.w);
  if (homeGround) y0 = groundY - r1*s; // remove in-place vertical hopping from padded art
  if (mirror) x0 = cx - ((int)a.w*2-visCenter2)*s/2;
  if(&m==&pmd)infoHomeBounds(x0+(mirror?a.w-c1:c0)*s,y0+r0*s,(c1-c0)*s,(r1-r0)*s);
  for (int r = r0; r < r1; r++) {
    const uint8_t *row = fr + r * a.w;
    int c = c0;
    while (c < c1) {
      uint8_t idx = row[c];
      int run = 1;
      while (c + run < c1 && row[c + run] == idx) run++;
      if (idx != 0xFF) {
        uint16_t col = sil ? INK_K : homePetNightColor(m.pal[idx]);
        canvasFillRectFast(x0 + (mirror ? a.w-c-run : c) * s, y0 + r * s, run * s, s, col);
      }
      c += run;
    }
  }
}
void drawPmdActM(PmdMon &m, uint8_t actId, int cx, int groundY, uint32_t t, bool loop, bool sil, uint8_t maxS) {
  drawPmdActImpl(m,actId,cx,groundY,t,loop,sil,maxS,false,false);
}
void drawPmdAct(uint8_t actId, int cx, int groundY, uint32_t t, bool loop, bool sil, uint8_t maxS) {
  drawPmdActM(pmd, actId, cx, groundY, t, loop, sil, maxS);
}

// elige el siguiente capricho del bicho cuando esta contento
void behNext() {
  uint32_t now = millis();
  beh.t0 = now;
  int r = random(100);
  if (r < 70) {
    // Even packs with only idle art can move across the scene.
    homeWalkBegin(now);
  } else if (r < 82 && pmd.has(PMD_NOD)) {
    beh.mode = 2;
    beh.act = PMD_NOD;
    beh.until = now + pmdActTotalMs(pmd.acts[beh.act]);
  } else {
    beh.mode = 0;
    beh.until = now + 1200 + random(1800);
  }
}

void drawPetPMD() {
  uint32_t now = millis();
  if (pet.evolving()) { drawEvolveFX(now); return; }
  if (evoPmd.loaded) evoPmd.unload();
  PetMood m = pet.mood();
  uint8_t act = PMD_IDLE;
  bool loop = true, mirror = false, ground = false;
  if (m == MOOD_SLEEPING || m == MOOD_EATING || m == MOOD_SAD) {
    uint8_t preferred = m==MOOD_SLEEPING ? PMD_SLEEP : m==MOOD_EATING ? PMD_EAT : PMD_HURT;
    if (pmd.has(preferred)) act=preferred;
    if (beh.mode==1) homeRest(now);
    beh.mode=0;
    beh.until=now+900;
  } else {
    if ((int32_t)(now-beh.until)>=0) behNext();
    if (beh.mode==1 && !pmd.has(PMD_WALKL) && !pmd.has(PMD_WALKR)) homeRest(now);
    if (beh.mode==1 && homeWalkStep(now)) {
      uint8_t wanted=beh.faceRight?PMD_WALKR:PMD_WALKL;
      uint8_t opposite=beh.faceRight?PMD_WALKL:PMD_WALKR;
      if (pmd.has(wanted)) act=wanted;
      else if (pmd.has(opposite)) { act=opposite; mirror=true; }
      // Directional art is required; otherwise remain in place.
      ground=true;
    } else if (beh.mode==2 && pmd.has(beh.act)) {
      act=beh.act; loop=false;
    } else {
      ground=true;
    }
  }
  if (!pmd.has(act)) return;
  drawPmdActImpl(pmd,act,(int)beh.x,PET_GROUND,now-beh.t0,loop,false,5,mirror,ground);
  if (pet.showHeart() && !gInfoCaptureHome) drawMap(SPR_HEART, 32, (int)beh.x + 50, PET_GROUND - 190, 2, false);
}

// sprite animado desde la SD: zoom entero por pixel, frames a su ritmo
void drawPetSD() {
  int s = mon.scale;
  int w = mon.w * s, h = mon.h * s;
  const bool mobile=pet.mood()==MOOD_HAPPY && !pet.evolving();
  homeFallbackMotion(millis(), mobile);
  int x = (int)beh.x - w / 2;
  int y = PET_GROUND - h;
  infoHomeBounds(x,y,w,h);

  bool sil = false;
  if (pet.evolving()) {
    drawEvolutionTransitionOverlay(millis(), false);
    sil = (millis() / 300) % 2;
  }

  uint16_t fm = mon.frameMs ? mon.frameMs : 100;
  uint16_t fi = pet.sleeping ? 0 : (millis() / fm) % mon.frames;
  const uint8_t *fr = mon.data + (uint32_t)fi * mon.w * mon.h;
  for (int r = 0; r < mon.h; r++) {
    const uint8_t *row = fr + r * mon.w;
    for (int c = 0; c < mon.w; c++) {
      uint8_t idx = row[c];
      if (idx == 0xFF) continue;
      uint16_t col = sil ? INK_K : homePetNightColor(mon.pal[idx]);
      gfx->fillRect(x + c * s, y + r * s, s, s, col);
    }
  }

  // emotes en vez de expresiones (los sprites importados no tienen anclas)
  if (pet.showHeart() && !gInfoCaptureHome) drawMap(SPR_HEART, 32, x + w - 30, y - 50, 2, false);
}

// ojo cerrado: borra el ojo 3x4 y dibuja el parpado
void overlayEye(const Species &sp, int x, int y, int s, int col) {
  gfx->fillRect(x + col * s, y + sp.eyeRow * s, 3 * s, 4 * s, homePetNightColor(sp.bodyColor));
  gfx->fillRect(x + col * s, y + (sp.eyeRow + 2) * s, 3 * s, s, INK_K);
}

// borra la sonrisa base y pinta boca abierta (comer) o ceno (triste)
void overlayMouth(const Species &sp, int x, int y, int s, bool open) {
  int mc = sp.mouthCol, mr = sp.mouthRow;
  gfx->fillRect(x + (mc - 3) * s, y + mr * s, 7 * s, 2 * s, homePetNightColor(sp.bodyColor));
  if (open) {
    gfx->fillRect(x + (mc - 2) * s, y + mr * s, 5 * s, 2 * s, INK_K);
  } else {
    gfx->fillRect(x + (mc - 2) * s, y + mr * s, 5 * s, s, INK_K);
    gfx->fillRect(x + (mc - 3) * s, y + (mr + 1) * s, s, s, INK_K);
    gfx->fillRect(x + (mc + 3) * s, y + (mr + 1) * s, s, s, INK_K);
  }
}

void drawPoops() {
  for (int i = 0; i < pet.poops; i++) {
    drawMap(SPR_POOP, 32, 36 + i * 46, 244, 2, false);
  }
}

void drawBars() {
  drawBar(78, 318, T(S_BAR_FOOD), pet.fullness);
  drawBar(244, 318, T(S_BAR_JOY), pet.joy);
  drawBar(78, 346, T(S_BAR_ENE), pet.energy);
  drawBar(244, 346, T(S_BAR_HYG), pet.hygiene);
}

void drawBar(int x, int y, const char *label, uint8_t val) {
  // v3.108.20: bottom care labels match the header: solid white, no shadow
  // and no outline. The EdgeHUD band supplies the contrast behind them.
  gfx->setTextColor(UI_WHITE);
  uiSetTextSize(2);
  uiSetCursor(x, y);
  gfx->print(label);
  int bx = x + 48, bw = 100, bh = 15;  // +48: deja sitio a etiquetas de 4 letras (EN)
  uint16_t fill = (val >= 50) ? UI_BAR_OK : (val >= 25) ? UI_BAR_WARN : UI_BAR_BAD;
  gfx->fillRoundRect(bx, y, bw, bh, 4, UI_TRACK);
  int fw = (bw - 4) * val / 100;
  if (fw > 0) gfx->fillRoundRect(bx + 2, y + 2, fw, bh - 4, 3, fill);
}

void drawButtons() {
  for (int i = 0; i < BTN_COUNT; i++) {
    bool off = uiButtonDisabled(i);   // durmiendo solo funciona LUZ
    int bx = buttons[i].cx - BTN_HALF, by = buttons[i].cy - BTN_HALF;
    // v3.108.15: sleeping greys the unavailable buttons, but LIGHT is the
    // one control that wakes the pet, so its familiar background must remain.
    if (!pet.sleeping || i == BTN_LIGHT)
      gfx->fillRoundRect(bx, by, 2 * BTN_HALF, 2 * BTN_HALF, 14, UI_WHITE);
    gfx->drawRoundRect(bx, by, 2 * BTN_HALF, 2 * BTN_HALF, 14, inkColor());
    if (!off) drawMap(buttons[i].icon, 16, buttons[i].cx - 16, buttons[i].cy - 16, 2, false);
  }
}

const char *eggMsg() {
  switch (pet.eggCracks()) {
    case 0: return T(S_EGG_TOUCH);
    case 1: return T(S_EGG_MOVES);
    default: return T(S_EGG_ALMOST);
  }
}

const char *statusMsg() {
  if (pet.evolving()) return T(S_EVOLVING);
  if (bathUntil) return "첨벙첨벙!";
  if (pet.sleeping) return "Zzz...";
  if (pet.eating()) return T(S_EATING);
  if (pet.showHeart()) return T(S_LIKES);
  if (pet.fullness < 25) return T(S_HUNGRY);
  if (pet.hygiene < 25) return T(S_NEEDS_BATH);
  if (pet.energy < 25) return T(S_EXHAUSTED);
  if (pet.joy < 25) return T(S_SAD);
  if (pet.weight > 60) return T(S_CHUBBY);
  if (pet.shiny && pet.ageMinutes < 15) return T(S_IS_SHINY);
  return T(S_HAPPY);
}

// dibuja un mapa de n x n pixeles escalado; silhouette=true lo pinta en tinta
// An 8bpp indexed avatar, same shape as the badge art: 0xFF is transparent.
void drawAvatar(uint8_t which, int x, int y, int s) {
  const AvatarArt &a = AVATARS[which % AVATAR_COUNT];
  for (int r = 0; r < AVATAR_PX; r++)
    for (int c = 0; c < AVATAR_PX; c++) {
      uint8_t v = a.idx[r * AVATAR_PX + c];
      if (v == 0xFF) continue;
      canvasFillRectFast(x + c * s, y + r * s, s, s, a.pal[v]);
    }
}

void drawMap(const char *const *map, int n, int x, int y, int s, bool silhouette) {
  for (int r = 0; r < n; r++) {
    for (int c = 0; c < n; c++) {
      char ch = map[r][c];
      if (ch == '.') continue;
      uint16_t col = silhouette ? INK_K : homePetNightColor(spriteColor(ch));
      canvasFillRectFast(x + c * s, y + r * s, s, s, col);
    }
  }
}
