/**
 * ESP32-S3-Nano + 1.69" ST7789V —— 桌面时钟 & 天气站
 *
 * 功能：
 *   - WiFi 连接（凭据在 wifi_creds.h，或用 menuconfig 的例子里改）
 *   - SNTP 对时（默认 Asia/Shanghai）
 *   - 大数字时钟 HH:MM（秒点闪烁 + 秒进度条）
 *   - Open-Meteo 免费天气 API（无需 key，HTTPS）：
 *     当前温度 / 体感 / 天气现象 / 风速 / 湿度，10 分钟刷新
 *   - 状态栏：WiFi 信号 + IP；未联网时显示本地运行时间
 *
 * 接线：SCL→D12(47) SDA→D11(38) RES→D5(8) DC→D4(7) CS→D3(6) BLK→D2(5)
 *       GND→右列GND VCC→3V3
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#include "st7789.h"
#include "st7789_font.h"

#include "wifi_creds.h"

/* ============ 用户配置（改这里） ============ */
/* 天气城市：经纬度在 https://open-meteo.com 首页地图上点一下即可获得 */
#define WEATHER_LAT   36.6512
#define WEATHER_LON   117.1201
#define WEATHER_PLACE "JINAN"
/* WiFi：复制 main/wifi_creds.h.example 为 wifi_creds.h 并填入 SSID/密码 */
/* =========================================== */

static const char *TAG = "clock";

/* ---------------- 显示辅助 ---------------- */

/* 把 8x16 字库放大 n 倍绘制（大数字时钟用） */
static void draw_big_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, int scale)
{
    if (c < 0x20 || c > 0x7E) c = '?';
    const uint8_t *glyph = st7789_font_1608[c - 0x20];
    for (int r = 0; r < 16; r++) {
        uint8_t bits = glyph[r];
        for (int b = 0; b < 8; b++) {
            uint16_t color = (bits & (1 << b)) ? fg : bg;   /* 字库 LSB 在左 */
            st7789_fill_rect(x + b * scale, y + r * scale, scale, scale, color);
        }
    }
}

static void draw_big_string(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, int scale)
{
    for (; *s; s++, x += 8 * scale) {
        draw_big_char(x, y, *s, fg, bg, scale);
    }
}

static uint16_t big_string_width(const char *s, int scale)
{
    return (uint16_t)(strlen(s) * 8 * scale);
}

/* ---------------- 状态 ---------------- */

typedef struct {
    bool wifi_ok;
    bool ntp_ok;
    int rssi;
    char ip[16];
    float temp;          /* 当前温度 °C */
    float feels;         /* 体感温度 */
    int humidity;        /* 湿度 % */
    float wind;          /* 风速 m/s */
    int wcode;           /* WMO weather code */
    bool weather_ok;
} app_state_t;

static app_state_t g_st = { .temp = -999 };

static const char *wmo_text(int code)
{
    if (code == 0)  return "CLEAR";
    if (code <= 2)  return "PARTLY";
    if (code == 3)  return "CLOUDY";
    if (code <= 48) return "FOG";
    if (code <= 57) return "DRIZZLE";
    if (code <= 67) return "RAIN";
    if (code <= 77) return "SNOW";
    if (code <= 82) return "SHOWERS";
    if (code >= 95) return "THUNDER";
    return "--";
}

/* ---------------- WiFi + SNTP ---------------- */

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
    snprintf(g_st.ip, sizeof(g_st.ip), IPSTR, IP2STR(&ev->ip_info.ip));
    g_st.wifi_ok = true;
    ESP_LOGI(TAG, "got ip %s", g_st.ip);
}

static void on_disconnect(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    g_st.wifi_ok = false;
    ESP_LOGW(TAG, "wifi disconnected, retrying");
    esp_wifi_connect();
}

static void wifi_start(void)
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
}

static void sntp_start(void)
{
    /* lwip 默认 CONFIG_LWIP_SNTP_MAX_SERVERS=1，多服务器会 init 失败 */
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
    ESP_ERROR_CHECK(esp_netif_sntp_init(&cfg));
    setenv("TZ", "CST-8", 1);
    tzset();
}

/* ---------------- 天气 ---------------- */

