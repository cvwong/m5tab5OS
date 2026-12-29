#include "camera_service.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/jpeg_encode.h"
#include "driver/ppa.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/esp_cache_private.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "esp_video_ioctl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "linux/videodev2.h"
#include "sdkconfig.h"

#define TAG "camera_service"

#define CAMERA_V4L2_BUFFER_COUNT 2
#define CAMERA_PREVIEW_BUFFER_COUNT 2
#define CAMERA_TASK_STACK_SIZE (8 * 1024)
#define CAMERA_TASK_PRIORITY 5
#define CAMERA_TASK_CORE 0
#define CAMERA_DQBUF_TIMEOUT_US 200000
#define CAMERA_JPEG_OUTPUT_SIZE (3u * 1024u * 1024u)
#define CAMERA_JPEG_QUALITY 92

#define CAMERA_PREVIEW_BYTES ((size_t)CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT * 2u)
#define CAMERA_SENSOR_BYTES ((size_t)CAMERA_SENSOR_WIDTH * CAMERA_SENSOR_HEIGHT * 2u)
#define CAMERA_PHOTO_BYTES ((size_t)CAMERA_PHOTO_WIDTH * CAMERA_PHOTO_HEIGHT * 2u)
#define CAMERA_PHOTO_BGR_BYTES ((size_t)CAMERA_PHOTO_WIDTH * CAMERA_PHOTO_HEIGHT * 3u)

/*
 * Calibrated on the Tab5: the camera's native landscape frame is upright with
 * our default 90-degree landscape display rotation. Flipping the interface
 * by 180 degrees (270-degree display rotation) needs the image turned by 180.
 */
#if CONFIG_APP_DISPLAY_ROTATION_270
#define CAMERA_DEFAULT_FLIPPED true
#else
#define CAMERA_DEFAULT_FLIPPED false
#endif

typedef struct {
    int fd;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;
    uint8_t *buffers[CAMERA_V4L2_BUFFER_COUNT];
    size_t lengths[CAMERA_V4L2_BUFFER_COUNT];
    uint32_t buffer_count;
    bool buffers_requested;
    bool streaming;
} camera_v4l2_t;

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_exit_sem;
static TaskHandle_t s_task;
static volatile bool s_stop_requested;
static camera_service_state_t s_state = CAMERA_SERVICE_STATE_IDLE;
static size_t s_frame_alignment;

static uint8_t *s_preview_buf[CAMERA_PREVIEW_BUFFER_COUNT];
static int s_preview_ready = -1;
static int s_preview_pending = -1;
static int s_preview_displayed = -1;
static uint32_t s_preview_sequence;
static volatile bool s_preview_paused;
static volatile bool s_orientation_flipped = CAMERA_DEFAULT_FLIPPED;

static bool s_capture_pending;
static bool s_capture_busy;
static bool s_capture_result_ready;
static bool s_capture_result_ok;
static char s_capture_result_name[128];

static bool s_hardware_ready;

static void camera_lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void camera_unlock(void)
{
    xSemaphoreGive(s_lock);
}

static void camera_set_state(camera_service_state_t state)
{
    camera_lock();
    s_state = state;
    camera_unlock();
}

static bool camera_sync_init(void)
{
    if (s_lock != NULL) {
        return true;
    }
    s_lock = xSemaphoreCreateMutex();
    s_exit_sem = xSemaphoreCreateBinary();
    if (s_lock == NULL || s_exit_sem == NULL) {
        ESP_LOGE(TAG, "Could not create camera synchronization objects");
        return false;
    }
    return true;
}

static esp_err_t camera_init_alignment(void)
{
    if (s_frame_alignment != 0) {
        return ESP_OK;
    }
    size_t alignment = 0;
    esp_err_t err = esp_cache_get_alignment(MALLOC_CAP_SPIRAM, &alignment);
    if (err != ESP_OK || alignment == 0) {
        ESP_LOGE(TAG, "Could not query PSRAM alignment: %s", esp_err_to_name(err));
        return err != ESP_OK ? err : ESP_FAIL;
    }
    size_t dma_alignment = 0;
    if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA, &dma_alignment) == ESP_OK &&
        dma_alignment > alignment) {
        alignment = dma_alignment;
    }
    s_frame_alignment = alignment;
    return ESP_OK;
}

static size_t camera_frame_storage_size(size_t size)
{
    if (s_frame_alignment == 0) {
        return size;
    }
    return (size + s_frame_alignment - 1u) & ~(s_frame_alignment - 1u);
}

static void *camera_alloc_frame(size_t size)
{
    if (s_frame_alignment == 0) {
        return NULL;
    }
    return heap_caps_aligned_calloc(s_frame_alignment, 1, camera_frame_storage_size(size),
                                    MALLOC_CAP_SPIRAM);
}

static ppa_srm_rotation_angle_t camera_rotation_angle(void)
{
    return s_orientation_flipped ? PPA_SRM_ROTATION_ANGLE_180
                                 : PPA_SRM_ROTATION_ANGLE_0;
}

