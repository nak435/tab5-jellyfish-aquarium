/*
 * Tab5 表示: MIPI-DSI 2 lane (ILI9881C / ST7123 / ST7121, 720x1280 RGB565)
 *
 * 描画は 480x480 の描画面 (PSRAM、2 面または 3 面) に行う。
 * tab5_display_present() で描画面を表示タスクへ渡すと、表示タスクが
 *   1. PPA で 1.5 倍に拡大し、液晶のフレームバッファ (2 面) の裏の面の中央 720x720 に書き込む
 *   2. esp_lcd_panel_draw_bitmap() にフレームバッファ自身を渡して、次のフレームからその面を送出させる
 *   3. フレーム完了割り込みを待つ (それまで表だった面が空く)
 * を行う。描画タスクは次の描画面に描き始められるので、描画と拡大・表示切替が重なる。
 *
 * パネルのタイミングと初期化は M5Tab5-UserDemo の m5stack_tab5.c と同じ。
 */
#include "tab5_board.h"

#include <string.h>
#include "driver/ppa.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ili9881c.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st7121.h"
#include "esp_lcd_st7123.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "ili9881_init_data.h"
#include "font5x7.h"
#include <stdio.h>

static const char *TAG = "tab5_disp";

#define DPHY_LDO_CHAN 3 /* VDD_MIPI_DPHY */
#define DPHY_LDO_MV   2500
#define PANEL_FB_BYTES (TAB5_PANEL_W * TAB5_PANEL_H * 2)

