#include "wav.h"

#include <cstring>

namespace audio::wav {
namespace {

constexpr uint16_t kFmtPcm = 0x0001;
constexpr uint16_t kFmtFloat = 0x0003;
constexpr uint16_t kFmtImaAdpcm = 0x0011;
constexpr uint16_t kFmtExtensible = 0xFFFE;

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

struct Mem {
    const uint8_t* buf;
    size_t len;
};

size_t read_mem(void* ctx, uint32_t offset, void* dst, size_t n) {
    const Mem* m = static_cast<const Mem*>(ctx);
    if (offset >= m->len) return 0;
    size_t k = m->len - offset < n ? m->len - offset : n;
    memcpy(dst, m->buf + offset, k);
    return k;
}

}  // namespace

const char* describe(Error e) {
    switch (e) {
        case Error::None: return "ok";
        case Error::Io: return "read error";
        case Error::NotRiff: return "not a WAV file (no RIFF header)";
        case Error::NotWave: return "RIFF file, but not WAVE";
        case Error::NoFmt: return "WAV file has no fmt chunk";
        case Error::BadFmt: return "WAV fmt chunk is damaged";
        case Error::Adpcm: return "IMA ADPCM WAV is not supported yet; save as 16-bit PCM";
        case Error::Float: return "32-bit float WAV is not supported; save as 16-bit PCM";
        case Error::Format: return "compressed WAV is not supported; save as 16-bit PCM";
        case Error::Bits: return "only 8-bit and 16-bit PCM are supported";
        case Error::Channels: return "only mono and stereo are supported";
        case Error::Rate: return "sample rate outside 4000..96000 Hz";
        case Error::NoData: return "WAV file has no sound data";
    }
    return "?";
}

Error parse(ReadFn read, void* ctx, uint32_t file_size, Info& out) {
    out = Info{};
    uint8_t h[12];
    if (file_size < 12 || read(ctx, 0, h, 12) != 12) return file_size < 12 ? Error::NotRiff : Error::Io;
    if (memcmp(h, "RIFF", 4) != 0) return Error::NotRiff;
    if (memcmp(h + 8, "WAVE", 4) != 0) return Error::NotWave;

    bool have_fmt = false;
    uint32_t pos = 12;
    while (pos + 8 <= file_size) {
        uint8_t ch[8];
        if (read(ctx, pos, ch, 8) != 8) return Error::Io;
        uint32_t size = le32(ch + 4);
        uint32_t body = pos + 8;
        uint32_t avail = file_size - body;

        if (memcmp(ch, "fmt ", 4) == 0) {
            if (size < 16 || size > avail) return Error::BadFmt;
            uint8_t f[40] = {};
            size_t want = size < sizeof f ? size : sizeof f;
            if (read(ctx, body, f, want) != want) return Error::Io;
            uint16_t format = le16(f);
            out.channels = le16(f + 2);
            out.rate = le32(f + 4);
            out.block_align = le16(f + 12);
            out.bits = le16(f + 14);
            if (format == kFmtExtensible) {
                // WAVEFORMATEXTENSIBLE: cbSize(2) validBits(2) channelMask(4) subFormat GUID, whose first 2 bytes
                // are the real format tag.
                if (size < 40) return Error::BadFmt;
                format = le16(f + 24);
            }
            if (format == kFmtImaAdpcm) return Error::Adpcm;
            if (format == kFmtFloat) return Error::Float;
            if (format != kFmtPcm) return Error::Format;
            if (out.bits != 8 && out.bits != 16) return Error::Bits;
            if (out.channels != 1 && out.channels != 2) return Error::Channels;
            if (out.rate < kMinRate || out.rate > kMaxRate) return Error::Rate;
            if (out.block_align != out.channels * (out.bits / 8)) return Error::BadFmt;
            have_fmt = true;
        } else if (memcmp(ch, "data", 4) == 0) {
            if (!have_fmt) return Error::NoFmt;
            uint32_t bytes = size < avail ? size : avail;  // clamp a size larger than the file
            bytes -= bytes % out.block_align;
            if (bytes == 0) return Error::NoData;
            out.data_offset = body;
            out.data_bytes = bytes;
            return Error::None;
        }
        // Next chunk; chunks are padded to an even size.
        uint64_t next = static_cast<uint64_t>(body) + size + (size & 1u);
        if (next > file_size) break;
        pos = static_cast<uint32_t>(next);
    }
    return have_fmt ? Error::NoData : Error::NoFmt;
}

Error parse_memory(const uint8_t* buf, size_t len, Info& out) {
    Mem m{buf, len};
    uint32_t size = len > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(len);
    return parse(read_mem, &m, size, out);
}

void to_mono16(const uint8_t* src, size_t frames, const Info& info, int16_t* dst) {
    if (info.bits == 8) {
        if (info.channels == 1) {
            for (size_t i = 0; i < frames; ++i) dst[i] = static_cast<int16_t>((src[i] - 128) * 256);
        } else {
            for (size_t i = 0; i < frames; ++i) {
                int s = (src[2 * i] - 128) + (src[2 * i + 1] - 128);
                dst[i] = static_cast<int16_t>(s * 128);
            }
        }
    } else {
        if (info.channels == 1) {
            for (size_t i = 0; i < frames; ++i) dst[i] = static_cast<int16_t>(le16(src + 2 * i));
        } else {
            for (size_t i = 0; i < frames; ++i) {
                int l = static_cast<int16_t>(le16(src + 4 * i));
                int r = static_cast<int16_t>(le16(src + 4 * i + 2));
                dst[i] = static_cast<int16_t>((l + r) / 2);
            }
        }
    }
}

size_t resampled_length(size_t n_in, uint32_t in_rate, uint32_t out_rate) {
    if (in_rate == 0 || out_rate == 0) return 0;
    uint64_t n = static_cast<uint64_t>(n_in) * out_rate;
    return static_cast<size_t>((n + in_rate - 1) / in_rate);
}

size_t resample_linear(const int16_t* in, size_t n_in, uint32_t in_rate, int16_t* out, size_t out_cap,
                       uint32_t out_rate) {
    size_t n_out = resampled_length(n_in, in_rate, out_rate);
    if (n_out > out_cap) n_out = out_cap;
    if (n_in == 0 || n_out == 0) return 0;
    if (in_rate == out_rate) {
        memcpy(out, in, n_out * sizeof(int16_t));
        return n_out;
    }
    // Position in the input as 32.32 fixed point.
    const uint64_t step = (static_cast<uint64_t>(in_rate) << 32) / out_rate;
    uint64_t pos = 0;
    for (size_t i = 0; i < n_out; ++i, pos += step) {
        size_t idx = static_cast<size_t>(pos >> 32);
        if (idx >= n_in) idx = n_in - 1;
        int32_t s0 = in[idx];
        int32_t s1 = idx + 1 < n_in ? in[idx + 1] : s0;
        int32_t frac = static_cast<int32_t>((pos >> 17) & 0x7FFF);  // 15-bit fraction: (s1 - s0) * frac fits int32
        out[i] = static_cast<int16_t>(s0 + (((s1 - s0) * frac) >> 15));
    }
    return n_out;
}

}  // namespace audio::wav
