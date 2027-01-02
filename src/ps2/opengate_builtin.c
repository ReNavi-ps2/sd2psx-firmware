#include "reset_bin_trace.h"
#include "opengate_builtin.h"
#include "card_emu/opengate_ecc_layout.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "sd.h"
#include "pico.h"
#include "hardware/timer.h"
#include "debug.h"
#include "opengate_builtin_data.inc"
/* v137: boot.irx lives in flash, not on the SD card. */
#include "opengate_boot_irx.inc"

#ifndef OPENGATE_ELF_BASE_PAGE
#define OPENGATE_ELF_BASE_PAGE 86u
#endif

#if LOG_LEVEL_PS2_CM == 0
    #define log(x...)
#else
    #define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_PS2_CM, level, fmt, ##x)
#endif

static void oglog_session_start(void);
void opengate_log_write(uint32_t page, const void *data);
void opengate_log_note(const char *what);

#define SCRATCH_PAGES 8
static struct {uint32_t page;uint8_t data[512];} scratch[SCRATCH_PAGES];
static unsigned used;

static uint32_t irx_size = 0;
static uint32_t irx_pages = 0;

static int elf_fd = -1;
#ifndef OPENGATE_QUIET
static int log_fd = -1;
#endif
static uint32_t elf_size = 0;
static uint32_t elf_pages = 0;
static bool elf_header_traced = false;
static volatile opengate_diag_t diag = OPENGATE_DIAG_IDLE;
static uint8_t restore_read_mask = 0;

/* Set around the look-ahead read so its side effects are not traced. */
static volatile bool readahead_active = false;
/* Card return: set on core 1 when the console requests the last BOOT.ELF page;
 * consumed on core 0 once the bus has then been quiet (see ps2_cardman_task). */
static volatile bool elf_done = false;
static volatile uint32_t last_req_us = 0;
/* Stall detection: set on core 1, evaluated on core 0. */
static volatile bool req_seen = false;
static volatile bool trigger_seen = false;
static uint32_t busy_us = 0;
/* For the screen. Kept after the card goes away, cleared by the next mount. */
#define MARK_NONE 0xffu
#define BOOT_DONE_SHOW_US 15000000u
#define BOOT_FAILED_SHOW_US 60000000u
static enum { BOOT_NONE, BOOT_NO_ELF, BOOT_WAIT, BOOT_DONE, BOOT_FAILED } boot_state;
static bool boot_stalled; /* boot_end_us is the time of the failure */
static volatile uint8_t last_mark = MARK_NONE;  /* last checkpoint, see oglog_page_name() */
static volatile bool irx_seen = false;
static volatile uint32_t elf_read = 0;
static uint32_t elf_start_us, elf_end_us, elf_sd_us; /* time of the ELF reads, and the SD card part of it */
static volatile uint32_t first_req_us = 0;
static uint32_t boot_us, boot_end_us;
/* boot.irx follows the trigger page within milliseconds. */
#define STALL_AFTER_TRIGGER_US 2000000u
/* Card was read but the trigger page was not reached. */
#define STALL_NO_TRIGGER_US    15000000u
/* boot.irx was read: it waits up to 2 s for the EE, then loads the ELF. */
#define STALL_LOADER_US        10000000u
#define TRACE_LOG_MAX 28  /* FW25: "OG:" + 28 = two 16-char OLED lines */
static volatile uint8_t trace_log[TRACE_LOG_MAX];
static volatile uint8_t trace_used = 0;

void opengate_builtin_readahead(bool active) {
    readahead_active = active;
}

/* FW25: the last slot is reserved for '~', so a full log is never mistaken
 * for a complete one. */
static void __not_in_flash_func(trace_push)(char c) {
    if (trace_used < TRACE_LOG_MAX - 1)
        trace_log[trace_used++] = (uint8_t)c;
    else if (trace_used == TRACE_LOG_MAX - 1)
        trace_log[trace_used++] = (uint8_t)'~';
}

static void __not_in_flash_func(trace_note)(uint32_t page) {
    /* page 62000 + index -> one character; '.' marks an unused slot. */
    static const char codes[] = "01........ABCDEFG...KLMNO0123456789ABCDEF";
    uint32_t i = page - OPENGATE_TRACE_DMA_START_PAGE;
    trace_push(i < (sizeof(codes) - 1) ? codes[i] : '?');
}