#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
#define CAMERA_SC202CS_I2C_ADDRESS 0x36
#define CAMERA_SC202CS_CHIP_ID 0xeb52
#define CAMERA_SC202CS_REG_CHIP_ID_H 0x3107
#define CAMERA_SC202CS_REG_CHIP_ID_L 0x3108
#define CAMERA_SC202CS_REG_BLC_TARGET_H 0x3907
#define CAMERA_SC202CS_REG_BLC_TARGET_L 0x3908
#define CAMERA_SC202CS_I2C_TIMEOUT_MS 50

static esp_err_t camera_sccb_read(i2c_master_dev_handle_t device, uint16_t reg, uint8_t *value)
{
    uint8_t address[2] = {
        (uint8_t)(reg >> 8),
        (uint8_t)(reg & 0xff),
    };
    return i2c_master_transmit_receive(device, address, sizeof(address), value, 1,
                                       CAMERA_SC202CS_I2C_TIMEOUT_MS);
}

static esp_err_t camera_sccb_write(i2c_master_dev_handle_t device, uint16_t reg, uint8_t value)
{
    uint8_t buffer[3] = {
        (uint8_t)(reg >> 8),
        (uint8_t)(reg & 0xff),
        value,
    };
    return i2c_master_transmit(device, buffer, sizeof(buffer), CAMERA_SC202CS_I2C_TIMEOUT_MS);
}

/*
 * ESP32-P4 revisions before 3.0 do not remove the SC202CS black-level pedestal
 * in the ISP. The IPA tuning assumes it was removed, so the AWB gains produce
 * a noticeable colour cast. Clear the sensor's BLC target while streaming.
 */
static void camera_clear_sc202cs_black_level(void)
{
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == NULL) {
        return;
    }
    i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CAMERA_SC202CS_I2C_ADDRESS,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t device = NULL;
    esp_err_t err = i2c_master_bus_add_device(bus, &device_config, &device);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SC202CS black level: could not add I2C device: %s", esp_err_to_name(err));
        return;
    }

    uint8_t id_high = 0;
    uint8_t id_low = 0;
    err = camera_sccb_read(device, CAMERA_SC202CS_REG_CHIP_ID_H, &id_high);
    if (err == ESP_OK) {
        err = camera_sccb_read(device, CAMERA_SC202CS_REG_CHIP_ID_L, &id_low);
    }
    uint16_t chip_id = (uint16_t)(((uint16_t)id_high << 8) | id_low);
    if (err != ESP_OK || chip_id != CAMERA_SC202CS_CHIP_ID) {
        ESP_LOGW(TAG, "SC202CS black level not changed (sensor ID 0x%04x, %s)", chip_id,
                 esp_err_to_name(err));
        i2c_master_bus_rm_device(device);
        return;
    }

    uint8_t high = 0;
    uint8_t low = 0;
    err = camera_sccb_read(device, CAMERA_SC202CS_REG_BLC_TARGET_H, &high);
    if (err == ESP_OK) {
        err = camera_sccb_read(device, CAMERA_SC202CS_REG_BLC_TARGET_L, &low);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SC202CS black level read failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(device);
        return;
    }
    uint16_t before = (uint16_t)(((uint16_t)(high & 0x1f) << 8) | low);
    err = camera_sccb_write(device, CAMERA_SC202CS_REG_BLC_TARGET_H, (uint8_t)(high & 0xe0));
    if (err == ESP_OK) {
        err = camera_sccb_write(device, CAMERA_SC202CS_REG_BLC_TARGET_L, 0x00);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SC202CS black level write failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(device);
        return;
    }

    uint8_t after_high = 0;
    uint8_t after_low = 0;
    err = camera_sccb_read(device, CAMERA_SC202CS_REG_BLC_TARGET_H, &after_high);
    if (err == ESP_OK) {
        err = camera_sccb_read(device, CAMERA_SC202CS_REG_BLC_TARGET_L, &after_low);
    }
    if (err == ESP_OK) {
        uint16_t after = (uint16_t)(((uint16_t)(after_high & 0x1f) << 8) | after_low);
        ESP_LOGI(TAG, "SC202CS black level target 0x%03x -> 0x%03x", before, after);
    } else {
        ESP_LOGW(TAG, "SC202CS black level verify failed: %s", esp_err_to_name(err));
    }
    i2c_master_bus_rm_device(device);
}
#else
static void camera_clear_sc202cs_black_level(void)
{
}
#endif

static esp_err_t camera_ensure_hardware(void)
{
    if (s_hardware_ready) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing camera hardware (PSRAM free: %u bytes)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    esp_err_t err = bsp_i2c_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not initialize the I2C bus: %s", esp_err_to_name(err));
        return err;
    }
    err = bsp_feature_enable(BSP_FEATURE_CAMERA, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not power the camera: %s", esp_err_to_name(err));
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == NULL) {
        ESP_LOGE(TAG, "No I2C bus for the camera");
        return ESP_FAIL;
    }

    /*
     * The display already acquired the shared MIPI DPHY LDO (channel 3), so
     * the camera must not acquire it again.
     */
    const esp_video_init_csi_config_t csi_config = {
        .sccb_config =
            {
                .init_sccb = false,
                .i2c_handle = bus,
                .freq = 400000,
            },
        .reset_pin = BSP_CAMERA_RST,
        .pwdn_pin = GPIO_NUM_NC,
        .dont_init_ldo = true,
    };
    esp_video_init_config_t video_config = {
        .csi = &csi_config,
    };
    err = esp_video_init_with_flags(&video_config, ESP_VIDEO_INIT_FLAGS_ISP |
                                    ESP_VIDEO_INIT_FLAGS_MIPI_CSI);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_video_init_with_flags failed: %s", esp_err_to_name(err));
        return err;
    }

    s_hardware_ready = true;
    ESP_LOGI(TAG, "Camera hardware initialized");
    return ESP_OK;
}

