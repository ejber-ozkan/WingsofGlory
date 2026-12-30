// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/rpck_ppkc.hpp"

#include <algorithm>
#include <cctype>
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

void push_be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v & 0xffu));
}

void push_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    out.push_back(static_cast<uint8_t>(v & 0xffu));
}

} // namespace

RpckResult decompress_rpck(std::span<const uint8_t> input) {
    RpckResult res;
    if (input.size() < 8 || std::memcmp(input.data(), "Rpck", 4) != 0) {
        res.error = "Missing 'Rpck' header";
        return res;
    }

    res.expected_size = read_be32(input.data() + 4);
    res.data.reserve(res.expected_size);

    std::size_t pos = 8;
    while (pos < input.size() && res.data.size() < res.expected_size) {
        const int8_t ctrl = static_cast<int8_t>(input[pos++]);
        if (ctrl < 0) {
            const std::size_t lit = static_cast<std::size_t>(-static_cast<int>(ctrl));
            if (pos + lit > input.size()) {
                res.error = "Truncated literal run in Rpck stream";
                return res;
            }
            res.data.insert(res.data.end(),
                            input.begin() + static_cast<std::ptrdiff_t>(pos),
                            input.begin() + static_cast<std::ptrdiff_t>(pos + lit));
            pos += lit;
        } else {
            const std::size_t run = static_cast<std::size_t>(ctrl) + 1u;
            if (pos >= input.size()) {
                res.error = "Truncated repeat run in Rpck stream";
                return res;
            }
            const uint8_t val = input[pos++];
            res.data.insert(res.data.end(), run, val);
        }
    }

    if (res.data.size() != res.expected_size) {
        res.error = "Rpck decompressed size mismatch: got " + std::to_string(res.data.size()) +
                    ", expected " + std::to_string(res.expected_size);
        return res;
    }

    res.ok = true;
    return res;
}

std::vector<uint8_t> compress_rpck(std::span<const uint8_t> raw) {
    std::vector<uint8_t> out;
    out.reserve(raw.size() + 16u);
    out.push_back('R');
    out.push_back('p');
    out.push_back('c');
    out.push_back('k');
    push_be32(out, static_cast<uint32_t>(raw.size()));

    std::size_t pos = 0;
    while (pos < raw.size()) {
        // Check for a repeat run of at least 3 identical bytes
        std::size_t run = 1;
        while (pos + run < raw.size() && run < 128u && raw[pos + run] == raw[pos]) {
            ++run;
        }
        if (run >= 3u) {
            out.push_back(static_cast<uint8_t>(run - 1u));
            out.push_back(raw[pos]);
            pos += run;
            continue;
        }

        // Accumulate literal bytes (up to 127) until next run of >= 3 identical bytes
        const std::size_t lit_start = pos;
        std::size_t lit_len = 0;
        while (pos < raw.size() && lit_len < 127u) {
            if (pos + 2u < raw.size() && raw[pos] == raw[pos + 1u] && raw[pos] == raw[pos + 2u]) {
                break;
            }
            ++pos;
            ++lit_len;
        }
        out.push_back(static_cast<uint8_t>(static_cast<int8_t>(-static_cast<int>(lit_len))));
        out.insert(out.end(),
                   raw.begin() + static_cast<std::ptrdiff_t>(lit_start),
                   raw.begin() + static_cast<std::ptrdiff_t>(lit_start + lit_len));
    }
    return out;
}

