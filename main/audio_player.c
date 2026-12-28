#include "audio_player.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "app_settings.h"
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#define AUDIO_PATH_MAX 512
#define AUDIO_MAX_FILE_SIZE (16u * 1024u * 1024u)
#define AUDIO_TASK_STACK (40 * 1024)
#define AUDIO_QUEUE_LENGTH 6
#define AUDIO_TONE_RATE 16000

typedef enum {
    AUDIO_CMD_PLAY_FILE = 0,
    AUDIO_CMD_PLAY_TONE,
    AUDIO_CMD_PLAY_ALARM,
    AUDIO_CMD_STOP,
    AUDIO_CMD_PAUSE,
    AUDIO_CMD_RESUME,
} audio_command_type_t;

typedef struct {
    audio_command_type_t type;
    char path[AUDIO_PATH_MAX];
    uint32_t tone_hz;
    uint32_t tone_duration_ms;
    bool tone_loop;
} audio_command_t;

typedef enum {
    PLAYBACK_DONE = 0,
    PLAYBACK_STOPPED,
    PLAYBACK_ERROR,
    PLAYBACK_SWITCHED,
} playback_result_t;

typedef struct {
    uint16_t format;
    uint16_t channels;
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;
    uint32_t data_offset;
    uint32_t data_size;
} wav_info_t;

static const char *TAG = "audio_player";

static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_codec_lock;
static esp_codec_dev_handle_t s_codec;
static volatile audio_player_state_t s_state = AUDIO_STATE_IDLE;
static volatile uint32_t s_position_ms;
static volatile uint32_t s_duration_ms;
static char s_error[96];
static uint8_t s_volume = 70;
static bool s_initialized;

static void *audio_alloc(size_t bytes)
{
    void *buffer = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buffer == NULL) {
        buffer = malloc(bytes);
    }
    return buffer;
}

static void set_error(const char *message)
{
    snprintf(s_error, sizeof(s_error), "%s", message);
}

static bool ensure_codec(void)
{
    if (s_codec != NULL) {
        return true;
    }
    s_codec = bsp_audio_codec_speaker_init();
    if (s_codec == NULL) {
        set_error("Audio device is not available");
        return false;
    }
    esp_codec_dev_set_out_vol(s_codec, s_volume);
    return true;
}

static bool codec_open(uint32_t sample_rate, uint8_t channels)
{
    xSemaphoreTake(s_codec_lock, portMAX_DELAY);
    bool ok = ensure_codec();
    if (ok) {
        esp_codec_dev_sample_info_t info = {
            .bits_per_sample = 16,
            .channel = channels,
            .sample_rate = sample_rate,
        };
        ok = esp_codec_dev_open(s_codec, &info) == ESP_OK;
        if (!ok) {
            set_error("Could not open the audio output");
        }
    }
    xSemaphoreGive(s_codec_lock);
    return ok;
}

static void codec_close(void)
{
    xSemaphoreTake(s_codec_lock, portMAX_DELAY);
    if (s_codec != NULL) {
        esp_codec_dev_close(s_codec);
    }
    xSemaphoreGive(s_codec_lock);
}

static bool codec_write(const void *data, size_t bytes)
{
    xSemaphoreTake(s_codec_lock, portMAX_DELAY);
    bool ok = s_codec != NULL && esp_codec_dev_write(s_codec, (void *)data, (int)bytes) == ESP_OK;
    xSemaphoreGive(s_codec_lock);
    if (!ok) {
        set_error("Audio output failed");
    }
    return ok;
}

