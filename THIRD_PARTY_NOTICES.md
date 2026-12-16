# 同梱しているほかの著作物

このリポジトリと、ここからビルドしたファームウェア（`firmware/*.bin`）には、次の著作物が含まれます。
ファームウェアを配布するときは、このファイルと各ライセンス文を一緒に配布してください。

| 場所 | 出典 | ライセンス |
|---|---|---|
| 全体（水族館の描画・操作など） | [kim-xps12/corep4x-jellyfish-aquarium](https://github.com/kim-xps12/corep4x-jellyfish-aquarium) | MIT（[LICENSE](LICENSE)） |
| `components/esp_lcd_ili9881c/` | [espressif/esp-bsp](https://github.com/espressif/esp-bsp) | Apache-2.0（[license.txt](components/esp_lcd_ili9881c/license.txt)、[NOTICE.md](components/esp_lcd_ili9881c/NOTICE.md)） |
| `components/esp_lcd_st7121/`、`components/esp_lcd_st7123/` | [m5stack/M5Tab5-UserDemo](https://github.com/m5stack/M5Tab5-UserDemo) | MIT（各フォルダの LICENSE） |
| `components/tab5_board/ili9881_init_data.h`、`tab5_display.c` の ST7123 初期化コマンド | 同上 | MIT（[components/esp_lcd_st7123/LICENSE](components/esp_lcd_st7123/LICENSE)） |
| `components/tab5_board/bmi270_config.h` | Bosch Sensortec BMI270 Sensor API | BSD-3-Clause（ファイル先頭に全文） |
| ESP-IDF（ビルド時にリンク） | [espressif/esp-idf](https://github.com/espressif/esp-idf) | Apache-2.0 ほか（ESP-IDF 同梱のライセンス） |