/* One character per kind of page, the first time it is served. */
static void __not_in_flash_func(trace_once)(char c) {
    for (unsigned i = 0; i < trace_used; i++)
        if (trace_log[i] == (uint8_t)c)
            return;
    trace_push(c);
}

/* True for the diagnostic checkpoint pages the BOOT.IRX / trampoline read.
 * The command path must not prefetch page+1 for these: mcman reads one raw
 * page at a time, so a prefetch would log a checkpoint nobody asked for
 * (that is where the impossible OG:...ABC... and ...FG came from). */
bool __not_in_flash_func(opengate_builtin_is_trace_page)(uint32_t page) {
    (void)page;
    return false;
}

unsigned opengate_builtin_trace_str(char *out, unsigned max) {
    unsigned n = 0;
    if (trace_used == 0 || max < 8)
        return 0;
    out[n++] = 'O';
    out[n++] = 'G';
    out[n++] = ':';
    for (unsigned i = 0; i < trace_used && (n + 1) < max; i++)
        out[n++] = (char)trace_log[i];
    out[n] = 0;
    return n;
}

bool opengate_builtin_started(void) {
    return req_seen;
}

void opengate_builtin_cancel(void) {
    boot_state = BOOT_NONE;
}

/* After each SD read of the ELF over MMCE; start_us is when the read began. */
void opengate_builtin_elf_progress(uint64_t offset, uint32_t start_us) {
    uint32_t now = time_us_32();
    if (!elf_sd_us)
        elf_start_us = start_us;
    elf_sd_us += now - start_us;
    elf_end_us = now;
    elf_read = (uint32_t)offset;
}

/* Where the boot stopped, from the last checkpoint. */
static const char *boot_error(void) {
    if (!trigger_seen)
        return "Not read fully";
    if (!irx_seen)
        return "Exploit failed";
    switch (last_mark) {
        case MARK_NONE: return "Err: stage2";
        case 0: case 1: case 14: return "Err: EE DMA";
        case 2: case 3: return "Err: IOP module";
        case 9: return "Err: EE no reply";
        case 12: case 13: return "Bad BB_MMCE.ELF";
        case 15: case 16: return "ELF read error";
        default: return "Loader stopped";
    }
}

void opengate_builtin_status(opengate_status_t *status) {
    *status = (opengate_status_t){ .view = OPENGATE_VIEW_NONE, .detail = "", .hint = "" };
    switch (boot_state) {
        case BOOT_NONE:
            break;
        case BOOT_WAIT:
            /* This view stays during the exploit: a redraw takes time on the core that serves the card. */
            status->view = OPENGATE_VIEW_WAIT;
            if (last_mark >= 10 && last_mark <= 11 && elf_size) {
                status->view = OPENGATE_VIEW_LOADING;
                status->percent = (int)((uint64_t)elf_read * 10u / elf_size) * 10;
                if (status->percent > 100)
                    status->percent = 100;
            }
            break;
        case BOOT_DONE:
            status->view = OPENGATE_VIEW_DONE;
            status->tenths = boot_us / 100000u;
            if (time_us_32() - boot_end_us >= BOOT_DONE_SHOW_US)
                boot_state = BOOT_NONE;
            break;
        case BOOT_NO_ELF:
            status->view = OPENGATE_VIEW_FAILED;
            status->detail = "Copy BB_MMCE.ELF";
            status->hint = "to PSBBN/ on SD";
            break;
        case BOOT_FAILED:
            status->view = OPENGATE_VIEW_FAILED;
            status->detail = boot_error();
            status->hint = "Restart the PS2";
            break;
    }
    /* The normal card is back in the slot by now, so its screen has to come back too. */
    if (status->view == OPENGATE_VIEW_FAILED && boot_stalled && time_us_32() - boot_end_us >= BOOT_FAILED_SHOW_US)
        boot_state = BOOT_NONE;
}

