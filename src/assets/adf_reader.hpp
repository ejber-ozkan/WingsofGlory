// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace wof::assets {

struct AdfImage {
    std::string volume_name;
    bool is_ffs = false;
    std::map<std::string, std::vector<uint8_t>> files;

    std::optional<std::span<const uint8_t>> find_case_insensitive(std::string_view path) const;
};

struct AdfParseResult {
    bool ok = false;
    std::string error;
    AdfImage image;
};

AdfParseResult parse_adf(std::span<const uint8_t> adf_bytes);

} // namespace wof::assets
