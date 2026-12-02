#pragma once

// Speaker output: NS4168 I2S amp on the JC8048W550C (speaker connector P6).
// Sounds are 16 kHz mono 16-bit PCM compiled into flash (src/sounds).
// Also included by the generated C files, so keep it plain C.

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const int16_t *pcm;
    size_t samples;
} Sound;

extern const Sound snd_reactor_online;
extern const Sound snd_sensors_online;
extern const Sound snd_all_systems_nominal;

#ifdef __cplusplus
}

namespace sound {

static const uint32_t SAMPLE_RATE = 16000;
static const uint32_t GAP_MS = 250;   // silence between queued sounds

inline uint32_t duration_ms(const Sound &s) { return s.samples * 1000 / SAMPLE_RATE; }

// Starts the I2S output; it sends silence while idle, which keeps the amp quiet
bool begin();

// Queues sounds to play one after another in the background; nullptr ends the list
void play(const Sound *const *sequence);

}  // namespace sound
#endif
