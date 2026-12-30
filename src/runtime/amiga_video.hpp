// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace wof::runtime {

struct M68kCpu;

// Exact Amiga OCS/ECS Copper + Bitplane + Blitter hardware video subsystem.
// Renders into a 640x200 RGBA8888 framebuffer (320px Lo-Res doubled to 640px,
// 640px Hi-Res cockpit dashboard rendered 1:1).
struct AmigaVideo {
    static constexpr int kWidth  = 640;
    static constexpr int kHeight = 200;

    std::vector<uint32_t> framebuffer; // kWidth * kHeight RGBA8888 (0xAABBGGRR)

    // Custom chip registers (0x000..0x1FF, indexed by byte offset >> 1)
    std::array<uint16_t, 256> regs{};

    // Active Copper list pointer ($DFF080/$DFF082)
    uint32_t cop1lc = 0;

    AmigaVideo() : framebuffer(static_cast<std::size_t>(kWidth) * kHeight, 0xff000000u) {}

    // Handle a 16-bit write to $DFF000 + offset
    void write_reg(M68kCpu& cpu, uint16_t offset, uint16_t val);

    // Handle a 16-bit read from $DFF000 + offset
    uint16_t read_reg(uint16_t offset) const;

    // Execute the active Copper list and rasterize one 640x200 RGBA32 frame
    void render_frame(const M68kCpu& cpu);

private:
    void execute_blitter(M68kCpu& cpu, uint16_t bltsize);
};

} // namespace wof::runtime
