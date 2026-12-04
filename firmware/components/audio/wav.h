// WAV parsing, sample conversion and resampling. Private to the audio component.
//
// No ESP-IDF dependencies, so it can be built into the host unit tests later (firmware-plan.md Phase 1).
#pragma once

#include <cstddef>
#include <cstdint>

namespace audio::wav {

enum class Error : uint8_t {
    None,
    Io,           // read failed
    NotRiff,      // no "RIFF" at the start
    NotWave,      // RIFF, but not "WAVE"
    NoFmt,        // no "fmt " chunk before "data"
    BadFmt,       // "fmt " chunk too short or inconsistent
    Adpcm,        // IMA ADPCM: planned, not supported yet
    Float,        // IEEE float samples
    Format,       // any other compressed format
    Bits,         // PCM, but not 8 or 16 bits
    Channels,     // not mono or stereo
    Rate,         // sample rate outside kMinRate..kMaxRate
    NoData,       // no "data" chunk, or it is empty
};

// One line, for the console and the log.
const char* describe(Error e);

constexpr uint32_t kMinRate = 4000;
constexpr uint32_t kMaxRate = 96000;

struct Info {
    uint16_t channels = 0;
    uint16_t bits = 0;
    uint16_t block_align = 0;  // bytes per frame (all channels)
    uint32_t rate = 0;
    uint32_t data_offset = 0;  // file offset of the first sample
    uint32_t data_bytes = 0;   // whole frames only; clamped to the file size
    uint32_t frames() const { return block_align ? data_bytes / block_align : 0; }
};

// Reads n bytes at offset into dst; returns the number of bytes read.
using ReadFn = size_t (*)(void* ctx, uint32_t offset, void* dst, size_t n);

// Walks the RIFF chunks to "fmt " and "data". file_size bounds every chunk (a "data" size larger than the file, as
// some recorders write, is clamped).
Error parse(ReadFn read, void* ctx, uint32_t file_size, Info& out);

// The same over a buffer in memory (the self-check, and sounds already loaded).
Error parse_memory(const uint8_t* buf, size_t len, Info& out);

// Converts frames of raw PCM (8-bit unsigned or 16-bit signed little-endian, mono or stereo) to mono 16-bit.
// Stereo is downmixed as (L + R) / 2.
void to_mono16(const uint8_t* src, size_t frames, const Info& info, int16_t* dst);

// Output length of resample_linear(): ceil(n_in * out_rate / in_rate). 0 if either rate is 0.
size_t resampled_length(size_t n_in, uint32_t in_rate, uint32_t out_rate);

// Linear interpolation from in_rate to out_rate. Writes min(out_cap, resampled_length()) samples; returns the count.
// Downsampling has no low-pass filter, so content above the new Nyquist aliases: convert files to the output rate
// on the PC (the web page will) for the best sound.
size_t resample_linear(const int16_t* in, size_t n_in, uint32_t in_rate, int16_t* out, size_t out_cap,
                       uint32_t out_rate);

}  // namespace audio::wav
