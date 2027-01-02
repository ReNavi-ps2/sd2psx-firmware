/* The card side of the OpenGate boot test.
 *
 * Runs the real firmware code on the host: the command dispatcher
 * (ps2_memory_card.c), the memory card and MMCE commands, the SD side of MMCE
 * and the built-in card. Replaced here: the PIO backend (one call per SIO2
 * transaction), the SD card (one file in memory) and the card manager.
 */
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* The dispatcher loop is static, so its file is compiled as a part of this one. */
#include "../../../src/ps2/card_emu/ps2_memory_card.c"
#include "opengate_builtin.h"
#include "sd.h"
#include "usb_dbgcon.h"

/* Firmware code the boot must not reach. Not abort(): macOS shows a dialog for it. */
static _Noreturn void unexpected(const char *function) {
    printf("the card called %s()\n", function);
    fflush(stdout);
    _exit(1);
}

/* ---- SIO2 bus: byte n of the answer leaves the card while byte n arrives ---- */
static const uint8_t *bus_tx;
static uint8_t *bus_rx;
static unsigned bus_ntx, bus_clocks, bus_in, bus_out;
static bool bus_selected;

static uint8_t bus_receive(uint8_t *cmd) {
    if (bus_in >= bus_clocks)
        return PS2_RECEIVE_RESET;
    *cmd = bus_in < bus_ntx ? bus_tx[bus_in] : 0;
    bus_in++;
    return PS2_RECEIVE_OK;
}
static uint8_t bus_receive_first(uint8_t *cmd) {
    return bus_receive(cmd);
}
static void bus_respond(uint8_t ch) {
    if (bus_out < bus_in)
        bus_out = bus_in;
    if (bus_out < bus_clocks)
        bus_rx[bus_out] = ch;
    bus_out++;
}
/* True once per transaction; then mc_main_loop() sees the exit request. */
static bool bus_transaction(void) {
    bool start = bus_selected;
    bus_selected = false;
    return start;
}
static void nop(void) {}
static bool no(void) { return false; }
static ps2_memory_card_backend_t backend = {
    .receive = bus_receive, .receiveFirst = bus_receive_first, .respond = bus_respond,
    .transactionAborted = bus_transaction, .signalTransactionReady = nop,
    .abort = nop, .finish = nop, .probe = no,
};
ps2_memory_card_backend_t *ps2_card_backend_get(void) { return &backend; }

/* ---- SD card with PSBBN/BB_MMCE.ELF ---- */
static uint8_t *elf;
static int elf_size;
static int64_t sd_pos[16];
static bool sd_used[16];

int sd_open(const char *path, int flags) {
    while (*path == '/')
        path++;
    if (!elf || flags != O_RDONLY || strcasecmp(path, "PSBBN/BB_MMCE.ELF"))
        return -1;
    for (int fd = 0; fd < 16; fd++)
        if (!sd_used[fd]) {
            sd_used[fd] = true;
            sd_pos[fd] = 0;
            return fd;
        }
    return -1;
}
int sd_fd_is_open(int fd) { return fd >= 0 && fd < 16 && sd_used[fd]; }
int sd_close(int fd) {
    if (!sd_fd_is_open(fd))
        return -1;
    sd_used[fd] = false;
    return 0;
}
int sd_read(int fd, void *buf, size_t count) {
    if (!sd_fd_is_open(fd))
        return -1;
    int64_t left = elf_size - sd_pos[fd];
    if ((int64_t)count > left)
        count = left > 0 ? (size_t)left : 0;
    memcpy(buf, elf + sd_pos[fd], count);
    sd_pos[fd] += (int64_t)count;
    return (int)count;
}
int sd_seek64(int fd, int64_t offset, int whence) {
    if (!sd_fd_is_open(fd))
        return -1;
    int64_t pos = offset + (whence == 0 ? 0 : whence == 1 ? sd_pos[fd] : elf_size);
    if (pos < 0 || pos > elf_size)
        return -1;
    sd_pos[fd] = pos;
    return 0;
}
int sd_seek(int fd, int32_t offset, int whence) { return sd_seek64(fd, offset, whence); }
uint64_t sd_tell64(int fd) { return sd_fd_is_open(fd) ? (uint64_t)sd_pos[fd] : 0; }
uint32_t sd_tell(int fd) { return (uint32_t)sd_tell64(fd); }
uint64_t sd_filesize64(int fd) { return sd_fd_is_open(fd) ? (uint64_t)elf_size : 0; }
int sd_filesize(int fd) { return (int)sd_filesize64(fd); }
/* Not used by the boot. */
int sd_write(int fd, void *buf, size_t n) { (void)fd; (void)buf; (void)n; unexpected(__func__); }
void sd_flush(int fd) { (void)fd; }
int sd_mkdir(const char *p) { (void)p; unexpected(__func__); }
int sd_rmdir(const char *p) { (void)p; unexpected(__func__); }
int sd_remove(const char *p) { (void)p; unexpected(__func__); }
int sd_rename(const char *a, const char *b) { (void)a; (void)b; unexpected(__func__); }
int sd_get_stat(int fd, ps2_fileio_stat_t *const st) { (void)fd; (void)st; unexpected(__func__); }
int sd_iterate_dir(int dir, int it) { (void)dir; (void)it; unexpected(__func__); }
size_t sd_get_name(int fd, char *name, size_t size) { (void)fd; (void)name; (void)size; unexpected(__func__); }
bool sd_is_dir(int fd) { (void)fd; return false; }
int sd_get_free_space(uint64_t *t, uint64_t *f, uint32_t *c) { (void)t; (void)f; (void)c; unexpected(__func__); }
bool sd_read_sector(uint32_t sector, uint8_t *dst) { (void)sector; (void)dst; unexpected(__func__); }
uint32_t sd_sector_count(void) { return 0; }

