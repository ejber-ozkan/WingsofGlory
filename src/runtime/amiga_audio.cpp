// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/amiga_audio.hpp"
#include "runtime/m68k_cpu.hpp"

#include <algorithm>
#include <cmath>

namespace wof::runtime {

void AmigaAudio::write_dmacon(uint16_t val) {
    std::lock_guard<std::mutex> lock(mutex);
    const uint16_t prev = dmacon;
    if (val & 0x8000u) dmacon |= (val & 0x7fffu);
    else               dmacon &= static_cast<uint16_t>(~(val & 0x7fffu));

    const bool master_dma = (dmacon & 0x0200u) != 0; // DMAEN
    for (int i = 0; i < 4; ++i) {
        const uint16_t bit = static_cast<uint16_t>(1u << i);
        const bool now_on = master_dma && ((dmacon & bit) != 0);
        const bool was_on = ((prev & 0x0200u) != 0) && ((prev & bit) != 0);
        ch[i].dma_enabled = now_on;
        if (now_on && !was_on) {
            // Rising edge of AUDxEN reloads DMA pointer/length and immediately signals AUDx INTREQ
            // (authentic Paula hardware: notifies CPU that shadow registers latched and next buffer can be queued).
            ch[i].cur_addr = ch[i].lc & 0x00fffffeu;
            ch[i].cur_bytes = static_cast<uint32_t>(ch[i].len) * 2u;
            ch[i].phase = 0.0;
            intreq |= static_cast<uint16_t>(1u << (7 + i));
        }
    }
}

void AmigaAudio::write_intreq(uint16_t val) {
    std::lock_guard<std::mutex> lock(mutex);
    if (val & 0x8000u) intreq |= (val & 0x7fffu);
    else               intreq &= static_cast<uint16_t>(~(val & 0x7fffu));
}

uint16_t AmigaAudio::read_intreq() const {
    std::lock_guard<std::mutex> lock(mutex);
    return intreq;
}

void AmigaAudio::write_reg(uint16_t offset, uint16_t val) {
    if (offset < 0x0a0u || offset >= 0x0e0u) return;
    std::lock_guard<std::mutex> lock(mutex);
    const int idx = (offset - 0x0a0u) >> 4;
    const uint16_t sub = offset & 0x0fu;
    auto& c = ch[idx];
    switch (sub) {
        case 0x0: c.lc = (c.lc & 0x0000ffffu) | (static_cast<uint32_t>(val) << 16); break;
        case 0x2: c.lc = (c.lc & 0xffff0000u) | (val & 0xfffeu); break;
        case 0x4: c.len = val; break;
        case 0x6: c.per = (val < 124u) ? 124u : val; break;
        case 0x8: c.vol = (val > 64u) ? 64u : val; break;
        case 0xa: c.sample = static_cast<int8_t>(val >> 8); break;
        default: break;
    }
}

void AmigaAudio::mix_stereo(const M68kCpu& cpu, int16_t* out_lr, int num_frames) {
    std::lock_guard<std::mutex> lock(mutex);
    const bool silent = muted || master_volume <= 0.001f;

    const std::size_t ram_sz = cpu.ram.size();
    for (int f = 0; f < num_frames; ++f) {
        float left = 0.0f;
        float right = 0.0f;

        for (int i = 0; i < 4; ++i) {
            auto& c = ch[i];
            if (!c.dma_enabled || c.cur_bytes == 0) continue;

            const double rate = kPaulaClockPal / static_cast<double>(c.per);
            c.phase += rate / static_cast<double>(kSampleRate);
            while (c.phase >= 1.0) {
                c.phase -= 1.0;
                if (c.cur_addr < ram_sz) {
                    c.sample = static_cast<int8_t>(cpu.ram[c.cur_addr]);
                }
                ++c.cur_addr;
                if (--c.cur_bytes == 0) {
                    // Signal audio channel DMA completion interrupt bit (7..10)
                    intreq |= static_cast<uint16_t>(1u << (7 + i));
                    // Loop from AUDxLC / AUDxLEN until Level-4 ISR disables DMA
                    c.cur_addr = ch[i].lc & 0x00fffffeu;
                    c.cur_bytes = static_cast<uint32_t>(ch[i].len) * 2u;
                    if (c.cur_bytes == 0) break;
                }
            }

            if (c.vol == 0) continue;
            const float s = (static_cast<float>(c.sample) / 128.0f) * (static_cast<float>(c.vol) / 64.0f);
            // Classic Amiga L-R-R-L with 75%/25% crossfeed for natural headphone stereo
            if (i == 0 || i == 3) {
                left  += s * 0.75f;
                right += s * 0.25f;
            } else {
                left  += s * 0.25f;
                right += s * 0.75f;
            }
        }

        if (silent) {
            out_lr[f * 2 + 0] = 0;
            out_lr[f * 2 + 1] = 0;
        } else {
            const float scale = 16000.0f * master_volume;
            const int32_t l = std::clamp<int32_t>(static_cast<int32_t>(left * scale), -32767, 32767);
            const int32_t r = std::clamp<int32_t>(static_cast<int32_t>(right * scale), -32767, 32767);
            out_lr[f * 2 + 0] = static_cast<int16_t>(l);
            out_lr[f * 2 + 1] = static_cast<int16_t>(r);
        }
    }
}

} // namespace wof::runtime
