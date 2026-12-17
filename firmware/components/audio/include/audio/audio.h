// Sound: I2S to the MAX98357A, AMP_SD order, tones and WAV playback (firmware-plan.md section 7).
//
// A task on core 1 mixes up to kVoices voices (tones and loaded WAV clips) into the left I2S slot. The amplifier is
// turned on when a sound starts and off after CONFIG_NERF_AUDIO_IDLE_OFF_MS of silence, always in the no-pop order:
//   on:  I2S clocks running with silence -> AMP_SD high -> wake time -> sound
//   off: fade out -> AMP_SD low -> silence -> I2S stopped
// While the flash is written (nerf_core/flash_pause.h) every sound is faded out and dropped, the amplifier is turned
// off, and new sounds are refused until the write ends.
//
// All functions are thread-safe. Sound requests return at once; the sound starts within the latency in README.md.
#pragma once

#include <cstdint>

#include "esp_err.h"

namespace audio {

// Firmware volume ceiling: full scale is multiplied by this before anything else. It stays fixed until the
// amplifier's current with the real speaker is measured (firmware-plan.md section 7), because the 1.5 A battery
// limit covers sound and LEDs together. config.json may lower the volume, never raise this.
constexpr float kVolumeCeiling = 0.5f;

// Voices mixed at once. A new sound when all are busy replaces the oldest.
constexpr int kVoices = 4;

// Bring the module up and register its hardware test commands and status. Returns an error if the hardware is
// missing or broken; the rest of the firmware still starts.
esp_err_t init();

// A sine tone with a short fade at both ends. volume 0..1 is relative to the master volume.
// ESP_ERR_INVALID_STATE before init() or while the flash is written; ESP_ERR_INVALID_ARG for hz outside 20 Hz to
// just under half the output rate, or ms outside 1..60000.
esp_err_t tone(uint32_t hz, uint32_t ms, float volume = 1.0f);

// A sine that glides exponentially from hz_from to hz_to. Same limits as tone().
esp_err_t sweep(uint32_t hz_from, uint32_t hz_to, uint32_t ms, float volume = 1.0f);

// Load a WAV file (PCM 8 or 16-bit, mono or stereo, 4..96 kHz) into PSRAM, convert it to the output rate and play
// it. Blocks the caller while the file loads. On failure, *reason (if given) points to a constant string that says
// why, e.g. "only 8-bit and 16-bit PCM are supported".
// ESP_ERR_NOT_FOUND: cannot open; ESP_ERR_NOT_SUPPORTED: format; ESP_ERR_INVALID_SIZE: longer than
// CONFIG_NERF_AUDIO_MAX_CLIP_KB after conversion; ESP_ERR_NO_MEM; ESP_ERR_INVALID_STATE as for tone().
// id (if given) gets the sound's id, or 0 if it does not play. loop: play it again from the start until stopped.
esp_err_t play_file(const char* path, float volume = 1.0f, const char** reason = nullptr, uint32_t* id = nullptr,
                    bool loop = false);

// The same with an id from new_id(), for a caller that must know the id before the file has loaded (the behaviour
// engine hands its sound tasks ids at once and loads in another task).
uint32_t new_id();
esp_err_t play_file_as(uint32_t id, const char* path, float volume = 1.0f, bool loop = false,
                       const char** reason = nullptr);

// ---- Clips: a sound loaded once into PSRAM, played many times with no wait for the drive ----
// load_clip blocks while the file loads (as play_file does, through the same FileAccess) and works before init().
// A clip stays until release_clip(); a voice playing it holds its own reference, so releasing it while it plays is
// safe. play_clip takes an id from new_id(); its end is reported through take_finished() like play_file's.
struct Clip;
esp_err_t load_clip(const char* path, Clip** out, const char** reason = nullptr);
void release_clip(Clip* c);
size_t clip_bytes(const Clip* c);
uint32_t clip_ms(const Clip* c);
esp_err_t play_clip(Clip* c, float volume, uint32_t id, bool loop = false);

// Every sound play_file() starts has an id, never 0. When it ends (played out, stopped, replaced because every voice
// was busy, or dropped while the flash is written) its id goes on a list that take_finished() empties: the behaviour
// engine's "wait until done". Writes at most max ids, oldest first, and returns how many. The list holds 32; older
// ids are dropped if nobody takes them.
size_t take_finished(uint32_t* out, size_t max);

// Fade out one sound (a few ms). Nothing happens if it has already ended.
void stop_id(uint32_t id);

// Holds the drive while play_file() and snd.play load a file, so a sound plays while the PC has the drive. main.cpp
// sets it (audio does not depend on storage). begin returns a token for end, or nullptr if the drive cannot be had:
// the load then goes ahead and fails with the usual reason.
struct FileAccess {
    void* (*begin)();
    void (*end)(void* token);
};
void set_file_access(FileAccess fa);

// Fade out every voice (a few ms). The amplifier then turns off after the idle time.
void stop();

// Master volume 0..1, multiplied by kVolumeCeiling. Takes effect on the next buffer (about 3 ms).
void set_volume(float volume);
float volume();

// True while any voice is sounding (including its fade-out).
bool playing();

// A short confirmation beep for other modules (2 kHz, 60 ms, half volume). Does nothing while the flash is written.
void beep();

// Turn the amplifier off now, in the no-pop order, and stop I2S. Blocks up to about 100 ms. For the power
// manager's shutdown hook. A later sound request turns it back on.
void off();

// Output sample rate in Hz (CONFIG_NERF_AUDIO_RATE).
uint32_t sample_rate();

}  // namespace audio
