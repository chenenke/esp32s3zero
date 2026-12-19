/**
 * ST7789V3 240x280 SPI 驱动实现（ESP-IDF spi_master，轮询 + DMA）
 *
 * 要点：
 *  - 4 线 SPI，DC 用 GPIO 手动控制：命令拉低、数据拉高
 *  - 所有 >4 字节的发送都经 DMA 缓冲中转（spi_master 对 DMA 缓冲有内存能力要求）
 *  - ST7789 允许 CS 在命令/数据之间抬升（厂家例程逐字节翻转 CS），
 *    因此每个 spi 事务独立拉 CS 没有问题
 *  - 初始化序列 = 厂家 tftlcd.c TFT==169 分支；软复位(0x01)会复位 MADCTL，
 *    所以旋转设置在软复位之后（厂家例程先写 0x36 再 0x01，横屏时实际是 bug）
 */
#include <string.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_check.h"

#include "st7789.h"
#include "st7789_font.h"

static const char *TAG = "st7789";

#define CHUNK_BYTES 2048                 /* 大块数据中转缓冲 */
#define SMALL_BYTES 512                  /* 命令参数/单个字形缓冲 */
#define CHUNK_PIXELS (CHUNK_BYTES / 2)

static spi_device_handle_t s_spi;
static int s_pin_dc = -1, s_pin_bl = -1;
static uint16_t s_w = ST7789_NATIVE_W, s_h = ST7789_NATIVE_H;
static uint16_t s_xoff = 0, s_yoff = 20;
static uint8_t *s_chunk;                 /* DMA 能力内存 */
static uint8_t *s_small;

/* ---------- 底层收发 ---------- */

static inline void lcd_tx(const uint8_t *dma_buf, size_t len)
{
    if (len == 0) return;
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = dma_buf,
    };
    ESP_ERROR_CHECK(spi_device_polling_transmit(s_spi, &t));
}

static void lcd_cmd(uint8_t cmd)
{
    s_small[0] = cmd;
    gpio_set_level(s_pin_dc, 0);
    lcd_tx(s_small, 1);
}

static void lcd_params(const uint8_t *p, size_t n)
{
    memcpy(s_small, p, n);
    gpio_set_level(s_pin_dc, 1);
    lcd_tx(s_small, n);
}

/* 任意来源（含 flash 常量）的数据，分块经 DMA 缓冲发送 */
static void lcd_write_data(const uint8_t *src, size_t len)
{
    gpio_set_level(s_pin_dc, 1);
    while (len) {
        size_t n = len > CHUNK_BYTES ? CHUNK_BYTES : len;
        memcpy(s_chunk, src, n);
        lcd_tx(s_chunk, n);
        src += n;
        len -= n;
    }
}

static void lcd_set_window(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2)
{
    uint16_t a = x1 + s_xoff, b = x2 + s_xoff;
    uint16_t c = y1 + s_yoff, d = y2 + s_yoff;
    uint8_t p[4];

    lcd_cmd(0x2A);
    p[0] = a >> 8; p[1] = a & 0xFF; p[2] = b >> 8; p[3] = b & 0xFF;
    lcd_params(p, 4);

    lcd_cmd(0x2B);
    p[0] = c >> 8; p[1] = c & 0xFF; p[2] = d >> 8; p[3] = d & 0xFF;
    lcd_params(p, 4);

    lcd_cmd(0x2C);
}

/* ---------- 初始化 ---------- */