static void camera_log_fourcc(const char *label, uint32_t fourcc)
{
    char text[5] = {
        (char)(fourcc & 0xff),
        (char)((fourcc >> 8) & 0xff),
        (char)((fourcc >> 16) & 0xff),
        (char)((fourcc >> 24) & 0xff),
        '\0',
    };
    ESP_LOGI(TAG, "%s: %s (0x%08" PRIx32 ")", label, text, fourcc);
}

static esp_err_t camera_v4l2_open(camera_v4l2_t *camera)
{
    memset(camera, 0, sizeof(*camera));
    camera->fd = -1;

    int fd = open(BSP_CAMERA_DEVICE, O_RDONLY);
    if (fd < 0) {
        ESP_LOGE(TAG, "Could not open %s: errno=%d (%s)", BSP_CAMERA_DEVICE, errno,
                 strerror(errno));
        return ESP_FAIL;
    }

    struct v4l2_capability capability = {0};
    if (ioctl(fd, VIDIOC_QUERYCAP, &capability) != 0) {
        ESP_LOGE(TAG, "VIDIOC_QUERYCAP failed: errno=%d (%s)", errno, strerror(errno));
        close(fd);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Video device: driver=%s card=%s bus=%s", capability.driver, capability.card,
             capability.bus_info);

    struct v4l2_format format = {0};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_G_FMT, &format) != 0) {
        ESP_LOGE(TAG, "VIDIOC_G_FMT failed: errno=%d (%s)", errno, strerror(errno));
        close(fd);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Driver default format: %" PRIu32 "x%" PRIu32, format.fmt.pix.width,
             format.fmt.pix.height);
    camera_log_fourcc("Driver default pixel format", format.fmt.pix.pixelformat);

    memset(&format, 0, sizeof(format));
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    format.fmt.pix.width = CAMERA_SENSOR_WIDTH;
    format.fmt.pix.height = CAMERA_SENSOR_HEIGHT;
    format.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565;
    format.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(fd, VIDIOC_S_FMT, &format) != 0) {
        ESP_LOGE(TAG, "VIDIOC_S_FMT failed: errno=%d (%s)", errno, strerror(errno));
        close(fd);
        return ESP_FAIL;
    }

    struct v4l2_ext_control control = {0};
    struct v4l2_ext_controls controls = {
        .ctrl_class = V4L2_CID_USER_CLASS,
        .count = 1,
        .controls = &control,
    };
    control.id = V4L2_CID_VFLIP;
    control.value = BSP_CAMERA_VFLIP;
    if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
        ESP_LOGW(TAG, "Could not set vertical flip: errno=%d (%s)", errno, strerror(errno));
    }
    control.id = V4L2_CID_HFLIP;
    control.value = BSP_CAMERA_HFLIP;
    if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
        ESP_LOGW(TAG, "Could not set horizontal flip: errno=%d (%s)", errno, strerror(errno));
    }

    memset(&format, 0, sizeof(format));
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_G_FMT, &format) != 0) {
        ESP_LOGE(TAG, "VIDIOC_G_FMT (final) failed: errno=%d (%s)", errno, strerror(errno));
        close(fd);
        return ESP_FAIL;
    }
    camera_log_fourcc("Capture pixel format", format.fmt.pix.pixelformat);
    if (format.fmt.pix.width != CAMERA_SENSOR_WIDTH ||
        format.fmt.pix.height != CAMERA_SENSOR_HEIGHT) {
        ESP_LOGE(TAG, "Unexpected camera resolution: %" PRIu32 "x%" PRIu32, format.fmt.pix.width,
                 format.fmt.pix.height);
        close(fd);
        return ESP_ERR_INVALID_SIZE;
    }
    if (format.fmt.pix.pixelformat != V4L2_PIX_FMT_RGB565 &&
        format.fmt.pix.pixelformat != V4L2_PIX_FMT_RGB565X) {
        ESP_LOGE(TAG, "Unsupported camera pixel format");
        close(fd);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (format.fmt.pix.bytesperline != 0 &&
        format.fmt.pix.bytesperline != CAMERA_SENSOR_WIDTH * 2u) {
        ESP_LOGE(TAG, "Unexpected camera stride: %" PRIu32, format.fmt.pix.bytesperline);
        close(fd);
        return ESP_ERR_INVALID_SIZE;
    }
    if (format.fmt.pix.sizeimage != 0 && format.fmt.pix.sizeimage < CAMERA_SENSOR_BYTES) {
        ESP_LOGE(TAG, "Camera image buffer is too small: %" PRIu32, format.fmt.pix.sizeimage);
        close(fd);
        return ESP_ERR_INVALID_SIZE;
    }

    struct timeval timeout = {
        .tv_sec = 0,
        .tv_usec = CAMERA_DQBUF_TIMEOUT_US,
    };
    if (ioctl(fd, VIDIOC_S_DQBUF_TIMEOUT, &timeout) != 0) {
        ESP_LOGE(TAG, "Could not set camera dequeue timeout: errno=%d (%s)", errno,
                 strerror(errno));
        close(fd);
        return ESP_FAIL;
    }

    camera->fd = fd;
    camera->width = format.fmt.pix.width;
    camera->height = format.fmt.pix.height;
    camera->pixel_format = format.fmt.pix.pixelformat;
    ESP_LOGI(TAG, "Camera opened: %" PRIu32 "x%" PRIu32 "%s", camera->width, camera->height,
             camera->pixel_format == V4L2_PIX_FMT_RGB565X ? " (swapped bytes)" : "");
    return ESP_OK;
}

