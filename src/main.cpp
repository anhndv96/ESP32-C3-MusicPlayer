#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "pcm5102a.h"
#include "driver/i2s.h"
#include "esp_spiffs.h" 
#include "sdcard_spi.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_timer.h"
#include <string.h>
#include <math.h>
#include <dirent.h>
#include <esp_sleep.h>
#include "wifi.h"

// --- TAG for ESP_LOG ---
static const char *TAG = "MUSIC";
#define AUDIO_POWER_ENABLE_PIN 8


// ---------------------------------------------------------------------
// Audio region
// ---------------------------------------------------------------------
#define WAV_PATH "/sdcard/loveme.wav"
#define MUSIC_DIR "/sdcard"
//#define WAV_PATH "/spiffs/sound/startup2.wav"
//#define WAV_PATH "/spiffs/sound/sound_effect_success.wav"
#define BUF_SAMPLES 256

#define AUDIO_VOLUME_MIN_DB   (-60.0f)   // gần mute
#define AUDIO_VOLUME_MAX_DB   (-1.0f)    // headroom an toàn
#define AUDIO_VOLUME_DEFAULT  40         // 0–10

static volatile int g_audio_volume = AUDIO_VOLUME_DEFAULT; // có thể đổi runtime
static volatile bool g_pause = false;
static volatile int64_t g_last_isr_time = 0;
#define DEBOUNCE_US 200000   // 200ms

typedef struct {
    char id[4];
    uint32_t size;
} __attribute__((packed)) riff_chunk_t;

typedef struct {
    char riff[4];
    uint32_t size;
    char wave[4];
    char fmt[4];
    uint32_t fmt_size;
    uint16_t audio_format;
    uint16_t channels;
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;
} __attribute__((packed)) wav_header_t;





static inline float volume_to_gain(int vol)
{
    if (vol <= 0) return 0.0f;
    if (vol >= 100) vol = 100;

    float db = AUDIO_VOLUME_MIN_DB +
               (AUDIO_VOLUME_MAX_DB - AUDIO_VOLUME_MIN_DB) *
               ((float)vol / 100.0f);

    return powf(10.0f, db / 20.0f);
}

static void enter_deep_sleep()
{
    ESP_LOGI(TAG, "Go to deep sleep, wait for button...");
    gpio_set_direction((gpio_num_t)AUDIO_POWER_ENABLE_PIN, GPIO_MODE_DISABLE);
    esp_deep_sleep_enable_gpio_wakeup(BIT(GPIO_NUM_5), ESP_GPIO_WAKEUP_GPIO_LOW); // wake when LOW
    esp_deep_sleep_start();
}

static void play_wav_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;

    wav_header_t hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1) {
        fclose(f);
        return;
    }

    riff_chunk_t chunk;
    uint32_t data_size = 0;
    long data_offset = 0;

    while (fread(&chunk, sizeof(chunk), 1, f) == 1) {
        if (memcmp(chunk.id, "data", 4) == 0) {
            data_size = chunk.size;
            data_offset = ftell(f);
            break;
        }
        fseek(f, (chunk.size + 1) & ~1, SEEK_CUR);
    }

    if (data_size == 0) {
        fclose(f);
        return;
    }

    i2s_set_clk(I2S_NUM_0,
                hdr.sample_rate,
                I2S_BITS_PER_SAMPLE_16BIT,
                I2S_CHANNEL_STEREO);

    fseek(f, data_offset, SEEK_SET);
    i2s_zero_dma_buffer(I2S_NUM_0);
    pcm5102_start();

    int16_t buf[BUF_SAMPLES];
    uint32_t bytes_left = data_size;
    float current_gain = volume_to_gain(g_audio_volume);

    while (bytes_left > 0) {
        if (g_pause) {
            i2s_zero_dma_buffer(I2S_NUM_0);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        size_t to_read = MIN(bytes_left, BUF_SAMPLES * sizeof(int16_t));
        size_t r = fread(buf, 1, to_read, f);
        if (r == 0) break;

        float target_gain = volume_to_gain(g_audio_volume);

        for (int i = 0; i < r / 2; i++) {
            current_gain += (target_gain - current_gain) * 0.002f;
            int32_t v = (int32_t)(buf[i] * current_gain);
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            buf[i] = (int16_t)v;
        }

        pcm5102_write(buf, r / sizeof(int16_t));
        bytes_left -= r;
    }

    i2s_zero_dma_buffer(I2S_NUM_0);
    vTaskDelay(pdMS_TO_TICKS(10));
    pcm5102_stop();
    fclose(f);
}

