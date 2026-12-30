// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/ilbm_decoder.hpp"
#include "assets/rpck_ppkc.hpp"

#include <cstring>

namespace wof::assets {

namespace {

uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

} // namespace

std::vector<Rgb8> decode_raw_cmap(std::span<const uint8_t> input) {
    std::vector<Rgb8> pal;
    if (input.size() < 8 || std::memcmp(input.data(), "CMAP", 4) != 0) {
        return pal;
    }
    // Note: Wings of Fury standalone .p CMAP files are 104 bytes: 8-byte header + 32*3 RGB bytes
    const std::size_t start = 8;
    const std::size_t count = (input.size() - start) / 3u;
    pal.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        pal.push_back({input[start + i * 3], input[start + i * 3 + 1], input[start + i * 3 + 2]});
    }
    return pal;
}

IlbmImage decode_ilbm(std::span<const uint8_t> input) {
    IlbmImage img;
    std::vector<uint8_t> unpacked;
    std::span<const uint8_t> buf = input;

    if (input.size() >= 4 && std::memcmp(input.data(), "Rpck", 4) == 0) {
        auto dec = decompress_rpck(input);
        if (!dec.ok) {
            img.error = "Rpck decompression failed: " + dec.error;
            return img;
        }
        unpacked = std::move(dec.data);
        buf = unpacked;
    }

    if (buf.size() < 12 || std::memcmp(buf.data(), "FORM", 4) != 0 ||
        std::memcmp(buf.data() + 8, "ILBM", 4) != 0) {
        img.error = "Not an IFF FORM/ILBM file";
        return img;
    }

    bool has_bmhd = false;
    std::span<const uint8_t> body;

    std::size_t pos = 12;
    while (pos + 8 <= buf.size()) {
        const uint8_t* id = buf.data() + pos;
        const uint32_t csize = read_be32(buf.data() + pos + 4);
        pos += 8;
        if (pos + csize > buf.size()) break;

        if (std::memcmp(id, "BMHD", 4) == 0 && csize >= 20) {
            img.width       = read_be16(buf.data() + pos + 0);
            img.height      = read_be16(buf.data() + pos + 2);
            img.num_planes  = buf[pos + 8];
            img.masking     = buf[pos + 9];
            img.compression = buf[pos + 10];
            has_bmhd = true;
        } else if (std::memcmp(id, "CMAP", 4) == 0) {
            const std::size_t colors = csize / 3u;
            img.palette.clear();
            img.palette.reserve(colors);
            for (std::size_t i = 0; i < colors; ++i) {
                img.palette.push_back({
                    buf[pos + i * 3],
                    buf[pos + i * 3 + 1],
                    buf[pos + i * 3 + 2],
                });
            }
        } else if (std::memcmp(id, "BODY", 4) == 0) {
            body = buf.subspan(pos, csize);
        }

        pos += csize + (csize & 1u);
    }

    if (!has_bmhd) {
        img.error = "Missing BMHD chunk in ILBM";
        return img;
    }

    // Palette-only ILBM files (e.g., ocean.p) may have no BODY chunk
    if (body.empty()) {
        img.ok = true;
        return img;
    }

    const std::size_t row_bytes = ((static_cast<std::size_t>(img.width) + 15u) / 16u) * 2u;
    const std::size_t total_planes = img.num_planes + (img.masking == 1 ? 1u : 0u);
    const std::size_t expected_planar = row_bytes * total_planes * img.height;

    std::vector<uint8_t> planar;
    if (img.compression == 0) {
        planar.assign(body.begin(), body.end());
    } else if (img.compression == 1) {
        planar.reserve(expected_planar);
        std::size_t p = 0;
        while (p < body.size() && planar.size() < expected_planar) {
            const int8_t n = static_cast<int8_t>(body[p++]);
            if (n >= 0) {
                const std::size_t cnt = static_cast<std::size_t>(n) + 1u;
                if (p + cnt > body.size()) break;
                planar.insert(planar.end(),
                              body.begin() + static_cast<std::ptrdiff_t>(p),
                              body.begin() + static_cast<std::ptrdiff_t>(p + cnt));
                p += cnt;
            } else if (n != -128) {
                const std::size_t cnt = static_cast<std::size_t>(-static_cast<int>(n)) + 1u;
                if (p >= body.size()) break;
                planar.insert(planar.end(), cnt, body[p++]);
            }
        }
    } else {
        img.error = "Unsupported ILBM compression type";
        return img;
    }

    if (planar.size() < expected_planar) {
        img.error = "Truncated ILBM BODY planar data";
        return img;
    }

    img.indices.assign(static_cast<std::size_t>(img.width) * img.height, 0);
    img.rgba32.resize(static_cast<std::size_t>(img.width) * img.height * 4u);

    for (uint16_t y = 0; y < img.height; ++y) {
        const std::size_t y_base = static_cast<std::size_t>(y) * total_planes * row_bytes;
        for (uint16_t x = 0; x < img.width; ++x) {
            uint8_t idx = 0;
            const std::size_t byte_off = x / 8u;
            const uint8_t bit_mask = static_cast<uint8_t>(0x80u >> (x & 7u));
            for (uint8_t pl = 0; pl < img.num_planes; ++pl) {
                if (planar[y_base + pl * row_bytes + byte_off] & bit_mask) {
                    idx |= static_cast<uint8_t>(1u << pl);
                }
            }
            const std::size_t px = static_cast<std::size_t>(y) * img.width + x;
            img.indices[px] = idx;
            const Rgb8 col = (idx < img.palette.size()) ? img.palette[idx] : Rgb8{idx, idx, idx};
            img.rgba32[px * 4 + 0] = col.r;
            img.rgba32[px * 4 + 1] = col.g;
            img.rgba32[px * 4 + 2] = col.b;
            img.rgba32[px * 4 + 3] = 255;
        }
    }

    img.ok = true;
    return img;
}