static esp_err_t camera_v4l2_start(camera_v4l2_t *camera)
{
    struct v4l2_requestbuffers request = {0};
    request.count = CAMERA_V4L2_BUFFER_COUNT;
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    if (ioctl(camera->fd, VIDIOC_REQBUFS, &request) != 0 || request.count < 2) {
        ESP_LOGE(TAG, "VIDIOC_REQBUFS failed: errno=%d (%s)", errno, strerror(errno));
        return ESP_FAIL;
    }
    camera->buffers_requested = true;
    uint32_t count = request.count;
    if (count > CAMERA_V4L2_BUFFER_COUNT) {
        count = CAMERA_V4L2_BUFFER_COUNT;
    }
    camera->buffer_count = count;

    for (uint32_t i = 0; i < count; ++i) {
        struct v4l2_buffer buffer = {0};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        if (ioctl(camera->fd, VIDIOC_QUERYBUF, &buffer) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QUERYBUF failed: errno=%d (%s)", errno, strerror(errno));
            return ESP_FAIL;
        }
        void *mapped = mmap(NULL, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, camera->fd,
                            buffer.m.offset);
        if (mapped == MAP_FAILED) {
            ESP_LOGE(TAG, "mmap failed: errno=%d (%s)", errno, strerror(errno));
            return ESP_FAIL;
        }
        camera->buffers[i] = mapped;
        camera->lengths[i] = buffer.length;
        if (buffer.length < CAMERA_PHOTO_BYTES) {
            ESP_LOGE(TAG, "Camera buffer %" PRIu32 " is too small: %zu", i, buffer.length);
            return ESP_FAIL;
        }
        if (ioctl(camera->fd, VIDIOC_QBUF, &buffer) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed: errno=%d (%s)", errno, strerror(errno));
            return ESP_FAIL;
        }
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(camera->fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed: errno=%d (%s)", errno, strerror(errno));
        return ESP_FAIL;
    }
    camera->streaming = true;
    ESP_LOGI(TAG, "Camera streaming started with %" PRIu32 " V4L2 buffers", count);
    return ESP_OK;
}

static void camera_v4l2_cleanup(camera_v4l2_t *camera)
{
    if (camera == NULL) {
        return;
    }
    if (camera->streaming) {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ioctl(camera->fd, VIDIOC_STREAMOFF, &type) != 0) {
            ESP_LOGW(TAG, "VIDIOC_STREAMOFF failed: errno=%d (%s)", errno, strerror(errno));
        }
        camera->streaming = false;
    }
    for (uint32_t i = 0; i < camera->buffer_count; ++i) {
        if (camera->buffers[i] != NULL) {
            if (munmap(camera->buffers[i], camera->lengths[i]) != 0) {
                ESP_LOGW(TAG, "munmap failed: errno=%d (%s)", errno, strerror(errno));
            }
            camera->buffers[i] = NULL;
        }
    }
    if (camera->buffers_requested && camera->fd >= 0) {
        struct v4l2_requestbuffers request = {0};
        request.count = 0;
        request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        request.memory = V4L2_MEMORY_MMAP;
        if (ioctl(camera->fd, VIDIOC_REQBUFS, &request) != 0) {
            ESP_LOGW(TAG, "VIDIOC_REQBUFS(0) failed: errno=%d (%s)", errno, strerror(errno));
        }
        camera->buffers_requested = false;
    }
    if (camera->fd >= 0) {
        close(camera->fd);
        camera->fd = -1;
    }
}