/* ---- the other core: MMCE file operations ----
 * The card core only runs while this one has nothing to do: no operation, or
 * the read ring is full. The result does not depend on thread timing. */
static void sd_core_wait(void) {
    ps2_mmceman_fs_op_data_t *d = ps2_mmceman_fs_get_op_data();
    for (;;) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int op = ps2_mmceman_fs_get_operation();
        if (op == MMCEMAN_FS_NONE ||
            (op == MMCEMAN_FS_READ && d->bytes_read < d->length &&
             d->chunk_state[d->head_idx] == CHUNK_STATE_READY))
            break;
        sched_yield();
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}
static void *sd_core(void *arg) {
    (void)arg;
    for (;;) {
        ps2_mmceman_fs_run();
        sched_yield();
    }
}
#undef ps2_mmceman_fs_signal_operation
void ps2_mmceman_fs_signal_operation(int op);
void test_signal_operation(int op) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    ps2_mmceman_fs_signal_operation(op);
    sd_core_wait();
}

/* ---- time ---- */
static uint64_t now_us = 1000000;
uint64_t time_us_64(void) { return __atomic_add_fetch(&now_us, 1, __ATOMIC_RELAXED); }
uint32_t time_us_32(void) { return (uint32_t)time_us_64(); }
uint64_t RAM_time_us_64(void) { return time_us_64(); }
void sleep_us(uint64_t us) { __atomic_add_fetch(&now_us, us, __ATOMIC_RELAXED); sched_yield(); }
void sleep_ms(uint32_t ms) { sleep_us(ms * 1000ull); }

/* ---- card manager: the built-in card is in the slot ---- */
static uint8_t page_data[512];
static ps2_mcdi_page_t page_state;
bool ps2_cardman_builtin_active(void) { return true; }
bool ps2_cardman_is_accessible(void) { return true; }
bool ps2_cardman_is_idle(void) { return true; }
uint32_t ps2_cardman_get_card_size(void) { return 8u * 1024u * 1024u; }
ps2_cardman_state_t ps2_cardman_get_state(void) { return PS2_CM_STATE_BOOT; }
void ps2_cardman_opengate_notify_reset(void) {}
void ps2_mc_data_interface_setup_read_page(uint32_t page, bool readahead, bool wait) {
    (void)readahead;
    (void)wait;
    if (opengate_builtin_read(page, page_data, ps2_mc_opengate_raw_reads()) < 0)
        memset(page_data, 0xff, sizeof(page_data));
    page_state.page = page;
    page_state.data = page_data;
}
volatile ps2_mcdi_page_t *ps2_mc_data_interface_get_page(uint32_t page) {
    if (page_state.page != page || !page_state.data)
        ps2_mc_data_interface_setup_read_page(page, false, false);
    return &page_state;
}
void ps2_mc_data_interface_wait_for_byte(uint32_t offset) { (void)offset; }
bool ps2_mc_data_interface_data_available(void) { return true; }
bool ps2_mc_data_interface_delay_required(void) { return false; }
void ps2_mc_data_interface_write_mc(uint32_t page, void *buf) { (void)page; (void)buf; unexpected(__func__); }
void ps2_mc_data_interface_erase(uint32_t page) { (void)page; unexpected(__func__); }