static void lcd_init_regs(void)
{
    /* 软复位 + 退出睡眠 */
    lcd_cmd(0x01);
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_cmd(0x11);
    vTaskDelay(pdMS_TO_TICKS(120));

    lcd_cmd(0x3A); lcd_params((uint8_t[]){0x05}, 1);          /* RGB565 */
    lcd_cmd(0xC5); lcd_params((uint8_t[]){0x1A}, 1);          /* VCOM */
    lcd_cmd(0xB2); lcd_params((uint8_t[]){0x05,0x05,0x00,0x33,0x33}, 5); /* Porch */
    lcd_cmd(0xB7); lcd_params((uint8_t[]){0x05}, 1);          /* Gate */
    lcd_cmd(0xBB); lcd_params((uint8_t[]){0x3F}, 1);          /* VCOMS */
    lcd_cmd(0xC0); lcd_params((uint8_t[]){0x2C}, 1);          /* LCM */
    lcd_cmd(0xC2); lcd_params((uint8_t[]){0x01}, 1);          /* VDV/VRH en */
    lcd_cmd(0xC3); lcd_params((uint8_t[]){0x0F}, 1);          /* VRH */
    lcd_cmd(0xC4); lcd_params((uint8_t[]){0x20}, 1);          /* VDV */
    lcd_cmd(0xC6); lcd_params((uint8_t[]){0x01}, 1);          /* 111Hz */
    lcd_cmd(0xD0); lcd_params((uint8_t[]){0xA4,0xA1}, 2);     /* Power1 */
    lcd_cmd(0xE8); lcd_params((uint8_t[]){0x03}, 1);
    lcd_cmd(0xE9); lcd_params((uint8_t[]){0x09,0x09,0x08}, 3);

    /* 正极性 Gamma */
    lcd_cmd(0xE0);
    lcd_params((uint8_t[]){0xD0,0x05,0x09,0x09,0x08,0x14,0x28,0x33,0x3F,0x07,0x13,0x14,0x28,0x30}, 14);
    /* 负极性 Gamma */
    lcd_cmd(0xE1);
    lcd_params((uint8_t[]){0xD0,0x05,0x09,0x09,0x08,0x03,0x24,0x32,0x32,0x3B,0x14,0x13,0x28,0x2F}, 14);

    lcd_cmd(0x21);                       /* IPS 必须反显 */
    st7789_set_rotation(0);
    lcd_cmd(0x29);                       /* Display ON */
    vTaskDelay(pdMS_TO_TICKS(20));
}

esp_err_t st7789_init(const st7789_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(cfg, ESP_ERR_INVALID_ARG, TAG, "cfg null");

    s_pin_dc = cfg->pin_dc;
    s_pin_bl = cfg->pin_bl;
    int clock = cfg->clock_hz > 0 ? cfg->clock_hz : 40 * 1000 * 1000;

    /* DC / RST / BL GPIO */
    uint64_t mask = (1ULL << cfg->pin_dc);
    if (cfg->pin_rst >= 0) mask |= (1ULL << cfg->pin_rst);
    if (cfg->pin_bl >= 0)  mask |= (1ULL << cfg->pin_bl);
    gpio_config_t io = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "gpio");
    gpio_set_level(cfg->pin_dc, 1);
    if (cfg->pin_bl >= 0) gpio_set_level(cfg->pin_bl, 0);
    if (cfg->pin_rst >= 0) gpio_set_level(cfg->pin_rst, 1);

    /* SPI 总线 + 设备：只写，无 MISO */
    spi_bus_config_t bus = {
        .mosi_io_num = cfg->pin_mosi,
        .miso_io_num = -1,
        .sclk_io_num = cfg->pin_sclk,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = CHUNK_BYTES,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(cfg->host, &bus, SPI_DMA_CH_AUTO), TAG, "bus");

    spi_device_interface_config_t dev = {
        .clock_speed_hz = clock,
        .mode = 0,
        .spics_io_num = cfg->pin_cs,
        .queue_size = 1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(cfg->host, &dev, &s_spi), TAG, "dev");

    /* DMA 中转缓冲 */
    s_chunk = heap_caps_malloc(CHUNK_BYTES + SMALL_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(s_chunk, ESP_ERR_NO_MEM, TAG, "dma buf");
    s_small = s_chunk + CHUNK_BYTES;

    /* 硬复位（模块自带 RC 复位，RST 接 -1 时跳过） */
    if (cfg->pin_rst >= 0) {
        gpio_set_level(cfg->pin_rst, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level(cfg->pin_rst, 1);
        vTaskDelay(pdMS_TO_TICKS(120));
    }

    lcd_init_regs();
    st7789_backlight(true);

    ESP_LOGI(TAG, "ST7789V3 ready: %ux%u, SPI%d @ %d MHz", s_w, s_h,
             cfg->host == SPI2_HOST ? 2 : (int)cfg->host, clock / 1000000);
    return ESP_OK;
}

/* ---------- 旋转 / 背光 ---------- */

void st7789_set_rotation(uint8_t rot)
{
    static const uint8_t madctl[4] = {0x00, 0x60, 0xC0, 0xA0};
    rot &= 3;
    lcd_cmd(0x36);
    lcd_params(&madctl[rot], 1);
    if (rot & 1) {           /* 横屏 280x240：GRAM 长边为列 */
        s_w = ST7789_NATIVE_H; s_h = ST7789_NATIVE_W;
        s_xoff = 20; s_yoff = 0;
    } else {                 /* 竖屏 240x280 */
        s_w = ST7789_NATIVE_W; s_h = ST7789_NATIVE_H;
        s_xoff = 0; s_yoff = 20;
    }
}

uint16_t st7789_width(void)  { return s_w; }
uint16_t st7789_height(void) { return s_h; }

void st7789_backlight(bool on)
{
    if (s_pin_bl >= 0) gpio_set_level(s_pin_bl, on ? 1 : 0);
}

/* ---------- 绘图 ---------- */

void st7789_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (x >= s_w || y >= s_h || w == 0 || h == 0) return;
    if (x + w > s_w) w = s_w - x;
    if (y + h > s_h) h = s_h - y;

    lcd_set_window(x, y, x + w - 1, y + h - 1);

    uint8_t hi = color >> 8, lo = color & 0xFF;
    size_t remain = (size_t)w * h;
    size_t npx = remain > CHUNK_PIXELS ? CHUNK_PIXELS : remain;
    for (size_t i = 0; i < npx; i++) {
        s_chunk[2 * i] = hi;
        s_chunk[2 * i + 1] = lo;
    }
    gpio_set_level(s_pin_dc, 1);
    while (remain) {
        size_t n = remain > npx ? npx : remain;
        lcd_tx(s_chunk, n * 2);
        remain -= n;
    }
}