void opengate_builtin_note_card_return(void) {
    if (elf_sd_us) {
        char text[64];
        snprintf(text, sizeof(text), "ELF over MMCE: %lu bytes, %lu ms, SD card %lu ms", (unsigned long)elf_read,
                 (unsigned long)((elf_end_us - elf_start_us) / 1000u), (unsigned long)(elf_sd_us / 1000u));
        opengate_log_note(text);
    }
    opengate_log_note("switching back to the normal card");
    if (diag == OPENGATE_DIAG_IRX_READ)
        diag = OPENGATE_DIAG_CARD_RETURN;
}

bool opengate_builtin_has_irx(void) {
    return irx_pages > 0;
}

uint32_t opengate_builtin_irx_pages(void) {
    return irx_pages;
}

bool opengate_builtin_has_elf(void) {
    return (elf_fd >= 0 && elf_pages > 0);
}

uint32_t opengate_builtin_elf_pages(void) {
    return elf_pages;
}

void opengate_builtin_reset(void) {
    if (boot_state == BOOT_WAIT || (boot_state == BOOT_NO_ELF && !boot_stalled))
        boot_state = BOOT_NONE;
    used = 0;
    restore_read_mask = 0;
    /* Keep the last observation visible after switching away from the boot card. */
    irx_size = 0;
    irx_pages = 0;

    if (elf_fd >= 0) {
        sd_close(elf_fd);
        elf_fd = -1;
    }
    elf_size = 0;
    elf_pages = 0;
    elf_header_traced = false;
    readahead_active = false;
    elf_done = false;
    req_seen = false;
    busy_us = time_us_32();
}

bool opengate_builtin_take_elf_done(uint32_t quiet_us) {
    if (!elf_done || (time_us_32() - last_req_us) < quiet_us)
        return false;
    elf_done = false;
    boot_us = last_req_us - first_req_us;
    boot_end_us = time_us_32();
    boot_state = last_mark >= 12 && last_mark != MARK_NONE ? BOOT_FAILED : BOOT_DONE;
    boot_stalled = boot_state == BOOT_FAILED;
    return true;
}

bool opengate_builtin_stalled(bool armed, bool busy) {
    if (!req_seen)
        return false;
    /* Read the core 1 timestamp first: taken after now, it could be newer. */
    uint32_t req = last_req_us;
    uint32_t now = time_us_32();
    if (busy)
        busy_us = now;
    uint32_t idle = now - req;
    if (now - busy_us < idle)
        idle = now - busy_us;
    uint32_t limit = !armed ? STALL_LOADER_US :
                     trigger_seen ? STALL_AFTER_TRIGGER_US : STALL_NO_TRIGGER_US;
    if (idle < limit)
        return false;
    if (boot_state != BOOT_NO_ELF)
        boot_state = BOOT_FAILED;
    boot_end_us = now;
    boot_stalled = true;
    opengate_log_note(!armed ? "STALL: boot.irx was read, but BOOT.ELF was not finished" :
                      trigger_seen ? "STALL: trigger page was read, but the exploit did not start" :
                      "STALL: trigger page was never read");
    return true;
}

bool opengate_builtin_owns_fd(int fd) {
#ifndef OPENGATE_QUIET
    if (fd == log_fd)
        return true;
#endif
    return fd == elf_fd;
}

void opengate_builtin_mount(void) {
    reset_bin_record(28,1);
    opengate_builtin_reset();
    trigger_seen = irx_seen = false;
    last_mark = MARK_NONE;
    elf_read = 0;
    elf_sd_us = 0;

    // v137: BOOT.IRX is embedded in the firmware; any SD copy is ignored.
    irx_size = OPENGATE_EMBEDDED_IRX_SIZE;
    irx_pages = (irx_size + 511) / 512;
    log(LOG_INFO, "OpenGate: embedded BOOT.IRX (%lu bytes, %lu pages)\n",
        (unsigned long)irx_size, (unsigned long)irx_pages);

    // Check if PSBBN/BB_MMCE.ELF exists on the SD card
    elf_fd = sd_open("PSBBN/BB_MMCE.ELF", O_RDONLY);

    if (elf_fd >= 0) {
        elf_size = sd_filesize(elf_fd);
        if (elf_size > 0 && elf_size <= OPENGATE_MAX_ELF_SIZE) {
            elf_pages = (elf_size + 511) / 512;
            log(LOG_INFO, "OpenGate: Mounted BOOT.ELF (%lu bytes, %lu pages)\n",
                (unsigned long)elf_size, (unsigned long)elf_pages);
        } else {
            sd_close(elf_fd);
            elf_fd = -1;
            elf_size = 0;
            elf_pages = 0;
        }
    }

    diag = irx_pages == 0 ? OPENGATE_DIAG_IRX_MISSING :
           elf_fd < 0 ? OPENGATE_DIAG_ELF_MISSING : OPENGATE_DIAG_FILES_READY;
    boot_state = elf_fd < 0 ? BOOT_NO_ELF : BOOT_WAIT;
    boot_stalled = false;
    oglog_session_start();
}

