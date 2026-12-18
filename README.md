# ESDeck

ESDeck 是跑在 Waveshare ESP32-S3-Touch-LCD-7（7 吋 800×480 觸控螢幕）上的桌面控制面板韌體，用 ESP-IDF 和 LVGL 8 開發。透過 USB 接到 PC 後，可以當作快捷鍵面板、系統監控螢幕、媒體控制器或觸控板使用。

## 搭配 ESDeckPC

ESDeck 要跟 PC 端的 [ESDeckPC](https://github.com/Wchun77/ESDeckPC) 一起使用，兩邊缺一不可：

| | ESDeck（本專案） | ESDeckPC |
|---|---|---|
| 角色 | 顯示介面、接收觸控 | 執行動作、提供資料 |
| 負責 | 畫面、按鈕、側欄、設定 | 執行按鈕的 action、回傳 CPU/GPU 等監控數據、媒體資訊、Canvas 頁面、透過 USB 更新韌體 |

兩者之間透過 USB 的 vendor HID 介面溝通。觸控板和鍵盤輸入則走標準 HID，不裝 ESDeckPC 也能用。

## 硬體

- 開發板：Waveshare ESP32-S3-Touch-LCD-7（ESP32-S3、16MB flash 模組、8MB Octal PSRAM、RGB 介面 LCD、GT911 觸控）
- microSD 卡：放設定檔、icon、背景圖和開機動畫。Deck、Monitor、Mix 和 Storage 模式需要
- 電路圖：[`doc/ESP32-S3-Touch-LCD-7-Sch.pdf`](doc/ESP32-S3-Touch-LCD-7-Sch.pdf)

韌體的分區表以 8MB flash 規劃，見 [`partitions.csv`](partitions.csv)。

## 功能

### 模式

| 模式 | 說明 | 需要 SD 卡 |
|---|---|---|
| Deck | 多頁的快捷鍵面板，按鈕的動作由 ESDeckPC 執行 | 是 |
| Monitor | 顯示 CPU、GPU、記憶體、網路、硬碟等數據和時鐘 | 是 |
| Media | 播放中的媒體資訊和控制 | 否 |
| Touchpad | Windows Precision Touchpad，支援多指手勢，內建注音鍵盤 | 否 |
| Canvas | 由 ESDeckPC 繪製並傳送的頁面 | 否 |
| Mix | 從其他模式挑選頁面，組成同一條側邊欄 | 是 |

沒有插 SD 卡時，需要 SD 卡的模式會變成灰色、不能選，插卡後要重新開機才會恢復。開機時要進入哪個模式，可以在 Settings 裡設定。

### 其他

- **USB 複合裝置**：vendor HID（跟 ESDeckPC 溝通）、鍵盤加滑鼠、Precision Touchpad，共 3 個 HID 介面
- **Storage 模式**：把 SD 卡當成 USB 隨身碟掛到 PC，直接在 PC 上編輯設定檔和圖片
- **韌體更新**：可以從 SD 卡更新，也可以透過 ESDeckPC 走 USB 更新（見下方「更新韌體」）
- **自動關背光**：PC 睡眠或關機時（USB suspend）自動關背光，PC 開機或喚醒時重新打開；背光關著時碰螢幕會暫時亮起。只關背光，不讓 ESP32 休眠
- **側欄 icon 主題**：每個模式（Canvas 除外）可以在 Settings > Select Theme（或 ESDeckPC 的 Device > Theme）各自選一套 icon，只換 side icon，不換背景（見下方「側欄 icon 主題」）
- **開機動畫**：可以自訂，從 SD 卡讀取 JPEG 序列幀
- **螢幕旋轉**：可以設定 0 度或 180 度
- **裝置上的 Log 檢視**：所有 `ESP_LOG` 都會另外存一份在 64KB 的環形緩衝區，不接序列埠也能在裝置上查看
- **Coredump**：當機時把 coredump 存到 flash，下次開機自動複製到 SD 卡，解析方式見 [`doc/Coredump_解析說明.md`](doc/Coredump_解析說明.md)
- **BLE 手機通知（ANCS）**：開發中，目前預設關閉（`app_config.h` 的 `ESDECK_ENABLE_BLE`）

## SD 卡結構

第一次開機時，缺少的資料夾會自動建立。

```
/
├── config/
│   ├── deck/          Deck 設定檔（.json，可以放多個，在 Settings 選擇要用哪一個）
│   ├── monitor/       Monitor 設定檔
│   ├── media/         Media 設定檔
│   ├── touchpad/      Touchpad 設定檔
│   └── mix/           Mix 設定檔
├── assets/
│   ├── icons/         Deck 按鈕的 icon
│   ├── side_icons/    側欄 icon（64×64 PNG），主題 icon 以「主題_頁面名稱.png」命名
│   ├── backgrounds/   背景圖
│   ├── boot/          自訂開機動畫（frame_0000.jpg、frame_0001.jpg…）
│   └── fonts/bin/     預先轉好的 LVGL 字型（lv_font_conv --format bin）
│       ├── clock/     Monitor 時鐘的數字字型
│       └── notify/    通知用的中文字型
├── update/            放韌體更新檔
└── .dump/             當機時匯出的 coredump
```

字型只支援預先轉換好的 `.bin` 格式，不支援在裝置上直接讀 `.ttf`。原因寫在 `main/app_config.h` 的註解裡。

## 側欄 icon 主題

主題 icon 依頁面名稱命名，不需要額外的設定檔，設定檔的格式也不用改。設定檔裡的 `side_icon` 就是 Default 時顯示的圖。

- **哪些主題可以選**：`assets/side_icons/` 裡只要有 `<前綴>_setting.png`，這個前綴就是一個主題。例如有 `work_setting.png`，就會出現 `work` 主題。
- **目前用哪個主題**：每個模式各自存在 NVS（`deck_theme`、`mon_theme`、`media_theme`、`tpad_theme`、`mix_theme`）。沒選過就是 Default，完全照設定檔寫的圖顯示。切換設定檔不會改變主題。
- **側欄頁面**：套用 `work` 主題時找 `work_<頁面名稱>.png`，例如頁面 `ble` 找 `work_ble.png`；找不到就用設定檔的 `side_icon`，再找不到就顯示文字。設定檔沒寫 `side_icon` 的頁面，有主題圖也會顯示。Monitor 的時鐘頁名稱是 `Clock`。頁面改名的話，主題圖也要跟著改名。
- **Touchpad 快捷鍵 icon**：不套主題，一律照設定檔。
- **齒輪**：固定找 `<主題>_setting.png`。Touchpad 的鍵盤按鈕在設定檔沒寫 `keyboard_icon` 時，會找 `<主題>_keyboard.png`。
- **Mix**：用 Mix 自己的主題，跟頁面原本屬於哪個模式無關。

新增一套主題，只要把 `<主題>_<頁面名稱>.png` 放進 `assets/side_icons/` 就好，記得一定要有 `<主題>_setting.png`。

## 建置與燒錄

### 環境

- ESP-IDF **v5.4.1**
- 相依元件由 component manager 自動下載：`espressif/esp_tinyusb`（2.1.1）、`espressif/tinyusb`、`espressif/esp_new_jpeg`
- `components/` 裡直接放了修改過的 `lvgl`（8.4.0）、`esp_lcd_touch` 和 `esp_lcd_touch_gt911`

### 步驟

```bash
idf.py set-target esp32s3   # 第一次才需要
idf.py build
idf.py -p <COM 埠> flash monitor
```

改過 `sdkconfig.defaults` 或 Kconfig 選項之後，建議先執行 `idf.py fullclean` 再建置。

### 注意事項

- **`sdkconfig` 和 `sdkconfig.defaults` 裡只能寫 ASCII**。Windows 上的 kconfgen 會用系統編碼（例如 cp950）讀檔，遇到 UTF-8 的中文註解就會建置失敗。`.c` 和 `.h` 檔不受影響。
- **不要自己定義 `tud_mount_cb`、`tud_umount_cb`、`tud_suspend_cb`、`tud_resume_cb`**。esp_tinyusb 已經定義了這些函式，USB 事件請透過 `tinyusb_config_t` 的 `event_cb` 處理（見 `main/usb/usb_hid.c`）。
- **`waveshare_rgb_lcd_port.h` 裡定義了 `static const char *TAG`**。有 include 這個標頭檔的 `.c` 檔，log tag 要取別的名字。
- **跨 task 操作 LVGL 請用 `lvgl_port_async_call()`**，不要直接呼叫 `lv_async_call()`，見 `main/lvgl_port.h`。

## 更新韌體

韌體版本定義在最上層 `CMakeLists.txt` 的 `PROJECT_VER`。

**從 SD 卡更新**

1. 把建置出來的 `.bin` 放到 SD 卡的 `update/` 資料夾。檔名必須包含 `ESDeck` 並以 `.bin` 結尾，例如 `ESDeck_v6_2_4.bin`，避免誤刷到別的專案的韌體。
2. 重新開機，裝置會先詢問要不要更新。選 Yes 就會更新並自動重開機。

**透過 USB 更新**

由 ESDeckPC 把韌體透過 vendor HID 傳給裝置，不需要拔 SD 卡。

分區表有兩個 app 分區（`ota_0`、`ota_1`），更新失敗時會留在原本的版本。

## 專案結構

```
main/
├── main.c                  開機流程
├── app_config.h            專案名稱、SD 卡路徑、功能開關
├── lvgl_port.c/.h          LVGL 移植層（畫面、觸控、跨 task 呼叫）
├── waveshare_rgb_lcd_port.c/.h   LCD、背光、CH422G IO 擴充
├── sys_clock.c             系統時間
├── sys_log.c               Log 環形緩衝區
├── ui/                     各模式的畫面、設定頁、共用元件、圖片池
├── usb/                    USB HID、USB 隨身碟（MSC）
├── ble/                    BLE / ANCS（開發中）
├── power_manager/          PC 睡眠時自動關背光
├── fs_manager/             SD 卡掛載和檔案工具
├── nvs_manager/            NVS 存取
├── ota_manager/            韌體更新
├── dump_manager/           Coredump 匯出
├── dev_info/               裝置序號和名稱
└── anim/                   開機動畫
components/                 修改過的 LVGL 和觸控驅動
doc/                        電路圖、Coredump 解析說明
tools/                      輔助腳本
```
