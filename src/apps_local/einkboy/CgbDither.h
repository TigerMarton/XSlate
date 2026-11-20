#pragma once

// Scales the Walnut-CGB luminance frame (160x144, 8-bit, 0 = black) to the
// panel and dithers it to the framebuffer's 1 bit per pixel (1 = white) with
// serpentine Floyd-Steinberg error diffusion (ported from Ink-boy, MIT).

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace cgbdither {

constexpr int kSourceWidth = 160;
constexpr int kSourceHeight = 144;
constexpr int kMaxScale = 3;
constexpr int kMaxOutputWidth = kSourceWidth * kMaxScale;
constexpr int kMaxRowBytes = kMaxOutputWidth / 8;

constexpr int kWhiteLevel = 255 * 16;
constexpr int kThreshold = 128 * 16;

// 3x3 ordered Bayer threshold matrix (0..255) for scale == 3, anchored to the
// subpixel offset within each game pixel so 1-game-pixel scrolling never
// flips dither phase or propagates quantization error wakes across rows.
constexpr uint8_t kBayer3x3[3][3] = {
    {18, 189, 75},
    {132, 246, 104},
    {47, 217, 161},
};

// 4x4 ordered Bayer threshold matrix (0..255) for scale != 3.
constexpr uint8_t kBayer4x4[4][4] = {
    {15, 135, 45, 165},
    {195, 75, 225, 105},
    {60, 180, 30, 150},
    {240, 120, 210, 90},
};

inline void ditherRowThreshold(const uint8_t* srcRow, const int scale, uint8_t* rowBits) {
  if (scale == 3) {
    for (int g = 0; g < kSourceWidth; g += 8, srcRow += 8) {
      const uint32_t acc = (srcRow[0] >= 128 ? (0x7u << 21) : 0u) | (srcRow[1] >= 128 ? (0x7u << 18) : 0u) |
                           (srcRow[2] >= 128 ? (0x7u << 15) : 0u) | (srcRow[3] >= 128 ? (0x7u << 12) : 0u) |
                           (srcRow[4] >= 128 ? (0x7u << 9) : 0u) | (srcRow[5] >= 128 ? (0x7u << 6) : 0u) |
                           (srcRow[6] >= 128 ? (0x7u << 3) : 0u) | (srcRow[7] >= 128 ? 0x7u : 0u);
      *rowBits++ = static_cast<uint8_t>(acc >> 16);
      *rowBits++ = static_cast<uint8_t>(acc >> 8);
      *rowBits++ = static_cast<uint8_t>(acc);
    }
    return;
  }
  if (scale == 2) {
    for (int g = 0; g < kSourceWidth; g += 4, srcRow += 4) {
      *rowBits++ = static_cast<uint8_t>((srcRow[0] >= 128 ? 0xC0u : 0u) | (srcRow[1] >= 128 ? 0x30u : 0u) |
                                        (srcRow[2] >= 128 ? 0x0Cu : 0u) | (srcRow[3] >= 128 ? 0x03u : 0u));
    }
    return;
  }
  for (int g = 0; g < kSourceWidth; g += 8, srcRow += 8) {
    *rowBits++ = static_cast<uint8_t>((srcRow[0] >= 128 ? 0x80u : 0u) | (srcRow[1] >= 128 ? 0x40u : 0u) |
                                      (srcRow[2] >= 128 ? 0x20u : 0u) | (srcRow[3] >= 128 ? 0x10u : 0u) |
                                      (srcRow[4] >= 128 ? 0x08u : 0u) | (srcRow[5] >= 128 ? 0x04u : 0u) |
                                      (srcRow[6] >= 128 ? 0x02u : 0u) | (srcRow[7] >= 128 ? 0x01u : 0u));
  }
}

inline void ditherRowOrdered(const uint8_t* srcRow, const int scale, const int subY, const int py, uint8_t* rowBits) {
  if (scale == 3) {
    const uint8_t t0 = kBayer3x3[subY][0];
    const uint8_t t1 = kBayer3x3[subY][1];
    const uint8_t t2 = kBayer3x3[subY][2];
    auto packPixel = [t0, t1, t2](const uint8_t lum) -> uint32_t {
      return (static_cast<uint32_t>(lum > t0) << 2) | (static_cast<uint32_t>(lum > t1) << 1) |
             static_cast<uint32_t>(lum > t2);
    };
    for (int g = 0; g < kSourceWidth; g += 8, srcRow += 8) {
      const uint32_t acc = (packPixel(srcRow[0]) << 21) | (packPixel(srcRow[1]) << 18) | (packPixel(srcRow[2]) << 15) |
                           (packPixel(srcRow[3]) << 12) | (packPixel(srcRow[4]) << 9) | (packPixel(srcRow[5]) << 6) |
                           (packPixel(srcRow[6]) << 3) | packPixel(srcRow[7]);
      *rowBits++ = static_cast<uint8_t>(acc >> 16);
      *rowBits++ = static_cast<uint8_t>(acc >> 8);
      *rowBits++ = static_cast<uint8_t>(acc);
    }
    return;
  }
  const uint8_t* bayerRow = kBayer4x4[py & 3];
  int px = 0;
  uint32_t acc = 0;
  for (int g = 0; g < kSourceWidth; ++g) {
    const uint8_t lum = srcRow[g];
    for (int k = 0; k < scale; ++k, ++px) {
      const int white = lum > bayerRow[px & 3];
      acc = (acc << 1) | static_cast<uint32_t>(white);
      if ((px & 7) == 7) rowBits[px >> 3] = static_cast<uint8_t>(acc);
    }
  }
}

inline void ditherRowLeftToRight(const uint8_t* srcRow, const int scale, const int16_t* cur, int16_t* next,
                                 uint8_t* rowBits) {
  int px = 0;
  int carry = 0;
  int p = 0;
  int q = 0;
  uint32_t acc = 0;
  for (int g = 0; g < kSourceWidth; ++g) {
    const int lum = static_cast<int>(srcRow[g]) * 16;
    for (int k = 0; k < scale; ++k, ++px) {
      int adjusted = lum + cur[px] + carry;
      adjusted = adjusted < 0 ? 0 : (adjusted > kWhiteLevel ? kWhiteLevel : adjusted);
      const int white = adjusted >= kThreshold;
      const int error = adjusted - (white ? kWhiteLevel : 0);
      carry = (error * 7) / 16;
      next[px - 1] = static_cast<int16_t>(p + (error * 3) / 16);
      p = q + (error * 5) / 16;
      q = error / 16;
      acc = (acc << 1) | static_cast<uint32_t>(white);
      if ((px & 7) == 7) rowBits[px >> 3] = static_cast<uint8_t>(acc);
    }
  }
  next[px - 1] = static_cast<int16_t>(p);
}

inline void ditherRowRightToLeft(const uint8_t* srcRow, const int scale, const int16_t* cur, int16_t* next,
                                 uint8_t* rowBits) {
  int px = kSourceWidth * scale - 1;
  int carry = 0;
  int p = 0;
  int q = 0;
  uint32_t acc = 0;
  for (int g = kSourceWidth - 1; g >= 0; --g) {
    const int lum = static_cast<int>(srcRow[g]) * 16;
    for (int k = 0; k < scale; ++k, --px) {
      int adjusted = lum + cur[px] + carry;
      adjusted = adjusted < 0 ? 0 : (adjusted > kWhiteLevel ? kWhiteLevel : adjusted);
      const int white = adjusted >= kThreshold;
      const int error = adjusted - (white ? kWhiteLevel : 0);
      carry = (error * 7) / 16;
      next[px + 1] = static_cast<int16_t>(p + (error * 3) / 16);
      p = q + (error * 5) / 16;
      q = error / 16;
      acc = (acc >> 1) | (static_cast<uint32_t>(white) << 7);
      if ((px & 7) == 0) rowBits[px >> 3] = static_cast<uint8_t>(acc);
    }
  }
  next[px + 1] = static_cast<int16_t>(p);
}

inline void writePortraitBand(const uint8_t (&rows)[8][kMaxRowBytes], const int rowBytes, const int band,
                              uint8_t* framebuffer, const int gameX, const int gameY, const int panelBytes,
                              const int panelHeight) {
  uint8_t* column = framebuffer + (gameY >> 3) + band;
  for (int c = 0; c < rowBytes; ++c) {
    const unsigned r0 = rows[0][c], r1 = rows[1][c], r2 = rows[2][c], r3 = rows[3][c];
    const unsigned r4 = rows[4][c], r5 = rows[5][c], r6 = rows[6][c], r7 = rows[7][c];
    for (int j = 0; j < 8; ++j) {
      const int shift = 7 - j;
      const unsigned value = (((r0 >> shift) & 1U) << 7) | (((r1 >> shift) & 1U) << 6) | (((r2 >> shift) & 1U) << 5) |
                             (((r3 >> shift) & 1U) << 4) | (((r4 >> shift) & 1U) << 3) | (((r5 >> shift) & 1U) << 2) |
                             (((r6 >> shift) & 1U) << 1) | ((r7 >> shift) & 1U);
      const int px = c * 8 + j;
      column[static_cast<size_t>(panelHeight - 1 - (gameX + px)) * static_cast<size_t>(panelBytes)] =
          static_cast<uint8_t>(value);
    }
  }
}

inline bool cgbDitherFrame(const uint8_t* source, uint8_t* framebuffer, const int gameX, const int gameY,
                           const int scale, const int panelBytes, const int panelHeight, const bool portrait,
                           const bool orderedDither = false, const bool thresholdOnly = false) {
  if (!source || !framebuffer || scale < 1 || scale > kMaxScale || panelBytes <= 0 || panelHeight <= 0) return false;
  if ((portrait ? gameY : gameX) < 0 || ((portrait ? gameY : gameX) & 7) != 0) return false;

  const int outputWidth = kSourceWidth * scale;
  const int rowBytes = outputWidth / 8;

  uint8_t rows[8][kMaxRowBytes];
  uint8_t* const landscapeRow = rows[0];

  if (thresholdOnly) {
    uint8_t tmpRow[kMaxRowBytes];
    int py = 0;
    for (int gy = 0; gy < kSourceHeight; ++gy) {
      ditherRowThreshold(source + static_cast<size_t>(gy) * kSourceWidth, scale, tmpRow);
      for (int sy = 0; sy < scale; ++sy, ++py) {
        if (!portrait) {
          std::memcpy(framebuffer + static_cast<size_t>(gameY + py) * static_cast<size_t>(panelBytes) + (gameX >> 3),
                      tmpRow, static_cast<size_t>(rowBytes));
        } else {
          std::memcpy(rows[py & 7], tmpRow, static_cast<size_t>(rowBytes));
          if ((py & 7) == 7) {
            writePortraitBand(rows, rowBytes, py >> 3, framebuffer, gameX, gameY, panelBytes, panelHeight);
          }
        }
      }
    }
    return true;
  }

  if (orderedDither) {
    int py = 0;
    for (int gy = 0; gy < kSourceHeight; ++gy) {
      const uint8_t* srcRow = source + static_cast<size_t>(gy) * kSourceWidth;
      for (int sy = 0; sy < scale; ++sy, ++py) {
        uint8_t* bits = portrait ? rows[py & 7] : landscapeRow;
        ditherRowOrdered(srcRow, scale, sy, py, bits);
        if (!portrait) {
          std::memcpy(framebuffer + static_cast<size_t>(gameY + py) * static_cast<size_t>(panelBytes) + (gameX >> 3),
                      bits, static_cast<size_t>(rowBytes));
        } else if ((py & 7) == 7) {
          writePortraitBand(rows, rowBytes, py >> 3, framebuffer, gameX, gameY, panelBytes, panelHeight);
        }
      }
    }
    return true;
  }

  const int outputHeight = kSourceHeight * scale;
  int16_t errorA[kMaxOutputWidth + 2] = {};
  int16_t errorB[kMaxOutputWidth + 2] = {};
  int16_t* cur = errorA + 1;
  int16_t* next = errorB + 1;

  for (int py = 0; py < outputHeight; ++py) {
    const uint8_t* srcRow = source + static_cast<size_t>(py / scale) * kSourceWidth;
    uint8_t* bits = portrait ? rows[py & 7] : landscapeRow;
    if ((py & 1) == 0) {
      ditherRowLeftToRight(srcRow, scale, cur, next, bits);
    } else {
      ditherRowRightToLeft(srcRow, scale, cur, next, bits);
    }
    std::swap(cur, next);

    if (!portrait) {
      std::memcpy(framebuffer + static_cast<size_t>(gameY + py) * static_cast<size_t>(panelBytes) + (gameX >> 3), bits,
                  static_cast<size_t>(rowBytes));
    } else if ((py & 7) == 7) {
      writePortraitBand(rows, rowBytes, py >> 3, framebuffer, gameX, gameY, panelBytes, panelHeight);
    }
  }
  return true;
}

}  // namespace cgbdither
