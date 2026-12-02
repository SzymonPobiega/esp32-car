#include "sound.hpp"
#include <Arduino.h>
#include "driver/i2s_std.h"
#include "freertos/queue.h"

// NS4168 class-D amp, pins from the ESP32-8048S050 schematic. Its CTRL pin is pulled up
// to the supply, so the amp is always on: with the pins left floating it plays whatever
// noise they pick up. Running the I2S output all the time (zeros when idle) keeps it quiet.
static const int PIN_BCLK = 0;    // through R23; also the BOOT pin, free once running
static const int PIN_WS = 18;
static const int PIN_DOUT = 17;

// Halves the clips' level (the Toyota codec sits at -6 dB)
static const int VOLUME_SHIFT = 1;
using sound::SAMPLE_RATE;
using sound::GAP_MS;

static i2s_chan_handle_t tx;
static QueueHandle_t queue;

static void write_silence(uint32_t ms)
{
    static const int16_t zeros[256] = {};
    size_t left = SAMPLE_RATE * ms / 1000, written;
    while (left) {
        size_t n = left < 256 ? left : 256;
        i2s_channel_write(tx, zeros, n * sizeof(int16_t), &written, portMAX_DELAY);
        left -= n;
    }
}

static void write_sound(const Sound *s)
{
    static int16_t buf[256];
    size_t done = 0, written;
    while (done < s->samples) {
        size_t n = s->samples - done < 256 ? s->samples - done : 256;
        for (size_t i = 0; i < n; i++) buf[i] = s->pcm[done + i] >> VOLUME_SHIFT;
        i2s_channel_write(tx, buf, n * sizeof(int16_t), &written, portMAX_DELAY);
        done += n;
    }
}

static void sound_task(void *)
{
    const Sound *s;
    for (;;) {
        xQueueReceive(queue, &s, portMAX_DELAY);
        write_sound(s);
        write_silence(GAP_MS);
    }
}

namespace sound {

bool begin()
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.auto_clear = true;   // send zeros when there is nothing to play
    if (i2s_new_channel(&chan, &tx, nullptr) != ESP_OK) return false;

    i2s_std_config_t std = {};
    std.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE);
    std.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    std.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;   // same sample on both channels
    std.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std.gpio_cfg.bclk = (gpio_num_t)PIN_BCLK;
    std.gpio_cfg.ws = (gpio_num_t)PIN_WS;
    std.gpio_cfg.dout = (gpio_num_t)PIN_DOUT;
    std.gpio_cfg.din = I2S_GPIO_UNUSED;
    if (i2s_channel_init_std_mode(tx, &std) != ESP_OK) return false;
    if (i2s_channel_enable(tx) != ESP_OK) return false;

    queue = xQueueCreate(8, sizeof(const Sound *));
    xTaskCreate(sound_task, "sound", 3072, nullptr, 3, nullptr);
    return true;
}

void play(const Sound *const *sequence)
{
    if (!queue) return;
    for (; *sequence; sequence++) xQueueSend(queue, sequence, 0);
}

}  // namespace sound
