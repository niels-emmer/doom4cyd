// ESP32 sound: Doom's DMX sound effects through the CYD's speaker.
//
// Hardware: GPIO26 = DAC2 -> 8002A amplifier -> mono speaker. The ESP32 DAC is fed by the
// continuous-mode DMA driver at 22050 Hz. Our packed WAD stores each DS* lump as IMA ADPCM
// (4 bits/sample) at 11025 Hz (tools/wadpack), so the mixer decodes two output samples per
// source sample and sums up to 8 voices.
//
// The engine's sound API (i_sound.h) is fire-and-forget: I_StartSound(id, channel, vol, sep)
// starts a one-shot on that channel and I_SoundIsPlaying(channel) says when it finished.
#include "i_sound.h"

#include <string.h>

#include "adpcm.h"
#include "sounds.h"
#include "w_wad.h"

#include "board.h"
#include "driver/dac_continuous.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "audio";

const int snd_samplerate = 11025;

#define OUT_RATE 22050
#define VOICES 8
#define MIX_SAMPLES 512 // output samples per DMA write (23 ms at 22050 Hz)

// SFX lump formats written by tools/wadpack/wadpack.py.
#define SFX_FMT_ADPCM 4
#define SFX_FMT_PCM8 5

typedef struct {
    volatile bool active;
    const uint8_t *data; // ADPCM nibbles or PCM8 samples
    uint32_t nsamples;
    uint32_t pos; // next sample index to produce
    int32_t predictor; // ADPCM state (16-bit sample domain)
    uint8_t step_index;
    uint8_t gain; // 0..255
    uint8_t sample; // last produced sample, signed 8-bit bit pattern
    uint8_t format;
} voice_t;

static voice_t s_voice[VOICES];
// I_StartSound runs on the Doom task (core 1), the mixer on the audio task (core 0); the voice
// table is the only state they share, and every access goes through this spinlock.
static portMUX_TYPE s_voice_mux = portMUX_INITIALIZER_UNLOCKED;
static int16_t s_lump_cache[NUMSFX]; // sfx id -> lump number, -1 unknown
static uint8_t s_mix[MIX_SAMPLES];
static dac_continuous_handle_t s_dac;
static volatile bool s_started;

// Diagnostics for the serial '?' status line.
static volatile uint32_t s_stat_writes;
static volatile uint32_t s_stat_started;
static volatile int s_stat_active;
static volatile int s_stat_peak;

void audio_get_stats(uint32_t *writes, uint32_t *started, int *active, int *peak)
{
    *writes = s_stat_writes;
    *started = s_stat_started;
    *active = s_stat_active;
    *peak = s_stat_peak;
}

// Produce the next sample of a voice (called once per 11025 Hz source sample).
static inline int voice_next(voice_t *v)
{
    if (v->pos >= v->nsamples) {
        v->active = false;
        return (int)(int8_t)v->sample;
    }
    int out;
    if (v->format == SFX_FMT_PCM8) {
        out = (int)(int8_t)v->data[v->pos];
    } else if (v->pos == 0) {
        // first sample: the ADPCM block's initial predictor
        out = v->predictor >> 8;
    } else {
        const uint32_t k = v->pos - 1;
        const uint8_t byte = v->data[k >> 1];
        const uint8_t nib = (k & 1) ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0F);
        adpcm_state_t st = {.predictor = v->predictor, .step_index = v->step_index};
        out = adpcm_decode_sample(&st, nib);
        v->predictor = st.predictor;
        v->step_index = st.step_index;
    }
    v->sample = (uint8_t)(int8_t)out;
    v->pos++;
    if (v->pos >= v->nsamples) {
        v->active = false;
    }
    return out;
}

// Fill one output buffer: each 11025 Hz source sample is held for two 22050 Hz output samples.
static void mix_buffer(uint8_t *out, int samples)
{
    int32_t last = 128;
    for (int i = 0; i < samples; i += 2) {
        if ((i & 1) == 0) {
            int32_t acc = 0;
            for (int v = 0; v < VOICES; v++) {
                taskENTER_CRITICAL(&s_voice_mux);
                if (s_voice[v].active) {
                    acc += (int32_t)voice_next(&s_voice[v]) * s_voice[v].gain;
                }
                taskEXIT_CRITICAL(&s_voice_mux);
            }
            acc >>= 8;
            if (acc > 127) {
                acc = 127;
            } else if (acc < -128) {
                acc = -128;
            }
            if (acc < 0 ? -acc : acc > s_stat_peak) {
                s_stat_peak = (int)(acc < 0 ? -acc : acc);
            }
            int32_t val = acc + 128;
            if (val < 0) {
                val = 0;
            } else if (val > 255) {
                val = 255;
            }
            last = val;
        }
        out[i] = (uint8_t)last;
        if (i + 1 < samples) {
            out[i + 1] = (uint8_t)last;
        }
    }
}

