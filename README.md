# M5Stack Tab5 Starter Firmware

An ESP-IDF starter project for the **M5Stack Tab5** (ESP32-P4 + ESP32-C6).
It boots into a 1280×720 LVGL dashboard with:

- Wi-Fi provisioning over a temporary SoftAP (ESP SoftAP Provisioning app)
- A 1280×720 landscape dashboard with touch input
- Backlight brightness control, saved to NVS
- HTTPS OTA updates from a URL set at build time, with A/B partitions and
  bootloader rollback
- NTP clock and status display

The Wi-Fi radio is the Tab5's ESP32-C6 co-processor, accessed by the ESP32-P4
through ESP-Hosted over SDIO.

## Hardware and firmware requirements

- **M5Stack Tab5**, original model with ESP32-P4 revision below 3.0. The
  configuration in this project does not support the newer Tab5X / ESP32-P4
  revision 3.x.
- **ESP-IDF 5.5.7** (tested). The component versions are pinned in
  [`main/idf_component.yml`](main/idf_component.yml) and
  [`dependencies.lock`](dependencies.lock).
- **ESP32-C6 ESP-Hosted firmware 2.12.12.** Some Tab5 units ship with an older
  C6 image (for example 1.4.x) that is not compatible with the 2.12.12 host
  stack. If Wi-Fi fails to start and the log reports a co-processor version
  mismatch, update the C6 using M5Stack's
  [bundled 2.12.12 C6 image](https://github.com/m5stack/M5Tab5-UserDemo/tree/main/platforms/tab5/wifi_c6_fw)
  and their
  [C6 restore guide](https://docs.m5stack.com/en/guide/tab5/c6_wifi_restore).
  Updating the C6 is a separate step over its reserved UART interface; it is
  not done by this project's OTA update.
- A USB-C data cable.

## Build, flash, and monitor

```bash
git clone https://github.com/cvwong/m5tab5OS.git
cd m5tab5OS
. "$IDF_PATH/export.sh"
idf.py set-target esp32p4
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

Replace `/dev/ttyACM0` with the Tab5's serial port. If the board does not
respond, put it in download mode first: hold the power button until the green
LED blinks, then release it.

The build produces:

- `build/tab5_starter.bin` — application image, also used as the OTA payload
- `build/bootloader/bootloader.bin`
- `build/partition_table/partition-table.bin`

### Prebuilt flash image

A merged image built from the source in this directory is available at
[`dist/tab5-starter-v1.0.0.bin`](dist/tab5-starter-v1.0.0.bin). It is flashed
at offset `0x0`:

```bash
esptool.py --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
  write_flash 0x0 dist/tab5-starter-v1.0.0.bin
```

This merged image includes the bootloader, partition table, OTA data, and
application. Flashing it at offset `0x0` **erases saved NVS contents**
(Wi-Fi credentials and brightness). Use `idf.py flash` or OTA for later
updates if you want to keep them.

The application-only image for OTA is
[`dist/tab5-starter-v1.0.0-app.bin`](dist/tab5-starter-v1.0.0-app.bin); this is
the file to publish at `APP_OTA_URL`. Both prebuilt images use the default
configuration, so OTA is initially disabled until you set `APP_OTA_URL` and
rebuild.

```text
0a81f6224af82023a6df700d3d1a797aff0a3a1dfcf92ad7bd88a9ea7227448f  tab5-starter-v1.0.0.bin
c3fca417e37ab687f55d33f3f1d947459434c5fbabcb433a6e359a510de0f98f  tab5-starter-v1.0.0-app.bin
```

## Configuration

Run `idf.py menuconfig` and open **Tab5 Starter Firmware**.

| Option | Default | Purpose |
| --- | --- | --- |
| `APP_DISPLAY_ROTATION` | 90° | Landscape orientation. Pick 270° if the dashboard is upside down. |
| `APP_OTA_URL` | empty | HTTPS URL of the firmware `.bin`. Empty disables OTA in the UI. |
| `APP_PROV_POP` | `tab5-setup` | Proof-of-possession string for the provisioning app (1–64 characters). |
| `APP_NTP_SERVER` | `pool.ntp.org` | NTP server used after Wi-Fi connects. |
| `APP_TIMEZONE` | `UTC0` | POSIX timezone for the clock, for example `MYT-8` for Malaysia or `CET-1CEST,M3.5.0,M10.5.0/3` for central Europe. |

`sdkconfig.defaults` contains the board-specific settings: 16 MB flash, 200 MHz
PSRAM, the ESP32-P4 revision range, SDIO pins for the C6, and the corresponding
ESP-Hosted options. `sdkconfig` is generated locally and is not committed.

## Wi-Fi setup

On first boot, or after selecting **Change Wi-Fi**, the firmware starts a
temporary provisioning SoftAP and opens the **Set up Wi-Fi** screen.

1. Connect a phone or computer to the displayed `PROV_XXXXXX` network.
2. Open the **Espressif ESP SoftAP Provisioning** app.
3. Select the device, enter the displayed PoP, and choose your Wi-Fi network.
4. The Tab5 joins that network and the dashboard shows the assigned IP
   address.

The setup network is an open SoftAP whose name is derived from the Tab5's
Wi-Fi MAC address. The provisioning exchange itself is protected by Espressif
Security 1 using the PoP; the PoP is shown on the setup screen and can be
changed in menuconfig.

- **Close** hides the setup screen but leaves provisioning running. Use
  **Show Setup** on the Wi-Fi card to reopen it.
- **Cancel & Restart** leaves provisioning and reboots the Tab5. It is the
  quick way out if setup was started by accident.
- **Change Wi-Fi** can be used at any time to provision a different network.

The provisioning protocol is compatible with the standard Espressif
provisioning apps. For a machine-only workflow, the ESP-IDF `esp_prov` tool
can also be used in SoftAP mode.

## OTA updates

1. Set **Tab5 Starter Firmware → APP_OTA_URL** to an HTTPS URL that returns the
   application image directly.
2. Build, flash, and boot that configuration once.
3. Publish a new application image (`build/tab5_starter.bin`) at the URL.
4. Connect Wi-Fi and press **Check for Updates**.

The OTA client validates the server certificate with the ESP-IDF trusted-root
certificate bundle, checks the downloaded application image, writes it to the
inactive OTA slot, and reboots into it. The bootloader rolls back to the
previous image if the new image does not reach the point at which the
application marks itself valid. OTA updates the P4 application only; the C6
co-processor firmware and the partition table are not updated.

The URL must use HTTPS. If you host the image yourself, use a certificate
chained to a CA in the ESP-IDF bundle.

## Project layout

```text
.
├── CMakeLists.txt
├── partitions.csv              # 2 × 7 MB OTA slots + NVS + SPIFFS
├── sdkconfig.defaults
├── dependencies.lock
├── dist/
│   ├── tab5-starter-v1.0.0.bin
│   ├── tab5-starter-v1.0.0-app.bin
│   └── SHA256SUMS
└── main/
    ├── app_main.c              # startup, display init, brightness, validation
    ├── ui.c / ui.h             # LVGL dashboard and setup modal
    ├── wifi_manager.c / .h     # ESP-Hosted station + network provisioning
    ├── ota_manager.c / .h      # HTTPS OTA task and progress state
    ├── app_settings.c / .h     # brightness persistence in NVS
    └── Kconfig.projbuild
```

Key implementation notes:

- `espressif/m5stack_tab5` supplies the display/touch BSP. The UI is built
  after rotating the native 720×1280 panel to 1280×720 landscape.
- Wi-Fi uses `espressif/esp_hosted` 2.12.12 and
  `espressif/network_provisioning`, which provides the provisioning manager
  for targets whose Wi-Fi is remote.
- OTA uses `esp_https_ota`, with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`.

## Verification

The project builds cleanly with ESP-IDF v5.5.7. At version 1.0.0 the application
image is about 1.5 MB, leaving 79% free in each 7 MB OTA slot. The display,
touch, C6 Wi-Fi link, and OTA path have not been exercised on physical Tab5
hardware in the environment where this project was generated.