/* ST7123 の初期化コマンド (M5Tab5-UserDemo の st7123_vendor_specific_init_default) */
static const st7123_lcd_init_cmd_t st7123_init_cmds[] = {
    {0x60, (uint8_t[]){0x71, 0x23, 0xa2}, 3, 0},
    {0x60, (uint8_t[]){0x71, 0x23, 0xa3}, 3, 0},
    {0x60, (uint8_t[]){0x71, 0x23, 0xa4}, 3, 0},
    {0xA4, (uint8_t[]){0x31}, 1, 0},
    {0xD7, (uint8_t[]){0x10, 0x0A, 0x10, 0x2A, 0x80, 0x80}, 6, 0},
    {0x90, (uint8_t[]){0x71, 0x23, 0x5A, 0x20, 0x24, 0x09, 0x09}, 7, 0},
    {0xA3, (uint8_t[]){0x80, 0x01, 0x88, 0x30, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46, 0x00, 0x00,
                       0x1E, 0x5C, 0x1E, 0x80, 0x00, 0x4F, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46,
                       0x00, 0x00, 0x1E, 0x5C, 0x1E, 0x80, 0x00, 0x6F, 0x58, 0x00, 0x00, 0x00, 0xFF},
     40, 0},
    {0xA6, (uint8_t[]){0x03, 0x00, 0x24, 0x55, 0x36, 0x00, 0x39, 0x00, 0x6E, 0x6E, 0x91, 0xFF, 0x00, 0x24,
                       0x55, 0x38, 0x00, 0x37, 0x00, 0x6E, 0x6E, 0x91, 0xFF, 0x00, 0x24, 0x11, 0x00, 0x00,
                       0x00, 0x00, 0x6E, 0x6E, 0x91, 0xFF, 0x00, 0xEC, 0x11, 0x00, 0x03, 0x00, 0x03, 0x6E,
                       0x6E, 0xFF, 0xFF, 0x00, 0x08, 0x80, 0x08, 0x80, 0x06, 0x00, 0x00, 0x00, 0x00},
     55, 0},
    {0xA7, (uint8_t[]){0x19, 0x19, 0x80, 0x64, 0x40, 0x07, 0x16, 0x40, 0x00, 0x44, 0x03, 0x6E, 0x6E, 0x91, 0xFF,
                       0x08, 0x80, 0x64, 0x40, 0x25, 0x34, 0x40, 0x00, 0x02, 0x01, 0x6E, 0x6E, 0x91, 0xFF, 0x08,
                       0x80, 0x64, 0x40, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x6E, 0x6E, 0x91, 0xFF, 0x08, 0x80,
                       0x64, 0x40, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x6E, 0x6E, 0x84, 0xFF, 0x08, 0x80, 0x44},
     60, 0},
    {0xAC, (uint8_t[]){0x03, 0x19, 0x19, 0x18, 0x18, 0x06, 0x13, 0x13, 0x11, 0x11, 0x08, 0x08, 0x0A, 0x0A, 0x1C,
                       0x1C, 0x07, 0x07, 0x00, 0x00, 0x02, 0x02, 0x01, 0x19, 0x19, 0x18, 0x18, 0x06, 0x12, 0x12,
                       0x10, 0x10, 0x09, 0x09, 0x0B, 0x0B, 0x1C, 0x1C, 0x07, 0x07, 0x03, 0x03, 0x01, 0x01},
     44, 0},
    {0xAD, (uint8_t[]){0xF0, 0x00, 0x46, 0x00, 0x03, 0x50, 0x50, 0xFF, 0xFF, 0xF0, 0x40, 0x06, 0x01,
                       0x07, 0x42, 0x42, 0xFF, 0xFF, 0x01, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF},
     25, 0},
    {0xAE, (uint8_t[]){0xFE, 0x3F, 0x3F, 0xFE, 0x3F, 0x3F, 0x00}, 7, 0},
    {0xB2,
     (uint8_t[]){0x15, 0x19, 0x05, 0x23, 0x49, 0xAF, 0x03, 0x2E, 0x5C, 0xD2, 0xFF, 0x10, 0x20, 0xFD, 0x20, 0xC0, 0x00},
     17, 0},
    {0xE8, (uint8_t[]){0x20, 0x6F, 0x04, 0x97, 0x97, 0x3E, 0x04, 0xDC, 0xDC, 0x3E, 0x06, 0xFA, 0x26, 0x3E}, 15, 0},
    {0x75, (uint8_t[]){0x03, 0x04}, 2, 0},
    {0xE7, (uint8_t[]){0x3B, 0x00, 0x00, 0x7C, 0xA1, 0x8C, 0x20, 0x1A, 0xF0, 0xB1, 0x50, 0x00,
                       0x50, 0xB1, 0x50, 0xB1, 0x50, 0xD8, 0x00, 0x55, 0x00, 0xB1, 0x00, 0x45,
                       0xC9, 0x6A, 0xFF, 0x5A, 0xD8, 0x18, 0x88, 0x15, 0xB1, 0x01, 0x01, 0x77},
     36, 0},
    {0xEA, (uint8_t[]){0x13, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x2C}, 8, 0},
    {0xB0, (uint8_t[]){0x22, 0x43, 0x11, 0x61, 0x25, 0x43, 0x43}, 7, 0},
    {0xb7, (uint8_t[]){0x00, 0x00, 0x73, 0x73}, 0x04, 0},
    {0xBF, (uint8_t[]){0xA6, 0XAA}, 2, 0},
    {0xA9, (uint8_t[]){0x00, 0x00, 0x73, 0xFF, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03}, 10, 0},
    {0xC8, (uint8_t[]){0x00, 0x00, 0x10, 0x1F, 0x36, 0x00, 0x5D, 0x04, 0x9D, 0x05, 0x10, 0xF2, 0x06,
                       0x60, 0x03, 0x11, 0xAD, 0x00, 0xEF, 0x01, 0x22, 0x2E, 0x0E, 0x74, 0x08, 0x32,
                       0xDC, 0x09, 0x33, 0x0F, 0xF3, 0x77, 0x0D, 0xB0, 0xDC, 0x03, 0xFF},
     37, 0},
    {0xC9, (uint8_t[]){0x00, 0x00, 0x10, 0x1F, 0x36, 0x00, 0x5D, 0x04, 0x9D, 0x05, 0x10, 0xF2, 0x06,
                       0x60, 0x03, 0x11, 0xAD, 0x00, 0xEF, 0x01, 0x22, 0x2E, 0x0E, 0x74, 0x08, 0x32,
                       0xDC, 0x09, 0x33, 0x0F, 0xF3, 0x77, 0x0D, 0xB0, 0xDC, 0x03, 0xFF},
     37, 0},
    {0x36, (uint8_t[]){0x00}, 1, 0},
    {0x11, (uint8_t[]){0x00}, 1, 100},
    {0x29, (uint8_t[]){0x00}, 1, 0},
    {0x35, (uint8_t[]){0x00}, 1, 100},
};

