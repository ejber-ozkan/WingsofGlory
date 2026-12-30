// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/checksums.hpp"
#include "assets/sha256.hpp"

#include <array>

namespace wof::assets {

namespace {

constexpr std::array<KnownChecksum, 6> kKnownChecksums = {{
    {
        SourceKind::BroderbundAdfZip,
        "Wings of Fury (1990)(Broderbund).zip",
        350916,
        "3e4d07ca",
        "2c0ee83d6c6f5c13dd2d50ed684189b4eabb0ca18a43a42d31f3243a048a4e1b",
    },
    {
        SourceKind::BroderbundAdf,
        "Wings of Fury (1990)(Broderbund).adf",
        901120,
        "1f355766",
        "d5381b6a1194ee9216e623fe00802f82eb43c14be17449e034b1ce4e0cc08f16",
    },
    {
        SourceKind::WhdloadZip,
        "WingsOfFury_v1.0.zip",
        434166,
        "c42f7326",
        "a57453f173149aaf0f471d450122c1a0e27ca2ec5e89c5d1cb6c1033a063f9f5",
    },
    {
        SourceKind::WhdloadSlave,
        "WingsOfFury.Slave (v1.0)",
        1332,
        "db4d1821",
        "746cb345318a07ff026402b1d2385f05088480acd5c6669abb13e88aa40cc113",
    },
    {
        SourceKind::WhdloadDisk1,
        "WHDLoad WingsOfFury/data/Disk.1",
        901120,
        "23c05dc1",
        "654d34be35dea389d470e226308b394f454bf4a7d555b7676ed74faf970ac082",
    },
    {
        SourceKind::WhdloadLha,
        "Wings Of Fury.lha (WHDLoad)",
        366410,
        "74a2d476",
        "59537413d393858489bd426b47f6eb42b660633e8dddb96801bb62e35c6850b5",
    },
}};

} // namespace

std::span<const KnownChecksum> known_checksums() {
    return kKnownChecksums;
}

VerificationResult verify_buffer(std::span<const uint8_t> data) {
    VerificationResult res;
    res.actual_size = data.size();
    res.actual_crc32 = crc32_hex(data);
    res.actual_sha256 = sha256_hex(data);

    for (const auto& k : kKnownChecksums) {
        if (k.size == res.actual_size && k.sha256 == res.actual_sha256) {
            res.matched = true;
            res.known = k;
            break;
        }
    }
    return res;
}

} // namespace wof::assets