PpkcBank parse_ppkc_bank(std::span<const uint8_t> input) {
    PpkcBank bank;
    std::vector<uint8_t> unpacked;
    std::span<const uint8_t> buf = input;

    if (input.size() >= 4 && std::memcmp(input.data(), "Rpck", 4) == 0) {
        bank.was_rpck = true;
        auto dec = decompress_rpck(input);
        if (!dec.ok) {
            bank.error = "Rpck decompression failed: " + dec.error;
            return bank;
        }
        unpacked = std::move(dec.data);
        buf = unpacked;
    }

    if (buf.size() < 6 || std::memcmp(buf.data(), "PPkc", 4) != 0) {
        bank.error = "Missing 'PPkc' header";
        return bank;
    }

    const uint16_t count = read_be16(buf.data() + 4);
    const std::size_t names_off = 6;
    const std::size_t offsets_off = names_off + static_cast<std::size_t>(count) * 4u;
    const std::size_t data_base = offsets_off + static_cast<std::size_t>(count) * 4u;
    if (data_base > buf.size()) {
        bank.error = "Truncated PPkc header tables";
        return bank;
    }

    bank.shapes.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        ShapeEntry entry;
        entry.name.assign(reinterpret_cast<const char*>(buf.data() + names_off + i * 4u), 4);
        const uint32_t rel_off = read_be32(buf.data() + offsets_off + i * 4u);
        const std::size_t start = data_base + rel_off;
        const std::size_t end = (i + 1 < count)
            ? (data_base + read_be32(buf.data() + offsets_off + (i + 1) * 4u))
            : buf.size();

        if (start > buf.size() || end > buf.size() || end < start) {
            bank.error = "Invalid shape offset in PPkc bank at index " + std::to_string(i);
            return bank;
        }

        entry.raw_record.assign(buf.begin() + static_cast<std::ptrdiff_t>(start),
                                buf.begin() + static_cast<std::ptrdiff_t>(end));
        if (entry.raw_record.size() >= 20) {
            const uint8_t* r = entry.raw_record.data();
            entry.byte_width  = read_be16(r + 0);
            entry.height      = read_be16(r + 2);
            entry.pixel_width = read_be16(r + 4);
            entry.field_06    = read_be16(r + 6);
            entry.hotspot_x   = read_be16(r + 8);
            entry.hotspot_y   = read_be16(r + 10);
            std::memcpy(entry.plane_flags, r + 12, 8);
        }
        bank.shapes.push_back(std::move(entry));
    }

    bank.ok = true;
    return bank;
}

std::vector<uint8_t> build_ppkc_bank(std::span<const ShapeEntry> shapes) {
    std::vector<uint8_t> out;
    out.push_back('P');
    out.push_back('P');
    out.push_back('k');
    out.push_back('c');
    push_be16(out, static_cast<uint16_t>(shapes.size()));

    // 4-char ASCII names table
    for (const auto& s : shapes) {
        for (std::size_t i = 0; i < 4u; ++i) {
            out.push_back(i < s.name.size() ? static_cast<uint8_t>(s.name[i]) : static_cast<uint8_t>(' '));
        }
    }

    // 32-bit relative offsets table (relative to end of offset table)
    uint32_t rel = 0;
    for (const auto& s : shapes) {
        push_be32(out, rel);
        rel += static_cast<uint32_t>(s.raw_record.size());
    }

    // Shape records
    for (const auto& s : shapes) {
        out.insert(out.end(), s.raw_record.begin(), s.raw_record.end());
    }
    return out;
}

std::string sanitize_shape_filename(std::string_view raw_name, std::size_t index) {
    std::string out;
    for (char c : raw_name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '_' || c == '-' || c == '.') {
            out.push_back(static_cast<char>(std::tolower(uc)));
        }
    }
    if (out.empty()) {
        out = "shape_" + std::to_string(index);
    }
    return out;
}

std::vector<uint8_t> decode_ppkc_shape_rgba(const ShapeEntry& shape, std::span<const Rgb8> palette) {
    const std::size_t w = static_cast<std::size_t>(shape.byte_width) * 8u;
    const std::size_t h = static_cast<std::size_t>(shape.height);
    if (w == 0 || h == 0 || shape.raw_record.size() < 20u) return {};

    const std::size_t plane_bytes = static_cast<std::size_t>(shape.byte_width) * h;
    // pf[1] holds bitmask of planes that are constant 1 across the entire sprite raster
    std::vector<uint8_t> indices(w * h, shape.plane_flags[1]);

    std::size_t stored_idx = 0;
    for (int slot = 0; slot < 6; ++slot) {
        const uint8_t mask = shape.plane_flags[2 + slot];
        if (mask == 0) continue;
        const std::size_t base = 20u + stored_idx * plane_bytes;
        ++stored_idx;
        if (base + plane_bytes > shape.raw_record.size()) break;

        for (std::size_t y = 0; y < h; ++y) {
            const std::size_t row_off = base + y * shape.byte_width;
            for (std::size_t bx = 0; bx < shape.byte_width; ++bx) {
                const uint8_t byte = shape.raw_record[row_off + bx];
                if (byte == 0) continue;
                for (std::size_t bit = 0; bit < 8u; ++bit) {
                    if (byte & static_cast<uint8_t>(0x80u >> bit)) {
                        indices[y * w + bx * 8u + bit] |= mask;
                    }
                }
            }
        }
    }

    std::vector<uint8_t> rgba(w * h * 4u, 0);
    for (std::size_t i = 0; i < w * h; ++i) {
        const uint8_t idx = indices[i];
        if (idx == 0) {
            rgba[i * 4 + 0] = 0;
            rgba[i * 4 + 1] = 0;
            rgba[i * 4 + 2] = 0;
            rgba[i * 4 + 3] = 0;
        } else {
            const Rgb8 col = (idx < palette.size()) ? palette[idx] : Rgb8{idx, idx, idx};
            rgba[i * 4 + 0] = col.r;
            rgba[i * 4 + 1] = col.g;
            rgba[i * 4 + 2] = col.b;
            rgba[i * 4 + 3] = 255;
        }
    }
    return rgba;
}