static const uint8_t *lookup(uint32_t page) {
    unsigned lo=0,hi=sizeof(gb_pages)/sizeof(gb_pages[0]);
    while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(gb_pages[mid].page<page)lo=mid+1;else hi=mid;}
    if(lo==sizeof(gb_pages)/sizeof(gb_pages[0]) || gb_pages[lo].page!=page)return NULL;
    return gb_blob+gb_pages[lo].offset;
}

static inline int32_t elf_phys_to_logical(uint32_t phys) {
    if (phys < 86u || phys >= 16288u) return -1;
    if (phys < 594u) return (int32_t)(phys - 86u);
    if (phys < 10324u) {
        uint32_t off = phys - 594u;
        if ((off & 511u) < 2u) return -1;
        return (int32_t)(508u + (off >> 9) * 510u + ((off & 511u) - 2u));
    }
    return (int32_t)(10198u + (phys - 10324u));
}

int opengate_builtin_read(uint32_t page, void *out, bool raw) {
    if (page >= OPENGATE_CARD_PAGES) return -1;
    if (!raw) {
        for (unsigned i = 0; i < used; i++) {
            if (scratch[i].page == page) {
                memcpy(out, scratch[i].data, 512);
                return 0;
            }
        }
    }

    // BOOT.IRX, served from the embedded copy in flash
    if (irx_pages && page >= OPENGATE_IRX_BASE_PAGE && page < (OPENGATE_IRX_BASE_PAGE + irx_pages)) {
        /* A real first IRX page starts a new attempt. Preserve the preceding
         * trace across card return/reset until this exact point, so an early
         * IOP reset cannot erase the only evidence of where the chain stopped. */
        if (!readahead_active && page == OPENGATE_IRX_BASE_PAGE)
            trace_used = 0;
        uint32_t offset = (page - OPENGATE_IRX_BASE_PAGE) * 512;
        memset(out, 0, 512);
        uint32_t expected = irx_size - offset;
        if (expected > 512) expected = 512;
        memcpy(out, og_boot_irx + offset, expected);
        int read_result = (int)expected;
        if (readahead_active) return 0;
        trace_once(read_result == (int)expected ? 'i' : 'x');
        if (read_result != (int)expected) { diag = OPENGATE_DIAG_SD_ERROR; opengate_log_note("SD READ ERROR in BOOT.IRX"); }
        else if (elf_fd >= 0 && diag != OPENGATE_DIAG_SD_ERROR) {
            if (page == OPENGATE_IRX_BASE_PAGE + irx_pages - 1)
                diag = OPENGATE_DIAG_IRX_END;
            else if (diag == OPENGATE_DIAG_FILES_READY || diag == OPENGATE_DIAG_IRX_READ)
                diag = OPENGATE_DIAG_IRX_READ;
        }
        return 0;
    }

    // Dynamic stream for BOOT.ELF if present on SD
    int32_t elf_rel = elf_phys_to_logical(page);
    if (elf_fd >= 0 && elf_rel >= 0 && (uint32_t)elf_rel < elf_pages) {
        uint32_t offset = (uint32_t)elf_rel * 512u;
        memset(out, 0, 512);
        int seek_result = sd_seek(elf_fd, offset, SEEK_SET);
        int read_result = seek_result == 0 ? sd_read(elf_fd, out, 512) : -1;
        uint32_t expected = elf_size - offset;
        if (expected > 512) expected = 512;
        if (readahead_active) return 0;
        if (read_result != (int)expected) trace_once('x');
        if (read_result != (int)expected) { diag = OPENGATE_DIAG_SD_ERROR; opengate_log_note("SD READ ERROR in BOOT.ELF"); }
        else if (diag != OPENGATE_DIAG_SD_ERROR)
            diag = (uint32_t)elf_rel == elf_pages - 1u ?
                   OPENGATE_DIAG_ELF_END : OPENGATE_DIAG_ELF_READ;
        return 0;
    }

    const uint8_t *p = lookup(page);
    if (!p) { memset(out, 0xff, 512); return 0; }
    uint8_t *dst = out; unsigned n = 0;
    while (n < 512) {
        uint8_t t = *p++; unsigned len = (t & 127) + 1; if (len > 512 - n) return -1;
        if (t & 128) { memset(dst + n, *p++, len); } else { memcpy(dst + n, p, len); p += len; } n += len;
    }
    /* Passive trace of the two restoration-page reads after BOOT.IRX. */
    if (irx_pages && elf_fd >= 0 && !readahead_active &&
        (diag == OPENGATE_DIAG_IRX_END || diag == OPENGATE_DIAG_RESTORE_READ) &&
        page >= OPENGATE_IRX_BASE_PAGE + irx_pages &&
        page < OPENGATE_IRX_BASE_PAGE + irx_pages + 2u) {
        restore_read_mask |= (uint8_t)(1u << (page - OPENGATE_IRX_BASE_PAGE - irx_pages));
        trace_once('r');
        diag = restore_read_mask == 3u ? OPENGATE_DIAG_RESTORE_END : OPENGATE_DIAG_RESTORE_READ;
    }
    return 0;
}

