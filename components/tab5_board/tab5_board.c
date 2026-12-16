/*
 * Tab5 ボード初期化: 内部 I2C、IO エキスパンダ PI4IOE5V6408 (0x43, 0x44)、タッチと液晶のリセット、
 * 液晶の種類の判定、バックライト、電池電圧 (INA226)、タッチ (GT911 / ST7123)、加速度 (BMI270)
 *
 * IO エキスパンダの設定順は M5Tab5-UserDemo の bsp_io_expander_pi4ioe_init() / bsp_reset_tp() と同じ。
 * 液晶の判定は同 bsp_detect_display_type() と M5GFX の Tab5 判定に合わせた。
 */
#include "tab5_board.h"

#include <string.h>
#include "bmi270_config.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "tab5";

#define I2C_PORT      I2C_NUM_0
#define I2C_SCL       32
#define I2C_SDA       31
#define I2C_HZ        400000
#define I2C_TIMEOUT   50

#define ADDR_PI4IOE1  0x43
#define ADDR_PI4IOE2  0x44
#define ADDR_GT911_A  0x14 /* INT を High にしてリセットしたとき (M5 の BSP と同じ) */
#define ADDR_GT911_B  0x5D
#define ADDR_ST7123   0x55
#define ADDR_INA226   0x41
#define ADDR_BMI270   0x68

#define TOUCH_INT_GPIO 23
#define BACKLIGHT_GPIO 22
#define BL_LEDC_TIMER  LEDC_TIMER_0
#define BL_LEDC_CH     LEDC_CHANNEL_1

/* PI4IOE5V6408 のレジスタ */
#define PI4IO_REG_CHIP_RESET 0x01
#define PI4IO_REG_IO_DIR     0x03
#define PI4IO_REG_OUT_SET    0x05
#define PI4IO_REG_OUT_H_IM   0x07
#define PI4IO_REG_IN_DEF_STA 0x09
#define PI4IO_REG_PULL_EN    0x0B
#define PI4IO_REG_PULL_SEL   0x0D
#define PI4IO_REG_INT_MASK   0x11

/* PI4IOE1 (0x43) のピン: P1 SPK_EN, P2 EXT5V_EN, P4 LCD_RST, P5 TP_RST, P6 CAM_RST */
#define IOE1_LCD_RST 4
#define IOE1_TP_RST  5

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_ioe1, s_ioe2, s_ina, s_imu, s_touch;
static tab5_panel_t s_panel = TAB5_PANEL_ILI9881C;
static uint8_t s_touch_addr;

i2c_master_bus_handle_t tab5_i2c_bus(void)
{
    return s_bus;
}

tab5_panel_t tab5_panel_type(void)
{
    return s_panel;
}

const char *tab5_panel_name(void)
{
    switch (s_panel) {
    case TAB5_PANEL_ST7123: return "ST7123";
    case TAB5_PANEL_ST7121: return "ST7121";
    default: return "ILI9881C";
    }
}

static esp_err_t add_dev(uint8_t addr, uint32_t hz, i2c_master_dev_handle_t *dev)
{
    i2c_device_config_t cfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = hz};
    return i2c_master_bus_add_device(s_bus, &cfg, dev);
}

static esp_err_t reg_write8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(dev, b, 2, I2C_TIMEOUT);
}

static esp_err_t reg_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, buf, len, I2C_TIMEOUT);
}

static esp_err_t reg_update8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t mask, uint8_t bits)
{
    uint8_t v;
    ESP_RETURN_ON_ERROR(reg_read(dev, reg, &v, 1), TAG, "read 0x%02x", reg);
    return reg_write8(dev, reg, (v & ~mask) | (bits & mask));
}

