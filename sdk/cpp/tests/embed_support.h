#pragma once
#include <doctest/doctest.h>

#include <caliper/embed.hpp>
#include <caliper/services/metrics_v1.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool require_gpu_env() {
    const char* v = std::getenv("CALIPER_REQUIRE_GPU");
    return v != nullptr && std::strcmp(v, "1") == 0;
}

bool handle_no_gpu(const std::string& reason) {
    if (require_gpu_env()) {
        FAIL("CALIPER_REQUIRE_GPU=1 but " << reason);
        return false;
    }
    std::cout << "GPU test skipped: " << reason << "\n";
    return true;
}

fs::path fresh_scratch_dir(const std::string& name) {
    const fs::path dir = fs::path(CALIPER_CPP_TEST_SCRATCH_DIR) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

int count_bright_pixels(const caliper::embed::RgbaImage& img) {
    int n = 0;
    for (size_t i = 0; i + 3u < img.pixels.size(); i += 4u) {
        uint8_t m = img.pixels[i];
        if (img.pixels[i + 1u] > m) m = img.pixels[i + 1u];
        if (img.pixels[i + 2u] > m) m = img.pixels[i + 2u];
        if (m > 80u) ++n;
    }
    return n;
}

bool has_nonzero_rgb(const caliper::embed::RgbaImage& img) {
    for (size_t i = 0; i + 3u < img.pixels.size(); i += 4u) {
        if (img.pixels[i] != 0u || img.pixels[i + 1u] != 0u || img.pixels[i + 2u] != 0u) return true;
    }
    return false;
}

// Strict parser for PNG files encoded with uncompressed (stored) deflate blocks
// and filter type 0 (None). Verifies 8-byte PNG signature, chunk CRC32s, IHDR
// dimensions/format, zlib header checksum, stored deflate LEN/NLEN integrity,
// Adler32 checksum, and optionally returns decoded RGBA8 pixels.
bool verify_png_bytes(const std::vector<uint8_t>& bytes, int expect_w, int expect_h,
                      std::vector<uint8_t>* out_rgba = nullptr) {
    static const uint8_t kSig[8] = {0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au};
    if (bytes.size() < 8u + 25u + 12u) return false;
    if (std::memcmp(bytes.data(), kSig, 8u) != 0) return false;

    size_t pos = 8u;
    bool seen_ihdr = false;
    bool seen_iend = false;
    std::vector<uint8_t> zlib_data;

    while (pos + 12u <= bytes.size()) {
        const uint32_t len = read_be32(bytes.data() + pos);
        const char* type = reinterpret_cast<const char*>(bytes.data() + pos + 4u);
        pos += 8u;
        if (pos + static_cast<size_t>(len) + 4u > bytes.size()) return false;
        const uint8_t* payload = bytes.data() + pos;
        const uint32_t got_crc = read_be32(payload + len);
        uint32_t expect_crc = caliper::embed::detail::crc32_update(
            0u, reinterpret_cast<const uint8_t*>(type), 4u);
        if (len > 0u) {
            expect_crc = caliper::embed::detail::crc32_update(expect_crc, payload, len);
        }
        if (got_crc != expect_crc) return false;

        if (std::memcmp(type, "IHDR", 4u) == 0) {
            if (seen_ihdr || len != 13u) return false;
            const int w = static_cast<int>(read_be32(payload));
            const int h = static_cast<int>(read_be32(payload + 4u));
            if (w != expect_w || h != expect_h) return false;
            if (payload[8] != 8u || payload[9] != 6u || payload[10] != 0u || payload[11] != 0u ||
                payload[12] != 0u) {
                return false;
            }
            seen_ihdr = true;
        } else if (std::memcmp(type, "IDAT", 4u) == 0) {
            if (!seen_ihdr || seen_iend) return false;
            zlib_data.insert(zlib_data.end(), payload, payload + len);
        } else if (std::memcmp(type, "IEND", 4u) == 0) {
            if (len != 0u || got_crc != 0xAE426082u) return false;
            seen_iend = true;
        }
        pos += static_cast<size_t>(len) + 4u;
    }
    if (!seen_ihdr || !seen_iend || pos != bytes.size()) return false;
    if (zlib_data.size() < 6u) return false;

    // Zlib header check (CMF/FLG)
    const uint16_t hdr = (static_cast<uint16_t>(zlib_data[0]) << 8) | zlib_data[1];
    if ((zlib_data[0] & 0x0Fu) != 8u || (hdr % 31u) != 0u) return false;

    // Decode stored deflate blocks
    std::vector<uint8_t> raw;
    size_t zpos = 2u;
    const size_t zend = zlib_data.size() - 4u;
    bool saw_final = false;
    while (zpos < zend) {
        if (zpos + 5u > zend) return false;
        const uint8_t bheader = zlib_data[zpos];
        const bool is_final = (bheader & 0x01u) != 0u;
        const uint8_t btype = (bheader >> 1) & 0x03u;
        if (btype != 0u) return false;
        const uint16_t blen = static_cast<uint16_t>(zlib_data[zpos + 1u]) |
                              (static_cast<uint16_t>(zlib_data[zpos + 2u]) << 8);
        const uint16_t bnlen = static_cast<uint16_t>(zlib_data[zpos + 3u]) |
                               (static_cast<uint16_t>(zlib_data[zpos + 4u]) << 8);
        if (static_cast<uint16_t>(~blen) != bnlen) return false;
        zpos += 5u;
        if (zpos + blen > zend) return false;
        raw.insert(raw.end(), zlib_data.data() + zpos, zlib_data.data() + zpos + blen);
        zpos += blen;
        if (is_final) {
            saw_final = true;
            break;
        }
    }
    if (!saw_final || zpos != zend) return false;

    const uint32_t got_adler = read_be32(zlib_data.data() + zend);
    const uint32_t expect_adler = caliper::embed::detail::adler32(raw.data(), raw.size());
    if (got_adler != expect_adler) return false;

    const size_t row_bytes = static_cast<size_t>(expect_w) * 4u;
    if (raw.size() != static_cast<size_t>(expect_h) * (1u + row_bytes)) return false;
    if (out_rgba != nullptr) {
        out_rgba->clear();
        out_rgba->reserve(static_cast<size_t>(expect_h) * row_bytes);
    }
    for (int y = 0; y < expect_h; ++y) {
        const size_t off = static_cast<size_t>(y) * (1u + row_bytes);
        if (raw[off] != 0u) return false;
        if (out_rgba != nullptr) {
            out_rgba->insert(out_rgba->end(), raw.data() + off + 1u, raw.data() + off + 1u + row_bytes);
        }
    }
    return true;
}

std::vector<uint8_t> read_file_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<float> make_ramp_f32(int w, int h, float lo = 0.0f, float hi = 1.0f) {
    std::vector<float> out(static_cast<size_t>(w) * static_cast<size_t>(h), 0.0f);
    const float denom = (w * h > 1) ? static_cast<float>(w * h - 1) : 1.0f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float t = static_cast<float>(y * w + x) / denom;
            out[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
                lo + t * (hi - lo);
        }
    }
    return out;
}

}  // namespace

namespace embed_test {
bool has_points();
void set_unsupported_renderer(caliper::embed::CoreOptions&);
void verify_points(caliper::embed::Core&, int count);
}
