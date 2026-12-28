// Encode RGBA pixels as PNG bytes or a file without a renderer.
// Each call owns its buffers and can run on any thread. Invalid input
// returns an empty vector or false. RFC 1950, 1951 and 2083 define the format.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace caliper::embed {

namespace detail {

inline uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) noexcept {
    static const std::array<uint32_t, 256> kTable = []() {
        std::array<uint32_t, 256> t{};
        for (uint32_t n = 0; n < 256u; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[n] = c;
        }
        return t;
    }();
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = kTable[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

inline uint32_t adler32(const uint8_t* data, size_t len) noexcept {
    constexpr uint32_t kMod = 65521u;
    uint32_t s1 = 1u;
    uint32_t s2 = 0u;
    size_t i = 0;
    while (i < len) {
        const size_t end = (std::min)(len, i + static_cast<size_t>(4096u));
        for (; i < end; ++i) {
            s1 += data[i];
            s2 += s1;
        }
        s1 %= kMod;
        s2 %= kMod;
    }
    return (s2 << 16) | s1;
}

inline void append_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

inline void append_png_chunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
    append_be32(out, static_cast<uint32_t>(len));
    const auto* type_bytes = reinterpret_cast<const uint8_t*>(type);
    out.insert(out.end(), type_bytes, type_bytes + 4);
    if (len > 0 && data != nullptr) {
        out.insert(out.end(), data, data + len);
    }
    uint32_t crc = crc32_update(0u, type_bytes, 4u);
    if (len > 0 && data != nullptr) {
        crc = crc32_update(crc, data, len);
    }
    append_be32(out, crc);
}

}  // namespace detail

// Encode tightly packed or strided 8-bit RGBA pixels into a standards-compliant
// PNG byte stream using RFC 1950 zlib + RFC 1951 stored deflate blocks.
inline std::vector<uint8_t> encode_png(const uint8_t* rgba, int width, int height, int stride_bytes = 0) {
    if (rgba == nullptr || width <= 0 || height <= 0) return {};
    const uint64_t w64 = static_cast<uint64_t>(width);
    const uint64_t h64 = static_cast<uint64_t>(height);
    if (w64 > 0x7FFFFFFFull / 4ull) return {};
    const size_t row_bytes = static_cast<size_t>(w64 * 4ull);
    if (stride_bytes < 0) return {};
    const size_t stride = stride_bytes == 0 ? row_bytes : static_cast<size_t>(stride_bytes);
    if (stride < row_bytes) return {};

    const uint64_t scanline_bytes = 1ull + static_cast<uint64_t>(row_bytes);
    const uint64_t max_size = static_cast<uint64_t>((std::numeric_limits<size_t>::max)());
    if (h64 > max_size / scanline_bytes) return {};
    const size_t raw_len = static_cast<size_t>(h64 * scanline_bytes);

    std::vector<uint8_t> raw;
    raw.reserve(raw_len);
    for (int y = 0; y < height; ++y) {
        raw.push_back(0x00u);  // PNG filter type 0 (None)
        const uint8_t* row = rgba + static_cast<size_t>(y) * stride;
        raw.insert(raw.end(), row, row + row_bytes);
    }

    constexpr size_t kMaxStoredBlock = 65535u;
    const size_t num_blocks = raw.size() / kMaxStoredBlock + 1u;
    if (raw.size() > max_size - 6u || num_blocks > (max_size - 6u - raw.size()) / 5u) return {};
    std::vector<uint8_t> zlib_stream;
    zlib_stream.reserve(2u + raw.size() + num_blocks * 5u + 4u);
    zlib_stream.push_back(0x78u);  // CMF: deflate, 32 KiB window
    zlib_stream.push_back(0x01u);  // FLG: no dict, fastest level, FCHECK (0x7801 % 31 == 0)

    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t chunk = (std::min)(kMaxStoredBlock, raw.size() - pos);
        const bool is_final = (pos + chunk == raw.size());
        const uint16_t len16 = static_cast<uint16_t>(chunk);
        const uint16_t nlen16 = static_cast<uint16_t>(~len16);
        zlib_stream.push_back(is_final ? 0x01u : 0x00u);
        zlib_stream.push_back(static_cast<uint8_t>(len16 & 0xFFu));
        zlib_stream.push_back(static_cast<uint8_t>((len16 >> 8) & 0xFFu));
        zlib_stream.push_back(static_cast<uint8_t>(nlen16 & 0xFFu));
        zlib_stream.push_back(static_cast<uint8_t>((nlen16 >> 8) & 0xFFu));
        zlib_stream.insert(zlib_stream.end(), raw.data() + pos, raw.data() + pos + chunk);
        pos += chunk;
    }
    detail::append_be32(zlib_stream, detail::adler32(raw.data(), raw.size()));

    std::vector<uint8_t> png;
    png.reserve(8u + 25u + zlib_stream.size() + 24u + 12u);
    static const uint8_t kSignature[8] = {0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au};
    png.insert(png.end(), kSignature, kSignature + 8);

    std::vector<uint8_t> ihdr;
    ihdr.reserve(13u);
    detail::append_be32(ihdr, static_cast<uint32_t>(width));
    detail::append_be32(ihdr, static_cast<uint32_t>(height));
    ihdr.push_back(8u);  // 8-bit depth
    ihdr.push_back(6u);  // RGBA truecolor with alpha
    ihdr.push_back(0u);  // deflate compression
    ihdr.push_back(0u);  // adaptive filtering
    ihdr.push_back(0u);  // no interlace
    detail::append_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());

    constexpr size_t kMaxIdatChunk = 0x40000000u;
    size_t zpos = 0;
    while (zpos < zlib_stream.size()) {
        const size_t chunk = (std::min)(kMaxIdatChunk, zlib_stream.size() - zpos);
        detail::append_png_chunk(png, "IDAT", zlib_stream.data() + zpos, chunk);
        zpos += chunk;
    }
    detail::append_png_chunk(png, "IEND", nullptr, 0u);
    return png;
}

inline bool write_png(const std::string& path, const uint8_t* rgba, int width, int height,
                      int stride_bytes = 0) {
    if (path.empty()) return false;
    const std::vector<uint8_t> png = encode_png(rgba, width, height, stride_bytes);
    if (png.empty()) return false;
    std::ofstream out(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    out.flush();
    return out.good();
}

}  // namespace caliper::embed
