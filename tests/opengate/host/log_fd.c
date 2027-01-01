/* The boot log and the disk image share the SD card: after the reset command of
 * mmceman the log must not write into a file the console has opened since. */
#include <stdlib.h>
#include <string.h>

#include "../../../src/ps2/opengate_builtin.c"
#undef log
#include "../../../src/ps2/mmceman/ps2_mmceman_fs.c"

static struct { bool used; char name[32]; int written; } file[16];

int sd_open(const char *path, int flags) {
    (void)flags;
    for (int fd = 0; fd < 16; fd++)
        if (!file[fd].used) {
            file[fd].used = true;
            file[fd].written = 0;
            snprintf(file[fd].name, sizeof(file[fd].name), "%s", path);
            return fd;
        }
    return -1;
}
int sd_close(int fd) {
    if (fd < 0 || fd >= 16 || !file[fd].used)
        return -1;
    file[fd].used = false;
    return 0;
}
int sd_write(int fd, void *buf, size_t n) { (void)buf; file[fd].written += (int)n; return (int)n; }
int sd_read(int fd, void *buf, size_t n) { (void)fd; memset(buf, 0, n); return (int)n; }
int sd_seek(int fd, int32_t offset, int whence) { (void)fd; (void)offset; (void)whence; return 0; }
int sd_seek64(int fd, int64_t offset, int whence) { (void)fd; (void)offset; (void)whence; return 0; }
uint64_t sd_tell64(int fd) { (void)fd; return 0; }
int sd_filesize(int fd) { (void)fd; return 1024 * 1024; }
uint64_t sd_filesize64(int fd) { return (uint64_t)sd_filesize(fd); }
uint32_t sd_tell(int fd) { (void)fd; return 0; }
int sd_fd_is_open(int fd) { return fd >= 0 && fd < 16 && file[fd].used; }
void sd_flush(int fd) { (void)fd; }
int sd_mkdir(const char *p) { (void)p; return -1; }
int sd_rmdir(const char *p) { (void)p; return -1; }
int sd_remove(const char *p) { (void)p; return -1; }
int sd_rename(const char *a, const char *b) { (void)a; (void)b; return -1; }
int sd_get_stat(int fd, ps2_fileio_stat_t *const st) { (void)fd; (void)st; return -1; }
int sd_iterate_dir(int dir, int it) { (void)dir; (void)it; return -1; }
size_t sd_get_name(int fd, char *name, size_t size) { (void)fd; (void)name; (void)size; return 0; }
bool sd_is_dir(int fd) { (void)fd; return false; }
int sd_get_free_space(uint64_t *t, uint64_t *f, uint32_t *c) { (void)t; (void)f; (void)c; return -1; }

static uint64_t now_us = 1000000;
uint64_t time_us_64(void) { return ++now_us; }
uint32_t time_us_32(void) { return (uint32_t)time_us_64(); }
void sleep_us(uint64_t us) { now_us += us; }
void sleep_ms(uint32_t ms) { now_us += ms * 1000ull; }

int cardman_fd = -1;
volatile bool mmceman_fs_abort_read;
static bool builtin = true;
bool ps2_cardman_builtin_active(void) { return builtin; }
void reset_bin_record(uint32_t event, uint32_t value) { (void)event; (void)value; }

static int console_open(const char *path) {
    strcpy((char *)op_data.buffer[0], path);
    ps2_mmceman_fs_signal_operation(MMCEMAN_FS_OPEN);
    ps2_mmceman_fs_run();
    return op_data.fd;
}
static void console_reset(void) {
    ps2_mmceman_fs_signal_operation(MMCEMAN_FS_RESET);
    ps2_mmceman_fs_run();
}
static int find(const char *name) {
    for (int fd = 0; fd < 16; fd++)
        if (file[fd].used && strstr(file[fd].name, name))
            return fd;
    return -1;
}
#define CHECK(x) do { if (!(x)) { printf("log_fd: line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void) {
    ps2_mmceman_fs_init();
    for (int boot = 0; boot < 20; boot++) { /* the SD card keeps its power between the boots */
        builtin = true;
        opengate_builtin_mount();
        CHECK(find("OGLOG") >= 0);
        CHECK(console_open("/PSBBN/BB_MMCE.ELF") >= 0);
        opengate_builtin_reset(); /* the normal card is back */
        builtin = false;
        cardman_fd = sd_open("card.mcd", 0);

        console_reset(); /* mmceman of the kernel starts */
        int image = console_open("/PSBBN/psbbn.img");
        CHECK(image >= 0 && find("OGLOG") >= 0 && find("card.mcd") == cardman_fd);

        int logged = file[find("OGLOG")].written;
        opengate_log_request(0, false);
        sleep_ms(1000);
        opengate_log_task();
        CHECK(file[image].written == 0);
        CHECK(file[find("OGLOG")].written > logged);

        sd_close(cardman_fd); /* the console is switched off with the image open */
        cardman_fd = -1;
    }
    puts("the boot log stays out of the files of the console");
    return 0;
}
