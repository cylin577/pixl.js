/* Use the production VFS functions with deterministic filesystem return values. */
enum { VFS_OK = 0, LFS_ERR_OK = 0, LFS_O_CREAT = 1, LFS_O_TRUNC = 2, LFS_O_WRONLY = 4,
       SPIFFS_CREAT = 1, SPIFFS_TRUNC = 2, SPIFFS_WRONLY = 4 };
struct lfs_file { int unused; };
typedef int spiffs_file;
static int fs, lfs;
static int write_result, close_result;
static unsigned closes;
static int vfs_check_file_path(const char *file) { return VFS_OK; }
static int vfs_lfs_map_error_code(int error) { return error; }
static int vfs_spiffs_map_error_code(int error) { return error; }
static int lfs_file_open(int *volume, struct lfs_file *fd, const char *path, int flags) { return LFS_ERR_OK; }
static int lfs_file_write(int *volume, struct lfs_file *fd, void *data, size_t size) { return write_result; }
static int lfs_file_close(int *volume, struct lfs_file *fd) { ++closes; return close_result; }
static spiffs_file SPIFFS_open(int *volume, const char *path, int flags, int mode) { return 1; }
static int SPIFFS_write(int *volume, spiffs_file fd, void *data, size_t size) { return write_result; }
static int SPIFFS_close(int *volume, spiffs_file fd) { ++closes; return close_result; }
#include "driver_functions.inc"

static bool write_contract(int32_t (*write_file)(const char *, void *, size_t)) {
    uint8_t bytes[8] = {0};
    driver.write_file_data = write_file;
    bool passed = true;
    const struct { int written, closed; bool expected; } cases[] = {
        {8, 0, true}, {8, -5, false}, {7, 0, false}, {0, 0, false}, {-5, -5, false},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        write_result = cases[i].written;
        close_result = cases[i].closed;
        closes = 0;
        bool saved = fds_write_sync(0, TAG_SENSE_HF, sizeof(bytes), bytes);
        if (saved != cases[i].expected || closes != 1) {
            printf("  write %d, close %d, expected %d, returned %d, closes %u\n",
                   write_result, close_result, cases[i].expected, saved, closes);
            passed = false;
        }
    }
    driver.write_file_data = write_file_data;
    return passed;
}

static bool lfs_contract(void) { return write_contract(vfs_lfs_write_file_data); }
static bool spiffs_contract(void) { return write_contract(vfs_spiffs_write_file_data); }