static esp_err_t camera_process_frame(ppa_client_handle_t ppa, const camera_v4l2_t *camera,
                                      const uint8_t *input, uint8_t *output, uint32_t out_width,
                                      uint32_t out_height, size_t out_size, bool native_crop)
{
    if (out_width == 0 || out_height == 0 || camera->width == 0 || camera->height == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * A full-resolution 1600x1200 still is saved at full resolution.  The
     * preview uses a centered native crop instead: the PPA scaling factor has
     * only four fractional bits, so scaling the 1600x820 preview crop to
     * 1280x656 (0.8) actually applies 0.75 and leaves the right 80 columns and
     * bottom 41 rows of the buffer unfilled.  A 1:1 crop fills the buffer
     * exactly and keeps the preview crop offsets 16-pixel aligned.
     */
    uint32_t crop_w = camera->width;
    uint32_t crop_h = camera->height;
    uint32_t crop_x = 0;
    uint32_t crop_y = 0;
    if (native_crop) {
        crop_w = out_width < camera->width ? out_width : camera->width;
        crop_h = out_height < camera->height ? out_height : camera->height;
        crop_x = (camera->width - crop_w) / 2;
        crop_y = (camera->height - crop_h) / 2;
        static bool crop_logged;
        if (!crop_logged) {
            crop_logged = true;
            ESP_LOGI(TAG, "Preview native crop %ux%u at (%u,%u)", (unsigned)crop_w,
                     (unsigned)crop_h, (unsigned)crop_x, (unsigned)crop_y);
        }
    } else {
        uint64_t width_scaled = (uint64_t)out_width * camera->height;
        uint64_t height_scaled = (uint64_t)out_height * camera->width;
        if (width_scaled < height_scaled) {
            crop_w = (uint32_t)(((uint64_t)camera->height * out_width) / out_height);
            if (crop_w == 0 || crop_w > camera->width) {
                crop_w = camera->width;
            }
            crop_x = (camera->width - crop_w) / 2;
        } else if (width_scaled > height_scaled) {
            crop_h = (uint32_t)(((uint64_t)camera->width * out_height) / out_width);
            if (crop_h == 0 || crop_h > camera->height) {
                crop_h = camera->height;
            }
            crop_y = (camera->height - crop_h) / 2;
        }
    }

    ppa_srm_oper_config_t config = {
        .in =
            {
                .buffer = input,
                .pic_w = camera->width,
                .pic_h = camera->height,
                .block_w = crop_w,
                .block_h = crop_h,
                .block_offset_x = crop_x,
                .block_offset_y = crop_y,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
                .yuv_range = PPA_COLOR_RANGE_FULL,
                .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
            },
        .out =
            {
                .buffer = output,
                .buffer_size = (uint32_t)out_size,
                .pic_w = out_width,
                .pic_h = out_height,
                .block_offset_x = 0,
                .block_offset_y = 0,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
                .yuv_range = PPA_COLOR_RANGE_FULL,
                .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
        },
        .rotation_angle = camera_rotation_angle(),
        .scale_x = (float)out_width / (float)crop_w,
        .scale_y = (float)out_height / (float)crop_h,
        .mirror_x = false,
        .mirror_y = false,
        .rgb_swap = false,
        .byte_swap = camera->pixel_format == V4L2_PIX_FMT_RGB565X,
        .alpha_update_mode = PPA_ALPHA_NO_CHANGE,
        .alpha_fix_val = 0,
        .mode = PPA_TRANS_MODE_BLOCKING,
        .user_data = NULL,
    };
    return ppa_do_scale_rotate_mirror(ppa, &config);
}

static void camera_produce_preview(const camera_v4l2_t *camera, ppa_client_handle_t ppa,
                                   uint8_t *const preview[], const uint8_t *input)
{
    int index = -1;
    camera_lock();
    for (int i = 0; i < CAMERA_PREVIEW_BUFFER_COUNT; ++i) {
        if (i != s_preview_ready && i != s_preview_pending && i != s_preview_displayed) {
            index = i;
            break;
        }
    }
    camera_unlock();
    if (index < 0) {
        return;
    }

    esp_err_t err = camera_process_frame(
        ppa, camera, input, preview[index], CAMERA_PREVIEW_WIDTH, CAMERA_PREVIEW_HEIGHT,
        camera_frame_storage_size(CAMERA_PREVIEW_BYTES), true);
    if (err != ESP_OK) {
        static uint32_t failures;
        failures++;
        if (failures == 1 || (failures % 30u) == 0) {
            ESP_LOGW(TAG, "Preview PPA failed: %s", esp_err_to_name(err));
        }
        return;
    }

    camera_lock();
    s_preview_ready = index;
    s_preview_sequence++;
    camera_unlock();
}

static bool camera_make_photo_directory(void)
{
    struct stat info;
    if (stat(CAMERA_PHOTO_DIR, &info) == 0) {
        return S_ISDIR(info.st_mode);
    }
    if (mkdir(CAMERA_PHOTO_DIR, 0777) == 0) {
        return true;
    }
    ESP_LOGE(TAG, "Could not create %s: errno=%d (%s)", CAMERA_PHOTO_DIR, errno, strerror(errno));
    return false;
}

static bool camera_make_photo_path(char *name, size_t name_size, char *path, size_t path_size)
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (attempt == 0) {
            snprintf(name, name_size, "IMG_%04d%02d%02d_%02d%02d%02d.jpg", local.tm_year + 1900,
                     local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
        } else {
            snprintf(name, name_size, "IMG_%04d%02d%02d_%02d%02d%02d_%d.jpg",
                     local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour,
                     local.tm_min, local.tm_sec, attempt);
        }
        if (snprintf(path, path_size, "%s/%s", CAMERA_PHOTO_DIR, name) >= (int)path_size) {
            return false;
        }
        struct stat info;
        if (stat(path, &info) != 0) {
            return true;
        }
    }
    ESP_LOGE(TAG, "Could not find a free photo file name");
    return false;
}

