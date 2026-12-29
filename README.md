# M5Tab5 OS

M5Tab5 OS is an ESP-IDF 5.5.7 application suite for the original **M5Stack
Tab5** (ESP32-P4 + ESP32-C6). It boots into a 1280×720 LVGL desktop with an
application launcher, a configurable shortcut sidebar, themes, and English /
Simplified Chinese UI text.

Version 2.1.0 implements the full suite described below. It builds with
ESP-IDF 5.5.7 and has had a limited bring-up on a physical Tab5; see
[Verification](#verification) for exactly what was and was not exercised.

## Release notes

- **2.1.0** — Adds support for the optional **Keyboard for Tab5** (M5Stack
  A164) on Ext.Port1: I2C address 0x6D, hotplug detection, a top-bar keyboard
  icon, and typing into the active text field. The on-screen keyboard is
  hidden while the hardware keyboard is attached and returns for the active
  field when it is removed. Physical-key activity resets the idle standby
  timer, and a key wakes the screen. Also adds a **Calendar** app with a
  month grid, today highlight, month navigation, and a Back-to-this-month
  button, and **Sticky notes** with up to 12 pastel notes, color swatches,
  add/edit/delete, and persistence in the internal SPIFFS partition.
- **2.0.9** — Adds **idle standby**: after the selected inactivity timeout
  the display backlight turns off, and the first touch wakes the screen. The
  wake tap is caught by a full-screen layer so it does not press the UI
  underneath. The timeout is configurable in **Settings → Display** as
  **5 s**, **10 s**, **30 s**, **1 min**, or **Never**, and is stored in NVS.
  Also adds a **Normal / 180°** landscape orientation setting that rotates the
  interface and camera image by 180°. The Photos viewer's downscale now uses
  an exact software box filter so its 1256×644 area is fully written, and the
  Camera live preview uses a centered 1:1 sensor crop so the whole 1280×656
  buffer is filled (the saved photo remains full-frame). Text fields now draw
  the blinking caret in the app's text colour, so it is visible in the dark
  theme.
- **2.0.8** — Fixes the on-screen keyboard: its hide key now hides only the
  keyboard instead of closing the prompt/Files/Remote dialog, and the keyboard
  can be brought back by tapping the text field or the dialog's keyboard
  icon. The Editor's text area also reopens its keyboard. The Camera live
  preview now fills the app's content area (a 1280×656 preview buffer,
  center-cropped to the app area) with the Take Photo / Photos controls
  overlaid at the bottom. The Photos viewer fills its 1256×644 area with a
  center-cropped image, and its Previous/Next buttons use a background
  prefetch cache and
  hardware PPA scaling, so adjacent photos switch without a synchronous SD
  read, decode, or scale.
- **2.0.7** — Adds a **Photos list** to the Camera app: tap **Photos** to see
  the JPEG files in `/sdcard/Photos` newest first, tap a file to view it, and
  delete from either the list or the viewer with a confirmation. The saved
  photo is now the full **1600×1200** sensor frame (JPEG quality 92), while the
  live preview remains a 960×540, 16:9 center crop. Fixes the photo viewer's
  colour rendering by using the RGB565 byte order expected by the display in
  both the Camera Photos and Media JPEG viewers. The Print screen's format
  note now lists only `.txt`/`.jpg`/`.jpeg` files.
- **2.0.6** — Fixes network printing to printers that do not accept PDF.
  Before a network job, the Print app queries the printer's IPP capabilities
  (`document-format-supported`, PWG Raster types and resolutions, and
  `media-default`). Test pages and `.txt` files are sent as PDF when the
  printer accepts PDF; otherwise they are rendered locally as 300 dpi PWG
  Raster on the printer's default media. JPEG files continue to use
  `image/jpeg`, and a printer without PDF support now reports that clearly
  for PDF files. Verified on an HP DeskJet 3630 series: the printer reported
  PDF unsupported with JPEG and PWG Raster supported, and its test page
  printed.
- **2.0.5** — Adds the built-in camera: a live preview from the Tab5's
  MIPI-CSI SC202CS/SC2356 sensor, 1280×720 JPEG capture to
  `/sdcard/Photos`, and an in-app photo viewer with Previous/Next/Close that
  lists the newest photos first. The Camera app's **Photos** button now opens
  that viewer instead of Media. Fixes the preview/photo 180° rotation,
  switches the saved photos to the same RGB888 JPEG path as Drawing (the
  RGB565 path produced a strong colour cast), and clears the SC202CS
  black-level target on ESP32-P4 revisions below 3.0. Adds **Date & time**
  settings with RX8130 RTC restore, manual date/time entry, NTP sync and a
  stored UTC offset. Adds a top-bar battery icon and percentage with
  charging status from the INA226 and enables battery charging through the
  board's power expander. The Share server now requires HTTP Basic Auth
  (username `tab5` plus a random 8-character password generated at each
  start) and shows a global upload-success toast. The on-screen keyboard is
  now a standard QWERTY layout with a larger 32 px key font. Enlarges the
  top bar/sidebar icons and touch targets, the media/settings/drawing
  sliders, and the calculator keypad. Fixes the drawing canvas invalidation
  and the TF-card folder navigation bug. Adds a two-tone alarm beep pattern.
- **2.0.4** — Larger UI fonts throughout the suite (captions, body text,
  buttons, titles, headings, and the on-screen keyboard). Adds an on-device
  **Wi-Fi networks** screen that scans, accepts the password on the Tab5,
  and joins a network without a phone; the existing SoftAP flow remains as
  **Phone setup**. Scanning stops the provisioning SoftAP first and uses a
  passive scan to lower peak current. Fixes the ESP32-C6 reset/enable
  polarity in `sdkconfig.defaults`: the previous active-low setting held the
  C6 in reset unless the C6 UART adapter was attached and masking the
  problem. On the bring-up unit the C6 now enumerates without the adapter;
  the on-device scan listed 24 networks and joined a WPA2 network.
