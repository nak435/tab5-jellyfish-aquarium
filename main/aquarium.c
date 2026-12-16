#include "tab5_board.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "reef.h"
#include "gesture.h"

static bool touch_ok;
typedef struct { int x,y; Gesture kind; bool second; } Tap;
static QueueHandle_t taps, gravity, voltage;
static bool imu_ok;
typedef struct { int16_t x,y,z; } Accel;

static esp_err_t poll_touch(void)
{
    static Touch state;
    bool down;
    int x, y;
    esp_err_t err = tab5_touch_read(&down, &x, &y);
    if (err != ESP_OK) return err;
    // tab5_touch_read() は描画面 (480x480) の座標を返す。黒帯を触っているときは down=false。
    Gesture event=gesture_update(&state,down,x,y,esp_timer_get_time());
    if (event!=NONE) {
        Tap point={state.x,state.y,event,state.second};
        xQueueSend(taps,&point,0);
        ESP_LOGI("reef","%s %d %d",event==BATTERY?"double":event==HOLD?"hold":"tap",point.x,point.y);
    }
    return ESP_OK;
}

// 描画中の短いタップも拾う。I2C は初期化完了後、このタスクだけが使う。
static void touch_task(void *unused)
{
    int errors = 0, tick=0;
    int64_t next_sample=0;
    for (;;) {
        esp_err_t err = touch_ok ? poll_touch() : ESP_OK;
        if (imu_ok && tick++%2==0) {
            int16_t v[3];
            if (tab5_imu_read(v)==ESP_OK) {
                Accel a={v[0],v[1],v[2]};
                xQueueOverwrite(gravity,&a);
            }
        }
        int64_t now=esp_timer_get_time();
        if (now>=next_sample) {
            uint16_t mv;
            if (tab5_battery_mv(&mv)!=ESP_OK) mv=0;
            xQueueOverwrite(voltage,&mv);
            next_sample=now+250000;
        }
        if (err != ESP_OK && ++errors % 100 == 1)
            ESP_LOGW("reef", "touch error %d: %s", errors, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(err == ESP_OK ? 10 : 50));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(tab5_board_init());
    ESP_ERROR_CHECK(tab5_display_init_buffers(3));
    esp_err_t status = tab5_touch_init();
    touch_ok = status == ESP_OK;
    if (!touch_ok) ESP_LOGW("reef", "touch init: %s", esp_err_to_name(status));
    status=tab5_imu_init();
    imu_ok = status == ESP_OK;
    ESP_LOGI("reef","BMI270 %s",esp_err_to_name(status));
    uint16_t *bg = heap_caps_aligned_alloc(64,REEF_LIGHT_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    assert(bg);
    reef_init(bg);
    int64_t last = esp_timer_get_time(), report = last;
    int frames = 0, missed=0, peak=0;
    uint32_t previous=0;
    Accel a={0};
    ESP_ERROR_CHECK(tab5_backlight_set(85));
    {
        voltage=xQueueCreate(1,sizeof(uint16_t));
        assert(voltage);
        gravity=xQueueCreate(1,sizeof(Accel));
        taps=xQueueCreate(4,sizeof(Tap));
        assert(gravity && taps);
        BaseType_t ok=xTaskCreatePinnedToCore(touch_task,"touch",4096,NULL,4,NULL,1);
        if (ok!=pdPASS) ESP_LOGE("reef","touch task failed");
    }
    for (;;) {
        Tap point;
        uint16_t mv;
        if (xQueueReceive(voltage,&mv,0)) reef_voltage(mv);
        while (xQueueReceive(taps,&point,0)) {
            if (point.kind==BATTERY) reef_show_battery();
            else {
                if (point.kind==TAP || point.second) reef_tap(point.x,point.y);
                if (point.kind==HOLD) reef_hold();
            }
        }
        // Tab5 の BMI270 は液晶の座標 (x 右、y 上) と同じ向き (M5Unified は軸を入れ替えない)。
        // 描画面の座標 (x 右、y 下) の重力方向に変換する。
        // 180 度回して表示するときは、描画面から見た重力の向きも逆になる。
        if (gravity && xQueueReceive(gravity,&a,0)) {
#if TAB5_VIEW_ROTATE_180
            reef_tilt(a.x/16384.f,-a.y/16384.f);
#else
            reef_tilt(-a.x/16384.f,a.y/16384.f);
#endif
        }
        int64_t now = esp_timer_get_time();
        reef_frame(tab5_display_back(), (now-last)*1e-6f);
        int render=(int)(esp_timer_get_time()-now);
        if (render>peak) peak=render;
        last = now;
        tab5_display_present(TAB5_FB_BYTES);
        uint32_t scan=tab5_display_frames_scanned();
        if (!previous) {
            report=esp_timer_get_time();
            previous=scan;
            peak=0;
            continue;
        }
        if (scan-previous>1) missed+=scan-previous-1;
        previous=scan;
        ++frames;
        now=esp_timer_get_time();
        if (now-report >= 5000000) {
            ESP_LOGI("reef","%.2f fps, %d frames, missed %d, max %d us, scale %u us, accel %d %d %d",
                     frames*1e6/(now-report),frames,missed,peak,(unsigned)tab5_display_scale_us(),a.x,a.y,a.z);
            ESP_LOGI("reef","VBAT %d mV, %d%%",reef_millivolts(),reef_percent());
            missed=peak=0;
            report = now;
            frames = 0;
        }
    }
}