static void weather_task(void *arg)
{
    char url[256];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m"
             "&timezone=auto",
             WEATHER_LAT, WEATHER_LON);

    while (1) {
        char body[1024] = { 0 };

        esp_http_client_config_t hc = {
            .url = url,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 10000,
        };
        esp_http_client_handle_t client = esp_http_client_init(&hc);
        if (client) {
            int total = 0;
            if (esp_http_client_open(client, 0) == ESP_OK) {
                esp_http_client_fetch_headers(client);
                /* 循环读：兼容 Content-Length 与 chunked（read 在 EOF/超时返回<=0） */
                while (total < (int)sizeof(body) - 1) {
                    int n = esp_http_client_read(client, body + total, sizeof(body) - 1 - total);
                    if (n <= 0) break;
                    total += n;
                }
                body[total] = 0;
            }
            int status = esp_http_client_get_status_code(client);
            esp_http_client_cleanup(client);

            if (status == 200 && total > 0) {
                /* 响应固定结构 current:{...}，按字段名逐个定位（IDF6.1 已移除 cJSON 组件） */
                const char *cur = strstr(body, "\"current\"");
                const char *p;
                float t = -999, f = -999, w = -1;
                int hum = -1, code = -1;
                if (cur) {
                    if ((p = strstr(cur, "\"temperature_2m\"")))      sscanf(p, "%*[^:]:%f", &t);
                    if ((p = strstr(cur, "\"relative_humidity_2m\""))) sscanf(p, "%*[^:]:%d", &hum);
                    if ((p = strstr(cur, "\"apparent_temperature\""))) sscanf(p, "%*[^:]:%f", &f);
                    if ((p = strstr(cur, "\"weather_code\"")))         sscanf(p, "%*[^:]:%d", &code);
                    if ((p = strstr(cur, "\"wind_speed_10m\"")))       sscanf(p, "%*[^:]:%f", &w);
                }
                if (t > -900) {
                    g_st.temp = t;
                    g_st.feels = f;
                    g_st.humidity = hum;
                    g_st.wind = w;
                    g_st.wcode = code;
                    g_st.weather_ok = true;
                    ESP_LOGI(TAG, "weather: %.1fC code=%d %s", g_st.temp, g_st.wcode, wmo_text(g_st.wcode));
                }
            } else {
                ESP_LOGW(TAG, "weather http %d", status);
            }
        }
        /* 首次成功前 30s 快速重试（等 WiFi/NTP 就绪），成功后 10 分钟刷新 */
        vTaskDelay(pdMS_TO_TICKS(g_st.weather_ok ? 10 * 60 * 1000 : 30 * 1000));
    }
}

/* ---------------- 界面 ---------------- */

#define COL_BG     0x0000
#define COL_FG     0xFFFF
#define COL_DIM    ST7789_GRAY
#define COL_TIME   0x07FF   /* cyan */
#define COL_DATE   0xFFFF
#define COL_WEATH  0xFFE0   /* yellow */
#define COL_TEMP   0xFC00   /* orange */
#define COL_BAR    0x07E0

static const char *weekday_en(int w) /* 0=Sun */
{
    static const char *d[] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
    return d[w];
}

static void ui_static(void)
{
    st7789_fill_screen(COL_BG);
    st7789_draw_string(4, 2, WEATHER_PLACE, COL_DIM, COL_BG, 12);
}

static void ui_status_line(void)
{
    char line[48];
    if (g_st.wifi_ok) {
        snprintf(line, sizeof(line), "WiFi %ddBm %s", g_st.rssi, g_st.ip);
    } else {
        snprintf(line, sizeof(line), "WiFi connecting...");
    }
    /* 12px 行在 y=264 */
    st7789_fill_rect(0, 262, st7789_width(), 14, COL_BG);
    st7789_draw_string(4, 264, line, COL_DIM, COL_BG, 12);
}