static playback_result_t poll_commands(audio_command_t *next, bool *paused, bool block)
{
    for (;;) {
        if (s_queue == NULL) {
            return PLAYBACK_DONE;
        }
        audio_command_t command;
        TickType_t wait = block ? portMAX_DELAY : 0;
        if (xQueueReceive(s_queue, &command, wait) != pdTRUE) {
            return PLAYBACK_DONE;
        }
        switch (command.type) {
        case AUDIO_CMD_PLAY_FILE:
        case AUDIO_CMD_PLAY_TONE:
        case AUDIO_CMD_PLAY_ALARM:
            *next = command;
            return PLAYBACK_SWITCHED;
        case AUDIO_CMD_STOP:
            return PLAYBACK_STOPPED;
        case AUDIO_CMD_PAUSE:
            *paused = true;
            s_state = AUDIO_STATE_PAUSED;
            break;
        case AUDIO_CMD_RESUME:
            *paused = false;
            s_state = AUDIO_STATE_PLAYING;
            break;
        default:
            break;
        }
        block = false;
    }
}

static bool submit_command(const audio_command_t *command)
{
    if (!audio_player_init() || s_queue == NULL) {
        return false;
    }
    return xQueueSend(s_queue, command, 0) == pdTRUE;
}

static playback_result_t read_wav_header(FILE *file, wav_info_t *info)
{
    uint8_t header[12];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVE", 4) != 0) {
        set_error("Not a WAV file");
        return PLAYBACK_ERROR;
    }

    bool have_format = false;
    bool have_data = false;
    while (!have_data) {
        uint8_t chunk[8];
        if (fread(chunk, 1, sizeof(chunk), file) != sizeof(chunk)) {
            set_error("WAV data chunk is missing");
            return PLAYBACK_ERROR;
        }
        uint32_t size = (uint32_t)chunk[4] | ((uint32_t)chunk[5] << 8) |
                        ((uint32_t)chunk[6] << 16) | ((uint32_t)chunk[7] << 24);
        if (memcmp(chunk, "fmt ", 4) == 0) {
            uint8_t format[16];
            if (size < sizeof(format) || fread(format, 1, sizeof(format), file) != sizeof(format)) {
                set_error("Invalid WAV format chunk");
                return PLAYBACK_ERROR;
            }
            info->format = (uint16_t)(format[0] | (format[1] << 8));
            info->channels = (uint16_t)(format[2] | (format[3] << 8));
            info->sample_rate = (uint32_t)format[4] | ((uint32_t)format[5] << 8) |
                                ((uint32_t)format[6] << 16) | ((uint32_t)format[7] << 24);
            info->byte_rate = (uint32_t)format[8] | ((uint32_t)format[9] << 8) |
                              ((uint32_t)format[10] << 16) | ((uint32_t)format[11] << 24);
            info->block_align = (uint16_t)(format[12] | (format[13] << 8));
            info->bits_per_sample = (uint16_t)(format[14] | (format[15] << 8));
            have_format = true;
            uint32_t remaining = size - sizeof(format);
            if (remaining > 0 && fseek(file, (long)remaining, SEEK_CUR) != 0) {
                set_error("Could not read WAV format chunk");
                return PLAYBACK_ERROR;
            }
        } else if (memcmp(chunk, "data", 4) == 0) {
            if (!have_format) {
                set_error("WAV data found before format");
                return PLAYBACK_ERROR;
            }
            long offset = ftell(file);
            if (offset < 0) {
                set_error("Could not read WAV data");
                return PLAYBACK_ERROR;
            }
            info->data_offset = (uint32_t)offset;
            info->data_size = size;
            have_data = true;
        } else {
            long skip = (long)size + (long)(size & 1u);
            if (fseek(file, skip, SEEK_CUR) != 0) {
                set_error("Could not read WAV chunks");
                return PLAYBACK_ERROR;
            }
        }
    }

    if (info->format != 1 || info->bits_per_sample != 16 ||
        (info->channels != 1 && info->channels != 2) ||
        info->sample_rate == 0 || info->block_align != (uint16_t)(info->channels * 2u)) {
        set_error("Unsupported WAV format");
        return PLAYBACK_ERROR;
    }
    return PLAYBACK_DONE;
}

