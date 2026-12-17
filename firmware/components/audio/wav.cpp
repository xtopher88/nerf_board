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

// IMA ADPCM step sizes and index changes (the IMA / Microsoft DVI tables).
constexpr int16_t kImaStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int8_t kImaIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

// One channel's decoder state.
struct Ima {
    int32_t sample;
    int32_t index;
    // The reference decoder: diff = (nibble + 0.5) * step / 4, built from shifts, so it matches other decoders exactly.
    int16_t next(uint8_t nibble) {
        const int32_t step = kImaStep[index];
        int32_t diff = step >> 3;
        if (nibble & 4) diff += step;
        if (nibble & 2) diff += step >> 1;
        if (nibble & 1) diff += step >> 2;
        sample += (nibble & 8) ? -diff : diff;
        if (sample > 32767) sample = 32767;
        if (sample < -32768) sample = -32768;
        index += kImaIndex[nibble & 15];
        if (index < 0) index = 0;
        if (index > 88) index = 88;
        return static_cast<int16_t>(sample);
    }
    void start(const uint8_t* h) {
        sample = static_cast<int16_t>(le16(h));
        index = h[2] > 88 ? 88 : h[2];
    }
};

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
        case Error::Float: return "32-bit float WAV is not supported; save as 16-bit PCM";
        case Error::Format: return "compressed WAV is not supported; save as 16-bit PCM";
        case Error::Bits: return "only 8-bit and 16-bit PCM, and 4-bit IMA ADPCM, are supported";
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
            if (format == kFmtFloat) return Error::Float;
            if (format != kFmtPcm && format != kFmtImaAdpcm) return Error::Format;
            if (out.channels != 1 && out.channels != 2) return Error::Channels;
            if (out.rate < kMinRate || out.rate > kMaxRate) return Error::Rate;
            if (format == kFmtImaAdpcm) {
                if (out.bits != 4) return Error::Bits;
                // A block is each channel's 4-byte header, then whole groups of 4 bytes per channel.
                const uint32_t head = 4u * out.channels;
                if (out.block_align <= head || (out.block_align - head) % head != 0) return Error::BadFmt;
                const uint32_t spb = (out.block_align - head) * 2 / out.channels + 1;
                // The extra field (cbSize 2, then wSamplesPerBlock) may give fewer; more cannot fit in the block.
                uint32_t given = size >= 20 && le16(f + 16) >= 2 ? le16(f + 18) : spb;
                if (given == 0 || given > spb) return Error::BadFmt;
                out.encoding = Encoding::ImaAdpcm;
                out.samples_per_block = static_cast<uint16_t>(given);
            } else {
                if (out.bits != 8 && out.bits != 16) return Error::Bits;
                if (out.block_align != out.channels * (out.bits / 8)) return Error::BadFmt;
            }
            have_fmt = true;
        } else if (memcmp(ch, "fact", 4) == 0) {
            uint8_t fa[4];
            if (size >= 4 && size <= avail && read(ctx, body, fa, 4) == 4) out.fact_frames = le32(fa);
        } else if (memcmp(ch, "data", 4) == 0) {
            if (!have_fmt) return Error::NoFmt;
            uint32_t bytes = size < avail ? size : avail;  // clamp a size larger than the file
            if (out.adpcm()) {
                // A short last block keeps its header and whole groups only.
                const uint32_t head = 4u * out.channels, part = bytes % out.block_align;
                if (part) bytes -= part < head ? part : (part - head) % head;
            } else {
                bytes -= bytes % out.block_align;
            }
            if (bytes == 0) return Error::NoData;
            out.data_offset = body;
            out.data_bytes = bytes;
            if (out.frames() == 0) return Error::NoData;
            return Error::None;
        }
        // Next chunk; chunks are padded to an even size.
        uint64_t next = static_cast<uint64_t>(body) + size + (size & 1u);
        if (next > file_size) break;
        pos = static_cast<uint32_t>(next);
    }
    return have_fmt ? Error::NoData : Error::NoFmt;
}

uint32_t Info::frames() const {
    if (!block_align) return 0;
    if (!adpcm()) return data_bytes / block_align;
    uint32_t n = (data_bytes / block_align) * ima_block_frames(block_align, *this);
    if (data_bytes % block_align) n += ima_block_frames(data_bytes % block_align, *this);
    return fact_frames && fact_frames < n ? fact_frames : n;
}

uint32_t ima_block_frames(size_t n, const Info& info) {
    const size_t head = 4u * info.channels;
    if (info.channels == 0 || n < head) return 0;
    const size_t whole = n > info.block_align ? info.block_align : n;
    const uint32_t frames = static_cast<uint32_t>(1 + (whole - head) / head * 8);
    return frames < info.samples_per_block ? frames : info.samples_per_block;
}

size_t ima_decode_block(const uint8_t* src, size_t n, const Info& info, int16_t* dst, size_t max_frames) {
    size_t frames = ima_block_frames(n, info);
    if (frames > max_frames) frames = max_frames;
    if (frames == 0) return 0;
    if (info.channels == 1) {
        Ima c;
        c.start(src);
        dst[0] = static_cast<int16_t>(c.sample);
        const uint8_t* p = src + 4;
        for (size_t i = 1; i < frames; i += 2, ++p) {
            dst[i] = c.next(*p & 0x0F);
            if (i + 1 < frames) dst[i + 1] = c.next(*p >> 4);
        }
        return frames;
    }
    // Stereo: after both headers, groups of 4 bytes (8 frames) for the left channel, then 4 for the right.
    Ima l, r;
    l.start(src);
    r.start(src + 4);
    dst[0] = static_cast<int16_t>((l.sample + r.sample) / 2);
    const uint8_t* p = src + 8;
    for (size_t i = 1; i < frames; i += 8, p += 8) {
        int16_t a[8], b[8];
        for (int k = 0; k < 4; ++k) {
            a[2 * k] = l.next(p[k] & 0x0F);
            a[2 * k + 1] = l.next(p[k] >> 4);
            b[2 * k] = r.next(p[4 + k] & 0x0F);
            b[2 * k + 1] = r.next(p[4 + k] >> 4);
        }
        for (size_t k = 0; k < 8 && i + k < frames; ++k) dst[i + k] = static_cast<int16_t>((a[k] + b[k]) / 2);
    }
    return frames;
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