- **2.0.3** — Derive the provisioning SoftAP name from the ESP32-C6's Wi-Fi
  MAC with `esp_wifi_get_mac()`. The previous P4-side `esp_read_mac()` lookup
  failed on the Tab5, so the name always fell back to `PROV_000000`. Verified
  on hardware as `PROV_94F0F0` on the bring-up unit.
- **2.0.2** — Fixed Wi-Fi initialization on the Tab5. `esp_hosted` 2.12.12
  initializes its transport from a startup constructor, which runs before
  `app_main()` can enable the ESP32-C6 power rail; the SDIO link then failed
  to enumerate the C6. The constructor's call is now deferred with a linker
  wrapper, and the Wi-Fi manager initializes the host after the C6 is
  powered. Hardware verification now shows the C6 enumerating and the
  provisioning SoftAP starting. This also supersedes the 2.0.1 hardware
  note that blamed the C6 bootloader for the SDIO failure. The provisioning
  SoftAP name in this release fell back to `PROV_000000`; fixed in 2.0.3.
- **2.0.1** — Fixed a boot-time LVGL allocation failure found on a physical
  Tab5 by moving the LVGL draw and rotation buffers to PSRAM. A TF-card
  SDMMC path was restored. Wi-Fi did not work on hardware in this release.
- **2.0.0** — Initial suite and release images. Not recommended for hardware
  because of the display-buffer boot crash; use 2.0.9 or later.

## Applications

| App | What it does |
| --- | --- |
| **Files** | Browse the TF card and a USB mass-storage drive, switch volumes, create folders, rename, delete, and open text files in the editor. |
| **Editor** | Plain-text/code editor with an on-screen keyboard, New/Open/Save/Save As, dirty tracking, 256 KB file limit, and UTF-8 display (including the built-in CJK fonts). |
| **Drawing** | 800×450 canvas with three layers, brush, eraser, rectangular selection, line/rectangle/ellipse shapes, raster text, selection flip/rotate/scale/delete, undo/redo, and JPEG export to the TF card. |
| **Media** | MP3/WAV playback through the ES8388 speaker path with play/pause/stop and volume, plus JPEG image browsing; camera photos are viewed in the Camera app's Photos viewer. |
| **Camera** | Full-area live preview from the built-in MIPI-CSI camera, 1600×1200 JPEG capture to `/sdcard/Photos`, and a Photos list with select, view, instant Previous/Next, and delete. |
| **Remote** | SSH password authentication with command execution and live console output, and SFTP upload/download. Connection host, user, and port are remembered. |
| **Print** | Network IPP printing and IPP-over-USB printing. Supports PDF and JPEG documents directly, and converts `.txt` files and the built-in test page to PDF. |
| **Share** | Starts an authenticated HTTP file server on port 80 so a browser on the same Wi-Fi network can list, download, upload, create folders, and delete TF-card files. Sign in with the username and random password shown in the app. |
| **Calculator** | Recursive-descent expression evaluator with the usual arithmetic, parentheses, and power operations. |
| **Alarm** | Four persistent daily alarms, audible ringing through the speaker, and a 5-minute auto-stop safety limit. |
| **Calendar** | Month grid with today highlight, previous/next month, a Back-to-this-month button, and the current date; English weeks start on Sunday, Chinese weeks on Monday. |
| **Sticky notes** | Up to 12 pastel notes in a 4×3 board with six color swatches, add/edit/delete, and persistence in internal SPIFFS (256 characters per note). |
| **Settings** | Wi-Fi setup, date & time (RTC, NTP, UTC offset), dark/light themes, four accent colors, brightness, standby timeout, interface orientation, language, sidebar visibility, per-app shortcut switches, OTA controls, storage status, and About. |

Shell features:

- Wi-Fi provisioning over a temporary SoftAP using the Espressif ESP SoftAP
  Provisioning app.
- HTTPS OTA application updates with A/B slots and bootloader rollback.
- TF-card, USB-drive, Wi-Fi and battery status icons, shared clock, alarm
  check, and per-app shortcut sidebar.
- Built-in camera preview, JPEG capture to the TF card, and an in-app photo
  viewer with previous/next navigation.
- Optional M5Stack Keyboard for Tab5 support: I2C on Ext.Port1, hotplug
  detection, a top-bar keyboard icon, and automatic suppression of the
  on-screen keyboard while the hardware keyboard is attached. Removing the
  hardware keyboard returns the on-screen keyboard for the active field.
- Idle standby turns the display backlight off after a configurable timeout
  (5 s, 10 s, 30 s, 1 min, or Never); any touch or physical key press wakes
  the screen, and physical-key activity resets the idle timer.
- Runtime landscape orientation setting (**Normal / 180°**) flips the whole
  interface and camera image by 180°.
- RX8130 battery-backed clock with RTC restore at boot, NTP sync, and a
  stored UTC-offset timezone.
- Battery icon and percentage with charging status from the INA226; battery
  charging is enabled through the board's power expander.
- Share server HTTP Basic Auth with a random password generated at each
  start.
- QWERTY on-screen keyboard with a larger key font, uppercase and symbols
  pages, and cursor keys.
- Theme, accent, language, brightness, standby timeout, interface orientation,
  sidebar visibility, and shortcut selection persist in NVS.

## Hardware and firmware requirements

- **M5Stack Tab5**, original model with ESP32-P4 revision below 3.0. The
  configuration does not support the newer Tab5X / ESP32-P4 revision 3.x.
- **ESP-IDF 5.5.7** (tested). Managed component versions are pinned in
  [`main/idf_component.yml`](main/idf_component.yml) and
  [`dependencies.lock`](dependencies.lock).
