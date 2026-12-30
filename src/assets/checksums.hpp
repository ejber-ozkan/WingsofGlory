// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace wof::assets {

enum class SourceKind {
    BroderbundAdfZip,
    BroderbundAdf,
    WhdloadZip,
    WhdloadSlave,
    WhdloadDisk1,
    WhdloadLha,
};

struct KnownChecksum {
    SourceKind kind;
    std::string_view label;
    std::size_t size;
    std::string_view crc32;
    std::string_view sha256;
};

struct VerificationResult {
    bool matched = false;
    std::optional<KnownChecksum> known;
    std::size_t actual_size = 0;
    std::string actual_crc32;
    std::string actual_sha256;
};

std::span<const KnownChecksum> known_checksums();
VerificationResult verify_buffer(std::span<const uint8_t> data);

} // namespace wof::assets