static esp_err_t ioe_init(void)
{
    uint8_t dummy;
    ESP_RETURN_ON_ERROR(add_dev(ADDR_PI4IOE1, I2C_HZ, &s_ioe1), TAG, "add ioe1");
    ESP_RETURN_ON_ERROR(add_dev(ADDR_PI4IOE2, I2C_HZ, &s_ioe2), TAG, "add ioe2");

    /* PI4IOE1: 液晶側の LCD_RST には 1.8 V の引き上げしかないので、High は入力 + 内部引き上げで出す */
    reg_write8(s_ioe1, PI4IO_REG_CHIP_RESET, 0xFF);
    reg_read(s_ioe1, PI4IO_REG_CHIP_RESET, &dummy, 1);
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe1, PI4IO_REG_PULL_SEL, 0x7F), TAG, "ioe1 pull sel");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe1, PI4IO_REG_PULL_EN, 0x7F), TAG, "ioe1 pull en");
    /* EXT5V_EN, TP_RST, CAM_RST を High。スピーカーは使わないので SPK_EN は Low */
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe1, PI4IO_REG_OUT_SET, 0x64), TAG, "ioe1 out");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe1, PI4IO_REG_OUT_H_IM, 0x00), TAG, "ioe1 hiz");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe1, PI4IO_REG_IO_DIR, 0x7F), TAG, "ioe1 dir"); /* LCD_RST を Low に */
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe1, PI4IO_REG_IO_DIR, 0x6F), TAG, "ioe1 dir"); /* LCD_RST を解放 */
    vTaskDelay(pdMS_TO_TICKS(50));

    /* PI4IOE2: P0 WLAN_PWR_EN, P3 USB5V_EN, P4 PWROFF_PULSE, P5 nCHG_QC_EN, P6 CHG_STAT, P7 CHG_EN */
    reg_write8(s_ioe2, PI4IO_REG_CHIP_RESET, 0xFF);
    reg_read(s_ioe2, PI4IO_REG_CHIP_RESET, &dummy, 1);
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe2, PI4IO_REG_IO_DIR, 0xB9), TAG, "ioe2 dir");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe2, PI4IO_REG_OUT_H_IM, 0x06), TAG, "ioe2 hiz");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe2, PI4IO_REG_PULL_SEL, 0xB9), TAG, "ioe2 pull sel");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe2, PI4IO_REG_PULL_EN, 0xF9), TAG, "ioe2 pull en");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe2, PI4IO_REG_IN_DEF_STA, 0x40), TAG, "ioe2 def");
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe2, PI4IO_REG_INT_MASK, 0xBF), TAG, "ioe2 int");
    /* 充電を許可 (M5Unified と同じ)、USB-A の 5 V は M5 の BSP と同じく有効。無線モジュールは切る */
    ESP_RETURN_ON_ERROR(reg_write8(s_ioe2, PI4IO_REG_OUT_SET, 0x88), TAG, "ioe2 out");
    return ESP_OK;
}

/* M5 の bsp_reset_tp() と同じ。タッチと液晶を一緒にリセットする (GT911 は INT が High なので 0x14 になる) */
static esp_err_t reset_touch_and_lcd(void)
{
    gpio_reset_pin(TOUCH_INT_GPIO);
    const uint8_t both = (1 << IOE1_LCD_RST) | (1 << IOE1_TP_RST);
    ESP_RETURN_ON_ERROR(reg_update8(s_ioe1, PI4IO_REG_OUT_SET, both, 0), TAG, "rst low");
    ESP_RETURN_ON_ERROR(reg_update8(s_ioe1, PI4IO_REG_IO_DIR, 1 << IOE1_LCD_RST, 1 << IOE1_LCD_RST), TAG, "lcd rst out");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(reg_update8(s_ioe1, PI4IO_REG_OUT_SET, both, 1 << IOE1_TP_RST), TAG, "tp rst high");
    ESP_RETURN_ON_ERROR(reg_update8(s_ioe1, PI4IO_REG_IO_DIR, 1 << IOE1_LCD_RST, 0), TAG, "lcd rst release");
    vTaskDelay(pdMS_TO_TICKS(100));
    return ESP_OK;
}

static esp_err_t st_read(uint16_t reg, uint8_t *buf, size_t len)
{
    uint8_t r[2] = {reg >> 8, reg & 0xFF};
    return i2c_master_transmit_receive(s_touch, r, 2, buf, len, I2C_TIMEOUT);
}

