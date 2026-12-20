/**
 * ESP32-S3-Nano + 1.69" ST7789V —— A股盯盘器
 *
 * 数据源：腾讯免费行情接口 http://qt.gtimg.cn/q=sh600519,sz000001
 *   无需 API key，明文 HTTP（省 TLS 内存）；返回 GBK 文本、'~' 分隔字段。
 *   屏上字库仅 ASCII，所以标的显示名在配置里用英文/拼音。
 *
 * 界面（240×280 竖屏，单页一只标的，自动轮播）：
 *   顶部：显示名 + 代码
 *   中部：当前价大字（2x）+ 涨跌额/涨跌幅（A股配色：涨红跌绿）
 *   下部：开/高/低/昨收 + 数据时间戳
 *   状态栏：本地时间（NTP）+ 行情状态
 *
 * 接线：SCL→D12(47) SDA→D11(38) RES→D5(8) DC→D4(7) CS→D3(6) BLK→D2(5)
 *       GND→右列GND VCC→3V3
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_http_client.h"
#include "nvs_flash.h"

#include "st7789.h"
#include "st7789_font.h"

#include "wifi_creds.h"

/* ============ 用户配置（改这里） ============ */
/* 自选列表：code 填腾讯代码（sh/sz/bj 前缀），name 用 ASCII（字库无中文） */
#define STOCK_COUNT 3
static const struct { const char *code; const char *name; } s_watch[] = {
    { "sh000001", "SH INDEX" },
    { "sh600519", "MOUTAI" },
    { "sz300750", "CATL" },
};
#define PAGE_SECONDS   6      /* 轮播间隔 */
#define REFRESH_TRADING 15    /* 交易时段刷新间隔（秒） */
#define REFRESH_IDLE    120   /* 休市刷新间隔（秒） */
/* WiFi：复制 main/wifi_creds.h.example 为 wifi_creds.h 并填入 */
/* =========================================== */

static const char *TAG = "watch";

#define COL_BG    0x0000
#define COL_FG    0xFFFF
#define COL_DIM   ST7789_GRAY
#define COL_UP    0xF800   /* A股：涨红 */
#define COL_DOWN  0x07E0   /* A股：跌绿 */
#define COL_FLAT  0xFFFF

typedef struct {
    bool valid;
    char code[12];
    char time[16];      /* "MM-DD HH:MM" */
    float cur, prev, open, high, low, chg, pct;
} quote_t;

static quote_t g_q[STOCK_COUNT];
static bool g_wifi_ok = false, g_ntp_ok = false;
static char g_ip[16];

/* ---------------- 大字号绘制（字库 LSB 在左） ---------------- */

static void draw_big_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, int scale)
{
    if (c < 0x20 || c > 0x7E) c = '?';
    const uint8_t *glyph = st7789_font_1608[c - 0x20];
    for (int r = 0; r < 16; r++) {
        uint8_t bits = glyph[r];
        for (int b = 0; b < 8; b++) {
            uint16_t color = (bits & (1 << b)) ? fg : bg;   /* LSB 在左 */
            st7789_fill_rect(x + b * scale, y + r * scale, scale, scale, color);
        }
    }
}

static void draw_big_string(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, int scale)
{
    for (; *s; s++, x += 8 * scale) draw_big_char(x, y, *s, fg, bg, scale);
}

static uint16_t big_string_width(const char *s, int scale)
{
    return (uint16_t)(strlen(s) * 8 * scale);
}

/* ---------------- WiFi + SNTP（与时钟版相同） ---------------- */

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
    snprintf(g_ip, sizeof(g_ip), IPSTR, IP2STR(&ev->ip_info.ip));
    g_wifi_ok = true;
}

static void on_disconnect(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    g_wifi_ok = false;
    esp_wifi_connect();
}

static void net_start(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_disconnect, NULL));

    wifi_config_t wc = { 0 };
    strlcpy((char *)wc.sta.ssid, WIFI_SSID, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, WIFI_PASS, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_connect());

    /* lwip 默认 CONFIG_LWIP_SNTP_MAX_SERVERS=1，只能配 1 个服务器 */
    esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sc));
    setenv("TZ", "CST-8", 1);
    tzset();
}

/* ---------------- 行情 ---------------- */

static bool market_open(const struct tm *t)
{
    if (t->tm_wday == 0 || t->tm_wday == 6) return false;
    int hm = t->tm_hour * 100 + t->tm_min;
    return (hm >= 915 && hm <= 1135) || (hm >= 1255 && hm <= 1505);
}

