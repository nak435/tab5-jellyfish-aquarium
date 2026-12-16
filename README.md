# Tab5 クラゲの水族館

kim-xps12 さんの [CoreP4X クラゲの水族館](https://github.com/kim-xps12/corep4x-jellyfish-aquarium)（M5Stack CoreP4X 向け、MIT License）を、
M5Stack Tab5 向けに移植した改変版です。
クラゲの描画、タップ・長押し・ダブルタップの操作、傾きによる回転、電池残量の表示は元のプロジェクトと同じです。
操作の詳細、描画の工夫、解説ページは元のリポジトリをご覧ください。

元のプロジェクトは、[@ganma_cat さんの投稿](https://x.com/ganma_cat/status/2131628581004681263)で紹介された Web アプリ「[ASTRA](https://astra-63.pages.dev/)」に着想を得て、独自に実装されたものです。

## 画面

元の 480×480 の水槽を、縦長の液晶（720×1280）の中央に表示します。大きさは 2 種類あります。

| ファームウェア | 水槽の大きさ | 位置 |
|---|---|---|
| `firmware/tab5-720.bin` | 1.5 倍（720×720） | 上下に 280 px の黒帯 |
| `firmware/tab5-480.bin` | 等倍（480×480） | 中央（周囲は黒） |

- 画面は液晶の向きから 180 度回転して表示します（`components/tab5_board/include/tab5_board.h` の `TAB5_VIEW_ROTATE_180`）。
- 下の黒帯の右下に、実際に表示しているフレームレートを 1 秒ごとに表示します（同 `TAB5_SHOW_FPS`）。
- 水槽の外（黒い部分）を触っても反応しません。

| 720x720 | 480x480 |
|:-:|:-:|
|<img src="images/SHOT0001.jpeg" alt="Tab5 で動くクラゲの水族館 1" width="200">|<img src="images/SHOT0003.jpeg" alt="Tab5 で動くクラゲの水族館 2" width="200">|


## 書き込み

`firmware/` の .bin は、ブートローダー・パーティション・アプリを結合した 1 ファイルで、0x0 から書き込みます。
ESP32-P4 rev v0.1〜v1.99 の Tab5 用です。書き込むと本体のアプリが置き換わります。

```sh
pip install esptool
./flash.sh 720 /dev/cu.usbmodem101      # 1.5 倍版
./flash.sh 480 /dev/cu.usbmodem101      # 等倍版
```

`flash.sh` は `esptool --chip esp32p4 -p <ポート> write-flash 0x0 firmware/tab5-720.bin` を実行するだけです。
チップの版は `esptool --chip esp32p4 -p <ポート> chip-id` の `Chip type: ESP32-P4 (revision vX.Y)` で確認できます。

## ビルド

ESP-IDF v5.5.6 を使います。外部コンポーネント（Component Manager）は使いません。

```sh
. $IDF_PATH/export.sh
./build.sh 720          # build-tab5-720/ にビルドし firmware/tab5-720.bin を作る
./build.sh 480          # 同 tab5-480
./build.sh 720 tab5x    # ESP32-P4 rev v3.x の Tab5（Tab5X）用、firmware/tab5x-720.bin
```

rev v1.x 用は CPU 360 MHz、rev v3.x 用は 400 MHz です。両者のバイナリに互換性はありません。

シリアルログ（115200 bps）には、液晶の種類の判別結果（`panel ...`）、加速度センサーの初期化結果、約 5 秒ごとの fps・描画時間・拡大転送時間（`scale`）・加速度の生値が出ます。

## CoreP4X からの変更点

| 項目 | CoreP4X | Tab5 |
|---|---|---|
| 内部 I2C | SCL 9 / SDA 11 | SCL 32 / SDA 31 |
| IO エキスパンダ | M5IOE1 (0x4F) | PI4IOE5V6408 ×2 (0x43, 0x44) |
| 液晶 | ST7102 480×480 | ILI9881C / ST7123 / ST7121 720×1280（タッチ IC で自動判別） |
| タッチ | CST3530 (0x58) | GT911 (0x14/0x5D) または ST7123 内蔵 (0x55) |
| 加速度 | LSM6DS3TR-C (0x6A) | BMI270 (0x68、設定ファイルを起動時に転送) |
| 電池電圧 | M5PM1 (0x6E) | INA226 (0x41)。電池は 2S のため、残量はセルあたり 3.30〜4.10 V で換算し、表示は電池全体の電圧 |
| バックライト | M5IOE1 の PWM | GPIO22 の LEDC |
| 表示 | 描画面 = 液晶のフレームバッファ | 480×480 の描画面 3 面に描き、表示タスクが PPA で拡大・回転して液晶のフレームバッファ 2 面を切り替え |

元の高速描画デモ（`FAST_DRAW_DEMO`）は CoreP4X 専用のため外しました。

| 場所 | 内容 |
|---|---|
| `main/` | 水族館（`reef.c` は元のプロジェクトとほぼ同じ。電池のセル数と表示ドライバの名前のみ変更） |
| `components/tab5_board/tab5_board.c` | I2C、IO エキスパンダ、タッチと液晶のリセット、液晶の判別、バックライト、INA226、タッチ、BMI270 |
| `components/tab5_board/tab5_display.c` | MIPI-DSI、液晶の初期化、拡大転送、テアリングを出さない切替、fps 表示 |
| `components/esp_lcd_ili9881c/` | espressif/esp-bsp からの複製 |
| `components/esp_lcd_st7123/`, `components/esp_lcd_st7121/` | M5Tab5-UserDemo からの複製 |
| `tools/` | 元のプロジェクトの、Mac で描画を確認するツール（`tools/preview.sh`、`tools/check_reef.c`） |

液晶の初期化とタイミング、IO エキスパンダの設定は [M5Tab5-UserDemo](https://github.com/m5stack/M5Tab5-UserDemo) の BSP に、
タッチの判別・ST7123 タッチの読み取り・電池と加速度の扱いは [M5GFX](https://github.com/m5stack/M5GFX) / [M5Unified](https://github.com/m5stack/M5Unified) に合わせました。
傾けたときの水流の向きが逆になる場合は、`main/aquarium.c` の `reef_tilt(...)` の符号を入れ替えてください。

## ライセンス

元のプロジェクトと同じく [MIT License](LICENSE) です（Copyright (c) 2026 kim-xps12）。
この MIT License は独自に作成した部分に適用され、着想元の「ASTRA」のコードや画像などの著作物に対する利用許諾は含みません。

同梱している液晶ドライバ・センサーの設定データなどのライセンスは [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) にまとめています。
`firmware/` の .bin を再配布するときは、`LICENSE` と `THIRD_PARTY_NOTICES.md`、各ライセンス文を添えてください。
