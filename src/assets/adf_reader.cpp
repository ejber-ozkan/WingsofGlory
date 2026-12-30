// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/adf_reader.hpp"

#include <algorithm>
#include <cctype>

namespace wof::assets {

namespace {

constexpr std::size_t kSectorSize = 512;
constexpr std::size_t kDdBlocks = 1760;
constexpr std::size_t kDdAdfSize = kSectorSize * kDdBlocks; // 901,120 bytes
constexpr uint32_t kRootBlock = 880;

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

int32_t read_be32s(const uint8_t* p) {
    return static_cast<int32_t>(read_be32(p));
}

std::string to_lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

std::optional<std::span<const uint8_t>> AdfImage::find_case_insensitive(std::string_view path) const {
    const std::string target = to_lower(path);
    for (const auto& [k, v] : files) {
        if (to_lower(k) == target) {
            return std::span<const uint8_t>(v);
        }
    }
    return std::nullopt;
}

AdfParseResult parse_adf(std::span<const uint8_t> adf_bytes) {
    AdfParseResult result;
    if (adf_bytes.size() != kDdAdfSize) {
        result.error = "Expected 901,120-byte Amiga DD ADF image";
        return result;
    }
    if (adf_bytes[0] != 'D' || adf_bytes[1] != 'O' || adf_bytes[2] != 'S') {
        result.error = "Missing 'DOS' bootblock magic";
        return result;
    }

    auto block = [&](uint32_t n) -> const uint8_t* {
        if (n >= kDdBlocks) return nullptr;
        return adf_bytes.data() + static_cast<std::size_t>(n) * kSectorSize;
    };

    const uint8_t* rb = block(kRootBlock);
    if (!rb || read_be32(rb) != 2u || read_be32s(rb + 508) != 1) {
        result.error = "Invalid AmigaDOS root block at sector 880";
        return result;
    }

    result.image.is_ffs = (adf_bytes[3] & 1u) != 0;
    const uint8_t vol_len = std::min<uint8_t>(rb[432], 30u);
    result.image.volume_name.assign(reinterpret_cast<const char*>(rb + 433), vol_len);

    auto walk_dir = [&](auto&& self, uint32_t dir_blk, const std::string& prefix, int depth) -> bool {
        if (depth > 16) return false;
        const uint8_t* b = block(dir_blk);
        if (!b) return false;

        for (int i = 0; i < 72; ++i) {
            uint32_t ptr = read_be32(b + 24 + i * 4);
            int chain_guard = 0;
            while (ptr != 0 && ++chain_guard < 512) {
                const uint8_t* eb = block(ptr);
                if (!eb) return false;

                const int32_t sec_type = read_be32s(eb + 508);
                const uint8_t nlen = std::min<uint8_t>(eb[432], 30u);
                const std::string ename(reinterpret_cast<const char*>(eb + 433), nlen);
                const std::string full = prefix.empty() ? ename : (prefix + "/" + ename);

                if (sec_type == 2) {
                    if (!self(self, ptr, full, depth + 1)) return false;
                } else if (sec_type == -3) {
                    const uint32_t fsize = read_be32(eb + 324);
                    std::vector<uint8_t> content;
                    content.reserve(fsize);

                    uint32_t ext = ptr;
                    uint32_t rem = fsize;
                    int ext_guard = 0;
                    while (ext != 0 && rem > 0 && ++ext_guard < 2048) {
                        const uint8_t* xb = block(ext);
                        if (!xb) return false;
                        const uint32_t high_seq = std::min<uint32_t>(read_be32(xb + 8), 72u);
                        for (uint32_t k = 0; k < high_seq && rem > 0; ++k) {
                            const uint32_t db_ptr = read_be32(xb + 308 - k * 4);
                            const uint8_t* db = block(db_ptr);
                            if (!db) return false;
                            if (result.image.is_ffs) {
                                const uint32_t take = std::min<uint32_t>(512u, rem);
                                content.insert(content.end(), db, db + take);
                                rem -= take;
                            } else {
                                const uint32_t dsize = read_be32(db + 12);
                                const uint32_t take = std::min<uint32_t>({dsize, rem, 488u});
                                content.insert(content.end(), db + 24, db + 24 + take);
                                rem -= take;
                            }
                        }
                        ext = read_be32(xb + 504);
                    }
                    result.image.files.emplace(full, std::move(content));
                }

                ptr = read_be32(eb + 496);
            }
        }
        return true;
    };

    if (!walk_dir(walk_dir, kRootBlock, "", 0)) {
        result.error = "Corrupt directory chain in ADF image";
        return result;
    }

    result.ok = true;
    return result;
}

} // namespace wof::assets