static void audio_play_task(void *arg)
{
    while (1) {
        ESP_LOGI(TAG, "START TO PLAY DIR");
        DIR *dir = opendir(MUSIC_DIR);
        if (!dir) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        struct dirent *ent;
        char path[512];

        while ((ent = readdir(dir)) != NULL) {
            ESP_LOGI(TAG, "found: %s", ent->d_name);

            if (ent->d_name[0] == '.') continue;
            if (!strstr(ent->d_name, ".wav") && !strstr(ent->d_name, ".WAV")) continue;

            snprintf(path, sizeof(path),
                    MUSIC_DIR "/%s", ent->d_name);

            ESP_LOGI(TAG, "Play: %s", path);
            play_wav_file(path);
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        ESP_LOGI(TAG, "END DIR");
        closedir(dir);

        /* nếu muốn lặp playlist */
        // vTaskDelay(pdMS_TO_TICKS(500));
        // continue;

        break;  // bỏ nếu muốn play 1 vòng rồi dừng
    }

    vTaskDelete(NULL);
}

void audio_start(void)
{
    xTaskCreate(
        audio_play_task,
        "audio_play",
        4096,
        NULL,
        9,
        NULL
    );
}

// --- SPIFFS Initialization Function ---
void init_spiffs() {
    ESP_LOGI(TAG, "Initializing SPIFFS");

    esp_vfs_spiffs_conf_t conf = {
      .base_path = "/spiffs",
      .partition_label = NULL,
      .max_files = 5,   
      .format_if_mount_failed = true 
    };

    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    // ... (Error handling omitted for brevity)
    if (ret != ESP_OK) { ESP_LOGE(TAG, "Failed to initialize SPIFFS (%s)", esp_err_to_name(ret)); }
}


static void IRAM_ATTR main_button_isr(void *arg)
{
    int64_t now = esp_timer_get_time();

    if (now - g_last_isr_time > DEBOUNCE_US) {
        g_pause = !g_pause;
        g_last_isr_time = now;
    }
}

extern "C" void app_main(void)
{

    vTaskDelay(pdMS_TO_TICKS(10));

    
    

    // Cấu hình nút trước khi sleep
    gpio_set_direction(GPIO_NUM_5, GPIO_MODE_INPUT);

    // Nếu boot bình thường (không phải do wake)
    ESP_LOGI(TAG, "wake_reason: %d", esp_sleep_get_wakeup_cause());
    if (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_GPIO) {
        //update OTA
        check_and_update_ota();
        enter_deep_sleep();
    }

    //init_spiffs();
    sdcard_init();

    vTaskDelay(pdMS_TO_TICKS(10)); 
    //I2S
    pcm5102_init();
    vTaskDelay(pdMS_TO_TICKS(10)); 

    gpio_config_t btn = {
        .pin_bit_mask = 1ULL << GPIO_NUM_5,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE   // nhấn xuống
    };
    gpio_config(&btn);

    gpio_install_isr_service(0);
    gpio_isr_handler_add(GPIO_NUM_5, main_button_isr, NULL);

    //enablle PCM5102 & PAM8403
    vTaskDelay(pdMS_TO_TICKS(10)); 
    gpio_set_direction((gpio_num_t)AUDIO_POWER_ENABLE_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)AUDIO_POWER_ENABLE_PIN, 0);
    

    adc_oneshot_unit_handle_t handle;

    adc_oneshot_unit_init_cfg_t init_cfg = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_cfg, &handle));

    adc_oneshot_chan_cfg_t cfg = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };

    ESP_ERROR_CHECK(
        adc_oneshot_config_channel(handle, ADC_CHANNEL_0, &cfg)
    );

    int raw;

    audio_start();
    //test_tone();


    
    while (1) {

        ESP_ERROR_CHECK(
            adc_oneshot_read(handle, ADC_CHANNEL_0, &raw)
        );

        ESP_LOGI(TAG, "ADC read: %d",raw);
    }
}
