// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/hunk_parser.hpp"

#include <cstring>

namespace wof::assets {

namespace {

constexpr uint32_t kHunkCode   = 0x3e9u;
constexpr uint32_t kHunkData   = 0x3eau;
constexpr uint32_t kHunkBss    = 0x3ebu;
constexpr uint32_t kHunkReloc32 = 0x3ecu;
constexpr uint32_t kHunkSymbol = 0x3f0u;
constexpr uint32_t kHunkDebug  = 0x3f1u;
constexpr uint32_t kHunkEnd    = 0x3f2u;
constexpr uint32_t kHunkHeader = 0x3f3u;

bool read_be32(std::span<const uint8_t> data, std::size_t& pos, uint32_t& out) {
    if (pos + 4 > data.size()) return false;
    out = (static_cast<uint32_t>(data[pos]) << 24) |
          (static_cast<uint32_t>(data[pos + 1]) << 16) |
          (static_cast<uint32_t>(data[pos + 2]) << 8) |
          static_cast<uint32_t>(data[pos + 3]);
    pos += 4;
    return true;
}

} // namespace

HunkExecutable parse_amiga_hunk(std::span<const uint8_t> data) {
    HunkExecutable exe;
    std::size_t pos = 0;
    uint32_t magic = 0;
    if (!read_be32(data, pos, magic) || magic != kHunkHeader) {
        exe.error = "Not an Amiga Hunk executable (missing 0x000003F3 HUNK_HEADER)";
        return exe;
    }

    // Resident library names (terminated by 0)
    while (true) {
        uint32_t nlongs = 0;
        if (!read_be32(data, pos, nlongs)) {
            exe.error = "Unexpected EOF in HUNK_HEADER resident library table";
            return exe;
        }
        if (nlongs == 0) break;
        const std::size_t skip = static_cast<std::size_t>(nlongs) * 4u;
        if (pos + skip > data.size()) {
            exe.error = "Unexpected EOF skipping resident library name";
            return exe;
        }
        pos += skip;
    }

    uint32_t num_hunks = 0, first_hunk = 0, last_hunk = 0;
    if (!read_be32(data, pos, num_hunks) ||
        !read_be32(data, pos, first_hunk) ||
        !read_be32(data, pos, last_hunk) ||
        last_hunk < first_hunk) {
        exe.error = "Invalid hunk count header";
        return exe;
    }

    const uint32_t seg_count = last_hunk - first_hunk + 1;
    exe.segments.resize(seg_count);
    for (uint32_t i = 0; i < seg_count; ++i) {
        uint32_t raw_sz = 0;
        if (!read_be32(data, pos, raw_sz)) {
            exe.error = "Unexpected EOF reading hunk size table";
            return exe;
        }
        exe.segments[i].index = first_hunk + i;
        exe.segments[i].mem_type = static_cast<HunkMemType>((raw_sz >> 30) & 3u);
        exe.segments[i].alloc_size = (raw_sz & 0x3fffffffu) * 4u;
    }

    uint32_t cur = 0;
    while (pos < data.size() && cur < seg_count) {
        uint32_t raw_type = 0;
        if (!read_be32(data, pos, raw_type)) break;
        const uint32_t htype = raw_type & 0x3fffffffu;

        if (htype == kHunkCode || htype == kHunkData) {
            uint32_t nlongs = 0;
            if (!read_be32(data, pos, nlongs)) {
                exe.error = "Unexpected EOF reading HUNK_CODE/DATA length";
                return exe;
            }
            const std::size_t nbytes = static_cast<std::size_t>(nlongs) * 4u;
            if (pos + nbytes > data.size()) {
                exe.error = "Unexpected EOF reading HUNK_CODE/DATA payload";
                return exe;
            }
            exe.segments[cur].kind = (htype == kHunkCode) ? HunkKind::Code : HunkKind::Data;
            exe.segments[cur].bytes.assign(data.begin() + static_cast<std::ptrdiff_t>(pos),
                                           data.begin() + static_cast<std::ptrdiff_t>(pos + nbytes));
            pos += nbytes;
        } else if (htype == kHunkBss) {
            uint32_t nlongs = 0;
            if (!read_be32(data, pos, nlongs)) {
                exe.error = "Unexpected EOF reading HUNK_BSS length";
                return exe;
            }
            exe.segments[cur].kind = HunkKind::Bss;
            exe.segments[cur].alloc_size = std::max(exe.segments[cur].alloc_size, nlongs * 4u);
        } else if (htype == kHunkReloc32) {
            while (true) {
                uint32_t count = 0;
                if (!read_be32(data, pos, count)) {
                    exe.error = "Unexpected EOF in HUNK_RELOC32";
                    return exe;
                }
                if (count == 0) break;
                uint32_t target = 0;
                if (!read_be32(data, pos, target)) {
                    exe.error = "Unexpected EOF reading HUNK_RELOC32 target";
                    return exe;
                }
                for (uint32_t i = 0; i < count; ++i) {
                    uint32_t off = 0;
                    if (!read_be32(data, pos, off)) {
                        exe.error = "Unexpected EOF reading HUNK_RELOC32 offset";
                        return exe;
                    }
                    exe.segments[cur].relocs.push_back({target, off});
                }
            }
        } else if (htype == kHunkSymbol) {
            while (true) {
                uint32_t nlongs = 0;
                if (!read_be32(data, pos, nlongs)) {
                    exe.error = "Unexpected EOF in HUNK_SYMBOL";
                    return exe;
                }
                if (nlongs == 0) break;
                const std::size_t nbytes = static_cast<std::size_t>(nlongs) * 4u;
                if (pos + nbytes + 4 > data.size()) {
                    exe.error = "Unexpected EOF reading HUNK_SYMBOL entry";
                    return exe;
                }
                std::string name(reinterpret_cast<const char*>(data.data() + pos), nbytes);
                while (!name.empty() && name.back() == '\0') name.pop_back();
                pos += nbytes;
                uint32_t val = 0;
                read_be32(data, pos, val);
                exe.segments[cur].symbols.push_back({std::move(name), val});
            }
        } else if (htype == kHunkDebug) {
            uint32_t nlongs = 0;
            if (!read_be32(data, pos, nlongs)) {
                exe.error = "Unexpected EOF in HUNK_DEBUG";
                return exe;
            }
            const std::size_t skip = static_cast<std::size_t>(nlongs) * 4u;
            if (pos + skip > data.size()) {
                exe.error = "Unexpected EOF skipping HUNK_DEBUG";
                return exe;
            }
            pos += skip;
        } else if (htype == kHunkEnd) {
            ++cur;
        } else {
            // Stop gracefully on trailing hunk extensions after all segments are read
            break;
        }
    }

    exe.ok = (cur == seg_count);
    if (!exe.ok) {
        exe.error = "Incomplete hunk list (parsed " + std::to_string(cur) + " of " + std::to_string(seg_count) + ")";
    }
    return exe;
}

} // namespace wof::assets