ShapeEntry encode_ppkc_shape_from_rgba(
    const ShapeEntry& orig,
    std::span<const uint8_t> rgba,
    int width,
    int height,
    std::span<const Rgb8> palette,
    uint8_t num_planes)
{
    ShapeEntry out = orig;
    const int dst_w = static_cast<int>(orig.byte_width) * 8;
    const int dst_h = static_cast<int>(orig.height);
    if (dst_w <= 0 || dst_h <= 0 || num_planes == 0 || num_planes > 6) {
        return out;
    }

    const auto indices = quantize_rgba_to_palette(rgba, width, height, dst_w, dst_h, palette, true);
    const std::size_t plane_bytes = static_cast<std::size_t>(orig.byte_width) * static_cast<std::size_t>(dst_h);

    std::memset(out.plane_flags, 0, sizeof(out.plane_flags));
    std::vector<std::vector<uint8_t>> stored_planes;

    for (uint8_t p = 0; p < num_planes; ++p) {
        const uint8_t bit_flag = static_cast<uint8_t>(1u << p);
        std::vector<uint8_t> plane(plane_bytes, 0);
        bool any_one = false;
        bool any_zero = false;

        for (int y = 0; y < dst_h; ++y) {
            for (int bx = 0; bx < static_cast<int>(orig.byte_width); ++bx) {
                uint8_t b = 0;
                for (int bit = 0; bit < 8; ++bit) {
                    const uint8_t idx = indices[static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) +
                                                static_cast<std::size_t>(bx * 8 + bit)];
                    if (idx & bit_flag) {
                        b |= static_cast<uint8_t>(0x80u >> bit);
                        any_one = true;
                    } else {
                        any_zero = true;
                    }
                }
                plane[static_cast<std::size_t>(y) * orig.byte_width + static_cast<std::size_t>(bx)] = b;
            }
        }

        if (!any_one) {
            out.plane_flags[0] |= bit_flag; // constant-0 plane
        } else if (!any_zero) {
            out.plane_flags[1] |= bit_flag; // constant-1 plane
        } else {
            // Deduplicate identical stored planes (authentic PPkc optimization)
            int match = -1;
            for (std::size_t s = 0; s < stored_planes.size(); ++s) {
                if (stored_planes[s] == plane) {
                    match = static_cast<int>(s);
                    break;
                }
            }
            if (match >= 0) {
                out.plane_flags[2 + match] |= bit_flag;
            } else if (stored_planes.size() < 6u) {
                out.plane_flags[2 + stored_planes.size()] |= bit_flag;
                stored_planes.push_back(std::move(plane));
            }
        }
    }

    out.raw_record.clear();
    out.raw_record.reserve(20u + stored_planes.size() * plane_bytes);
    push_be16(out.raw_record, out.byte_width);
    push_be16(out.raw_record, out.height);
    push_be16(out.raw_record, out.pixel_width);
    push_be16(out.raw_record, out.field_06);
    push_be16(out.raw_record, out.hotspot_x);
    push_be16(out.raw_record, out.hotspot_y);
    for (int i = 0; i < 8; ++i) out.raw_record.push_back(out.plane_flags[i]);
    for (const auto& pl : stored_planes) {
        out.raw_record.insert(out.raw_record.end(), pl.begin(), pl.end());
    }
    return out;
}

} // namespace wof::assets
