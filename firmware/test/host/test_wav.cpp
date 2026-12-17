// IMA ADPCM WAV decoding (components/audio/wav.cpp) against known vectors.
//
// data/ima_mono.wav and data/ima_stereo.wav were encoded by ffmpeg 8.1 (adpcm_ima_wav, 256- and 512-byte blocks) from
// a made-up 2000-frame 22050 Hz signal with a loud square burst in it, and the *.ffmpeg.s16 files are ffmpeg's own
// decoding of them (raw 16-bit little-endian, interleaved for stereo, with the last block's padding). data/ima_js.wav
// is web/sound.js's encoder on the same mono signal, and ima_js.ffmpeg.s16 ffmpeg's decoding of it. The decoder must
// match ffmpeg's to the sample, so a sound encoded by any of them plays the same on the board.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "wav.h"

using audio::wav::Error;
using audio::wav::Info;

namespace {

std::vector<uint8_t> load(const char* name) {
    std::string path = std::string(WAV_DATA_DIR) + "/" + name;
    std::vector<uint8_t> out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        std::printf("    cannot open %s\n", path.c_str());
        return out;
    }
    uint8_t buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    std::fclose(f);
    return out;
}

std::vector<int16_t> s16(const std::vector<uint8_t>& b) {
    std::vector<int16_t> out(b.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<int16_t>(b[2 * i] | (b[2 * i + 1] << 8));
    return out;
}

// Every block of the data, as audio.cpp's loader does it.
std::vector<int16_t> decode_all(const std::vector<uint8_t>& file, const Info& in) {
    std::vector<int16_t> out(in.frames());
    size_t done = 0;
    for (size_t at = 0; at < in.data_bytes && done < out.size(); at += in.block_align) {
        size_t n = in.data_bytes - at < in.block_align ? in.data_bytes - at : in.block_align;
        done += audio::wav::ima_decode_block(file.data() + in.data_offset + at, n, in, out.data() + done,
                                             out.size() - done);
    }
    out.resize(done);
    return out;
}

// The first index where a and b differ, or -1.
long first_diff(const std::vector<int16_t>& a, const std::vector<int16_t>& b, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i]) return static_cast<long>(i);
    return -1;
}

// A canonical IMA ADPCM header: fmt of 20 bytes (cbSize 2, samples per block), no fact chunk.
std::vector<uint8_t> ima_file(uint16_t channels, uint16_t block_align, uint16_t spb, const std::vector<uint8_t>& data,
                              uint16_t bits = 4) {
    std::vector<uint8_t> f;
    auto put = [&](uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) f.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    auto tag = [&](const char* t) { f.insert(f.end(), t, t + 4); };
    tag("RIFF");
    put(4 + 28 + 8 + static_cast<uint32_t>(data.size()), 4);
    tag("WAVE");
    tag("fmt ");
    put(20, 4);
    put(0x11, 2);
    put(channels, 2);
    put(22050, 4);
    put(11100, 4);
    put(block_align, 2);
    put(bits, 2);
    put(2, 2);
    put(spb, 2);
    tag("data");
    put(static_cast<uint32_t>(data.size()), 4);
    f.insert(f.end(), data.begin(), data.end());
    return f;
}

}  // namespace

TEST(ima_adpcm_known_block) {
    // Header: first sample 0, step index 0. Nibbles 7, 0, 15, 0, 0, 0, 0, 0, worked by hand from the step table.
    auto f = ima_file(1, 8, 9, {0, 0, 0, 0, 0x07, 0x0F, 0, 0});
    Info in;
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::None);
    CHECK(in.adpcm());
    CHECK_EQ(in.samples_per_block, 9);
    CHECK_EQ(in.frames(), 9u);
    auto got = decode_all(f, in);
    const std::vector<int16_t> want = {0, 11, 13, -12, -9, -6, -3, -1, 1};
    CHECK(got == want);
}

TEST(ima_adpcm_mono_matches_ffmpeg) {
    auto f = load("ima_mono.wav");
    auto ref = s16(load("ima_mono.ffmpeg.s16"));
    Info in;
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::None);
    CHECK(in.adpcm());
    CHECK_EQ(in.channels, 1);
    CHECK_EQ(in.bits, 4);
    CHECK_EQ(in.block_align, 256);
    CHECK_EQ(in.samples_per_block, 505);
    CHECK_EQ(in.fact_frames, 2000u);
    CHECK_EQ(in.frames(), 2000u);  // 4 blocks hold 2020: the fact chunk says where the sound ends
    auto got = decode_all(f, in);
    CHECK_EQ(got.size(), static_cast<size_t>(2000));
    CHECK(ref.size() >= 2000);
    if (got.size() == 2000 && ref.size() >= 2000) CHECK_EQ(first_diff(got, ref, 2000), -1L);
}