typedef struct {
    int lane_mbps, dpi_mhz;
    int hsync, hbp, hfp, vsync, vbp, vfp;
} timing_t;

/* M5Tab5-UserDemo の値 */
static const timing_t TIMING_ILI9881C = {730, 60, 40, 140, 40, 4, 20, 20};
static const timing_t TIMING_ST7123 = {965, 70, 2, 40, 40, 2, 8, 220};
static const timing_t TIMING_ST7121 = {965, 70, 2, 40, 40, 20, 24, 200};

static const timing_t *s_timing;
static esp_ldo_channel_handle_t s_ldo;
static esp_lcd_dsi_bus_handle_t s_dsi;
static esp_lcd_panel_io_handle_t s_dbi;
static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_panel_fb[2];
static int s_panel_back = 1; /* 初期状態では面 0 が送出されている */
static uint16_t *s_view[3];
static int s_count;
static int s_back = 1;
static int s_core = -1;
static volatile uint32_t s_frames;
static TaskHandle_t volatile s_waiter;
static uint32_t s_extra_waits;
static volatile uint32_t s_scale_us;
static ppa_client_handle_t s_ppa;
static SemaphoreHandle_t s_job_done;
static TaskHandle_t s_present_task;
static uint16_t *volatile s_job;

static IRAM_ATTR bool on_frame_done(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata, void *ctx)
{
    s_frames++;
    BaseType_t hp = pdFALSE;
    TaskHandle_t w = s_waiter;
    if (w) {
        vTaskNotifyGiveFromISR(w, &hp);
    }
    return hp == pdTRUE;
}

static void swap_panel(void)
{
    /*
     * フレーム完了割り込みはこのコアで動く。draw_bitmap() の前後で s_frames が変わっていなければ、
     * 次の割り込みは必ず新しい面を読む。変わっていたら、どちらでも正しい「次の割り込み」まで待つ。
     */
    uint16_t *back = s_panel_fb[s_panel_back];
    s_waiter = xTaskGetCurrentTaskHandle();
    ulTaskNotifyTake(pdTRUE, 0);
    const uint32_t before = s_frames;
    /* 1 行だけ指定して、ドライバ内のキャッシュ書き戻しを最小にする (中身は PPA が DMA で書いた) */
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, TAB5_PANEL_W, 1, back);
    const uint32_t after = s_frames;
    if (after != before) {
        s_extra_waits++;
    }
    const uint32_t target = after + 1;
    TickType_t t0 = xTaskGetTickCount();
    while ((int32_t)(s_frames - target) < 0) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
        if (xTaskGetTickCount() - t0 > pdMS_TO_TICKS(500)) {
            ESP_LOGE(TAG, "no frame-done interrupt for 500 ms");
            break;
        }
    }
    s_waiter = NULL;
    s_panel_back ^= 1;
}

/* ---- fps の表示 ----
 * 画面を見る向きで、下の黒帯の右下に書く (TAB5_VIEW_ROTATE_180 のときは液晶の座標を反転して書く)。
 * 黒帯は PPA が書かないので、一度書けば消えない。値が変わったら液晶のフレームバッファ 2 面の両方に書く。
 */
#if TAB5_SHOW_FPS
#define FPS_SCALE  4
#define FPS_MARGIN 16
#define FPS_CHARS  8 /* "60.0 FPS" */
#define FPS_COLOR  0xBDF7 /* 明るい灰色 */

static char s_fps_text[FPS_CHARS + 1];
static uint8_t s_fps_dirty;

