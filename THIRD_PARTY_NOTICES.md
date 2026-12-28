# Third-party notices

M5Tab5 OS is built with ESP-IDF and the managed components pinned in
[`dependencies.lock`](dependencies.lock). The third-party code below is either
vendored in this repository or linked into the firmware.

## Vendored source

### minimp3

- File: [`main/minimp3.h`](main/minimp3.h)
- Project: <https://github.com/lieff/minimp3>
- License: CC0 1.0 Universal (public domain dedication)
- Use: MP3 decoding in the media player.

### font8x8_basic

- File: [`main/font8x8_basic.h`](main/font8x8_basic.h)
- Original author: Daniel Hepper, based on public-domain IBM VGA fonts
- License: Public Domain
- Use: raster text in the drawing app.

## libssh2

- Component: `skuodi/libssh2_esp` 1.1.0, wrapping libssh2 1.11.1
- License: BSD-3-Clause
- Use: SSH command execution and SFTP transfers in the Remote app.
- License texts:
  - [`third_party/licenses/libssh2_esp-LICENSE.txt`](third_party/licenses/libssh2_esp-LICENSE.txt)
  - [`third_party/licenses/libssh2-COPYING.txt`](third_party/licenses/libssh2-COPYING.txt)

## ESP-IDF and managed components

Other dependencies are provided by ESP-IDF 5.5.7 and the ESP Component
Registry, including LVGL, the M5Stack Tab5 BSP, ESP-Hosted, network
provisioning, USB host/MSC, audio codec support, the JPEG driver, and the
HTTP server, and the camera/ISP components (`esp_video`, `esp_cam_sensor`,
`esp_ipa`). Their exact versions and source hashes are recorded in
[`dependencies.lock`](dependencies.lock), and their license files are included
in the corresponding managed component directories after a build resolves
them.

## Reference project

The feature set was informed by the public documentation and user interface of
[Tab5OS](https://github.com/Belekos/Tab5OS). Tab5OS does not declare a general
license for its original code; no Tab5OS source code is included in this
repository.