namespace {

void push_be16_ilbm(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v & 0xffu));
}

void push_be32_ilbm(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    out.push_back(static_cast<uint8_t>(v & 0xffu));
}

void compress_byterun1_row(std::span<const uint8_t> row, std::vector<uint8_t>& out) {
    std::size_t pos = 0;
    while (pos < row.size()) {
        std::size_t run = 1;
        while (pos + run < row.size() && run < 128u && row[pos + run] == row[pos]) {
            ++run;
        }
        if (run >= 3u) {
            out.push_back(static_cast<uint8_t>(static_cast<int8_t>(1 - static_cast<int>(run))));
            out.push_back(row[pos]);
            pos += run;
            continue;
        }
        const std::size_t lit_start = pos;
        std::size_t lit_len = 0;
        while (pos < row.size() && lit_len < 128u) {
            if (pos + 2u < row.size() && row[pos] == row[pos + 1u] && row[pos] == row[pos + 2u]) {
                break;
            }
            ++pos;
            ++lit_len;
        }
        out.push_back(static_cast<uint8_t>(lit_len - 1u));
        out.insert(out.end(),
                   row.begin() + static_cast<std::ptrdiff_t>(lit_start),
                   row.begin() + static_cast<std::ptrdiff_t>(lit_start + lit_len));
    }
}

} // namespace

std::vector<uint8_t> quantize_rgba_to_palette(
    std::span<const uint8_t> rgba,
    int src_w,
    int src_h,
    int dst_w,
    int dst_h,
    std::span<const Rgb8> palette,
    bool index0_transparent)
{
    std::vector<uint8_t> indices(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h), 0);
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 || palette.empty()) {
        return indices;
    }

    const std::size_t start_idx = (index0_transparent && palette.size() > 1u) ? 1u : 0u;

    for (int y = 0; y < dst_h; ++y) {
        const int sy = (y * src_h) / dst_h;
        for (int x = 0; x < dst_w; ++x) {
            const int sx = (x * src_w) / dst_w;
            const std::size_t p = (static_cast<std::size_t>(sy) * static_cast<std::size_t>(src_w) +
                                   static_cast<std::size_t>(sx)) * 4u;
            const uint8_t r = rgba[p + 0];
            const uint8_t g = rgba[p + 1];
            const uint8_t b = rgba[p + 2];
            const uint8_t a = rgba[p + 3];

            if (index0_transparent && a < 128u) {
                indices[static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) + static_cast<std::size_t>(x)] = 0;
                continue;
            }

            std::size_t best_idx = start_idx;
            int best_dist = 1 << 30;
            for (std::size_t i = start_idx; i < palette.size(); ++i) {
                const int dr = static_cast<int>(r) - static_cast<int>(palette[i].r);
                const int dg = static_cast<int>(g) - static_cast<int>(palette[i].g);
                const int db = static_cast<int>(b) - static_cast<int>(palette[i].b);
                // Perceptual green-weighted Euclidean distance
                const int dist = dr * dr * 2 + dg * dg * 4 + db * db;
                if (dist < best_dist) {
                    best_dist = dist;
                    best_idx = i;
                    if (dist == 0) break;
                }
            }
            indices[static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) + static_cast<std::size_t>(x)] =
                static_cast<uint8_t>(best_idx);
        }
    }
    return indices;
}