static void ui_clock(struct tm *tmv, int sec_prev, int min_prev, int day_prev)
{
    char buf[32];

    if (tmv->tm_mday != day_prev) {  /* 日期行 */
        snprintf(buf, sizeof(buf), "%s %04d-%02d-%02d",
                 weekday_en(tmv->tm_wday), tmv->tm_year + 1900, tmv->tm_mon + 1, tmv->tm_mday);
        st7789_fill_rect(0, 34, st7789_width(), 18, COL_BG);
        st7789_draw_string(8, 36, buf, COL_DATE, COL_BG, 16);
    }

    if (tmv->tm_min != min_prev) {   /* HH:MM 大数字（3x 放大） */
        snprintf(buf, sizeof(buf), "%02d:%02d", tmv->tm_hour, tmv->tm_min);
        uint16_t x = (st7789_width() - big_string_width(buf, 3)) / 2;
        st7789_fill_rect(0, 64, st7789_width(), 52, COL_BG);
        draw_big_string(x, 66, buf, COL_TIME, COL_BG, 3);
    } else {                          /* 秒点闪烁：只重画冒号区域 */
        snprintf(buf, sizeof(buf), "%02d:%02d", tmv->tm_hour, tmv->tm_min);
        uint16_t x = (st7789_width() - big_string_width(buf, 3)) / 2;
        uint16_t colon_x = x + 8 * 3 * 2;
        uint16_t fg = (tmv->tm_sec % 2) ? COL_TIME : COL_BG;
        st7789_fill_rect(colon_x + 3, 66, 18, 48, COL_BG);
        draw_big_char(colon_x, 66, ':', fg, COL_BG, 3);
    }

    /* 秒进度条（底部 2px） */
    st7789_fill_rect(0, 122, (uint16_t)(st7789_width() * sec_prev / 60), 2, COL_BG);
    st7789_fill_rect(0, 122, (uint16_t)(st7789_width() * tmv->tm_sec / 60), 2, COL_BAR);

    if (!g_st.ntp_ok) {
        st7789_draw_string(8, 132, "time: syncing NTP...", COL_DIM, COL_BG, 12);
    } else {
        st7789_fill_rect(8, 132, 160, 14, COL_BG);
    }
}

static void ui_weather(void)
{
    char buf[48];
    /* 天气现象 + 风速湿度行 */
    st7789_fill_rect(0, 156, st7789_width(), 18, COL_BG);
    if (g_st.weather_ok) {
        snprintf(buf, sizeof(buf), "%s  wind %.0fkm/h  hum %d%%",
                 wmo_text(g_st.wcode), g_st.wind, g_st.humidity);
        st7789_draw_string(8, 158, buf, COL_WEATH, COL_BG, 16);

        /* 大温度 2x */
        snprintf(buf, sizeof(buf), "%.1f C", g_st.temp);
        uint16_t x = (st7789_width() - big_string_width(buf, 2)) / 2;
        st7789_fill_rect(0, 182, st7789_width(), 36, COL_BG);
        draw_big_string(x, 184, buf, COL_TEMP, COL_BG, 2);

        snprintf(buf, sizeof(buf), "feels %.1f C", g_st.feels);
        st7789_draw_string(8, 226, buf, COL_DIM, COL_BG, 12);
    } else {
        st7789_draw_string(8, 158, "weather: fetching...", COL_DIM, COL_BG, 16);
    }
}

/* ---------------- 主流程 ---------------- */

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
    ui_static();

    st7789_draw_string(8, 100, "desk clock booting", COL_DIM, COL_BG, 12);

    wifi_start();
    sntp_start();

    xTaskCreate(weather_task, "weather", 8192, NULL, 5, NULL);

    int min_prev = -1, day_prev = -1, sec_prev = -1, stat_prev = -1, wmin_prev = -1;
    while (1) {
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);

        bool synced = (now > 1700000000);
        if (synced != g_st.ntp_ok) {
            g_st.ntp_ok = synced;
            st7789_fill_rect(8, 132, 200, 14, COL_BG);
            if (synced) {
                ESP_LOGI(TAG, "NTP synced");
            }
        }

        if (g_st.wifi_ok) {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) g_st.rssi = ap.rssi;
        }

        ui_clock(&tmv, sec_prev, min_prev, day_prev);
        sec_prev = tmv.tm_sec;
        min_prev = tmv.tm_min;
        day_prev = tmv.tm_mday;

        if (tmv.tm_sec % 5 == 0 && stat_prev != tmv.tm_sec / 5) {
            ui_status_line();
            stat_prev = tmv.tm_sec / 5;
        }
        if (g_st.weather_ok && wmin_prev != tmv.tm_min) {
            ui_weather();
            wmin_prev = tmv.tm_min;
        }

        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