- **ESP32-C6 ESP-Hosted firmware 2.12.12 (full image).** The factory Tab5
  ships with an older C6 image (for example 1.4.1) that is not compatible
  with the 2.12.12 host stack. The tested configuration is M5Stack's full
  2.12.12 C6 image
  (`ESP32C6-WiFi-SDIO-Interface-V2.12.12-0985253_0x0.bin`, including its
  bootloader and partition table), written at address `0x0` through the C6
  programming pads using a 3.3 V USB-UART adapter (or M5Burner) and M5Stack's
  [C6 restore guide](https://docs.m5stack.com/en/guide/tab5/c6_wifi_restore).
  The image is in M5Stack's
  [Tab5 UserDemo firmware directory](https://github.com/m5stack/M5Tab5-UserDemo/tree/main/platforms/tab5/wifi_c6_fw).
  This is a separate hardware step; it is not done by this project's OTA
  update. Write it to the C6's own UART/USB-TTL port, not to the Tab5 USB-C
  port, which is the ESP32-P4 USB-serial/JTAG port. An app-only C6 update was
  not retested after the 2.0.2 host-side initialization fix. The C6 UART
  adapter is only needed for the flash: 2.0.4 fixes the C6 reset/enable
  polarity, so the suite brings up the C6 without the adapter attached.
- A stable **5 V/3 A USB-C supply or a charged internal battery**. The
  display and C6 Wi-Fi can draw enough current to brown out the ESP32-P4 on
  a weak USB port or hub (`E BOD: Brownout detector was triggered`). The
  passive scan in 2.0.4 lowers peak current, but an adequate supply is still
  required; reducing display brightness also helps.
- A FAT32 TF card; long filenames and UTF-8 names are supported by the
  firmware. The Camera app's photo capture and photo viewer use this card.
- The built-in SC202CS (also sold as SC2356) 2 MP MIPI-CSI camera is used by
  the Camera app; no extra camera hardware is required.
- Optional **Keyboard for Tab5** (M5Stack SKU A164) attached to Ext.Port1.
  Tab5OS enables the accessory's 5 V rail and polls its I2C address 0x6D for
  Character-mode key reports. It is not required; the on-screen keyboard
  remains available when it is not connected.
- A USB-C data cable for flashing.
- Optional hardware for the printer and remote features:
  - A network printer that accepts IPP jobs with `application/pdf` or
    `image/jpeg` documents.
  - A USB IPP printer exposing the USB printer class (class 7), subclass 1,
    protocol 4 (IPP-over-USB).
  - A USB mass-storage device for the USB volume.
- An external USB hub is not enabled in this build. Connect one USB storage
  device or one IPP-over-USB printer directly to the Tab5.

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

- `build/m5tab5os.bin` — application image, also used as the OTA payload
- `build/bootloader/bootloader.bin`
- `build/partition_table/partition-table.bin`
- `build/ota_data_initial.bin`

### Prebuilt flash images

The merged image from this source tree is
[`dist/m5tab5os-v2.1.0.bin`](dist/m5tab5os-v2.1.0.bin). It is flashed at
offset `0x0`:

```bash
esptool.py --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
  write_flash 0x0 dist/m5tab5os-v2.1.0.bin
```

The merged image contains the bootloader at its ESP32-P4 offset (`0x2000`),
the partition table, OTA data, and the application. Flashing it at `0x0`
**erases saved NVS contents** (Wi-Fi credentials and all persisted settings);
the TF card is untouched. Use `idf.py flash` or OTA for later updates if you
want to keep NVS.

The application-only image for OTA and for flashing at `0x20000` is
[`dist/m5tab5os-v2.1.0-app.bin`](dist/m5tab5os-v2.1.0-app.bin). This is the
file to publish at `APP_OTA_URL`. That build uses the default configuration,
so until `APP_OTA_URL` is set and the firmware rebuilt, OTA is disabled.

`dist/SHA256SUMS` contains the release hashes. The v2.1.0 files are:

```text
74bbb9b78c9d429428b2fc10ddb5c02d8eeba1e0931de1b06fcc432426db661f  m5tab5os-v2.1.0.bin
943dda1fca38777332f690e0a68db5c0da80cac81f9ea59f84c0a6279d607621  m5tab5os-v2.1.0-app.bin
```

The earlier starter firmware remains available in the `v1.0.0` git tag.
The `v2.1.0` tag contains this build.

## Configuration

Run `idf.py menuconfig` and open **M5Tab5 OS**.

| Option | Default | Purpose |
| --- | --- | --- |
| `APP_DISPLAY_ROTATION` | 90° | Boot default landscape orientation. Pick 270° if the desktop is upside down. Settings → Display can flip the interface 180° at runtime; the camera image rotates with it. |
| `APP_OTA_URL` | empty | HTTPS URL of the firmware `.bin`. Empty disables OTA in the UI. |
| `APP_PROV_POP` | `tab5-setup` | Proof-of-possession string for the provisioning app (1–64 characters). |
| `APP_NTP_SERVER` | `pool.ntp.org` | NTP server used after Wi-Fi connects. |
| `APP_TIMEZONE` | `UTC0` | Initial POSIX timezone for the clock, for example `MYT-8` for Malaysia or `CET-1CEST,M3.5.0,M10.5.0/3` for central Europe. A UTC offset set in Settings overrides it. |

The time zone, current date/time, NTP sync and manual date/time entry are
also available on the device under **Settings → Date & time**; the stored UTC
offset is used from then on and persists in NVS.

`sdkconfig.defaults` contains the board-specific settings: 16 MB flash, 200 MHz
PSRAM, the ESP32-P4 revision range, SDIO pins for the C6, ESP-Hosted options,
FAT long-filename/UTF-8 support, USB host DMA memory in PSRAM, the SC202CS
camera and ISP pipeline controller, the CJK and Unscii LVGL fonts, and the
managed-component configuration. `sdkconfig` is generated locally and is not
committed.

## Wi-Fi setup

The Tab5 can join a network entirely on-device, or use phone provisioning.

### On-device Wi-Fi networks

1. Open **Settings → Wi-Fi → Wi-Fi networks**, or **Wi-Fi networks** on the
   **Set up Wi-Fi** panel.
2. The Tab5 scans and lists nearby networks, strongest first. If phone setup
   was running, the firmware stops that SoftAP and then scans passively; the
   status line shows **Stopping phone setup...** briefly.
3. Tap an open network to join it, or tap a secured network, enter the
   password with the on-screen keyboard, and press **Connect**.
4. **Scan again** rescans. The credentials are saved, and the Tab5 reconnects
   automatically on later boots.

### Phone setup (SoftAP provisioning)

The **Phone setup** button starts a temporary provisioning SoftAP and opens
the **Set up Wi-Fi** screen.

1. Connect a phone or computer to the displayed `PROV_XXXXXX` network.
2. Open the **Espressif ESP SoftAP Provisioning** app.
3. Select the device, enter the displayed PoP, and choose your Wi-Fi network.
4. The Tab5 joins that network and the desktop shows the assigned IP address.

The setup network is an open SoftAP whose name is derived from the Tab5's
Wi-Fi MAC address. The provisioning exchange itself is protected by Espressif
Security 1 using the PoP; the PoP is shown on the setup screen and can be
changed in menuconfig.

- **Close** hides the setup screen but leaves provisioning running. Press
  **Phone setup** in Settings to reopen it.
- **Cancel & Restart** leaves provisioning and reboots the Tab5. It is the
  quick way out if setup was started by accident.
- **Phone setup** can be used at any time to provision a different network.

For a machine-only workflow, the ESP-IDF `esp_prov` tool can also be used in
SoftAP mode.

## OTA updates

1. Set **M5Tab5 OS → APP_OTA_URL** to an HTTPS URL that returns the application
   image directly.
2. Build, flash, and boot that configuration once.
3. Publish a new application image (`build/m5tab5os.bin`) at the URL.
4. Connect Wi-Fi and press **Check for Updates** in Settings.

The OTA client validates the server certificate with the ESP-IDF trusted-root
certificate bundle, checks the downloaded application image, writes it to the
inactive OTA slot, and reboots into it. The bootloader rolls back to the
previous image if the new image does not reach the point at which the
application marks itself valid. OTA updates the P4 application only; the C6
co-processor firmware and the partition table are not updated.

The URL must use HTTPS. If you host the image yourself, use a certificate
chained to a CA in the ESP-IDF bundle.

## Application notes

### Files and USB storage

- The Explorer opens on the TF card. The SD-card and USB buttons switch
  volumes; **Up** and **Refresh** operate on the selected volume.
- USB storage is mounted through the ESP-IDF USB MSC stack at `/usb`. Mounted
  USB volumes are currently limited to one device.
- A USB drive must be connected directly to the Tab5; the build has USB hub
  support disabled.
- **Open in Editor** appears for files and passes the full path to the editor.
- The browser Share service always exposes the TF card, not the USB volume.

### Editor

- **New** and **Open** ask before discarding unsaved edits. **Save** writes to
  the current path; **Save As** prompts for a filename in the current
  directory.
- Files are limited to 256 KB and must be text. Binary files and larger files
  are rejected.
- The editor displays UTF-8 (using the built-in CJK fonts when needed). The
  on-screen keyboard is QWERTY with uppercase/lowercase, a 1# symbols page,
  cursor keys and a larger 32 px key font; it is Latin even when the UI is in
  Chinese.
- Switching away from the editor with the shell's Home/sidebar controls can
  discard unsaved changes; there is no global close guard outside the
  editor's own New/Open prompts.

### Calendar

- Shows a Gregorian month grid, highlights today, dims weekends and
  adjacent-month days, and provides previous/next month plus **Back to this
  month**.
- English UI weeks start on Sunday; Simplified Chinese weeks start on Monday.
- The current date is shown above the grid.
- It does not include events, reminders, lunar dates, or the reference
  project's separate Chinese almanac (老黄历) page.

### Sticky notes

- The board holds up to 12 notes in a 4×3 grid. Each note has one of six pastel
  colors; tap a note to edit its text and color.
- **Done** saves and closes the editor; an empty note is removed instead.
  **Delete** removes the note immediately.
- Notes are limited to 256 characters and are stored in the internal
  `storage` SPIFFS partition at `/spiffs/notes.dat`, so they survive reboot
  without a TF card. They are not exposed through Share or the Files app.
- The editor uses the shared on-screen keyboard; the Keyboard for Tab5, when
  connected, hides it and types into the note text area instead.

### Keyboard for Tab5

- The official M5Stack Keyboard for Tab5 (SKU A164) connects to Ext.Port1:
  SDA G0, SCL G1, INT G50, I2C address 0x6D. Tab5OS enables the port's 5 V rail
  and polls the keyboard's Character-mode event queue; the INT pin is not
  used.
- The top bar shows a keyboard icon while the accessory is connected. Key
  presses are routed to the active text field in prompts, Files, the Remote
  form, the Editor, and Sticky notes.
- Printable keys, Backspace, Del, Enter, Esc, and the arrow keys are mapped.
  In one-line fields, Enter acts as the on-screen keyboard's OK key; in the
  Editor and Sticky notes it inserts a newline. Esc hides the on-screen
  keyboard. The keyboard's Aa and Sym keys are handled by its own firmware.
- While the hardware keyboard is attached, on-screen keyboards are suppressed;
  when it is removed, the on-screen keyboard returns for the active field.
- Ctrl/Alt shortcuts, Tab, and holding a key for auto-repeat are not
  implemented. Physical-key activity resets the idle standby timer and the
  first key wakes the screen.
- The on-screen keyboard remains the fallback when the hardware keyboard is
  not attached.

### Drawing

- Document size is fixed at 800×450 with three layers: Background, Layer 1 and
  Layer 2. Layer visibility and the active layer are controlled from the
  right panel.
- Tools: brush, eraser, rectangular selection, line, rectangle, ellipse, and
  text. Size applies to brush/shape thickness and text scale.
- The selection panel can flip horizontally or vertically, rotate 90°, scale
  2× or ½, delete the selected pixels, or deselect.
- Undo/redo stores layer snapshots (six steps). Layer contents stay in PSRAM
  while the tablet is powered, but there is no saved-project file and no
  open-image command.
- Text uses a built-in 8×8 ASCII font; non-ASCII characters are not available
  in the drawing text tool.
- **Export JPEG** writes to the TF-card root. It does not include the selection
  outline.

### Media

- Audio: MP3 and WAV only, write 16-bit PCM/MP3 through the ES8388 speaker
  path. There is no seek bar, playlist, video, FLAC/AAC/OGG, or web radio.
- MP3 files are loaded into PSRAM for decoding; the limit is 16 MB. WAV files
  are streamed.
- Images: JPEG and JPEG-in-`.jpeg` only. Media's viewer scales the image to
  fit. PNG, BMP, GIF, and animated images are not supported.
- The media list is a filtered directory browser: folders plus `.mp3`, `.wav`,
  `.jpg`, and `.jpeg` files.
- Leaving the Media app stops playback.
- Camera photos are viewed in the Camera app's own Photos viewer; Media's JPEG
  viewer remains available for images browsed in Media.

### Camera

- Live preview from the built-in MIPI-CSI camera (SC202CS, also sold as
  SC2356) fills the Camera app's content area: the preview pipeline produces
  1280×656, and the visible image is center-cropped to the current content
  width/height. The sensor is read through esp_video; the ISP converts its
  RAW8 output to RGB565, and the PPA copies a centered 1:1 1280×656 sensor
  region (no scaling, so the whole buffer is written). The Take Photo and
  Photos controls overlay the bottom of the preview.
- **Take photo** saves the full **1600×1200** sensor frame as a JPEG (quality
  92) to `/sdcard/Photos/` using the hardware JPEG encoder. The filename is
  `IMG_YYYYMMDD_HHMMSS.jpg`. A TF card is required.
- **Photos** opens a scrollable list of the JPEGs in `/sdcard/Photos`, newest
  first. Tap a filename to view it. The list rows have a Delete button, and
  the viewer has Previous/Next, Delete, and Back; every delete asks for
  confirmation. Back returns to the list, and Close on the list returns to the
  Camera. The live preview pauses while the list or viewer is open. The Photos
  button no longer goes through Media.
- The viewer displays each photo at the full 1256×644 area with a centered
  crop, downscaled by an exact software box filter (the PPA's unaligned
  right/bottom output edges could be left unfilled). A small background cache
  decodes and scales the previous and next photos ahead of time and keeps the
  photo just left, so Previous/Next normally swaps an already prepared image.
  The image currently on screen stays visible while a cache miss loads.
- The hardware JPEG decoder uses the RGB565 byte order expected by the display,
  so photos show the same colours in the viewer and in the saved file. The
  Media JPEG viewer uses the same corrected decoder order.
- The image is upright for the default 90° landscape display rotation. The
  runtime 180° orientation setting rotates the camera preview and stills by
  180° with the interface; a build with the 270° default behaves the same
  way. Saved photos use the RGB888 JPEG path that Drawing also uses.
- On ESP32-P4 revisions below 3.0 the SC202CS black-level target is cleared at
  startup to remove the colour cast; the ISP pipeline controller handles
  exposure and white balance.
- The camera is a 2 MP fixed-focus module. Low-light captures are noisy; use
  bright light and hold the Tab5 roughly 0.5–1 m away for the sharpest result.
  There is no flash, autofocus, zoom, video recording, or RAW capture.
- The camera shares the MIPI DPHY LDO with the display, so its initialization
  does not acquire the LDO again.

### Remote (SSH/SFTP)

- The console runs one command at a time with SSH `exec`, not an interactive
  PTY shell. ANSI escape sequences are stripped; the view is a readable output
  console rather than a full terminal emulator.
- Authentication is password-only. SSH host keys are **not verified** in this
  build; do not treat it as protection against a man-in-the-middle on an
  untrusted network.
- SFTP supports uploading and downloading one file at a time. The source and
  destination paths are entered directly.
- The connection host, username, and port are stored in NVS; the password is
  not.
- Leaving the Remote app queues a disconnect. If an operation is in progress,
  it is allowed to finish before the disconnect is processed.

### Print

- **Network IPP** uses HTTP transport. Enter an address such as
  `192.168.1.50`, `192.168.1.50:631`, `ipp://printer:631/ipp/print`, or
  `http://printer/ipp/print`. HTTPS/IPPS is not implemented.
- **USB printing** uses the USB IPP printer class (class 7, subclass 1,
  protocol 4) and the same IPP job path. It is not raw PCL/ESC-P printing.
- Before a network job, the app queries the printer's IPP capabilities
  (`document-format-supported`, the PWG Raster types and resolutions, and
  `media-default`). The test page and text files are sent as PDF when the
  printer accepts PDF. If it does not, they are rendered locally as monochrome
  300 dpi PWG Raster (`sgray_8`, falling back to `srgb_8` when required) on the
  printer's default media, such as the HP DeskJet 3630 series. Raster text uses
  the built-in 8×8 bitmap font; Chinese characters in text files are not
  preserved.
- JPEG files are sent as `image/jpeg`; printers that do not accept JPEG
  documents cannot print them. PDF files are sent as `application/pdf`; a
  printer that does not accept PDF (including the DeskJet 3630) reports
  "This printer does not accept PDF files", while its test page and text files
  still print through PWG Raster.
- The Print screen's format note lists `.txt`, `.jpg`, and `.jpeg` files. PDF
  files are still sent only when the printer advertises `application/pdf`; the
  DeskJet 3630 rejects them.
- The USB path uses PDF or JPEG; it does not query PWG Raster support.
- The print test page is generated locally. Network printer addresses persist;
  there is no printer discovery or mDNS scan.
- Files are read from any local path the user enters, typically `/sdcard/...`.
- The print worker continues a job if the Print app is left during printing.

### Share

- The server listens on port 80 and serves the TF card root. The app shows the
  address and the sign-in credentials. The browser prompts for the username
  `tab5` and a random 8-character password generated each time sharing starts;
  both are shown in the Share app.
- There is **no TLS**. The credentials and file data are sent in clear text
  over the local network; use the server only on a trusted network.
- The server remains active after leaving the Share app until **Stop sharing**
  is pressed or the Tab5 reboots.
- A successful upload shows a global "File uploaded successfully" toast on the
  Tab5.
- Uploads are written directly to the TF card; there is no per-file size limit
  in the browser UI beyond the capacity of the card.

### Alarms

- Four daily alarms are stored in NVS.
- An alarm rings audibly through the speaker, using the media volume setting.
- **Test sound** and the alarm use a short two-tone beep pattern.
- Ringing stops with **Stop** or after five minutes.
- Snooze and a separate alarm volume are not implemented.

### Settings and themes

- Date & time: current date/time, UTC-offset timezone, NTP sync, and manual
  date/time entry. The RX8130 RTC restores the clock at boot and is written
  after NTP or manual changes.
- Dark and light themes, four accent colors, English and Simplified Chinese,
  brightness, sidebar visibility, and per-app sidebar shortcuts.
- The top bar shows the battery percentage and charging state from the
  INA226; battery charging is enabled at startup.
- The sidebar and theme changes rebuild the application shell; an app's
  unsaved state can be lost during that rebuild.

## Project layout

```text
.
├── CMakeLists.txt
├── partitions.csv              # 2 × 7 MB OTA slots + NVS + SPIFFS (sticky notes)
├── sdkconfig.defaults
├── dependencies.lock
├── README.md
├── THIRD_PARTY_NOTICES.md
├── third_party/licenses/
├── dist/
│   ├── m5tab5os-v2.1.0.bin
│   ├── m5tab5os-v2.1.0-app.bin
│   └── SHA256SUMS
└── main/
    ├── app_main.c              # startup, display, services, validation
    ├── app.h / app_registry.c  # app descriptors
    ├── app_shell.c             # top bar, sidebar, app switching, status icons
    ├── app_home.c              # launcher
    ├── app_files.c             # TF/USB browser
    ├── app_editor.c            # text editor
    ├── app_draw.c              # drawing app
    ├── app_media.c             # audio/image browser
    ├── app_camera.c            # camera preview/capture and Photos viewer
    ├── camera_service.c        # MIPI-CSI capture, PPA, JPEG save
    ├── photo_viewer.c          # in-app photo viewer overlay
    ├── app_calendar.c          # month calendar
    ├── app_notes.c             # sticky notes board/editor
    ├── keyboard_service.c      # Keyboard for Tab5 I2C polling
    ├── notes_storage.c         # SPIFFS notes persistence
    ├── app_remote.c            # SSH/SFTP UI
    ├── app_print.c             # print UI
    ├── app_share.c             # sharing UI
    ├── app_calc.c              # calculator
    ├── app_alarm.c             # alarm UI
    ├── alarm_service.c         # daily alarm timer and ringing modal
    ├── power_service.c         # INA226 battery monitor and charging enable
    ├── time_service.c          # RX8130 RTC, timezone and NTP persistence
    ├── app_settings.c / app_settings_ui.c
    ├── theme.c / i18n.c / ui_kit.c / ui_prompt.c
    ├── storage.c               # TF card and USB MSC
    ├── share_service.c         # authenticated HTTP file server
    ├── ssh_client.c            # SSH/SFTP worker
    ├── audio_player.c          # MP3/WAV/tone playback
    ├── usb_printer.c           # IPP-over-USB transport
    ├── print_service.c         # IPP jobs and PDF generation
    ├── print_raster.c          # PWG Raster text page encoder
    ├── minimp3.h               # vendored MP3 decoder
    ├── font8x8_basic.h         # vendored drawing font
    ├── hosted_init.c           # defers esp_hosted_init until the C6 is powered
    ├── wifi_manager.c / ota_manager.c
    ├── wifi_setup_ui.c / wifi_setup_ui.h  # on-device Wi-Fi scan/join screen
    └── Kconfig.projbuild
```

Key implementation notes:

- `espressif/m5stack_tab5` supplies the display/touch BSP. The UI is built
  after rotating the native 720×1280 panel to 1280×720 landscape.
- Wi-Fi uses `espressif/esp_hosted` 2.12.12 and
  `espressif/network_provisioning`, which provides the provisioning manager
  for targets whose Wi-Fi is remote.
- `esp_hosted` 2.12.12 calls `esp_hosted_init()` from a startup constructor.
  On the Tab5 that constructor runs before `app_main()` can enable the C6
  power rail, so the SDIO link never enumerates. [`main/hosted_init.c`](main/hosted_init.c)
  redirects the constructor's call with `-Wl,--wrap=esp_hosted_init`; the
  Wi-Fi manager allows the real initialization after the C6 is powered. The
  `esp_hosted` component itself remains the unmodified managed dependency.
- The Tab5 C6 reset/enable line is active-high. `sdkconfig.defaults` selects
  `CONFIG_ESP_HOSTED_SDIO_RESET_ACTIVE_HIGH`; the earlier active-low value
  left the C6 held in reset unless the C6 UART adapter was attached.
- OTA uses `esp_https_ota`, with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`.
- FATFS is built with `CONFIG_FATFS_LFN_HEAP=y`, `CONFIG_FATFS_MAX_LFN=255`,
  and UTF-8 API encoding.
- USB host DMA memory is placed in PSRAM. The USB printer and USB MSC clients
  use the ESP-IDF USB Host library.
- The drawing canvas, PDF generator, and MP3 decoder use PSRAM where large
  buffers are needed.
- The Camera app uses `esp_video` (MIPI-CSI + ISP), `esp_cam_sensor`
  (SC202CS/SC2356) and `esp_driver_ppa`. The display already owns the shared
  MIPI DPHY LDO, so the camera initialization skips LDO acquisition. On
  ESP32-P4 revisions below 3.0 the SC202CS black-level target is cleared and
  saved photos use the RGB888 path that Drawing also uses. The sensor runs in
  its 1600×1200 RAW8 mode; stills are the full frame and are copied directly
  instead of a 1:1 PPA pass. The 1280×656 preview is a centered 1:1 sensor
  crop, because the PPA's four-bit fractional scaling could not fill the
  buffer at the requested 0.8 ratio. The photo viewer uses the hardware JPEG
  decoder with the display's RGB565 byte order and an exact software
  downscale.
- The Calendar app is a native LVGL month grid; the week starts on Sunday in
  English and Monday in Simplified Chinese.
- Sticky Notes stores up to 12 notes of 256 characters in the `storage`
  SPIFFS partition (`/spiffs/notes.dat`). The partition is mounted at boot and
  formatted once if it has never been mounted.
- The Keyboard for Tab5 service uses the free I2C controller (controller 0;
  the BSP's internal bus is controller 1) with SDA G0 and SCL G1, address
  0x6D. It enables Ext.Port1 5 V through the board I/O expander and polls the
  Character-mode queue.
- The clock uses the RX8130 RTC; the battery monitor uses the INA226. Battery
  charging is enabled through the board's power expander. The timezone offset
  persists in NVS.
- The Share server uses HTTP Basic Auth; the random password is generated each
  time sharing starts.
- The on-screen QWERTY keyboard maps and the physical-keyboard on-screen
  visibility policy live in `ui_kit.c`.
- SSH uses the BSD-3-Clause `skuodi/libssh2_esp` component. No Tab5OS source
  code is used; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Verification

The application builds successfully with ESP-IDF 5.5.7 and produces a 2.6 MB
application image (`0x2825d0` bytes), leaving 64% free in each 7 MB OTA slot.
The PDF generator was also compiled in a host test and its output was
validated with `pdfinfo` / `pdftotext` (including a 12-page document and an
empty document).

Physical bring-up was done on one original Tab5 (ESP32-P4 rev v1.3, board
version 2, 32 MB PSRAM). The 2.0.0 image failed at boot in LVGL because the
internal-RAM draw buffers could not accommodate the rotation buffer. Version
2.0.1 places those buffers in PSRAM; the display and touch controller then
initialized, the home screen was confirmed by the operator, and the
application reached `Startup complete`. TF-card mounting over SDMMC was
confirmed and remained functional after the bring-up card was physically
reinserted following an experimental SD-SPI test.

The 2.0.2 image was then booted on the same unit and confirmed the display,
touch, TF-card mount, and `Startup complete` again, with the Wi-Fi result
described below. Version 2.0.3 additionally fixes the provisioning SoftAP
name, which now comes from the C6's Wi-Fi MAC.

The 2.0.4 image adds the larger fonts and the on-device Wi-Fi flow. With the
C6 on the full 2.12.12 image and the C6 UART adapter removed, the bring-up
unit listed 24 networks, opened the password prompt, joined a WPA2 network
(`192.168.52.249` on `home-net-ex`), reconnected automatically after reboot,
and rescanned repeatedly without a brownout or reset. The operator also
reported that touch response became intermittent when the unit was hot; the
ST7123 controller initialized normally at every boot, so this is treated as
a thermal/hardware issue and was not changed in 2.0.4.

The 2.0.5 image adds the camera, the in-app photo viewer, Date & time, battery
monitoring, the authenticated Share server, and the QWERTY keyboard. On the
bring-up unit the SC202CS camera produced a live preview and saved 1280×720
JPEGs to the TF card. The first preview was inverted and the first JPEGs had
a strong colour cast; the rotation, RGB888 conversion, and SC202CS black-level
changes corrected both. The in-app photo viewer was added and approved for
release. The RX8130 restored the clock at boot, NTP sync updated the system
clock and RTC, and the INA226 reported battery voltage/current and charging
while the USB supply was connected. The operator confirmed that the Share
username/password authentication worked, the SSH console returned
`uname -a`, SFTP download succeeded, and the QWERTY keyboard layout was
accepted. Low-light camera images remain grainy; that is a limitation of the
2 MP fixed-focus module.

The 2.0.6 image adds the IPP capability query and PWG Raster fallback for
network printers. On the bring-up unit, the Print app queried an HP DeskJet
3630 series and received PDF unsupported, JPEG and PWG Raster supported,
300×300 dpi, and `iso_a4_210x297mm` default media. It built a 19,786-byte
`sgray_8` PWG Raster test page (2480×3508) and the printer printed it. The
serial log recorded `pdf=0 jpeg=1 pwg=1 sgray8=1 srgb8=1 dpi=300
media=iso_a4_210x297mm`. Printing `.txt` and JPEG files from the Tab5 to that
printer was not separately exercised; PDF files are not supported by that
printer.

The 2.0.7 image adds the Camera Photos list with view/delete, 1600×1200
stills, and the corrected JPEG decoder colour order. On the bring-up unit the
camera ran at 1600×1200 with a 960×540 16:9 preview; the saved JPEG was
verified correct while the viewer initially showed rainbow colours, which the
RGB565 byte-order correction fixed. The live-preview edge artifact was removed
by reverting the Photo viewer to the image-widget path. The photo list and
selection were exercised and the viewer colours confirmed; the delete
confirmation flow was implemented but not separately confirmed. The Media
JPEG viewer received the same colour-order correction but was not separately
confirmed. Close-up and low-light detail remain limited by the 2 MP
fixed-focus module.

The 2.0.8 image adds the keyboard hide/reopen fix, the full-area Camera
preview and Photo viewer, the background photo prefetch cache, and PPA photo
scaling. On the bring-up unit the camera preview was configured for 1280×656
and the photo viewer for 1256×644; serial logs confirmed the
Previous/Next cache path (`Viewer ... cache, total 0 ms`) while prefetch ran
in the background. The saved stills remained 1600×1200. The live-view edge
streak was later traced to an unfilled PPA preview-buffer edge; an earlier
reflection explanation was incorrect (see the 2.0.9 follow-up). The keyboard
hide/reopen path was implemented for prompts, Files, Remote and the Editor;
the operator's final testing focused on the camera and photo viewer.

The 2.0.9 image adds idle standby and the configurable timeout. On the
bring-up unit the serial log recorded `Entered standby after 5 seconds` and
`Woke from standby` after a touch, and a later 60-second inactivity timeout
also blanked the screen. Selecting **Never** logged `Standby disabled`, and
that setting remained in effect across the next reboot. The wake tap is
caught by the standby layer so it does not press the underlying UI. The
landscape orientation flip was exercised on the unit: the serial log
recorded `Interface orientation: 180 degrees` and then `normal`.

The 2.0.9 follow-up fixes the Camera/Photos edge artifacts. The operator
reported a streak on the live view that appeared on the first Camera open
after a cold boot. Raw preview-frame dumps showed the PPA was filling only
1200×615 of the 1280×656 preview buffer: the requested 0.8 scale is
quantized to 0.75 by the PPA's four fractional bits, leaving the right 80
columns and bottom 41 rows unfilled. The preview now uses a centered 1:1
sensor crop, which fills the buffer exactly and makes the live view slightly
more zoomed; saved stills remain 1600×1200. The Photos viewer's unaligned
1256×644 output showed the same class of unfilled-edge strips, so it now
uses the exact software box-filter downscale while keeping the prefetch
cache. After the change the operator confirmed the live view was clean.

The same follow-up fixes the on-screen keyboard caret. The shared textarea
style had overridden the text and background colours but not LVGL's built-in
light-theme caret colour, so the caret was dark-on-dark in the default dark
theme. It now uses the app's text colour with the usual 400 ms blink; the
operator confirmed the caret is visible while typing.

The 2.1.0 image adds the optional Keyboard for Tab5, the Calendar app, and
Sticky Notes. On the bring-up unit the build reported `App version: 2.1.0`,
the serial log recorded `tab5_keyboard: Tab5 keyboard detected at 0x6d
(firmware 0x01)`, and the notes partition mounted
(`Partition size: total: 1799921, used: 502`). The Calendar and Sticky Notes
apps are native LVGL implementations based on the reference month calendar
and 4×3 note board. The operator requested this release as version 2.1.0.

The C6 bring-up unit started on factory firmware **1.4.1** and was updated to
M5Stack's full 2.12.12 image through the C6 UART pads. Earlier 2.x host
builds failed to enumerate the C6 with `sdmmc_init_ocr ... 0x107`, including
runs with the full 2.12.12 C6 image. The cause was the esp_hosted 2.x
initialization constructor running before `app_main()` could enable the C6
power rail; it was not a C6 bootloader problem. Version 2.0.2 defers that
initialization; version 2.0.3 also uses the C6's MAC for the provisioning
name. Version 2.0.4 corrects the C6 reset/enable polarity; the previous
active-low setting held the C6 in reset unless the C6 UART adapter was
attached. In the final boot log the C6 reports `Card init success` and
`Identified slave [esp32c6]` without the adapter, and the provisioning
SoftAP starts (`PROV_94F0F0` on the bring-up unit). The on-device scan,
password prompt, WPA2 join, IP assignment and rescans were exercised on
hardware in 2.0.4; the phone-provisioning handshake was not.

Phone provisioning through the SoftAP app, printing JPEG/PDF/text file
contents from the Print app, USB IPP printing, USB mass storage, audio
playback, OTA, and the interactive editor/drawing/media/print workflows have
**not** been exercised on hardware. The network test page was exercised on
the DeskJet 3630 in 2.0.6. Deleting a photo from the Camera Photos list/viewer,
the Media JPEG viewer's corrected colours, and the keyboard hide/reopen path
in the prompts/Files/Remote were not separately confirmed.
The Share browser's upload/delete paths and upload toast, the alarm sound,
the calculator, the larger sliders, the manual Date & time prompts and
timezone controls, and the battery indicator rendering were implemented and
compiled but were not all separately confirmed. Treat those paths as
requiring their own bring-up checks.

## Third-party notices and licensing

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the vendored
`minimp3` (CC0), `font8x8_basic` (public domain), and libssh2 (BSD-3-Clause)
notices, plus the managed-component dependency pointer. No license file has
been added for this project's own code; choose one before distributing it.

The feature set was informed by the public documentation and UI of
[Tab5OS](https://github.com/Belekos/Tab5OS). Tab5OS does not declare a general
license for its original code. This repository is an independent
implementation and contains no Tab5OS source code.

The Calendar and Sticky Notes apps were inspired by the month calendar and
notes pages of
[tab5-web-display](https://github.com/yejun/tab5-web-display); no source code
from that project is included.