static void camera_convert_to_bgr888(const uint8_t *rgb565, uint8_t *bgr888)
{
    const uint16_t *source = (const uint16_t *)rgb565;
    const size_t pixels = (size_t)CAMERA_PHOTO_WIDTH * CAMERA_PHOTO_HEIGHT;
    for (size_t i = 0; i < pixels; ++i) {
        uint16_t pixel = source[i];
        uint8_t r5 = (uint8_t)((pixel >> 11) & 0x1f);
        uint8_t g6 = (uint8_t)((pixel >> 5) & 0x3f);
        uint8_t b5 = (uint8_t)(pixel & 0x1f);
        bgr888[i * 3] = (uint8_t)((b5 << 3) | (b5 >> 2));
        bgr888[i * 3 + 1] = (uint8_t)((g6 << 2) | (g6 >> 4));
        bgr888[i * 3 + 2] = (uint8_t)((r5 << 3) | (r5 >> 2));
    }
}

static bool camera_save_jpeg_bgr888(const uint8_t *bgr888, const char *path)
{
    jpeg_encode_memory_alloc_cfg_t output_memory = {
        .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER,
    };
    size_t allocated_output = 0;
    uint8_t *output =
        jpeg_alloc_encoder_mem(CAMERA_JPEG_OUTPUT_SIZE, &output_memory, &allocated_output);
    if (output == NULL) {
        ESP_LOGE(TAG, "Could not allocate the JPEG output buffer");
        return false;
    }

    jpeg_encoder_handle_t encoder = NULL;
    jpeg_encode_engine_cfg_t engine = {
        .timeout_ms = 5000,
    };
    esp_err_t err = jpeg_new_encoder_engine(&engine, &encoder);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "JPEG encoder init failed: %s", esp_err_to_name(err));
        free(output);
        return false;
    }

    jpeg_encode_cfg_t config = {
        .height = CAMERA_PHOTO_HEIGHT,
        .width = CAMERA_PHOTO_WIDTH,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB888,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = CAMERA_JPEG_QUALITY,
        .pixel_reverse = false,
    };
    uint32_t encoded_size = 0;
    err = jpeg_encoder_process(encoder, &config, bgr888, (uint32_t)CAMERA_PHOTO_BGR_BYTES, output,
                               (uint32_t)allocated_output, &encoded_size);
    jpeg_del_encoder_engine(encoder);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "JPEG encode failed: %s", esp_err_to_name(err));
        free(output);
        return false;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not open %s: errno=%d (%s)", path, errno, strerror(errno));
        free(output);
        return false;
    }
    bool ok = fwrite(output, 1, encoded_size, file) == encoded_size;
    if (fclose(file) != 0) {
        ok = false;
    }
    free(output);
    return ok;
}

static bool camera_take_photo(const camera_v4l2_t *camera, ppa_client_handle_t ppa,
                              const uint8_t *input, char *name, size_t name_size)
{
    if (s_stop_requested) {
        return false;
    }
    if (!storage_sd_mounted()) {
        ESP_LOGW(TAG, "No TF card for photo capture");
        return false;
    }
    if (!camera_make_photo_directory()) {
        return false;
    }
    char path[160];
    if (!camera_make_photo_path(name, name_size, path, sizeof(path))) {
        return false;
    }
    uint8_t *photo = camera_alloc_frame(CAMERA_PHOTO_BYTES);
    if (photo == NULL) {
        ESP_LOGE(TAG, "Could not allocate the photo buffer");
        return false;
    }
    esp_err_t err = ESP_OK;
    if (!s_orientation_flipped && camera->width == CAMERA_SENSOR_WIDTH &&
        camera->height == CAMERA_SENSOR_HEIGHT) {
        /*
         * A full-resolution still is a 1:1 copy of the RGB565 sensor frame.
         * Copying it directly avoids a large PPA operation that can disturb
         * the live preview path on this P4 revision.
         */
        memcpy(photo, input, CAMERA_PHOTO_BYTES);
    } else {
        err = camera_process_frame(ppa, camera, input, photo, CAMERA_PHOTO_WIDTH,
                                   CAMERA_PHOTO_HEIGHT,
                                   camera_frame_storage_size(CAMERA_PHOTO_BYTES), false);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Photo PPA failed: %s", esp_err_to_name(err));
        heap_caps_free(photo);
        return false;
    }
    if (s_stop_requested) {
        heap_caps_free(photo);
        return false;
    }
    jpeg_encode_memory_alloc_cfg_t input_memory = {
        .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER,
    };
    size_t allocated_input = 0;
    uint8_t *bgr888 =
        jpeg_alloc_encoder_mem(CAMERA_PHOTO_BGR_BYTES, &input_memory, &allocated_input);
    (void)allocated_input;
    if (bgr888 == NULL) {
        ESP_LOGE(TAG, "Could not allocate the JPEG input buffer");
        heap_caps_free(photo);
        return false;
    }
    camera_convert_to_bgr888(photo, bgr888);
    heap_caps_free(photo);
    if (s_stop_requested) {
        free(bgr888);
        return false;
    }
    bool ok = camera_save_jpeg_bgr888(bgr888, path);
    free(bgr888);
    if (ok) {
        ESP_LOGI(TAG, "Photo saved: %s", path);
    } else {
        ESP_LOGE(TAG, "Could not save photo: %s", path);
    }
    return ok;
}