static void detect_panel(void)
{
    /* GT911 があれば ILI9881C 版 */
    for (int i = 0; i < 2; i++) {
        uint8_t a = i ? ADDR_GT911_B : ADDR_GT911_A;
        if (i2c_master_probe(s_bus, a, I2C_TIMEOUT) == ESP_OK) {
            s_touch_addr = a;
            s_panel = TAB5_PANEL_ILI9881C;
            return;
        }
    }
    if (i2c_master_probe(s_bus, ADDR_ST7123, I2C_TIMEOUT) == ESP_OK) {
        s_touch_addr = ADDR_ST7123;
        s_panel = TAB5_PANEL_ST7123;
        if (add_dev(ADDR_ST7123, 100000, &s_touch) == ESP_OK) {
            uint8_t fw = 0;
            for (int i = 0; i < 6; i++) {
                if (st_read(0x0000, &fw, 1) == ESP_OK && fw) break;
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            ESP_LOGI(TAG, "ST712x touch FW %u", fw);
            if (fw == 1) s_panel = TAB5_PANEL_ST7121;
            i2c_master_bus_rm_device(s_touch);
            s_touch = NULL;
        }
        return;
    }
    ESP_LOGW(TAG, "no known touch controller, assuming ILI9881C");
    s_touch_addr = 0;
    s_panel = TAB5_PANEL_ILI9881C;
}

static esp_err_t backlight_init(void)
{
    const ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_12_BIT,
        .timer_num = BL_LEDC_TIMER, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&t), TAG, "ledc timer");
    const ledc_channel_config_t c = {
        .gpio_num = BACKLIGHT_GPIO, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = BL_LEDC_CH,
        .intr_type = LEDC_INTR_DISABLE, .timer_sel = BL_LEDC_TIMER, .duty = 0, .hpoint = 0,
    };
    return ledc_channel_config(&c);
}

esp_err_t tab5_backlight_set(uint8_t percent)
{
    if (percent > 100) percent = 100;
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CH, 4095u * percent / 100), TAG, "duty");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CH);
}

static esp_err_t ina226_init(void)
{
    ESP_RETURN_ON_ERROR(add_dev(ADDR_INA226, I2C_HZ, &s_ina), TAG, "add ina226");
    /* 平均 16 回、変換 1.1 ms、シャントとバスを連続測定 (M5Unified と同じ) */
    const uint16_t cfg = 0x4000 | (3 << 9) | (4 << 6) | (4 << 3) | 7;
    uint8_t b[3] = {0x00, cfg >> 8, cfg & 0xFF};
    return i2c_master_transmit(s_ina, b, 3, I2C_TIMEOUT);
}

esp_err_t tab5_battery_mv(uint16_t *mv)
{
    if (!s_ina) return ESP_ERR_INVALID_STATE;
    uint8_t v[2];
    esp_err_t err = reg_read(s_ina, 0x02, v, 2); /* バス電圧、1.25 mV/LSB */
    if (err != ESP_OK) return err;
    uint32_t raw = ((uint32_t)v[0] << 8) | v[1];
    *mv = (uint16_t)((raw * 5 + 2) / 4);
    return ESP_OK;
}

esp_err_t tab5_board_init(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_PORT,
        .sda_io_num = I2C_SDA,
        .scl_io_num = I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_bus), TAG, "i2c bus");
    ESP_RETURN_ON_ERROR(ioe_init(), TAG, "io expander");
    ESP_RETURN_ON_ERROR(reset_touch_and_lcd(), TAG, "reset");

    /* 診断用: バス上の全デバイスを表示 */
    char line[160];
    int n = 0;
    for (int a = 0x08; a < 0x78; a++) {
        if (i2c_master_probe(s_bus, a, 20) == ESP_OK && n < (int)sizeof(line) - 4) {
            n += snprintf(line + n, sizeof(line) - n, " %02X", a);
        }
    }
    ESP_LOGI(TAG, "I2C devices:%s", n ? line : " (none)");

    detect_panel();
    ESP_LOGI(TAG, "panel %s, touch 0x%02X", tab5_panel_name(), s_touch_addr);

    if (ina226_init() != ESP_OK) {
        ESP_LOGW(TAG, "INA226 not responding");
    }
    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight");
    return tab5_backlight_set(0);
}

/* ---- タッチ ---- */

