/* Read-only MMCE protocol adapter.
 * Dynamically resolves XSIO2MAN (>= 0x102) exports 24..26 from LOADCORE's
 * live library table; no hardcoded ROM addresses or ROMVER table needed.
 */
#include <loadcore.h>
#include <sio2man.h>
#include "mmce_transport.h"

#define MMCE_CHUNK 16384u
/* SIO2 clocks (24 MHz) between /ACK low and the next byte. The sd2psx pulls /ACK low only
 * when the byte is ready, so the wait adds nothing but time. SCPH-70008, 1 MB, same sum in
 * all cases: 0.91 s with 5 (MMCEMAN's value), 0.71 s with 0. */
#define MMCE_ACK_WAIT 0u
/* One read command of mmce_stream(). The firmware updates its screen only between commands,
 * and each command costs a pass of its main loop. */
#define MMCE_STREAM_CMD (256u * 1024u)

static void (*rom_sio2_mc_init)(void);
static void (*rom_sio2_reset)(void);
static uint8_t mmce_blocks[2][MMCE_CHUNK] __attribute__((aligned(64)));
#define mmce_cache mmce_blocks[0]
static uint32_t mmce_length, mmce_position, mmce_cache_base, mmce_cache_size;
static int mmce_fd, mmce_active;

static int mmce_resolve_sio2man(void) {
    iop_library_t *lib = GetLoadcoreInternalData()->let_next;
    while (lib) {
        const uint8_t *n = (const uint8_t *)lib->name;
        if (n[0] == 's' && n[1] == 'i' && n[2] == 'o' && n[3] == '2' &&
            n[4] == 'm' && n[5] == 'a' && n[6] == 'n' && n[7] == 0 &&
            lib->version >= 0x102) {
            void **exp = (void **)lib->exports;
            if (exp[24] && exp[25] && exp[26]) {
                rom_sio2_mc_init = (void (*)(void))exp[24];
                rom_sio2_reset = (void (*)(void))exp[26];
                return 1;
            }
        }
        lib = lib->prev;
    }
    return 0;
}

static uint32_t mmce_port = 2u;
static uint32_t mmce_get_slot(void) { return mmce_port - 2u; }

static void mmce_td_init(sio2_transfer_data_t *td) {
    uint32_t *p = (uint32_t *)td;
    for (uint32_t i = 0; i < sizeof(*td) / 4u; ++i)
        p[i] = 0;
    /* Physical slot 1 is SIO2 port 2, slot 2 is port 3 */
    td->port_ctrl1[mmce_port] = 0xff020005u;
    td->port_ctrl2[mmce_port] = 0x0000ffffu | (MMCE_ACK_WAIT << 16);
}

static int mmce_pio(uint8_t *tx, uint32_t nt, uint8_t *rx, uint32_t nr) {
    sio2_transfer_data_t td;
    mmce_td_init(&td);
    td.regdata[0] = mmce_port | 0x40u | (nt << 8) | (nr << 18);
    td.in_size = nt;
    td.out_size = nr;
    td.in = tx;
    td.out = rx;
    for (uint32_t i = 0; i < nr; ++i)
        rx[i] = 0;
    int result = mmce_transfer(&td);
    return (result == 1 && !(td.stat6c & 0x8000u)) ? 0 : -1;
}

static __attribute__((noinline)) uint32_t mmce_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int mmce_seek(uint32_t offset, uint8_t whence) {
    uint8_t tx[9] = {0x8b, 0x44, 0xff, 0, 0, 0, 0, 0, 0}, rx[14];
    tx[3] = (uint8_t)mmce_fd;
    tx[4] = offset >> 24;
    tx[5] = offset >> 16;
    tx[6] = offset >> 8;
    tx[7] = offset;
    tx[8] = whence;
    rom_sio2_mc_init();
    int result = mmce_pio(tx, 9, rx, 14);
    rom_sio2_reset();
    if (result < 0 || rx[1] != 0xaa)
        return -1;
    uint32_t pos = mmce_be32(rx + 9);
    if (pos > 0x7fffffffu)
        return -1;
    mmce_position = pos;
    return (int)pos;
}