static inline uint16_t *fps_px(uint16_t *fb, int ux, int uy)
{
#if TAB5_VIEW_ROTATE_180
    ux = TAB5_PANEL_W - 1 - ux;
    uy = TAB5_PANEL_H - 1 - uy;
#endif
    return &fb[uy * TAB5_PANEL_W + ux];
}

static void fps_fill(uint16_t *fb, int x0, int y0, int w, int h, uint16_t c)
{
    for (int y = y0; y < y0 + h; y++) {
#if TAB5_VIEW_ROTATE_180
        uint16_t *p = fps_px(fb, x0 + w - 1, y); /* 反転後も連続した領域 */
#else
        uint16_t *p = fps_px(fb, x0, y);
#endif
        for (int i = 0; i < w; i++) p[i] = c;
    }
}

static void draw_fps(uint16_t *fb)
{
    if (!s_fps_dirty) return;
    s_fps_dirty--;
    const int cw = 6 * FPS_SCALE, ch = 7 * FPS_SCALE, bw = FPS_CHARS * cw;
    const int x0 = TAB5_PANEL_W - FPS_MARGIN - bw, y0 = TAB5_PANEL_H - FPS_MARGIN - ch;
    fps_fill(fb, x0, y0, bw, ch, 0);
    int x = x0 + (FPS_CHARS - (int)strlen(s_fps_text)) * cw; /* 右寄せ */
    for (const char *p = s_fps_text; *p; p++, x += cw) {
        int c = *p;
        if (c < 0x20 || c > 0x5A) continue;
        const uint8_t *g = FONT5X7[c - 0x20];
        for (int col = 0; col < 5; col++) {
            for (int row = 0; row < 7; row++) {
                if (g[col] >> row & 1) fps_fill(fb, x + col * FPS_SCALE, y0 + row * FPS_SCALE, FPS_SCALE, FPS_SCALE, FPS_COLOR);
            }
        }
    }
    /* 書いた行だけメモリへ書き戻す (液晶の DMA が読むので) */
    int r0 = y0;
#if TAB5_VIEW_ROTATE_180
    r0 = TAB5_PANEL_H - (y0 + ch);
#endif
    esp_cache_msync(&fb[r0 * TAB5_PANEL_W], (size_t)ch * TAB5_PANEL_W * 2,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}
#endif

static void present_task(void *arg)
{
#if TAB5_SHOW_FPS
    int64_t fps_t0 = esp_timer_get_time();
    int fps_n = 0;
#endif
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint16_t *src = s_job;
        uint16_t *fb = s_panel_fb[s_panel_back];
        int64_t t = esp_timer_get_time();
        ppa_srm_oper_config_t op = {
            .in = {.buffer = src, .pic_w = TAB5_LCD_W, .pic_h = TAB5_LCD_H,
                   .block_w = TAB5_LCD_W, .block_h = TAB5_LCD_H,
                   .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
            .out = {.buffer = fb, .buffer_size = PANEL_FB_BYTES,
                    .pic_w = TAB5_PANEL_W, .pic_h = TAB5_PANEL_H,
                    .block_offset_x = TAB5_VIEW_X, .block_offset_y = TAB5_VIEW_Y,
                    .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
            .rotation_angle = TAB5_VIEW_ROTATE_180 ? PPA_SRM_ROTATION_ANGLE_180 : PPA_SRM_ROTATION_ANGLE_0,
            .scale_x = TAB5_VIEW_SCALE, .scale_y = TAB5_VIEW_SCALE,
            .mode = PPA_TRANS_MODE_BLOCKING,
        };
        esp_err_t err = ppa_do_scale_rotate_mirror(s_ppa, &op);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "ppa scale: %s", esp_err_to_name(err));
        }
        s_scale_us = (uint32_t)(esp_timer_get_time() - t);
#if TAB5_SHOW_FPS
        /* 表示へ回したフレーム数を 1 秒ごとに数える。PPA の後に書くので消されない */
        fps_n++;
        const int64_t now = esp_timer_get_time();
        if (now - fps_t0 >= 1000000) {
            snprintf(s_fps_text, sizeof s_fps_text, "%.1f FPS", fps_n * 1e6 / (double)(now - fps_t0));
            s_fps_dirty = 2;
            fps_t0 = now;
            fps_n = 0;
        }
        draw_fps(fb);
#endif
        swap_panel();
        xSemaphoreGive(s_job_done);
    }
}