/* 解析一条 v_code="..."（GBK 文本，'~' 分隔），只取数字字段避开中文 */
static void parse_quote(const char *seg, quote_t *q)
{
    /* 跳到引号内第一个字段 */
    const char *p = strchr(seg, '"');
    if (!p) return;
    p++;

    char field[32];
    int idx = 0;
    float cur = 0, prev = 0, open = 0, high = 0, low = 0, chg = 0, pct = 0;
    char tstamp[20] = { 0 };
    while (p && *p && *p != '"') {
        const char *e = strchr(p, '~');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len < sizeof(field)) {
            memcpy(field, p, len);
            field[len] = 0;
            switch (idx) {
                case 3:  cur  = atof(field); break;   /* 当前价 */
                case 4:  prev = atof(field); break;   /* 昨收 */
                case 5:  open = atof(field); break;   /* 今开 */
                case 30: strlcpy(tstamp, field, sizeof(tstamp)); break; /* yyyymmddHHMMSS */
                case 31: chg  = atof(field); break;   /* 涨跌额 */
                case 32: pct  = atof(field); break;   /* 涨跌幅% */
                case 33: high = atof(field); break;   /* 最高 */
                case 34: low  = atof(field); break;   /* 最低 */
            }
        }
        p = e ? e + 1 : NULL;
        idx++;
    }
    if (cur <= 0) return;

    q->cur = cur; q->prev = prev; q->open = open;
    q->high = high; q->low = low; q->chg = chg; q->pct = pct;
    /* tstamp: 20261219150345 -> "12-19 15:03" */
    if (strlen(tstamp) >= 14) {
        snprintf(q->time, sizeof(q->time), "%.2s-%.2s %.2s:%.2s",
                 tstamp + 4, tstamp + 6, tstamp + 8, tstamp + 10);
    }
    q->valid = true;
}

static void fetch_all(void)
{
    char url[128] = "http://qt.gtimg.cn/q=";
    for (int i = 0; i < STOCK_COUNT; i++) {
        strlcat(url, s_watch[i].code, sizeof(url));
        if (i < STOCK_COUNT - 1) strlcat(url, ",", sizeof(url));
    }

    static char body[2048];
    esp_http_client_config_t hc = { .url = url, .timeout_ms = 8000 };
    esp_http_client_handle_t client = esp_http_client_init(&hc);
    if (!client) return;

    int total = 0;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        esp_http_client_fetch_headers(client);
        /* chunked/分段响应中 read() 可能暂时返回负值，连续 3 次空读才算 EOF */
        int empty = 0;
        while (total < (int)sizeof(body) - 1 && empty < 3) {
            int n = esp_http_client_read(client, body + total, sizeof(body) - 1 - total);
            if (n > 0) { total += n; empty = 0; }
            else { empty++; vTaskDelay(pdMS_TO_TICKS(50)); }
        }
        body[total] = 0;
    }
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (status != 200 || total == 0) {
        ESP_LOGW(TAG, "quote http %d (%d bytes)", status, total);
        return;
    }
    ESP_LOGI(TAG, "quote body %d bytes", total);

    /* 逐条解析 v_code="..."，按 ';' 分段（段间可能带 \r\n，先跳过空白） */
    for (int i = 0; i < STOCK_COUNT; i++) g_q[i].valid = false;
    char *seg = body;
    while (seg && *seg) {
        while (*seg == '\r' || *seg == '\n' || *seg == ' ') seg++;
        if (!*seg) break;
        char *end = strchr(seg, ';');
        if (end) *end = 0;
        if (strncmp(seg, "v_", 2) == 0 && strchr(seg, '=')) {
            char code[12] = { 0 };
            sscanf(seg, "v_%11[^=]", code);
            for (int i = 0; i < STOCK_COUNT; i++) {
                if (strcmp(code, s_watch[i].code) == 0) {
                    strlcpy(g_q[i].code, code, sizeof(g_q[i].code));
                    parse_quote(seg, &g_q[i]);
                    if (g_q[i].valid) {
                        ESP_LOGI(TAG, "%s %.2f %+.2f %+.2f%% %s",
                                 s_watch[i].name, g_q[i].cur, g_q[i].chg, g_q[i].pct, g_q[i].time);
                    }
                }
            }
        }
        seg = end ? end + 1 : NULL;
    }
}

static void quote_task(void *arg)
{
    /* 先等 WiFi 就绪，避免首个周期把第一次拉取推迟到休市刷新间隔之后 */
    while (!g_wifi_ok) vTaskDelay(pdMS_TO_TICKS(500));

    while (1) {
        fetch_all();
        time_t now = time(NULL);
        struct tm t;
        localtime_r(&now, &t);
        vTaskDelay(pdMS_TO_TICKS((market_open(&t) ? REFRESH_TRADING : REFRESH_IDLE) * 1000));
    }
}