TEST(ima_adpcm_stereo_matches_ffmpeg) {
    auto f = load("ima_stereo.wav");
    auto ref = s16(load("ima_stereo.ffmpeg.s16"));
    Info in;
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::None);
    CHECK_EQ(in.channels, 2);
    CHECK_EQ(in.block_align, 512);
    CHECK_EQ(in.samples_per_block, 505);
    CHECK_EQ(in.frames(), 2000u);
    auto got = decode_all(f, in);
    std::vector<int16_t> mix(ref.size() / 2);
    for (size_t i = 0; i < mix.size(); ++i) mix[i] = static_cast<int16_t>((ref[2 * i] + ref[2 * i + 1]) / 2);
    CHECK_EQ(got.size(), static_cast<size_t>(2000));
    if (got.size() == 2000 && mix.size() >= 2000) CHECK_EQ(first_diff(got, mix, 2000), -1L);
}

TEST(ima_adpcm_js_encoder_matches_ffmpeg) {
    auto f = load("ima_js.wav");
    auto ref = s16(load("ima_js.ffmpeg.s16"));
    Info in;
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::None);
    CHECK(in.adpcm());
    CHECK_EQ(in.channels, 1);
    auto got = decode_all(f, in);
    CHECK_EQ(got.size(), static_cast<size_t>(in.frames()));
    CHECK(ref.size() >= got.size());
    if (ref.size() >= got.size()) CHECK_EQ(first_diff(got, ref, got.size()), -1L);
}

TEST(ima_adpcm_short_last_block) {
    // Two whole blocks of the ffmpeg file and 44 bytes of the third: its header and 10 groups of 4 bytes.
    auto f = load("ima_mono.wav");
    auto ref = s16(load("ima_mono.ffmpeg.s16"));
    Info in;
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::None);
    if (f.empty()) return;
    std::vector<uint8_t> data(f.begin() + in.data_offset, f.begin() + in.data_offset + 2 * 256 + 46);  // 2 stray bytes
    auto g = ima_file(1, 256, 505, data);
    Info gi;
    CHECK(audio::wav::parse_memory(g.data(), g.size(), gi) == Error::None);
    CHECK_EQ(gi.data_bytes, 2u * 256 + 44);
    CHECK_EQ(gi.frames(), 2u * 505 + 1 + 10 * 8);
    auto got = decode_all(g, gi);
    CHECK_EQ(got.size(), static_cast<size_t>(gi.frames()));
    if (got.size() == gi.frames()) CHECK_EQ(first_diff(got, ref, got.size()), -1L);
}

TEST(ima_adpcm_rejects_and_clamps) {
    Info in;
    std::vector<uint8_t> block(8, 0);
    auto f = ima_file(1, 6, 5, {0, 0, 0, 0, 0, 0});  // not whole 4-byte groups after the header
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::BadFmt);
    f = ima_file(1, 8, 10, block);  // more frames per block than 8 bytes hold
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::BadFmt);
    f = ima_file(1, 8, 9, block, 3);
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::Bits);
    f = ima_file(3, 24, 9, std::vector<uint8_t>(24, 0));
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::Channels);
    f = ima_file(1, 8, 9, {1, 2, 3});  // shorter than one block header
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::NoData);
    // A step index past 88 is taken as 88, and the samples stay in range.
    f = ima_file(1, 8, 9, {0x00, 0x70, 200, 0, 0x77, 0x77, 0x77, 0x77});
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::None);
    auto got = decode_all(f, in);
    CHECK_EQ(got.size(), static_cast<size_t>(9));
    if (got.size() == 9) {
        CHECK_EQ(got[0], 0x7000);
        CHECK_EQ(got[8], 32767);
    }
    // Fewer frames per block in the header than fit is kept.
    f = ima_file(1, 8, 5, block);
    CHECK(audio::wav::parse_memory(f.data(), f.size(), in) == Error::None);
    CHECK_EQ(in.frames(), 5u);
    // The ADPCM error message is gone; describe() names what is supported.
    CHECK(std::strstr(audio::wav::describe(Error::Bits), "IMA ADPCM") != nullptr);
}