static void camera_task(void *arg)
{
    (void)arg;

    camera_v4l2_t camera = {
        .fd = -1,
    };
    ppa_client_handle_t ppa = NULL;
    uint8_t *preview[CAMERA_PREVIEW_BUFFER_COUNT] = {0};
    bool failed = false;
    uint32_t invalid_frames = 0;
    bool first_frame_logged = false;

    esp_err_t err = camera_init_alignment();
    if (err != ESP_OK) {
        failed = true;
        goto done;
    }
    err = camera_ensure_hardware();
    if (err != ESP_OK) {
        failed = true;
        goto done;
    }
    err = camera_v4l2_open(&camera);
    if (err != ESP_OK) {
        failed = true;
        goto done;
    }
    err = camera_v4l2_start(&camera);
    if (err != ESP_OK) {
        failed = true;
        goto done;
    }
    camera_clear_sc202cs_black_level();

    for (int i = 0; i < CAMERA_PREVIEW_BUFFER_COUNT; ++i) {
        preview[i] = camera_alloc_frame(CAMERA_PREVIEW_BYTES);
        if (preview[i] == NULL) {
            ESP_LOGE(TAG, "Could not allocate preview buffer %d", i);
            failed = true;
            goto done;
        }
    }
    camera_lock();
    for (int i = 0; i < CAMERA_PREVIEW_BUFFER_COUNT; ++i) {
        s_preview_buf[i] = preview[i];
    }
    camera_unlock();

    ppa_client_config_t ppa_config = {
        .oper_type = PPA_OPERATION_SRM,
    };
    err = ppa_register_client(&ppa_config, &ppa);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not register the PPA client: %s", esp_err_to_name(err));
        ppa = NULL;
        failed = true;
        goto done;
    }

    camera_set_state(CAMERA_SERVICE_STATE_RUNNING);
    ESP_LOGI(TAG, "Camera running (preview %dx%d, photo %dx%d, rotation %d)",
             CAMERA_PREVIEW_WIDTH, CAMERA_PREVIEW_HEIGHT, CAMERA_PHOTO_WIDTH,
             CAMERA_PHOTO_HEIGHT, s_orientation_flipped ? 180 : 0);

    while (!s_stop_requested) {
        struct v4l2_buffer buffer = {0};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        if (ioctl(camera.fd, VIDIOC_DQBUF, &buffer) != 0) {
            int error = errno;
            if (error == EAGAIN || error == ETIMEDOUT || error == EINTR) {
                continue;
            }
            ESP_LOGE(TAG, "VIDIOC_DQBUF failed: errno=%d (%s)", error, strerror(error));
            failed = true;
            break;
        }
        if (buffer.index >= camera.buffer_count || camera.buffers[buffer.index] == NULL) {
            ESP_LOGE(TAG, "Driver returned invalid buffer index %" PRIu32, buffer.index);
            failed = true;
            break;
        }

        bool frame_valid = (buffer.flags & V4L2_BUF_FLAG_ERROR) == 0 &&
                           camera.lengths[buffer.index] >= CAMERA_PHOTO_BYTES &&
                           (buffer.bytesused == 0 || buffer.bytesused >= CAMERA_PHOTO_BYTES);
        if (!frame_valid) {
            invalid_frames++;
            if (invalid_frames == 1 || (invalid_frames % 30u) == 0) {
                ESP_LOGW(TAG,
                         "Dropping invalid camera frame %" PRIu32 " (flags=0x%08" PRIx32
                         ", bytesused=%" PRIu32 ")",
                         invalid_frames, buffer.flags, buffer.bytesused);
            }
            if (ioctl(camera.fd, VIDIOC_QBUF, &buffer) != 0) {
                ESP_LOGE(TAG, "VIDIOC_QBUF failed: errno=%d (%s)", errno, strerror(errno));
                failed = true;
                break;
            }
            continue;
        }

        if (!first_frame_logged) {
            first_frame_logged = true;
            ESP_LOGI(TAG, "First camera frame received");
        }

        bool capture = false;
        bool preview_paused = false;
        camera_lock();
        if (s_capture_pending && !s_capture_busy) {
            s_capture_pending = false;
            s_capture_busy = true;
            capture = true;
        }
        preview_paused = s_preview_paused;
        camera_unlock();

        if (capture) {
            char name[128] = {0};
            bool ok =
                camera_take_photo(&camera, ppa, camera.buffers[buffer.index], name, sizeof(name));
            camera_lock();
            s_capture_busy = false;
            s_capture_result_ok = ok;
            if (ok) {
                snprintf(s_capture_result_name, sizeof(s_capture_result_name), "%s", name);
            } else {
                s_capture_result_name[0] = '\0';
            }
            s_capture_result_ready = true;
            camera_unlock();
        } else if (!preview_paused) {
            camera_produce_preview(&camera, ppa, preview, camera.buffers[buffer.index]);
        }

        if (ioctl(camera.fd, VIDIOC_QBUF, &buffer) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed: errno=%d (%s)", errno, strerror(errno));
            failed = true;
            break;
        }
    }