int opengate_builtin_write(uint32_t page, const void *data) {
    if (page >= OPENGATE_CARD_PAGES) return -1;
    opengate_log_write(page, data);
    unsigned i; for (i = 0; i < used; i++) if (scratch[i].page == page) break;
    if (i == used) { if (used == SCRATCH_PAGES) return -1; used++; scratch[i].page = page; }
    memcpy(scratch[i].data, data, 512); return 0;
}

/* FW25 request log (core 1, from the card command handlers).
 *
 * Every 0x23 set-read-address the console sends is one MCMAN page read, so
 * logging here records exactly what the IOP asked for, in order, including
 * MCMAN retries - unlike opengate_builtin_read(), which also runs for the
 * firmware's own next-page prefetch.
 *   trace pages  -> their usual checkpoint letter (A, B, F, L, 0, D, G, M ...)
 *   ELF page 0-3 -> 'a' 'b' 'c' 'd' on every request (repeats are retries)
 *   ELF page 4+  -> '+' once;  last ELF page -> '$' once
 *   '.'          -> all 512 data bytes of ELF page 0-3 were clocked out */
void __not_in_flash_func(opengate_builtin_note_request)(uint32_t page) {
    last_req_us = time_us_32();
    if (!req_seen)
        first_req_us = last_req_us;
    if (page == OPENGATE_ECC_TRIGGER_PAGE)
        trigger_seen = true;
    else if (page == OPENGATE_IRX_BASE_PAGE)
        irx_seen = true;
    else if (page - OPENGATE_MARK_BASE_PAGE < 17u)
        last_mark = (uint8_t)(page - OPENGATE_MARK_BASE_PAGE);
    req_seen = true;
    if (page == OPENGATE_HANDOVER_PAGE) {
        elf_done = true;
        return;
    }
    if (opengate_builtin_is_trace_page(page)) {
        trace_note(page);
        return;
    }
    int32_t rel_i = elf_phys_to_logical(page);
    if (elf_pages == 0u || rel_i < 0 || (uint32_t)rel_i >= elf_pages)
        return;
    uint32_t rel = (uint32_t)rel_i;
    if (last_mark == 11u)   /* MMCE gave no answer: the ELF is read as pages */
        elf_read = (rel + 1u) * 512u;
    if (rel < 4u)
        trace_push((char)('a' + rel));
    else if (rel != elf_pages - 1u)
        trace_once('+');
    if (rel == elf_pages - 1u) {
        trace_once('$');
        elf_done = true;
    }
}

