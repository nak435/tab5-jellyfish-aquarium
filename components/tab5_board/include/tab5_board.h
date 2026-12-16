/*
 * M5Stack Tab5 ボード初期化と、480x480 の描画面を 720x1280 の液晶へ表示する表示ドライバ
 *
 * 値の出典:
 *   - M5Tab5-UserDemo (platforms/tab5/components/m5stack_tab5) の I2C、IO エキスパンダ、液晶初期化
 *   - M5GFX / M5Unified の Tab5 向け設定 (タッチ判定、INA226、BMI270 の軸)
 *
 * 水族館の描画コード (reef.c) は 480x480 の正方形を前提にしている。
 * そこで描画は 480x480 の「描画面」3 面に行い、表示時に画像処理回路 (PPA) で 1.5 倍に拡大して
 * (TAB5_VIEW_1X=1 なら等倍で) 縦長液晶 (720x1280) の中央に転送する。周りは黒のまま。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_types.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 描画面 (水族館の座標系) */
#define TAB5_LCD_W 480
#define TAB5_LCD_H 480
#define TAB5_FB_BYTES (TAB5_LCD_W * TAB5_LCD_H * 2) /* RGB565 */

/* 液晶の物理解像度と、描画面を置く位置 */
#define TAB5_PANEL_W 720
#define TAB5_PANEL_H 1280
/* TAB5_VIEW_1X=1 なら拡大せず 480x480 のまま中央に置く (ビルド時に -D で指定。build.sh の 480) */
#ifndef TAB5_VIEW_1X
#define TAB5_VIEW_1X 0
#endif
#if TAB5_VIEW_1X
#define TAB5_VIEW_SIZE 480
#define TAB5_VIEW_SCALE 1.0f
#else
#define TAB5_VIEW_SIZE 720 /* 480 * 1.5 */
#define TAB5_VIEW_SCALE 1.5f
#endif
#define TAB5_VIEW_X ((TAB5_PANEL_W - TAB5_VIEW_SIZE) / 2) /* 0 / 120 */
#define TAB5_VIEW_Y ((TAB5_PANEL_H - TAB5_VIEW_SIZE) / 2) /* 280 / 400 */

/* 1 にすると描画面を 180 度回して表示する (拡大時に PPA で回転。タッチ座標も合わせて反転) */
#ifndef TAB5_VIEW_ROTATE_180
#define TAB5_VIEW_ROTATE_180 1
#endif

/* 1 にすると、画面を見る向きで下の黒帯の右下に表示中の fps を出す */
#ifndef TAB5_SHOW_FPS
#define TAB5_SHOW_FPS 1
#endif

typedef enum {
    TAB5_PANEL_ILI9881C, /* 初期ロット: ILI9881C + GT911 */
    TAB5_PANEL_ST7123,   /* 後期ロット: ST7123 (タッチ内蔵, 0x55, FW 3) */
    TAB5_PANEL_ST7121,   /* ST7121 (タッチ内蔵, 0x55, FW 1) */
} tab5_panel_t;

/* I2C、IO エキスパンダ (PI4IOE5V6408 x2)、タッチと液晶のリセット、液晶の種類の判定、バックライト PWM の準備 */
esp_err_t tab5_board_init(void);
i2c_master_bus_handle_t tab5_i2c_bus(void);
tab5_panel_t tab5_panel_type(void);
const char *tab5_panel_name(void);

/* バックライト 0..100 % (GPIO22, LEDC) */
esp_err_t tab5_backlight_set(uint8_t percent);

/* 電池 (2S) の電圧 [mV]。INA226 (0x41) のバス電圧 */
esp_err_t tab5_battery_mv(uint16_t *mv);

/* タッチ。座標は描画面 (480x480) に換算済み。描画面の外 (上下の黒帯) を触ったときは down=false */
esp_err_t tab5_touch_init(void);
esp_err_t tab5_touch_read(bool *down, int *x, int *y);

/* 加速度センサー BMI270 (0x68)。±2 g、16384 LSB/g、液晶の座標 (x 右、y 上) の生値 */
esp_err_t tab5_imu_init(void);
esp_err_t tab5_imu_read(int16_t xyz[3]);

/* MIPI-DSI 液晶の初期化。描画面 count 面 (2 または 3) を PSRAM に確保する */
esp_err_t tab5_display_init_buffers(int count);
/* 3 面のときだけ、次回の背景を先に転送できる面を返す。 */
uint16_t *tab5_display_spare(void);

esp_lcd_panel_handle_t tab5_display_panel(void);

/* 次に描く面 */
uint16_t *tab5_display_back(void);
/* 直前に表示へ回した面 */
uint16_t *tab5_display_front(void);

/*
 * 裏の描画面を表示に回す。
 * - writeback_bytes: 描画面の先頭から何バイトをキャッシュからメモリへ書き戻すか。
 * - 拡大転送と液晶の切替は別タスクが行う。戻るのは「1 つ前に表示へ回した面」の拡大転送と
 *   切替が終わった時点なので、描画は 1 フレーム分だけ表示より先行する。
 */
void tab5_display_present(size_t writeback_bytes);

/* 送出を終えたフレームの累計数 (DMA のフレーム完了割り込みの回数) */
uint32_t tab5_display_frames_scanned(void);
/* タイミング設定から計算したリフレッシュレート [Hz] */
float tab5_display_nominal_hz(void);
/* 切替が割り込みと重なり 1 フレーム余分に待った回数 */
uint32_t tab5_display_extra_waits(void);
/* 直近の拡大転送 (PPA) にかかった時間 [us] */
uint32_t tab5_display_scale_us(void);

#ifdef __cplusplus
}
#endif