esp_err_t tab5_touch_init(void)
{
    if (!s_touch_addr) return ESP_ERR_NOT_FOUND;
    if (s_touch) return ESP_OK;
    return add_dev(s_touch_addr, I2C_HZ, &s_touch);
}

static esp_err_t gt911_read(bool *down, int *x, int *y)
{
    uint8_t reg[2] = {0x81, 0x4E}, status;
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(s_touch, reg, 2, &status, 1, I2C_TIMEOUT), TAG, "gt911");
    if (!(status & 0x80)) {
        /* 新しいデータがない。直前の状態を保つ */
        return ESP_ERR_NOT_FINISHED;
    }
    int points = status & 0x0F;
    if (points > 0 && points <= 5) {
        uint8_t p[4];
        uint8_t r[2] = {0x81, 0x50};
        esp_err_t err = i2c_master_transmit_receive(s_touch, r, 2, p, 4, I2C_TIMEOUT);
        if (err == ESP_OK) {
            *x = p[0] | (p[1] << 8);
            *y = p[2] | (p[3] << 8);
            *down = true;
        }
    } else {
        *down = false;
    }
    uint8_t clear[3] = {0x81, 0x4E, 0};
    return i2c_master_transmit(s_touch, clear, 3, I2C_TIMEOUT);
}

static esp_err_t st7123_read(bool *down, int *x, int *y)
{
    uint8_t adv = 0;
    ESP_RETURN_ON_ERROR(st_read(0x0010, &adv, 1), TAG, "st7123");
    *down = false;
    if (!(adv & 0x08)) return ESP_OK; /* with_coord */
    uint8_t max_touches = 0;
    ESP_RETURN_ON_ERROR(st_read(0x0009, &max_touches, 1), TAG, "st7123 max");
    if (max_touches > 10) max_touches = 10;
    if (!max_touches) return ESP_OK;
    uint8_t rep[10 * 7];
    ESP_RETURN_ON_ERROR(st_read(0x0014, rep, 7 * max_touches), TAG, "st7123 report");
    for (int i = 0; i < max_touches; i++) {
        const uint8_t *p = rep + 7 * i;
        if (!(p[0] & 0x80)) continue;
        *x = ((p[0] & 0x3F) << 8) | p[1];
        *y = (p[2] << 8) | p[3];
        *down = true;
        break;
    }
    return ESP_OK;
}

/* 画面を見る向きの座標 (720x1280) で読む */
static esp_err_t touch_read_screen(bool *down, int *ux, int *uy)
{
    static bool last_down;
    static int last_x, last_y;
    if (!s_touch) return ESP_ERR_INVALID_STATE;
    bool d = last_down;
    int px = 0, py = 0;
    esp_err_t err = (s_touch_addr == ADDR_ST7123) ? st7123_read(&d, &px, &py) : gt911_read(&d, &px, &py);
    if (err == ESP_ERR_NOT_FINISHED) {
        *down = last_down;
        *ux = last_x;
        *uy = last_y;
        return ESP_OK;
    }
    if (err != ESP_OK) return err;
    if (d && (px >= TAB5_PANEL_W || py >= TAB5_PANEL_H)) return ESP_ERR_INVALID_RESPONSE;
    if (d) {
#if TAB5_VIEW_ROTATE_180
        px = TAB5_PANEL_W - 1 - px;
        py = TAB5_PANEL_H - 1 - py;
#endif
        last_x = px;
        last_y = py;
    }
    last_down = *down = d;
    *ux = last_x;
    *uy = last_y;
    return ESP_OK;
}

/* 画面の座標を描画面の座標へ。描画面の外なら false */
static bool screen_to_view(int ux, int uy, int *x, int *y)
{
    /* 画面の向きでも描画面は中央なので、変換は拡大率で割るだけ */
    int lx = (ux - TAB5_VIEW_X) * TAB5_LCD_W / TAB5_VIEW_SIZE, ly = (uy - TAB5_VIEW_Y) * TAB5_LCD_H / TAB5_VIEW_SIZE;
    bool in = uy >= TAB5_VIEW_Y && uy < TAB5_VIEW_Y + TAB5_VIEW_SIZE && ux >= TAB5_VIEW_X &&
              ux < TAB5_VIEW_X + TAB5_VIEW_SIZE;
    if (lx < 0) lx = 0;
    if (lx >= TAB5_LCD_W) lx = TAB5_LCD_W - 1;
    if (ly < 0) ly = 0;
    if (ly >= TAB5_LCD_H) ly = TAB5_LCD_H - 1;
    *x = lx;
    *y = ly;
    return in;
}