void __not_in_flash_func(opengate_builtin_note_delivered)(uint32_t page) {
    if (elf_pages != 0u && page >= OPENGATE_ELF_BASE_PAGE &&
        page < OPENGATE_ELF_BASE_PAGE + 4u && page < OPENGATE_ELF_BASE_PAGE + elf_pages)
        trace_push('.');
}

/* ------------------------------------------------------------------------
 * SD log (BOOT/OGLOG.TXT).
 *
 * Core 1 only pushes (time, event) pairs into a lock-free single-producer
 * ring.  Core 0 formats them into text and writes the file only after the
 * card bus has been quiet for OGLOG_QUIET_US, so SD writes never compete
 * with the page stream the console is waiting for.
 * ---------------------------------------------------------------------- */
#ifdef OPENGATE_QUIET
static void oglog_session_start(void) {}
void __not_in_flash_func(opengate_log_request)(uint32_t page, bool builtin) {
    (void)page;
    (void)builtin;
}
void opengate_log_write(uint32_t page, const void *data) {
    (void)page;
    (void)data;
}
void opengate_log_note(const char *what) {
    (void)what;
}
void opengate_log_task(void) {}
#else
#include "pico/time.h"
#include "hardware/sync.h"

#define OGLOG_RING        2048u           /* power of two */
#define OGLOG_TEXT_MAX    8192u
#define OGLOG_QUIET_US    300000u
#define OGLOG_WINDOW_US   90000000u       /* log core-1 events for 90 s from the first one */
#define OGLOG_FILE_MAX    (4u * 1024u * 1024u)

enum { EV_REQ = 1, EV_DELIV = 2, EV_REQ_OTHER = 3 };

static volatile uint32_t ring_t[OGLOG_RING];
static volatile uint32_t ring_e[OGLOG_RING];
static volatile uint32_t ring_head, ring_tail, ring_drop;
static volatile bool log_armed;
static uint32_t log_t0;
static volatile uint32_t log_window;     /* time of the first event, 0 = none yet */
static volatile uint32_t log_last_event;

static uint32_t log_session;
static char log_text[OGLOG_TEXT_MAX];
static unsigned log_len;

/* Open run of consecutive page requests, printed as one line. */
static bool run_open;
static uint32_t run_first, run_last, run_t_first, run_t_last, run_kind;

static void __not_in_flash_func(oglog_push)(uint32_t ev) {
    if (!log_armed)
        return;
    uint32_t now = time_us_32();
    /* The card may wait for the console for any time, e.g. powered over USB. */
    if (log_window == 0)
        log_window = now | 1u;
    if ((int32_t)(now - log_window) > (int32_t)OGLOG_WINDOW_US)
        return;
    uint32_t h = ring_head;
    if (h - ring_tail >= OGLOG_RING) {
        ring_drop++;
        return;
    }
    ring_t[h & (OGLOG_RING - 1u)] = now;
    ring_e[h & (OGLOG_RING - 1u)] = ev;
    __dmb();
    ring_head = h + 1u;
    log_last_event = now;
}

/* Called from core 1 for every 0x23 set-read-address on any card. */
void __not_in_flash_func(opengate_log_request)(uint32_t page, bool builtin) {
    static bool have_card_kind,previous_builtin;
    if(!have_card_kind || previous_builtin!=builtin){
        reset_bin_record(45,builtin);
        previous_builtin=builtin;have_card_kind=true;
    }
    reset_bin_record(11,page);
    oglog_push(((builtin ? EV_REQ : EV_REQ_OTHER) << 24) | (page & 0xFFFFFFu));
}

static void oglog_puts(const char *s) {
    unsigned n = strlen(s);
    if (log_len + n >= OGLOG_TEXT_MAX)
        n = OGLOG_TEXT_MAX - 1u - log_len;
    memcpy(log_text + log_len, s, n);
    log_len += n;
}

static void oglog_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void oglog_printf(const char *fmt, ...) {
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    oglog_puts(line);
}

static double oglog_sec(uint32_t t) {
    return (double)(t - log_t0) / 1e6;
}