/* ---- MMCE state, defined in ps2_mmceman.c ---- */
void (*mmceman_callback)(void);
int mmceman_transfer_stage;
volatile bool mmceman_tx_queued, mmceman_op_in_progress, mmceman_timeout_detected, mmceman_fs_abort_read;
volatile uint8_t mmceman_tx_byte, mmceman_mcman_retry_counter, mmceman_cmd, mmceman_mode;
volatile uint16_t mmceman_cnum, mmceman_chn;
void ps2_mmceman_set_cb(void (*cb)(void)) { mmceman_callback = cb; }
void ps2_mmceman_queue_tx(uint8_t byte) { mmceman_tx_queued = true; mmceman_tx_byte = byte; }

/* ---- settings and traces ---- */
int settings_get_ps2_variant(void) { return PS2_VARIANT_RETAIL; }
void settings_set_mode(int mode) { (void)mode; }
void reset_bin_record(uint32_t event, uint32_t value) { (void)event; (void)value; }
void reset_bin_wire(uint32_t cmd, uint32_t now, uint32_t gap) { (void)cmd; (void)now; (void)gap; }
void reset_bin_subcommand(uint32_t cmd) { (void)cmd; }

/* Referenced by the compiled files, not reached by the boot. */
int cardman_fd = -1, ps2_magicgate = 1;
uint8_t ps2_civ[8];
typeof(dbgcon) dbgcon;
void multicore_lockout_victim_init(void) {}
void watchdog_reboot(uint32_t pc, uint32_t sp, uint32_t ms) { (void)pc; (void)sp; (void)ms; unexpected(__func__); }
void ps2_cardman_task(void) {}
int ps2_cardman_get_idx(void) { return 0; }
int ps2_cardman_get_channel(void) { return 1; }
void ps2_history_tracker_card_changed(void) {}
void ps2_mc_data_interface_task(void) {}
const char *ps2_mmceman_get_gameid(void) { return NULL; }
bool ps2_mmceman_set_gameid(const uint8_t *const id) { (void)id; return false; }
void ps2_mmceman_rearm_retry_counter(void) {}
int settings_get_mode(bool current) { (void)current; return MODE_PS2; }
bool settings_get_mca_enabled(void) { return false; }
int settings_get_usb_mode(bool current) { (void)current; return 0; }

/* ---- interface of the test ---- */
int card_init(const uint8_t *data, int size) {
    static pthread_t thread;
    elf = malloc((size_t)size);
    memcpy(elf, data, (size_t)size);
    elf_size = size;
    opengate_builtin_mount();
    ps2_mc_opengate_mount(true);
    ps2_mmceman_fs_init();
    ps2_card_backend = &backend;
    ps2_mc_exit_request = 1;
    return pthread_create(&thread, NULL, sd_core, NULL);
}
/* One chip select period. Returns 0, or 1 when the card answered more bytes than were clocked. */
int card_transaction(const uint8_t *tx, int ntx, uint8_t *rx, int clocks) {
    sd_core_wait();
    memset(rx, 0xff, (size_t)clocks);
    bus_tx = tx;
    bus_ntx = (unsigned)ntx;
    bus_rx = rx;
    bus_clocks = (unsigned)clocks;
    bus_in = bus_out = 0;
    bus_selected = true;
    ps2_card_active = true;
    if (mmceman_tx_queued) {
        bus_respond(mmceman_tx_byte);
        mmceman_tx_queued = false;
    }
    mc_main_loop();
    ps2_card_active = false;
    sd_core_wait();
    return bus_out > bus_clocks;
}
/* The boot is over: the firmware puts the normal card back. */
int card_finished(void) {
    sleep_ms(1000);
    return opengate_builtin_take_elf_done(300000u);
}
int card_status(int *percent) {
    opengate_status_t status;
    opengate_builtin_status(&status);
    *percent = status.percent;
    return status.view;
}
int card_armed(void) { return ps2_mc_opengate_raw_reads(); }
int card_open_files(void) {
    int n = 0;
    for (int fd = 0; fd < 16; fd++)
        n += sd_used[fd];
    return n;
}
