// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <mutex>

namespace wof::runtime {

struct M68kCpu;

// Exact Amiga OCS Paula 4-channel 8-bit signed PCM DMA audio synthesizer.
// Channels 0 & 3 pan left, Channels 1 & 2 pan right (classic Amiga L-R-R-L,
// blended slightly for comfortable modern headphone listening).
struct AmigaAudio {
    static constexpr int kSampleRate = 44100;
    static constexpr double kPaulaClockPal = 3546895.0;

    struct Channel {
        uint32_t lc = 0;         // AUDxLC (DMA start address in Chip RAM)
        uint16_t len = 0;        // AUDxLEN (length in 16-bit words)
        uint16_t per = 400;      // AUDxPER (period in Paula clock ticks)
        uint16_t vol = 0;        // AUDxVOL (0..64)

        bool dma_enabled = false;
        uint32_t cur_addr = 0;
        uint32_t cur_bytes = 0;
        double phase = 0.0;
        int8_t sample = 0;
    };

    std::array<Channel, 4> ch{};
    uint16_t dmacon = 0x0200u; // DMAEN is already enabled by Kickstart 1.3 at boot
    uint16_t intreq = 0;       // $DFF01E/$DFF09C audio channel completion flags (bits 7..10)
    float master_volume = 0.85f;
    bool muted = false;
    mutable std::mutex mutex;

    void write_dmacon(uint16_t val);
    void write_intreq(uint16_t val);
    uint16_t read_intreq() const;
    void write_reg(uint16_t offset, uint16_t val);

    // Mix `num_frames` stereo interleaved int16 frames from Chip RAM
    void mix_stereo(const M68kCpu& cpu, int16_t* out_lr, int num_frames);
};

} // namespace wof::runtime