static const char *oglog_page_name(uint32_t page) {
    static char buf[24];
    /* Checkpoints of stage2 and boot.irx: reads of empty pages. */
    static const char *const marks[] = {
        "stage2-libs", "stage2-dma-start", "stage2-dma-done", "stage2-irx-loaded",
        "stage2-irx-started", "irx-thread", "ee-hook-irq", "ee-hook-user", "ee-ready",
        "EE-NO-ANSWER", "mmce-open", "MMCE-NO-ANSWER", "ELF-ERR-0", "ELF-BAD",
        "ELF-DMA-ERR", "ELF-READ-ERR", "ELF-NO-PAGE0",
    };
    if (page - OPENGATE_MARK_BASE_PAGE < sizeof(marks) / sizeof(marks[0]))
        return marks[page - OPENGATE_MARK_BASE_PAGE];
    if (opengate_builtin_is_trace_page(page)) {
        static const char codes[] = "01........ABCDEFG...KLMNO0123456789ABCDEF";
        uint32_t i = page - OPENGATE_TRACE_DMA_START_PAGE;
        snprintf(buf, sizeof(buf), "TRACE '%c'", i < sizeof(codes) - 1 ? codes[i] : '?');
    } else if (irx_pages && page >= OPENGATE_IRX_BASE_PAGE && page < OPENGATE_IRX_BASE_PAGE + irx_pages) {
        snprintf(buf, sizeof(buf), "IRX#%lu", (unsigned long)(page - OPENGATE_IRX_BASE_PAGE));
    } else if (elf_pages && page >= OPENGATE_ELF_BASE_PAGE && page < OPENGATE_ELF_BASE_PAGE + elf_pages) {
        snprintf(buf, sizeof(buf), "ELF#%lu", (unsigned long)(page - OPENGATE_ELF_BASE_PAGE));
    } else {
        buf[0] = 0;
    }
    return buf;
}

static void oglog_close_run(void) {
    if (!run_open)
        return;
    run_open = false;
    const char *card = run_kind == EV_REQ ? "OG" : "MC";
    if (run_first == run_last) {
        char name[24];
        snprintf(name, sizeof(name), "%s", oglog_page_name(run_first));
        oglog_printf("%10.6f %s READ %lu %s\n", oglog_sec(run_t_first), card,
                     (unsigned long)run_first, run_kind == EV_REQ ? name : "");
    } else {
        char a[24], b[24];
        snprintf(a, sizeof(a), "%s", run_kind == EV_REQ ? oglog_page_name(run_first) : "");
        snprintf(b, sizeof(b), "%s", run_kind == EV_REQ ? oglog_page_name(run_last) : "");
        oglog_printf("%10.6f %s READ %lu..%lu (%lu pages, %.3f s) %s..%s\n",
                     oglog_sec(run_t_first), card, (unsigned long)run_first,
                     (unsigned long)run_last, (unsigned long)(run_last - run_first + 1u),
                     (double)(run_t_last - run_t_first) / 1e6, a, b);
    }
}

/* Drain core 1's ring into text (core 0). */
static void oglog_drain(void) {
    while (ring_tail != ring_head) {
        __dmb();
        uint32_t i = ring_tail & (OGLOG_RING - 1u);
        uint32_t t = ring_t[i], ev = ring_e[i];
        ring_tail = ring_tail + 1u;
        uint32_t kind = ev >> 24, page = ev & 0xFFFFFFu;
        if (kind == EV_DELIV) {
            continue;  /* not interesting in the file; OLED keeps it */
        }
        bool trace = kind == EV_REQ && opengate_builtin_is_trace_page(page);
        if (run_open && !trace && kind == run_kind && page == run_last + 1u) {
            run_last = page;
            run_t_last = t;
            continue;
        }
        oglog_close_run();
        if (trace) {
            oglog_printf("%10.6f OG %s (page %lu)\n", oglog_sec(t), oglog_page_name(page),
                         (unsigned long)page);
            continue;
        }
        run_open = true;
        run_kind = kind;
        run_first = run_last = page;
        run_t_first = run_t_last = t;
    }
    if (ring_drop) {
        oglog_close_run();
        oglog_printf("!! %lu events dropped (ring full)\n", (unsigned long)ring_drop);
        ring_drop = 0;
    }
}