static int mmce_close(void) {
    uint8_t tx[6] = {0x8b, 0x41, 0xff, 0, 0xff, 0xff}, rx[6];
    tx[3] = (uint8_t)mmce_fd;
    rom_sio2_mc_init();
    int result = mmce_pio(tx, 6, rx, 6);
    rom_sio2_reset();
    mmce_active = 0;
    return (result < 0 || rx[1] != 0xaa || rx[4] != 0) ? -1 : 0;
}

static int mmce_read_begin(uint32_t size) {
    uint8_t tx[10] = {0x8b, 0x42, 0xff, 0, 0, 0, 0, 0, 0, 0xff}, rx[10];
    tx[4] = (uint8_t)mmce_fd;
    tx[5] = size >> 24;
    tx[6] = size >> 16;
    tx[7] = size >> 8;
    tx[8] = size;
    rom_sio2_mc_init();
    return (mmce_pio(tx, 10, rx, 10) < 0 || rx[1] != 0xaa || rx[9] != 0) ? -1 : 0;
}

/* Starts the next packet, up to 4 KB; returns its size. */
static uint32_t mmce_packet_start(sio2_transfer_data_t *td, uint8_t *buffer, uint32_t left) {
    uint32_t elements = left / 256u;
    mmce_td_init(td);
    if (elements > 16u)
        elements = 16u;
    if (elements) {
        for (uint32_t i = 0; i < elements; ++i)
            td->regdata[i] = mmce_port | 0x40u | 0x20u | (256u << 18);
        td->out_dma.addr = buffer;
        td->out_dma.size = 64;
        td->out_dma.count = elements;
        left = elements * 256u;
    } else {
        td->regdata[0] = mmce_port | 0x40u | (left << 18);
        td->out_size = left;
        td->out = buffer;
    }
    mmce_start(td);
    return left;
}

static int mmce_packet_wait(sio2_transfer_data_t *td) {
    return (mmce_wait(td) == 1 && !(td->stat6c & 0x8000u)) ? 0 : -1;
}

/* The card tells how many bytes it has really read. */
static int mmce_read_end(uint32_t size) {
    uint8_t rx[6];
    if (mmce_pio(rx, 0, rx, 6) < 0)
        return -1;
    return mmce_be32(rx + 1) == size ? 0 : -1;
}

static int mmce_read(uint8_t *buffer, uint32_t size) {
    sio2_transfer_data_t td;
    if (!size || size > MMCE_CHUNK || ((uint32_t)buffer & 3u))
        return -1;
    int result = mmce_read_begin(size);
    for (uint32_t done = 0; result == 0 && done < size;) {
        done += mmce_packet_start(&td, buffer + done, size - done);
        result = mmce_packet_wait(&td);
    }
    if (result == 0)
        result = mmce_read_end(size);
    rom_sio2_reset();
    return result;
}

static int mmce_open(void) {
    uint8_t tx[5] = {0x8b, 0x40, 0xff, 0, 0xff}, rx[3];
    static uint8_t name[] = "/PSBBN/BB_MMCE.ELF";
    mmce_active = 0;
    mmce_cache_size = 0;
    if (!mmce_resolve_sio2man())
        return -1;
    for (uint32_t port = 2u; port <= 3u; ++port) {
        mmce_port = port;
        rom_sio2_mc_init();
        int result = mmce_pio(tx, 5, rx, 2);
        if (result == 0 && rx[1] == 0xaa) {
            result = mmce_pio(name, sizeof(name), rx, 0);
            if (result == 0) {
                result = mmce_pio(tx, 0, rx, 3);
                if (result == 0 && rx[1] != 0xff) {
                    mmce_fd = rx[1];
                    mmce_active = 1;
                }
            }
        }
        rom_sio2_reset();
        if (mmce_active)
            break;
    }
    if (!mmce_active)
        return -1;
    int length = mmce_seek(0, 2);
    if (length < 52 || (uint32_t)length > (29u * 1024u * 1024u) || mmce_seek(0, 0) != 0) {
        mmce_close();
        return -2;
    }
    mmce_length = (uint32_t)length;
    return 0;
}

