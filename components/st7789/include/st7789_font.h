/* ASCII 字库，提取自厂家 lcdfont.h（ascii_1206 / ascii_1608）。
 * 行扫描，每行 1 字节，LSB 在最左；字符范围 0x20~0x7E，共 95 个。 */
#pragma once
#include <stdint.h>

extern const uint8_t st7789_font_1206[95][12]; /* 6x12 */
extern const uint8_t st7789_font_1608[95][16]; /* 8x16 */