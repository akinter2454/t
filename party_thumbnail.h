#pragma once
#include <stdint.h>

// Thumbnail format: w,h,palette count, little-endian RGB565 palette, pixels.
// Fit only the visible artwork, not transparent padding. Nearest-neighbor
// preserves pixels; horizontal runs reduce display writes. No heap allocation.
template <typename DrawRun>
bool drawFittedPartyThumbnail(const uint8_t *b, int x, int y, int boxW, int boxH,
                              bool silhouette, uint16_t ink, DrawRun draw) {
  if (!b || boxW <= 0 || boxH <= 0) return false;
  const int w = b[0], h = b[1], n = b[2];
  if (!w || !h || !n) return false;
  const uint8_t *pal = b + 3, *pixels = pal + 2 * n;
  int left = w, right = -1, top = h, bottom = -1;
  for (int row = 0; row < h; ++row)
    for (int col = 0; col < w; ++col) {
      if (pixels[row * w + col] >= n) continue;
      if (col < left) left = col;
      if (col > right) right = col;
      if (row < top) top = row;
      if (row > bottom) bottom = row;
    }
  if (right < left) return false;
  const int sw = right - left + 1, sh = bottom - top + 1;
  int dw = boxW, dh = boxW * sh / sw;
  if (dh > boxH) { dh = boxH; dw = boxH * sw / sh; }
  if (dw < 1) dw = 1;
  if (dh < 1) dh = 1;
  const int ox = x + (boxW - dw) / 2, oy = y + (boxH - dh) / 2;
  for (int row = 0; row < dh; ++row) {
    const uint8_t *src = pixels + (top + row * sh / dh) * w + left;
    for (int col = 0; col < dw;) {
      const uint8_t idx = src[col * sw / dw];
      int end = col + 1;
      while (end < dw && src[end * sw / dw] == idx) ++end;
      if (idx < n) {
        const uint16_t color = silhouette ? ink : (uint16_t)(pal[2 * idx] | (pal[2 * idx + 1] << 8));
        draw(ox + col, oy + row, end - col, 1, color);
      }
      col = end;
    }
  }
  return true;
}