static esp_err_t new_panel(const esp_lcd_dpi_panel_config_t *dpi)
{
    esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = -1, /* リセットは IO エキスパンダ経由で tab5_board_init() が行う */
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    switch (tab5_panel_type()) {
    case TAB5_PANEL_ST7123: {
        static st7123_vendor_config_t v;
        v = (st7123_vendor_config_t){
            .init_cmds = st7123_init_cmds,
            .init_cmds_size = sizeof(st7123_init_cmds) / sizeof(st7123_init_cmds[0]),
            .mipi_config = {.dsi_bus = s_dsi, .dpi_config = dpi, .lane_num = 2},
        };
        dev.bits_per_pixel = 24; /* M5 の BSP と同じ (COLMOD は送らない) */
        dev.vendor_config = &v;
        return esp_lcd_new_panel_st7123(s_dbi, &dev, &s_panel);
    }
    case TAB5_PANEL_ST7121: {
        static st7121_vendor_config_t v;
        v = (st7121_vendor_config_t){
            .mipi_config = {.dsi_bus = s_dsi, .dpi_config = dpi},
        };
        dev.bits_per_pixel = 24;
        dev.vendor_config = &v;
        return esp_lcd_new_panel_st7121(s_dbi, &dev, &s_panel);
    }
    default: {
        static ili9881c_vendor_config_t v;
        v = (ili9881c_vendor_config_t){
            .init_cmds = tab5_lcd_ili9881c_specific_init_code_default,
            .init_cmds_size = sizeof(tab5_lcd_ili9881c_specific_init_code_default) /
                              sizeof(tab5_lcd_ili9881c_specific_init_code_default[0]),
            .mipi_config = {.dsi_bus = s_dsi, .dpi_config = dpi, .lane_num = 2},
        };
        dev.vendor_config = &v;
        return esp_lcd_new_panel_ili9881c(s_dbi, &dev, &s_panel);
    }
    }
}

