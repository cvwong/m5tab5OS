#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    AUDIO_STATE_IDLE = 0,
    AUDIO_STATE_PLAYING,
    AUDIO_STATE_PAUSED,
    AUDIO_STATE_ERROR,
} audio_player_state_t;

bool audio_player_init(void);
bool audio_player_play(const char *path);
bool audio_player_play_tone(uint32_t frequency_hz, uint32_t duration_ms, bool loop);
/**
 * @brief Play the clock-alarm pattern.
 *
 * duration_ms == 0 loops until stopped; a positive value stops after that many
 * milliseconds.
 */
bool audio_player_play_alarm(uint32_t duration_ms);
void audio_player_stop(void);
void audio_player_pause(bool pause);

audio_player_state_t audio_player_state(void);
uint32_t audio_player_position_ms(void);
uint32_t audio_player_duration_ms(void);
const char *audio_player_error(void);

void audio_player_set_volume(uint8_t percent);
void audio_player_save_volume(void);
uint8_t audio_player_volume(void);
