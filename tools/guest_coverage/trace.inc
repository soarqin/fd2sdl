/* 仅用于本地 DOSBox 0.74-3 normal 解释器。客户程序不打补丁，不写客户内存。
 * 每个地址首次取指时核对至多 15 字节。最终只验证实际指令长度以内的字节。 */
#include "keyboard.h"
#include "vga.h"
#include <unistd.h>
#include <cstdlib>
#include <cstdint>
#include <cstring>

namespace guest_pc {
using U = uint32_t;
static constexpr U max_code = 0x50000;
static unsigned char code[max_code], match[max_code], watched[max_code], frame[64000];
static U hits[max_code], base[3], segment, data_seg, code_size, entry, key, age, until, signal_va, total;
static U anchor[4], recent[32], cursor;
static int channel = -1;

static void transfer(void *ptr, size_t count, bool send) {
    auto p = static_cast<unsigned char *>(ptr);
    while (count) {
        auto n = send ? write(channel, p, count) : read(channel, p, count);
        if (n <= 0) throw 1;
        p += n;
        count -= n;
    }
}
static U receive() {
    U x;
    transfer(&x, sizeof(x), false);
    return x;
}
static void respond(U x) { transfer(&x, sizeof(x), true); }
static void snapshot(unsigned char *p, U at, U n) {
    for (U i = 0; i < n; ++i) p[i] = mem_readb(at + i);
}

static void identify(U pc) {
    if (!cpu.code.big || SegPhys(cs) || pc <= entry || ((pc ^ entry) & 15) ||
        mem_readb(pc) != 0xeb || mem_readw(pc+2) != 0x4157 ||
        mem_readd(pc+4) != 0x4d4f4354) return;
    base[0] = pc - entry;
    segment = SegValue(cs);
    data_seg = SegValue(ds);
    snapshot(code, base[0], code_size);
    for (int i = 0; i < 2; ++i) {
        U relocated;
        memcpy(&relocated, code + anchor[2*i], 4);
        base[i+1] = relocated - anchor[2*i+1];
    }
    signal_va = 0x10000 + entry;
}

static inline void sample(U pc) {
    if (!base[0]) {
        if (code_size) identify(pc);
        if (!base[0]) return;
    }
    U off = pc - base[0];
    if (off >= code_size || SegValue(cs) != segment || !cpu.code.big || SegPhys(cs)) return;
    if (!hits[off]) {
        U i = 0;
        while (i < 15 && off+i < code_size && mem_readb(pc+i) == code[off+i]) ++i;
        match[off] = i;
        ++total;
    }
    if (hits[off] != UINT32_MAX) ++hits[off];
    recent[cursor++ & 31] = off + 0x10000;
    if (watched[off] && !signal_va) signal_va = off + 0x10000;
}

static void poll() {
    if (channel < 0) {
        const char *s = getenv("FD_GUEST_FD");
        if (!s) return;
        channel = atoi(s);
        code_size = receive();
        entry = receive();
        if (channel < 3 || code_size > max_code || entry+16 >= code_size) throw 1;
        for (U &v : anchor) v = receive();
        if (anchor[0]+4 > code_size || anchor[2]+4 > code_size) throw 1;
    }
    if (++age < until && !signal_va) return;
    respond(age);
    respond(signal_va);
    respond(total);
    signal_va = 0;
    for (;;) {
        switch (receive()) {
        case 1: {
            U ms = receive(), next = receive();
            if (!ms || ms > 120000 || next >= KBD_LAST) throw 1;
            if (key != next) {
                if (key) KEYBOARD_AddKey(KBD_KEYS(key), false);
                if (next) KEYBOARD_AddKey(KBD_KEYS(next), true);
                key = next;
            }
            until = age + ms;
            return;
        }
        case 2:
            for (U v : base) respond(v);
            respond(segment);
            respond(data_seg);
            transfer(code, code_size, true);
            break;
        case 3:
            transfer(hits, 4*code_size, true);
            transfer(match, code_size, true);
            break;
        case 4:
            respond(vga.mode == M_VGA);
            respond(vga.config.display_start);
            snapshot(frame, 0xa0000, sizeof(frame));
            transfer(frame, sizeof(frame), true);
            static_assert(sizeof(RGBEntry) == 3, "unexpected DAC");
            transfer(vga.dac.rgb, sizeof(vga.dac.rgb), true);
            break;
        case 5:
            for (U i = 0; i < 32; ++i) respond(recent[(cursor+i) & 31]);
            break;
        case 6: {
            memset(watched, 0, code_size);
            U n = receive();
            if (n > 4096) throw 1;
            while (n--) {
                U index = receive() - 0x10000;
                if (index >= code_size) throw 1;
                watched[index] = 1;
            }
            break;
        }
        case 7: {
            U addr = receive(), n = receive();
            if (n > sizeof(frame) || addr > 0x1000000-n) throw 1;
            snapshot(frame, addr, n);
            transfer(frame, n, true);
            break;
        }
        case 8:
            respond(0x454e4421);
            throw 1; // DOSBox 的正常退出路径
        default: throw 1;
        }
    }
}
}
void fd_guest_tick() { guest_pc::poll(); }