esp_err_t tab5_display_init_buffers(int count)
{
    if (count != 2 && count != 3) return ESP_ERR_INVALID_ARG;
    s_count = count;
    switch (tab5_panel_type()) {
    case TAB5_PANEL_ST7123: s_timing = &TIMING_ST7123; break;
    case TAB5_PANEL_ST7121: s_timing = &TIMING_ST7121; break;
    default: s_timing = &TIMING_ILI9881C; break;
    }

    esp_ldo_channel_config_t ldo_cfg = {.chan_id = DPHY_LDO_CHAN, .voltage_mv = DPHY_LDO_MV};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &s_ldo), TAG, "ldo");

    esp_lcd_dsi_bus_config_t bus_cfg = {
        .bus_id = 0,
        .num_data_lanes = 2,
        /* phy_clk_src は 0 のままにする。ドライバがチップの版に合う既定値を選ぶ (Tab5X の rev3 対策) */
        .lane_bit_rate_mbps = s_timing->lane_mbps,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &s_dsi), TAG, "dsi bus");

    esp_lcd_dbi_io_config_t dbi_cfg = {.virtual_channel = 0, .lcd_cmd_bits = 8, .lcd_param_bits = 8};
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_dsi, &dbi_cfg, &s_dbi), TAG, "dbi io");

    esp_lcd_dpi_panel_config_t dpi_cfg = {
        .virtual_channel = 0,
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = s_timing->dpi_mhz,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = 2,
        .video_timing = {
            .h_size = TAB5_PANEL_W,
            .v_size = TAB5_PANEL_H,
            .hsync_pulse_width = s_timing->hsync,
            .hsync_back_porch = s_timing->hbp,
            .hsync_front_porch = s_timing->hfp,
            .vsync_pulse_width = s_timing->vsync,
            .vsync_back_porch = s_timing->vbp,
            .vsync_front_porch = s_timing->vfp,
        },
    };
    ESP_RETURN_ON_ERROR(new_panel(&dpi_cfg), TAG, "panel %s", tab5_panel_name());
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "disp on");

    void *fb0 = NULL, *fb1 = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(s_panel, 2, &fb0, &fb1), TAG, "get fb");
    s_panel_fb[0] = fb0;
    s_panel_fb[1] = fb1;
    for (int i = 0; i < 2; i++) {
        memset(s_panel_fb[i], 0, PANEL_FB_BYTES);
        esp_cache_msync(s_panel_fb[i], PANEL_FB_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
    for (int i = 0; i < count; i++) {
        s_view[i] = heap_caps_aligned_calloc(128, 1, TAB5_FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
        ESP_RETURN_ON_FALSE(s_view[i], ESP_ERR_NO_MEM, TAG, "view buffer");
        esp_cache_msync(s_view[i], TAB5_FB_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }

    esp_lcd_dpi_panel_event_callbacks_t cbs = {.on_frame_buf_complete = on_frame_done};
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_register_event_callbacks(s_panel, &cbs, NULL), TAG, "cbs");

    ppa_client_config_t pc = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
    ESP_RETURN_ON_ERROR(ppa_register_client(&pc, &s_ppa), TAG, "ppa");

    s_job_done = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_job_done, ESP_ERR_NO_MEM, TAG, "sem");
    xSemaphoreGive(s_job_done);
    s_core = xPortGetCoreID();
    /* フレーム完了割り込みと同じコアで、描画より高い優先度で動かす */
    BaseType_t ok = xTaskCreatePinnedToCore(present_task, "present", 4096, NULL, 6, &s_present_task, s_core);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "present task");

    ESP_LOGI(TAG, "%s %dx%d, view %d at y=%d, nominal %.2f Hz, core %d", tab5_panel_name(), TAB5_PANEL_W,
             TAB5_PANEL_H, TAB5_VIEW_SIZE, TAB5_VIEW_Y, tab5_display_nominal_hz(), s_core);
    return ESP_OK;
}

esp_lcd_panel_handle_t tab5_display_panel(void)
{
    return s_panel;
}

uint16_t *tab5_display_back(void)
{
    return s_view[s_back];
}

uint16_t *tab5_display_front(void)
{
    return s_view[(s_back + s_count - 1) % s_count];
}

uint16_t *tab5_display_spare(void)
{
    return s_count == 3 ? s_view[(s_back + 1) % 3] : NULL;
}

uint32_t tab5_display_frames_scanned(void)
{
    return s_frames;
}

uint32_t tab5_display_extra_waits(void)
{
    return s_extra_waits;
}

uint32_t tab5_display_scale_us(void)
{
    return s_scale_us;
}

float tab5_display_nominal_hz(void)
{
    if (!s_timing) return 0;
    const float htotal = TAB5_PANEL_W + s_timing->hsync + s_timing->hbp + s_timing->hfp;
    const float vtotal = TAB5_PANEL_H + s_timing->vsync + s_timing->vbp + s_timing->vfp;
    return s_timing->dpi_mhz * 1e6f / (htotal * vtotal);
}

void tab5_display_present(size_t writeback_bytes)
{
    uint16_t *back = s_view[s_back];
    if (writeback_bytes) {
        if (writeback_bytes > TAB5_FB_BYTES) {
            writeback_bytes = TAB5_FB_BYTES;
        }
        esp_cache_msync(back, writeback_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
    /* 前回渡した面の拡大と切替が終わるまで待つ。これで 2 つ前の面 (= 次の spare) も空いている */
    xSemaphoreTake(s_job_done, portMAX_DELAY);
    s_job = back;
    xTaskNotifyGive(s_present_task);
    s_back = (s_back + 1) % s_count;
}
