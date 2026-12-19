/**
 * ST7789V3 1.69" IPS TFT (240x280) SPI 驱动 —— ESP32-S31-Zero
 *
 * 硬件: 8 针蓝板模块 (GND VCC SCL SDA RES DC CS BLK)
 *   - 4 线 SPI（只写，无 MISO），SPI Mode 0，MSB first
 *   - GRAM 240x320，可视区 240x280：竖屏 y 偏移 20，横屏 x 偏移 20
 *   - BL 高电平点亮（SS8050 拉低 LEDK）
 *
 * 初始化序列移植自厂家 STM32 例程 tftlcd.c 的 TFT==169 分支。
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/spi_master.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ST7789_NATIVE_W 240
#define ST7789_NATIVE_H 280

/* 常用 RGB565 颜色 */
#define ST7789_WHITE   0xFFFF
#define ST7789_BLACK   0x0000
#define ST7789_RED     0xF800
#define ST7789_GREEN   0x07E0
#define ST7789_BLUE    0x001F
#define ST7789_YELLOW  0xFFE0
#define ST7789_CYAN    0x07FF
#define ST7789_MAGENTA 0xF81F
#define ST7789_GRAY    0x8410
#define ST7789_ORANGE  0xFC00

#define ST7789_COLOR565(r, g, b) \
    ((uint16_t)(((r) & 0xF8) << 8 | ((g) & 0xFC) << 3 | ((b) >> 3)))

typedef struct {
    spi_host_device_t host;  /* 一般用 SPI2_HOST */
    int pin_sclk;            /* 屏 SCL */
    int pin_mosi;            /* 屏 SDA */
    int pin_cs;              /* 屏 CS，低有效；传 -1 则需外部常拉低 */
    int pin_dc;              /* 屏 DC：0=命令 1=数据 */
    int pin_rst;             /* 屏 RES，低有效复位；传 -1 依赖模块 RC 复位 */
    int pin_bl;              /* 屏 BLK，高电平点亮；传 -1 不控制 */
    int clock_hz;            /* SPI 时钟，0 默认 40MHz；异常时降 20M/10M */
} st7789_config_t;

esp_err_t st7789_init(const st7789_config_t *cfg);

/* 旋转 0/1/2/3 = 0°/90°/180°/270°，自动处理 MADCTL 与 GRAM 偏移 */
void st7789_set_rotation(uint8_t rot);
uint16_t st7789_width(void);
uint16_t st7789_height(void);

void st7789_backlight(bool on);

void st7789_fill_screen(uint16_t color);
void st7789_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void st7789_draw_pixel(uint16_t x, uint16_t y, uint16_t color);

/* rgb565_be: 大端字节序 RGB565（高字节在前），w*h*2 字节 */
void st7789_draw_bitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t *rgb565_be);

void st7789_draw_line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);
void st7789_draw_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void st7789_draw_circle(uint16_t cx, uint16_t cy, uint16_t r, uint16_t color);

/* size: 12（6x12 字体）或 16（8x16 字体），仅 ASCII 0x20~0x7E */
void st7789_draw_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t size);
void st7789_draw_string(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, uint8_t size);

#ifdef __cplusplus
}
#endif