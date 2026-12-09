#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* ES8311 (I2C0 @0x18) + ampli NS4150, I2S 16kHz 16-bit mono */
esp_err_t kiosk_audio_init(void);
esp_err_t kiosk_audio_play_pcm(const uint8_t *pcm, size_t len);
/* Tai file PCM giong noi (TTS) tu AI Server roi phat ra loa */
esp_err_t kiosk_audio_play_url(const char *url);