static void oglog_write_out(void) {
    if (log_len == 0)
        return;
#ifdef OPENGATE_USB_LOG
    /* Core 0, card bus quiet: printing does not disturb the boot. Dropped when
     * no terminal is attached to the CDC port. */
    printf("%.*s", (int)log_len, log_text);
#endif
    if (log_fd >= 0) {
        sd_write(log_fd, log_text, log_len);
        sd_flush(log_fd);
    }
    log_len = 0;
}

static void oglog_open(void) {
    if (log_fd >= 0)
        return;
    log_fd = sd_open("BOOT/OGLOG.TXT", O_RDWR | O_CREAT);
    if (log_fd < 0)
        log_fd = sd_open("OGLOG.TXT", O_RDWR | O_CREAT);
    if (log_fd < 0)
        return;
    if ((uint32_t)sd_filesize(log_fd) > OGLOG_FILE_MAX) {
        sd_close(log_fd);
        sd_remove("BOOT/OGLOG.TXT");
        log_fd = sd_open("BOOT/OGLOG.TXT", O_RDWR | O_CREAT);
        if (log_fd < 0)
            return;
    }
    sd_seek(log_fd, 0, SEEK_END);
}

/* Core 0: start a new session at every boot-card mount. */
static void oglog_session_start(void) {
#ifdef OPENGATE_QUIET
    return; /* fast build: no BOOT/OGLOG.TXT */
#endif
    oglog_open();
    oglog_drain();
    oglog_close_run();
    log_t0 = time_us_32();
    log_last_event = log_t0;
    log_window = 0;
    ring_tail = ring_head;
    log_session++;
    oglog_printf("\n=== OpenGate session %lu (uptime %.3f s) ===\n", (unsigned long)log_session,
                 (double)time_us_64() / 1e6);
    oglog_printf("BOOT.IRX: %s, %lu bytes, %lu pages @%u\n", irx_pages ? "embedded" : "MISSING",
                 (unsigned long)irx_size, (unsigned long)irx_pages, (unsigned)OPENGATE_IRX_BASE_PAGE);
    oglog_printf("BOOT.ELF: %s, %lu bytes, %lu pages @%u\n", elf_fd >= 0 ? "found" : "MISSING",
                 (unsigned long)elf_size, (unsigned long)elf_pages, (unsigned)OPENGATE_ELF_BASE_PAGE);
    oglog_puts("time[s]    card  event   (OG = OpenGate boot card, MC = normal card)\n");
    __dmb();
    log_armed = true;
    oglog_write_out();
}

/* Core 0 event lines, kept in order with core 1's requests. */
static void oglog_event(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void oglog_event(const char *fmt, ...) {
    if (!log_armed)
        return;
    char line[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    oglog_drain();
    oglog_close_run();
    oglog_printf("%10.6f -- %s\n", oglog_sec(time_us_32()), line);
}

void opengate_log_write(uint32_t page, const void *data) {
    const uint8_t *d = data;
    oglog_event("OG WRITE page %lu %s: %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x",
                (unsigned long)page, oglog_page_name(page), d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
                d[8], d[9], d[10], d[11], d[12], d[13], d[14], d[15]);
}

void opengate_log_note(const char *what) {
    oglog_event("%s", what);
}

/* Core 0, from ps2_task() while the card side is idle. */
void opengate_log_task(void) {
    if (!log_armed)
        return;
    oglog_drain();
    uint32_t now = time_us_32();
    bool quiet = (now - log_last_event) > OGLOG_QUIET_US;
    if (quiet)
        oglog_close_run();
    if ((quiet && log_len) || log_len > OGLOG_TEXT_MAX * 3u / 4u) {
        if (quiet) {
            char trace[40];
            static char last_trace[40];
            if (opengate_builtin_trace_str(trace, sizeof(trace)) > 0 && strcmp(trace, last_trace) != 0) {
                oglog_printf("%10.6f -- OLED %s (diag %d)\n", oglog_sec(now), trace, (int)diag);
                strcpy(last_trace, trace);
            }
        }
        oglog_write_out();
    }
}
#endif