void st7789_fill_screen(uint16_t color)
{
    st7789_fill_rect(0, 0, s_w, s_h, color);
}

void st7789_draw_pixel(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= s_w || y >= s_h) return;
    lcd_set_window(x, y, x, y);
    uint8_t p[2] = { (uint8_t)(color >> 8), (uint8_t)color };
    lcd_params(p, 2);
}

void st7789_draw_bitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t *rgb565_be)
{
    if (x >= s_w || y >= s_h) return;
    if (x + w > s_w) w = s_w - x;
    if (y + h > s_h) h = s_h - y;
    lcd_set_window(x, y, x + w - 1, y + h - 1);
    lcd_write_data(rgb565_be, (size_t)w * h * 2);
}

void st7789_draw_line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    int dx = abs((int)x2 - (int)x1), sx = x1 < x2 ? 1 : -1;
    int dy = -abs((int)y2 - (int)y1), sy = y1 < y2 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        st7789_draw_pixel(x1, y1, color);
        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x1 += sx; }
        if (e2 <= dx) { err += dx; y1 += sy; }
    }
}

void st7789_draw_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (w == 0 || h == 0) return;
    st7789_fill_rect(x, y, w, 1, color);
    st7789_fill_rect(x, y + h - 1, w, 1, color);
    st7789_fill_rect(x, y, 1, h, color);
    st7789_fill_rect(x + w - 1, y, 1, h, color);
}

void st7789_draw_circle(uint16_t cx, uint16_t cy, uint16_t r, uint16_t color)
{
    int x = r, y = 0, err = 1 - (int)r;
    while (x >= y) {
        st7789_draw_pixel(cx + x, cy + y, color);
        st7789_draw_pixel(cx + y, cy + x, color);
        st7789_draw_pixel(cx - y, cy + x, color);
        st7789_draw_pixel(cx - x, cy + y, color);
        st7789_draw_pixel(cx - x, cy - y, color);
        st7789_draw_pixel(cx - y, cy - x, color);
        st7789_draw_pixel(cx + y, cy - x, color);
        st7789_draw_pixel(cx + x, cy - y, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

/* ---------- 文本（字库行扫描、LSB 在左） ---------- */

void st7789_draw_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t size)
{
    if (c < 0x20 || c > 0x7E) c = '?';
    uint8_t gw, gh;
    const uint8_t *font;
    if (size == 12)      { gw = 6; gh = 12; font = st7789_font_1206[c - 0x20]; }
    else if (size == 16) { gw = 8; gh = 16; font = st7789_font_1608[c - 0x20]; }
    else return;
    if (x + gw > s_w || y + gh > s_h) return;

    /* 先设窗口（窗口参数也占用 s_small），再构建字形 */
    lcd_set_window(x, y, x + gw - 1, y + gh - 1);

    uint8_t hi_f = fg >> 8, lo_f = fg & 0xFF;
    uint8_t hi_b = bg >> 8, lo_b = bg & 0xFF;
    size_t k = 0;
    for (uint8_t row = 0; row < gh; row++) {
        uint8_t bits = font[row];            /* 每行 1 字节，LSB 在左 */
        for (uint8_t col = 0; col < gw; col++) {
            bool on = bits & (1 << col);
            s_small[k++] = on ? hi_f : hi_b;
            s_small[k++] = on ? lo_f : lo_b;
        }
    }
    gpio_set_level(s_pin_dc, 1);
    lcd_tx(s_small, k);
}

void st7789_draw_string(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, uint8_t size)
{
    uint8_t gw = size == 12 ? 6 : 8;
    while (*s && x + gw <= s_w) {
        st7789_draw_char(x, y, *s++, fg, bg, size);
        x += gw;
    }
}