static playback_result_t play_wav_file(FILE *file, const wav_info_t *info, audio_command_t *next)
{
    fseek(file, 0, SEEK_END);
    long file_end = ftell(file);
    if (file_end <= 0 || (uint32_t)file_end < info->data_offset) {
        set_error("Could not read WAV data");
        return PLAYBACK_ERROR;
    }
    uint32_t available = (uint32_t)file_end - info->data_offset;
    uint32_t data_size = info->data_size;
    if (data_size == 0 || data_size > available) {
        data_size = available;
    }
    if (fseek(file, (long)info->data_offset, SEEK_SET) != 0) {
        set_error("Could not read WAV data");
        return PLAYBACK_ERROR;
    }

    if (!codec_open(info->sample_rate, (uint8_t)info->channels)) {
        return PLAYBACK_ERROR;
    }
    s_duration_ms = (uint32_t)(((uint64_t)data_size * 1000u) /
                               ((uint64_t)info->sample_rate * info->block_align));

    uint8_t buffer[4096];
    uint32_t remaining = data_size;
    bool paused = false;
    playback_result_t result = PLAYBACK_DONE;
    while (remaining > 0) {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
            break;
        }
        while (paused) {
            polled = poll_commands(next, &paused, true);
            if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
                result = polled;
                goto done;
            }
        }
        size_t request = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        size_t bytes = fread(buffer, 1, request, file);
        if (bytes == 0) {
            break;
        }
        bytes -= bytes % info->block_align;
        if (bytes == 0) {
            break;
        }
        if (!codec_write(buffer, bytes)) {
            result = PLAYBACK_ERROR;
            break;
        }
        remaining -= (uint32_t)bytes;
        s_position_ms = (uint32_t)(((uint64_t)(data_size - remaining) * 1000u) /
                                   ((uint64_t)info->sample_rate * info->block_align));
    }
    if (result == PLAYBACK_DONE) {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
        }
    }

done:
    codec_close();
    return result;
}

static playback_result_t play_wav(const char *path, audio_command_t *next)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        set_error("Could not open audio file");
        return PLAYBACK_ERROR;
    }
    wav_info_t info = {0};
    playback_result_t result = read_wav_header(file, &info);
    if (result == PLAYBACK_DONE) {
        result = play_wav_file(file, &info, next);
    }
    fclose(file);
    return result;
}

static playback_result_t play_mp3(const char *path, audio_command_t *next)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        set_error("Could not open audio file");
        return PLAYBACK_ERROR;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        set_error("Could not read audio file");
        return PLAYBACK_ERROR;
    }
    long length = ftell(file);
    if (length <= 0 || (uint32_t)length > AUDIO_MAX_FILE_SIZE) {
        fclose(file);
        set_error("MP3 file is too large");
        return PLAYBACK_ERROR;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        set_error("Could not read audio file");
        return PLAYBACK_ERROR;
    }

    mp3dec_t *decoder = (mp3dec_t *)audio_alloc(sizeof(mp3dec_t));
    mp3d_sample_t *pcm = (mp3d_sample_t *)audio_alloc(MINIMP3_MAX_SAMPLES_PER_FRAME *
                                                      sizeof(mp3d_sample_t));
    uint8_t *data = (uint8_t *)audio_alloc((size_t)length);
    if (decoder == NULL || pcm == NULL || data == NULL) {
        free(decoder);
        free(pcm);
        free(data);
        fclose(file);
        set_error("Not enough memory for MP3 playback");
        return PLAYBACK_ERROR;
    }
    size_t read = fread(data, 1, (size_t)length, file);
    fclose(file);
    if (read != (size_t)length) {
        free(decoder);
        free(pcm);
        free(data);
        set_error("Could not read audio file");
        return PLAYBACK_ERROR;
    }

    mp3dec_init(decoder);
    bool paused = false;
    bool codec_is_open = false;
    size_t offset = 0;
    playback_result_t result = PLAYBACK_DONE;
    int sample_rate = 0;
    int channels = 0;
    bool got_frame = false;

    while (offset < read) {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
            goto done;
        }
        while (paused) {
            polled = poll_commands(next, &paused, true);
            if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
                result = polled;
                goto done;
            }
        }
        if (offset + 4 > read) {
            break;
        }
        mp3dec_frame_info_t frame;
        int samples = mp3dec_decode_frame(decoder, data + offset, (int)(read - offset), pcm, &frame);
        if (frame.frame_bytes <= 0) {
            break;
        }
        offset += (size_t)frame.frame_bytes;
        if (!got_frame && samples > 0) {
            sample_rate = frame.hz;
            channels = frame.channels;
            if (sample_rate <= 0 || (channels != 1 && channels != 2) ||
                !codec_open((uint32_t)sample_rate, (uint8_t)channels)) {
                if (s_error[0] == '\0') {
                    set_error("Unsupported MP3 format");
                }
                result = PLAYBACK_ERROR;
                goto done;
            }
            codec_is_open = true;
            got_frame = true;
            if (frame.bitrate_kbps > 0) {
                s_duration_ms = (uint32_t)(((uint64_t)read * 8u) /
                                           (uint64_t)frame.bitrate_kbps);
            }
        }
        if (samples > 0 && codec_is_open) {
            size_t bytes = (size_t)samples * (size_t)channels * sizeof(mp3d_sample_t);
            if (!codec_write(pcm, bytes)) {
                result = PLAYBACK_ERROR;
                goto done;
            }
            s_position_ms += (uint32_t)(((uint64_t)samples * 1000u) /
                                        (uint64_t)sample_rate);
        }
    }
    if (!got_frame) {
        set_error("Unsupported MP3 file");
        result = PLAYBACK_ERROR;
    } else {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
        }
    }