static int mmce_read_page(uint32_t page, uint8_t *buffer) {
    uint32_t pos = page * 512u;
    if (page > mmce_length / 512u || pos >= mmce_length)
        return -1;
    if (!mmce_cache_size || pos < mmce_cache_base || pos >= mmce_cache_base + mmce_cache_size) {
        uint32_t base = pos & ~(MMCE_CHUNK - 1u);
        uint32_t size = mmce_length - base;
        if (size > MMCE_CHUNK)
            size = MMCE_CHUNK;
        mmce_cache_size = 0;
        if (mmce_position != base && mmce_seek(base, 0) != (int)base)
            return -1;
        if (mmce_read(mmce_cache, size) < 0)
            return -1;
        mmce_position = base + size;
        mmce_cache_base = base;
        mmce_cache_size = size;
    }
    uint32_t left = mmce_length - pos;
    if (left > 512u)
        left = 512u;
    for (uint32_t i = 0; i < 512u; ++i)
        buffer[i] = (i < left) ? mmce_cache[pos - mmce_cache_base + i] : 0;
    return 0;
}

/* Reads file bytes straight into EE RAM at dest (16-byte aligned), not writing at or above dest_end.
 * While a packet comes from the card, the previous block goes to the EE and the CPU sums the
 * previous packet. Like load_elf(): adds to rel[1], leaves the last bytes below 16 in rel[6..9]. */
static __attribute__((noinline)) int mmce_stream(uint32_t offset, uint32_t size, uint32_t dest,
                                                 uint32_t dest_end, uint32_t *rel) {
    sio2_transfer_data_t td;
    int sent[2] = {0, 0}, result = 0;
    uint32_t sum = 0, command_end = 0, command_size = 0;
    const uint8_t *last = mmce_cache;
    uint32_t last_size = 0;

    if (!size)
        return 0;
    mmce_cache_size = 0;
    if (mmce_position != offset && mmce_seek(offset, 0) != (int)offset)
        return -3;
    for (uint32_t done = 0; done < size;) {
        uint32_t at = done % MMCE_CHUNK, block = (done / MMCE_CHUNK) & 1u;
        uint8_t *buffer = mmce_blocks[block];
        if (done == command_end) {
            command_size = size - done;
            if (command_size > MMCE_STREAM_CMD)
                command_size = MMCE_STREAM_CMD;
            command_end = done + command_size;
            if (mmce_read_begin(command_size) < 0) {
                result = -3;
                break;
            }
        }
        if (at == 0 && sent[block] && dma_wait(sent[block]) < 0) {
            result = -2;
            break;
        }
        uint32_t n = mmce_packet_start(&td, buffer + at, command_end - done);
        sum += sum_words(last, last_size);
        last_size = 0;
        if (mmce_packet_wait(&td) < 0) {
            result = -3;
            break;
        }
        last = buffer + at;
        last_size = n;
        done += n;
        at += n;
        if (at == MMCE_CHUNK || done == size) {
            uint32_t target = dest + done - at, length = (at + 15u) & ~15u;
            for (uint32_t i = at; i < length; ++i)
                buffer[i] = 0;
            if (length > dest_end - target)
                length = (dest_end - target) & ~15u;
            for (uint32_t i = length; i < at; ++i)
                ((uint8_t *)(rel + 6))[i - length] = buffer[i];
            sent[block] = length ? dma_start(buffer, target, length) : 0;
            if (length && sent[block] <= 0) {
                result = -2;
                break;
            }
        }
        if (done == command_end) {
            result = mmce_read_end(command_size) < 0 ? -3 : 0;
            rom_sio2_reset();
            if (result < 0)
                return result;
        }
    }
    if (result < 0) {
        rom_sio2_reset();
        return result;
    }
    rel[1] += sum + sum_words(last, last_size);
    mmce_position = offset + size;
    for (uint32_t i = 0; i < 2u; ++i)
        if (sent[i] && dma_wait(sent[i]) < 0)
            return -2;
    return 0;
}

static int mmce_finish(int loaded) {
    int result = 0;
    if (loaded >= 0 && mmce_position != mmce_length) {
        if (mmce_seek(mmce_length - 1u, 0) < 0 || mmce_read(mmce_cache, 1) < 0)
            result = -1;
    }
    if (mmce_close() < 0)
        result = -1;
    return result;
}