/* ---------------- 界面 ---------------- */

static void ui_draw_page(int i)
{
    const quote_t *q = &g_q[i];
    uint16_t w = st7789_width(), h = st7789_height();

    st7789_fill_screen(COL_BG);

    /* 顶部：显示名 + 代码 + 页码 */
    char buf[40];
    snprintf(buf, sizeof(buf), "%s", s_watch[i].name);
    st7789_draw_string(8, 6, buf, COL_FG, COL_BG, 16);
    snprintf(buf, sizeof(buf), "%s  [%d/%d]", s_watch[i].code, i + 1, STOCK_COUNT);
    st7789_draw_string(8, 28, buf, COL_DIM, COL_BG, 12);

    if (!q->valid) {
        st7789_draw_string(8, 90, g_wifi_ok ? "fetching..." : "wifi connecting...", COL_DIM, COL_BG, 16);
        return;
    }

    uint16_t trend = q->chg > 0.005f ? COL_UP : (q->chg < -0.005f ? COL_DOWN : COL_FLAT);

    /* 当前价大字（2x）；指数和股价宽度不同，按字数自适应缩放 */
    snprintf(buf, sizeof(buf), "%.2f", q->cur);
    int scale = big_string_width(buf, 2) <= w - 16 ? 2 : 1;
    uint16_t x = (w - big_string_width(buf, scale)) / 2;
    draw_big_string(x, 58, buf, trend, COL_BG, scale);

    /* 涨跌额 + 涨跌幅（1.5x 没有整数缩放，直接用 16px 字号放大空域） */
    snprintf(buf, sizeof(buf), "%+.2f  %+.2f%%", q->chg, q->pct);
    x = (w - (uint16_t)(strlen(buf) * 8)) / 2;
    st7789_draw_string(x, 102, buf, trend, COL_BG, 16);

    /* 开/高/低/昨收 */
    snprintf(buf, sizeof(buf), "OPEN  %8.2f", q->open);
    st7789_draw_string(8, 138, buf, COL_FG, COL_BG, 16);
    snprintf(buf, sizeof(buf), "HIGH  %8.2f", q->high);
    st7789_draw_string(8, 160, buf, COL_UP, COL_BG, 16);
    snprintf(buf, sizeof(buf), "LOW   %8.2f", q->low);
    st7789_draw_string(8, 182, buf, COL_DOWN, COL_BG, 16);
    snprintf(buf, sizeof(buf), "PREV  %8.2f", q->prev);
    st7789_draw_string(8, 204, buf, COL_DIM, COL_BG, 16);

    /* 数据时间 */
    snprintf(buf, sizeof(buf), "quote %s", q->time);
    st7789_draw_string(8, 232, buf, COL_DIM, COL_BG, 12);

    /* 底部状态栏 */
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    char line[40];
    if (g_ntp_ok) {
        snprintf(line, sizeof(line), "%02d:%02d %s", t.tm_hour, t.tm_min,
                 market_open(&t) ? "LIVE" : "CLOSED");
    } else {
        snprintf(line, sizeof(line), "ntp...");
    }
    st7789_fill_rect(0, h - 18, w, 18, COL_BG);
    st7789_draw_string(8, h - 16, line, market_open(&t) ? COL_UP : COL_DIM, COL_BG, 12);
}

void app_main(void)
{
    st7789_config_t cfg = {
        .host = SPI2_HOST,
        .pin_sclk = 47, .pin_mosi = 38,
        .pin_cs = 6, .pin_dc = 7, .pin_rst = 8, .pin_bl = 5,
        .clock_hz = 40 * 1000 * 1000,
    };
    ESP_ERROR_CHECK(st7789_init(&cfg));
    st7789_set_rotation(0);
    st7789_fill_screen(COL_BG);
    st7789_draw_string(8, 8, "stock watcher", COL_DIM, COL_BG, 16);
    st7789_draw_string(8, 30, "booting...", COL_DIM, COL_BG, 12);

    net_start();
    xTaskCreate(quote_task, "quote", 8192, NULL, 5, NULL);

    int page = 0;
    int64_t last_flip = 0;
    while (1) {
        time_t now = time(NULL);
        bool synced = (now > 1700000000);
        if (synced != g_ntp_ok) g_ntp_ok = synced;

        /* 每 PAGE_SECONDS 翻页；翻页才整页重画 */
        if (last_flip == 0 || (esp_timer_get_time() - last_flip) / 1000000 >= PAGE_SECONDS) {
            ui_draw_page(page);
            page = (page + 1) % STOCK_COUNT;
            last_flip = esp_timer_get_time();
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