done:
    if (codec_is_open) {
        codec_close();
    }
    free(decoder);
    free(pcm);
    free(data);
    return result;
}

static playback_result_t play_tone(const audio_command_t *command, audio_command_t *next)
{
    if (command->tone_hz == 0 || !codec_open(AUDIO_TONE_RATE, 1)) {
        if (command->tone_hz == 0) {
            set_error("Invalid tone");
        }
        return PLAYBACK_ERROR;
    }
    s_duration_ms = command->tone_duration_ms;

    int16_t buffer[512];
    bool paused = false;
    uint32_t elapsed_ms = 0;
    float phase = 0.0f;
    float step = 2.0f * 3.14159265358979323846f * (float)command->tone_hz /
                 (float)AUDIO_TONE_RATE;
    playback_result_t result = PLAYBACK_DONE;
    for (;;) {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
            break;
        }
        while (paused) {
            polled = poll_commands(next, &paused, true);
            if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
                result = polled;
                goto done;
            }
        }
        for (size_t i = 0; i < sizeof(buffer) / sizeof(buffer[0]); ++i) {
            buffer[i] = (int16_t)(sinf(phase) * 5000.0f);
            phase += step;
            if (phase >= 2.0f * 3.14159265358979323846f) {
                phase -= 2.0f * 3.14159265358979323846f;
            }
        }
        if (!codec_write(buffer, sizeof(buffer))) {
            result = PLAYBACK_ERROR;
            break;
        }
        elapsed_ms += (uint32_t)((sizeof(buffer) / sizeof(buffer[0])) * 1000u /
                                 AUDIO_TONE_RATE);
        s_position_ms = elapsed_ms;
        if (command->tone_duration_ms > 0 && elapsed_ms >= command->tone_duration_ms) {
            if (command->tone_loop) {
                elapsed_ms = 0;
                s_position_ms = 0;
                phase = 0.0f;
            } else {
                break;
            }
        }
    }
    if (result == PLAYBACK_DONE) {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
        }
    }

done:
    codec_close();
    return result;
}

typedef struct {
    uint16_t hz;
    uint16_t ms;
} alarm_segment_t;

/* Two-tone beeps with short gaps, followed by a pause, repeated. */
static const alarm_segment_t s_alarm_pattern[] = {
    {880, 90},  {0, 60},
    {1175, 90}, {0, 60},
    {880, 90},  {0, 60},
    {1175, 90}, {0, 60},
    {880, 90},  {0, 60},
    {1175, 90}, {0, 60},
    {880, 90},  {0, 60},
    {1175, 90}, {0, 60},
    {0, 900},
};

