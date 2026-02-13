#include "pcm5102a.h"
#include "driver/i2s.h"
#include "driver/gpio.h"

#define I2S_PORT        I2S_NUM_0

// Pin mapping (ESP32-S2 Mini)
#define PIN_BCLK        GPIO_NUM_10
#define PIN_LRCLK       GPIO_NUM_6
#define PIN_DIN         GPIO_NUM_7
//#define PIN_SD_EN       9

esp_err_t pcm5102_init(void)
{
    // SD/EN
    //gpio_set_direction((gpio_num_t)PIN_SD_EN, GPIO_MODE_OUTPUT_OD);
    //gpio_set_level((gpio_num_t)PIN_SD_EN, 0);

    i2s_config_t i2s_cfg = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
        .sample_rate = 11025,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
        .channel_format = I2S_CHANNEL_FMT_ONLY_RIGHT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 4,
        .dma_buf_len = 256,
        .use_apll = false,
    };

    i2s_pin_config_t pin_cfg = {
        .bck_io_num = PIN_BCLK,
        .ws_io_num  = PIN_LRCLK,
        .data_out_num = PIN_DIN,
        .data_in_num  = I2S_PIN_NO_CHANGE,
    };

    ESP_ERROR_CHECK(i2s_driver_install(I2S_PORT, &i2s_cfg, 0, NULL));
    ESP_ERROR_CHECK(i2s_set_pin(I2S_PORT, &pin_cfg));

    return ESP_OK;
}

esp_err_t pcm5102_start(void)
{
    //gpio_set_level((gpio_num_t)PIN_SD_EN, 1); 
    return ESP_OK;
}

esp_err_t pcm5102_stop(void)
{
    //gpio_set_level((gpio_num_t)PIN_SD_EN, 0); 
    return ESP_OK;
}

esp_err_t pcm5102_write(const int16_t *samples, size_t sample_count)
{
    size_t bytes_written = 0;
    return i2s_write(
        I2S_PORT,
        samples,
        sample_count * sizeof(int16_t),
        &bytes_written,
        portMAX_DELAY
    );
}