esp_err_t tab5_touch_read(bool *down, int *x, int *y)
{
    int ux, uy;
    bool d;
    esp_err_t err = touch_read_screen(&d, &ux, &uy);
    if (err != ESP_OK) return err;
    *down = screen_to_view(ux, uy, x, y) && d;
    return ESP_OK;
}

/* ---- 加速度 (BMI270) ---- */

esp_err_t tab5_imu_init(void)
{
    i2c_master_dev_handle_t dev;
    ESP_RETURN_ON_ERROR(add_dev(ADDR_BMI270, I2C_HZ, &dev), TAG, "add bmi270");
    uint8_t id = 0;
    esp_err_t err = reg_read(dev, 0x00, &id, 1);
    if (err != ESP_OK || id != 0x24) {
        i2c_master_bus_rm_device(dev);
        return ESP_ERR_NOT_FOUND;
    }
    reg_write8(dev, 0x7E, 0xB6); /* ソフトリセット */
    vTaskDelay(pdMS_TO_TICKS(5));
    ESP_RETURN_ON_ERROR(reg_write8(dev, 0x7C, 0x00), TAG, "pwr_conf"); /* 省電力を切る */
    vTaskDelay(pdMS_TO_TICKS(2));
    ESP_RETURN_ON_ERROR(reg_write8(dev, 0x59, 0x00), TAG, "init_ctrl");
    /* 設定ファイル 8 KB を INIT_DATA へ書き込む */
    enum { CHUNK = 128 };
    uint8_t buf[CHUNK + 1];
    for (size_t off = 0; off < sizeof(bmi270_config_file); off += CHUNK) {
        size_t len = sizeof(bmi270_config_file) - off;
        if (len > CHUNK) len = CHUNK;
        ESP_RETURN_ON_ERROR(reg_write8(dev, 0x5B, (off / 2) & 0x0F), TAG, "init_addr0");
        ESP_RETURN_ON_ERROR(reg_write8(dev, 0x5C, (off / 2) >> 4), TAG, "init_addr1");
        buf[0] = 0x5E;
        memcpy(buf + 1, bmi270_config_file + off, len);
        ESP_RETURN_ON_ERROR(i2c_master_transmit(dev, buf, len + 1, I2C_TIMEOUT), TAG, "init_data");
    }
    ESP_RETURN_ON_ERROR(reg_write8(dev, 0x59, 0x01), TAG, "init_ctrl");
    uint8_t st = 0;
    for (int i = 0; i < 20 && (st & 0x0F) != 0x01; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        reg_read(dev, 0x21, &st, 1);
    }
    if ((st & 0x0F) != 0x01) {
        ESP_LOGW(TAG, "BMI270 init status 0x%02x", st);
    }
    ESP_RETURN_ON_ERROR(reg_write8(dev, 0x7D, 0x04), TAG, "pwr_ctrl");  /* 加速度のみ */
    ESP_RETURN_ON_ERROR(reg_write8(dev, 0x40, 0xA8), TAG, "acc_conf");  /* 100 Hz, normal, perf */
    ESP_RETURN_ON_ERROR(reg_write8(dev, 0x41, 0x00), TAG, "acc_range"); /* ±2 g */
    s_imu = dev;
    return ESP_OK;
}

esp_err_t tab5_imu_read(int16_t xyz[3])
{
    if (!s_imu) return ESP_ERR_INVALID_STATE;
    uint8_t d[6];
    esp_err_t err = reg_read(s_imu, 0x0C, d, 6);
    if (err != ESP_OK) return err;
    for (int i = 0; i < 3; i++) xyz[i] = (int16_t)(d[2 * i] | (d[2 * i + 1] << 8));
    return ESP_OK;
}