static playback_result_t play_alarm(const audio_command_t *command, audio_command_t *next)
{
    if (!codec_open(AUDIO_TONE_RATE, 1)) {
        return PLAYBACK_ERROR;
    }
    s_duration_ms = command->tone_duration_ms;

    enum { ALARM_SAMPLES = 512 };
    int16_t buffer[ALARM_SAMPLES];
    bool paused = false;
    playback_result_t result = PLAYBACK_DONE;
    uint32_t elapsed_ms = 0;
    size_t segment = 0;
    uint32_t segment_length = 0;
    uint32_t segment_remaining = 0;
    uint32_t segment_position = 0;
    float phase = 0.0f;
    float step = 0.0f;
    bool silent = true;
    uint32_t fade = 0;
    const size_t pattern_count = sizeof(s_alarm_pattern) / sizeof(s_alarm_pattern[0]);

    for (;;) {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
            break;
        }
        while (paused) {
            polled = poll_commands(next, &paused, true);
            if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
                result = polled;
                goto done;
            }
        }
        for (size_t i = 0; i < ALARM_SAMPLES; ++i) {
            if (segment_remaining == 0) {
                const alarm_segment_t *seg = &s_alarm_pattern[segment];
                segment = (segment + 1) % pattern_count;
                segment_length = ((uint32_t)seg->ms * AUDIO_TONE_RATE + 500u) / 1000u;
                segment_remaining = segment_length;
                segment_position = 0;
                silent = seg->hz == 0;
                step = silent ? 0.0f
                              : 2.0f * 3.14159265358979323846f * (float)seg->hz /
                                    (float)AUDIO_TONE_RATE;
                phase = 0.0f;
                fade = segment_length / 4;
                uint32_t max_fade = AUDIO_TONE_RATE / 125u; /* 8 ms */
                if (fade > max_fade) {
                    fade = max_fade;
                }
            }
            float sample = 0.0f;
            if (!silent) {
                float amplitude = 1.0f;
                if (fade > 0) {
                    if (segment_position < fade) {
                        amplitude = (float)segment_position / (float)fade;
                    } else if (segment_remaining <= fade) {
                        amplitude = (float)segment_remaining / (float)fade;
                    }
                }
                sample = sinf(phase) * 5000.0f * amplitude;
                phase += step;
                if (phase >= 2.0f * 3.14159265358979323846f) {
                    phase -= 2.0f * 3.14159265358979323846f;
                }
            }
            buffer[i] = (int16_t)sample;
            segment_position++;
            segment_remaining--;
        }
        if (!codec_write(buffer, sizeof(buffer))) {
            result = PLAYBACK_ERROR;
            break;
        }
        elapsed_ms += (uint32_t)((ALARM_SAMPLES * 1000u) / AUDIO_TONE_RATE);
        s_position_ms = elapsed_ms;
        if (command->tone_duration_ms > 0 && elapsed_ms >= command->tone_duration_ms) {
            break;
        }
    }
    if (result == PLAYBACK_DONE) {
        playback_result_t polled = poll_commands(next, &paused, false);
        if (polled == PLAYBACK_SWITCHED || polled == PLAYBACK_STOPPED) {
            result = polled;
        }
    }

done:
    codec_close();
    return result;
}

static void audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        audio_command_t command;
        if (xQueueReceive(s_queue, &command, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (command.type == AUDIO_CMD_STOP) {
            s_state = AUDIO_STATE_IDLE;
            continue;
        }
        if (command.type != AUDIO_CMD_PLAY_FILE && command.type != AUDIO_CMD_PLAY_TONE &&
            command.type != AUDIO_CMD_PLAY_ALARM) {
            continue;
        }

        audio_command_t current = command;
        for (;;) {
            s_state = AUDIO_STATE_PLAYING;
            s_position_ms = 0;
            s_duration_ms = 0;
            s_error[0] = '\0';
            audio_command_t next = {0};
            playback_result_t result;
            const char *extension = strrchr(current.path, '.');
            if (current.type == AUDIO_CMD_PLAY_TONE) {
                result = play_tone(&current, &next);
            } else if (current.type == AUDIO_CMD_PLAY_ALARM) {
                result = play_alarm(&current, &next);
            } else if (extension != NULL && strcasecmp(extension, ".wav") == 0) {
                result = play_wav(current.path, &next);
            } else {
                result = play_mp3(current.path, &next);
            }
            if (result == PLAYBACK_SWITCHED) {
                current = next;
                continue;
            }
            if (result == PLAYBACK_ERROR) {
                s_state = AUDIO_STATE_ERROR;
            } else {
                s_state = AUDIO_STATE_IDLE;
            }
            break;
        }
    }
}

