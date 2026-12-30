// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace wof::assets {

std::string sha256_hex(std::span<const uint8_t> data);
uint32_t crc32_compute(std::span<const uint8_t> data);
std::string crc32_hex(std::span<const uint8_t> data);

} // namespace wof::assets