std::vector<uint8_t> encode_ilbm(
    uint16_t width,
    uint16_t height,
    uint8_t num_planes,
    uint8_t masking,
    std::span<const Rgb8> palette,
    std::span<const uint8_t> indices,
    bool byte_run1)
{
    std::vector<uint8_t> body;
    const std::size_t row_bytes = ((static_cast<std::size_t>(width) + 15u) / 16u) * 2u;
    std::vector<uint8_t> row_buf(row_bytes, 0);

    for (uint16_t y = 0; y < height; ++y) {
        for (uint8_t pl = 0; pl < num_planes; ++pl) {
            std::fill(row_buf.begin(), row_buf.end(), uint8_t{0});
            const uint8_t pbit = static_cast<uint8_t>(1u << pl);
            for (uint16_t x = 0; x < width; ++x) {
                const uint8_t idx = indices[static_cast<std::size_t>(y) * width + x];
                if (idx & pbit) {
                    row_buf[x / 8u] |= static_cast<uint8_t>(0x80u >> (x & 7u));
                }
            }
            if (byte_run1) {
                compress_byterun1_row(row_buf, body);
            } else {
                body.insert(body.end(), row_buf.begin(), row_buf.end());
            }
        }
    }

    const uint32_t cmap_size = static_cast<uint32_t>(palette.size() * 3u);
    const uint32_t body_size = static_cast<uint32_t>(body.size());
    const uint32_t form_size =
        4u +                                   // "ILBM"
        8u + 20u +                             // "BMHD"
        8u + cmap_size + (cmap_size & 1u) +    // "CMAP"
        8u + body_size + (body_size & 1u);     // "BODY"

    std::vector<uint8_t> out;
    out.reserve(8u + form_size);
    out.insert(out.end(), {'F', 'O', 'R', 'M'});
    push_be32_ilbm(out, form_size);
    out.insert(out.end(), {'I', 'L', 'B', 'M'});

    // BMHD (20 bytes)
    out.insert(out.end(), {'B', 'M', 'H', 'D'});
    push_be32_ilbm(out, 20u);
    push_be16_ilbm(out, width);
    push_be16_ilbm(out, height);
    push_be16_ilbm(out, 0u); // x
    push_be16_ilbm(out, 0u); // y
    out.push_back(num_planes);
    out.push_back(masking == 1u ? 0u : masking); // no interleaved mask plane emitted
    out.push_back(byte_run1 ? 1u : 0u);
    out.push_back(0u); // pad
    push_be16_ilbm(out, 0u); // transparentColor
    out.push_back(10u); // xAspect
    out.push_back(11u); // yAspect
    push_be16_ilbm(out, width);
    push_be16_ilbm(out, height);

    // CMAP
    out.insert(out.end(), {'C', 'M', 'A', 'P'});
    push_be32_ilbm(out, cmap_size);
    for (const auto& c : palette) {
        out.push_back(c.r);
        out.push_back(c.g);
        out.push_back(c.b);
    }
    if (cmap_size & 1u) out.push_back(0u);

    // BODY
    out.insert(out.end(), {'B', 'O', 'D', 'Y'});
    push_be32_ilbm(out, body_size);
    out.insert(out.end(), body.begin(), body.end());
    if (body_size & 1u) out.push_back(0u);

    return out;
}

} // namespace wof::assets