bool audio_player_init(void)
{
    if (s_initialized) {
        return s_task != NULL;
    }
    s_initialized = true;
    const uint8_t saved = app_settings_get_u8_or("audio_vol", 70);
    s_volume = saved > 100 ? 100 : saved;
    s_codec_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(AUDIO_QUEUE_LENGTH, sizeof(audio_command_t));
    if (s_codec_lock == NULL || s_queue == NULL) {
        if (s_queue != NULL) {
            vQueueDelete(s_queue);
            s_queue = NULL;
        }
        if (s_codec_lock != NULL) {
            vSemaphoreDelete(s_codec_lock);
            s_codec_lock = NULL;
        }
        s_initialized = false;
        return false;
    }
    BaseType_t created = xTaskCreateWithCaps(audio_task, "audio_player", AUDIO_TASK_STACK,
                                             NULL, 5, &s_task,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        created = xTaskCreate(audio_task, "audio_player", AUDIO_TASK_STACK, NULL, 5, &s_task);
    }
    if (created != pdPASS) {
        s_task = NULL;
        ESP_LOGE(TAG, "Could not create the audio task");
        s_initialized = false;
        return false;
    }
    return true;
}

bool audio_player_play(const char *path)
{
    if (path == NULL || path[0] == '\0' || strlen(path) >= AUDIO_PATH_MAX) {
        return false;
    }
    const char *extension = strrchr(path, '.');
    if (extension == NULL || (strcasecmp(extension, ".mp3") != 0 &&
                              strcasecmp(extension, ".wav") != 0)) {
        return false;
    }
    audio_command_t command = { .type = AUDIO_CMD_PLAY_FILE };
    snprintf(command.path, sizeof(command.path), "%s", path);
    return submit_command(&command);
}

bool audio_player_play_tone(uint32_t frequency_hz, uint32_t duration_ms, bool loop)
{
    audio_command_t command = {
        .type = AUDIO_CMD_PLAY_TONE,
        .tone_hz = frequency_hz,
        .tone_duration_ms = duration_ms,
        .tone_loop = loop,
    };
    return submit_command(&command);
}

bool audio_player_play_alarm(uint32_t duration_ms)
{
    audio_command_t command = {
        .type = AUDIO_CMD_PLAY_ALARM,
        .tone_duration_ms = duration_ms,
    };
    return submit_command(&command);
}

void audio_player_stop(void)
{
    audio_command_t command = { .type = AUDIO_CMD_STOP };
    (void)submit_command(&command);
}

void audio_player_pause(bool pause)
{
    audio_command_t command = { .type = pause ? AUDIO_CMD_PAUSE : AUDIO_CMD_RESUME };
    (void)submit_command(&command);
}

audio_player_state_t audio_player_state(void)
{
    return s_state;
}

uint32_t audio_player_position_ms(void)
{
    return s_position_ms;
}

uint32_t audio_player_duration_ms(void)
{
    return s_duration_ms;
}

const char *audio_player_error(void)
{
    return s_error;
}

void audio_player_set_volume(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    s_volume = percent;
    if (s_codec_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_codec_lock, portMAX_DELAY);
    if (s_codec != NULL) {
        esp_codec_dev_set_out_vol(s_codec, s_volume);
    }
    xSemaphoreGive(s_codec_lock);
}

void audio_player_save_volume(void)
{
    app_settings_set_u8("audio_vol", s_volume);
}

uint8_t audio_player_volume(void)
{
    return s_volume;
}