static void mixer_task(void *arg)
{
    (void)arg;
    while (!s_started) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    for (;;) {
        mix_buffer(s_mix, MIX_SAMPLES);
        size_t loaded = 0;
        esp_err_t err = dac_continuous_write(s_dac, s_mix, MIX_SAMPLES, &loaded, 1000);
        s_stat_writes++;
        {
            int active = 0;
            taskENTER_CRITICAL(&s_voice_mux);
            for (int v = 0; v < VOICES; v++) {
                active += s_voice[v].active ? 1 : 0;
            }
            taskEXIT_CRITICAL(&s_voice_mux);
            s_stat_active = active;
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "dac write: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

static int sfx_lump_for(int id)
{
    if (id <= 0 || id >= NUMSFX) {
        return -1;
    }
    if (s_lump_cache[id] >= 0) {
        return s_lump_cache[id];
    }
    char name[9] = "DS";
    const char *base = S_sfx[id].name;
    for (int i = 0; i < 6 && base[i]; i++) {
        char c = base[i];
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        name[2 + i] = c;
    }
    const int lump = W_CheckNumForName(name);
    s_lump_cache[id] = (int16_t)lump;
    return lump;
}

void I_InitSound(void)
{
    if (s_dac != NULL) {
        return;
    }
    for (int i = 0; i < NUMSFX; i++) {
        s_lump_cache[i] = -1;
    }

    // The 8002A/8002B amplifier's shutdown pin sits on GPIO4 (the same common-anode net as the
    // red LED): high or floating mutes the speaker completely. Drive it LOW to enable the amp.
    // (Measured on this board family by the CYD-MP3-Player stage-0 pin walk; see NOTICE.)
    const gpio_config_t amp_enable = {
        .pin_bit_mask = 1ULL << BOARD_LED_R,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&amp_enable);
    gpio_set_level((gpio_num_t)BOARD_LED_R, 0);

    const dac_continuous_config_t cfg = {
        .chan_mask = DAC_CHANNEL_MASK_CH1, // DAC2 = GPIO26 (the 8002A amp)
        .chan_cfg = {0}, // ESP32: the only supported mode is the default voltage output
        .desc_num = 6,
        .buf_size = 1024,
        .freq_hz = OUT_RATE,
        .offset = 0,
        .clk_src = 0, // DAC_DIGI_CLK_SRC_DEFAULT
        .chan_mode = DAC_CHANNEL_MODE_SIMUL,
    };
    esp_err_t err = dac_continuous_new_channels(&cfg, &s_dac);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "dac_continuous_new_channels: %s", esp_err_to_name(err));
        s_dac = NULL;
        return;
    }
    err = dac_continuous_enable(s_dac);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "dac_continuous_enable: %s", esp_err_to_name(err));
        return;
    }

    // Mixer task on core 0 at a priority above the idle task, below the display/Doom task.
    xTaskCreatePinnedToCore(mixer_task, "audio", 3072, NULL, 5, NULL, 0);
    s_started = true;
    ESP_LOGI(TAG, "dac continuous @ %d Hz on GPIO26 (DAC2), %d voices", OUT_RATE, VOICES);
}

int I_StartSound(int id, int channel, int vol, int sep)
{
    (void)sep; // mono output: panning is dropped
    if (s_dac == NULL || channel < 0 || channel >= VOICES) {
        return channel;
    }
    const int lump = sfx_lump_for(id);
    if (lump < 0) {
        return channel;
    }
    const uint8_t *p = (const uint8_t *)W_CacheLumpNum(lump);
    const int len = W_LumpLength(lump);
    if (p == NULL || len < 8) {
        return channel;
    }
    const uint16_t fmt = (uint16_t)(p[0] | (p[1] << 8));
    uint32_t nsamples = (uint32_t)p[4] | ((uint32_t)p[5] << 8) | ((uint32_t)p[6] << 16) |
                        ((uint32_t)p[7] << 24);
    if (nsamples == 0 || (fmt != SFX_FMT_ADPCM && fmt != SFX_FMT_PCM8)) {
        return channel;
    }
    // Never trust the header's sample count beyond the bytes actually in the lump: the mixer
    // reads straight out of the memory-mapped flash and a corrupt lump must not run past it.
    uint32_t max_samples;
    if (fmt == SFX_FMT_ADPCM) {
        if (len < 12) {
            return channel;
        }
        max_samples = (uint32_t)(len - 12) * 2 + 1; // first sample is the predictor, then nibbles
    } else {
        max_samples = (uint32_t)(len - 8);
    }
    if (nsamples > max_samples) {
        nsamples = max_samples;
    }

    int gain = vol * 2;
    if (gain > 255) {
        gain = 255;
    } else if (gain < 0) {
        gain = 0;
    }

    taskENTER_CRITICAL(&s_voice_mux);
    voice_t *v = &s_voice[channel];
    v->active = false; // stop the old voice while we re-fill the struct
    v->format = (uint8_t)fmt;
    v->nsamples = nsamples;
    v->pos = 0;
    v->gain = (uint8_t)gain;
    v->sample = 0;
    if (fmt == SFX_FMT_ADPCM) {
        v->predictor = (int16_t)(p[8] | (p[9] << 8));
        v->step_index = p[10] > 88 ? 88 : p[10];
        v->data = p + 12;
    } else {
        v->predictor = 0;
        v->step_index = 0;
        v->data = p + 8;
    }
    v->active = true;
    taskEXIT_CRITICAL(&s_voice_mux);
    s_stat_started++;
    return channel;
}

int I_SoundIsPlaying(int channel)
{
    if (channel < 0 || channel >= VOICES) {
        return 0;
    }
    taskENTER_CRITICAL(&s_voice_mux);
    const int playing = s_voice[channel].active ? 1 : 0;
    taskEXIT_CRITICAL(&s_voice_mux);
    return playing;
}

void I_SetMusicVolume(int volume)
{
    (void)volume;
}

void I_PauseSong(int handle)
{
    (void)handle;
}

void I_ResumeSong(int handle)
{
    (void)handle;
}

void I_PlaySong(int handle, int looping)
{
    (void)handle;
    (void)looping;
    // Music is not shipped in the WAD image (see README: "what is not included").
}

void I_StopSong(int handle)
{
    (void)handle;
}

void I_UpdateSound(void)
{
}
