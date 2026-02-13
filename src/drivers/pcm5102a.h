#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t pcm5102_init(void);
esp_err_t pcm5102_start(void);
esp_err_t pcm5102_stop(void);
esp_err_t pcm5102_write(const int16_t *samples, size_t sample_count);