done:
    if (ppa != NULL) {
        ppa_unregister_client(ppa);
        ppa = NULL;
    }
    camera_v4l2_cleanup(&camera);

    if (failed) {
        camera_lock();
        s_state = CAMERA_SERVICE_STATE_FAILED;
        s_capture_pending = false;
        s_capture_busy = false;
        camera_unlock();
        while (!s_stop_requested) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

    camera_lock();
    for (int i = 0; i < CAMERA_PREVIEW_BUFFER_COUNT; ++i) {
        s_preview_buf[i] = NULL;
    }
    s_preview_ready = -1;
    s_preview_pending = -1;
    s_preview_displayed = -1;
    s_capture_pending = false;
    s_capture_busy = false;
    camera_unlock();

    for (int i = 0; i < CAMERA_PREVIEW_BUFFER_COUNT; ++i) {
        if (preview[i] != NULL) {
            heap_caps_free(preview[i]);
        }
    }

    camera_set_state(CAMERA_SERVICE_STATE_IDLE);
    xSemaphoreGive(s_exit_sem);
    vTaskDelete(NULL);
}

esp_err_t camera_service_start(void)
{
    if (!camera_sync_init()) {
        return ESP_ERR_NO_MEM;
    }

    camera_lock();
    if (s_state != CAMERA_SERVICE_STATE_IDLE) {
        camera_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    s_stop_requested = false;
    s_capture_pending = false;
    s_capture_busy = false;
    s_capture_result_ready = false;
    s_capture_result_ok = false;
    s_capture_result_name[0] = '\0';
    s_preview_ready = -1;
    s_preview_pending = -1;
    s_preview_displayed = -1;
    s_preview_sequence = 0;
    s_preview_paused = false;
    for (int i = 0; i < CAMERA_PREVIEW_BUFFER_COUNT; ++i) {
        s_preview_buf[i] = NULL;
    }
    s_task = NULL;
    s_state = CAMERA_SERVICE_STATE_STARTING;
    camera_unlock();

    (void)xSemaphoreTake(s_exit_sem, 0);
    BaseType_t created = xTaskCreatePinnedToCore(camera_task, "camera", CAMERA_TASK_STACK_SIZE, NULL,
                                                 CAMERA_TASK_PRIORITY, &s_task, CAMERA_TASK_CORE);
    if (created != pdPASS) {
        ESP_LOGE(TAG, "Could not create the camera task");
        camera_set_state(CAMERA_SERVICE_STATE_FAILED);
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void camera_service_stop(void)
{
    if (s_lock == NULL) {
        return;
    }

    camera_lock();
    bool task_present = s_task != NULL;
    if (task_present) {
        s_stop_requested = true;
    }
    camera_unlock();
    if (!task_present) {
        camera_lock();
        s_state = CAMERA_SERVICE_STATE_IDLE;
        s_capture_pending = false;
        s_capture_busy = false;
        camera_unlock();
        return;
    }

    (void)xSemaphoreTake(s_exit_sem, portMAX_DELAY);

    camera_lock();
    s_task = NULL;
    s_stop_requested = false;
    s_state = CAMERA_SERVICE_STATE_IDLE;
    s_capture_pending = false;
    s_capture_busy = false;
    s_preview_paused = false;
    camera_unlock();
}

camera_service_state_t camera_service_state(void)
{
    if (s_lock == NULL) {
        return CAMERA_SERVICE_STATE_IDLE;
    }
    camera_lock();
    camera_service_state_t state = s_state;
    camera_unlock();
    return state;
}

void camera_service_set_orientation_flipped(bool flipped)
{
    s_orientation_flipped = flipped;
}

bool camera_service_preview_acquire(const uint8_t **pixels, uint32_t *sequence)
{
    if (s_lock == NULL || pixels == NULL || sequence == NULL) {
        return false;
    }
    bool acquired = false;
    camera_lock();
    if (s_preview_ready >= 0) {
        int index = s_preview_ready;
        s_preview_ready = -1;
        s_preview_pending = index;
        *pixels = s_preview_buf[index];
        *sequence = s_preview_sequence;
        acquired = *pixels != NULL;
        if (!acquired) {
            s_preview_pending = -1;
        }
    }
    camera_unlock();
    return acquired;
}

void camera_service_preview_commit(void)
{
    if (s_lock == NULL) {
        return;
    }
    camera_lock();
    if (s_preview_pending >= 0) {
        s_preview_displayed = s_preview_pending;
        s_preview_pending = -1;
    }
    camera_unlock();
}

void camera_service_set_preview_paused(bool paused)
{
    if (s_lock == NULL) {
        return;
    }
    camera_lock();
    s_preview_paused = paused;
    camera_unlock();
}

bool camera_service_capture(void)
{
    if (s_lock == NULL || !storage_sd_mounted()) {
        return false;
    }
    bool accepted = false;
    camera_lock();
    if (s_state == CAMERA_SERVICE_STATE_RUNNING && !s_capture_pending && !s_capture_busy) {
        s_capture_pending = true;
        accepted = true;
    }
    camera_unlock();
    return accepted;
}

bool camera_service_capture_busy(void)
{
    if (s_lock == NULL) {
        return false;
    }
    camera_lock();
    bool busy = s_capture_pending || s_capture_busy;
    camera_unlock();
    return busy;
}

bool camera_service_take_capture_result(bool *ok, char *name, size_t name_size)
{
    if (s_lock == NULL || ok == NULL || name == NULL || name_size == 0) {
        return false;
    }
    bool available = false;
    camera_lock();
    if (s_capture_result_ready) {
        s_capture_result_ready = false;
        *ok = s_capture_result_ok;
        snprintf(name, name_size, "%s", s_capture_result_name);
        available = true;
    }
    camera_unlock();
    return available;
}
