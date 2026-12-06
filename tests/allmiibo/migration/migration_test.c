/* Host regression contracts for the SPIFFS -> LFS migration:
 *  - a staging read failure aborts BEFORE any format (legacy region untouched),
 *  - a failed restore write rolls the staged content back into SPIFFS (no data
 *    loss) and a retry completes the carry-over,
 *  - zero-length files and metadata survive the carry-over. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vfs.h"
#include "mui_mem.h"
#include "cwalk2.h"

#define NRF_LOG_WARNING(...) ((void)0)
#define NRF_LOG_INFO(...) ((void)0)
#define NRF_LOG_ERROR(...) ((void)0)

extern const vfs_driver_t vfs_driver_spiffs;
extern const vfs_driver_t vfs_driver_lfs;

#include "migrate_functions.inc"

/* ------------------------------------------------------------------ */
/* fakes                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *path;
    const uint8_t *data;
    size_t size;
    const char *meta; // NULL = empty meta
    int is_dir;
} fake_obj_t;

static fake_obj_t spiffs_table[16];
static unsigned spiffs_count;
static unsigned spiffs_mounts, spiffs_formats;
static const char *spiffs_fail_read_path; // short read when set
static bool spiffs_mountable = true;

/* rollback capture (what the migration wrote back into SPIFFS) */
static char rb_path[16][VFS_MAX_FULL_PATH_LEN];
static uint8_t rb_data[16][600];
static size_t rb_size[16];
static char rb_meta[16][VFS_MAX_META_LEN];
static bool rb_has_meta[16];
static unsigned rb_count;

static char g_dir_prefixes[8][VFS_MAX_FULL_PATH_LEN];
static unsigned g_dir_cursors[8];

static int32_t fake_spiffs_mount() { ++spiffs_mounts; return spiffs_mountable ? VFS_OK : VFS_ERR_FAIL; }
static int32_t fake_spiffs_umount() { return VFS_OK; }
static int32_t fake_spiffs_format() { ++spiffs_formats; rb_count = 0; return VFS_OK; }
static bool fake_spiffs_mounted() { return true; }

static int32_t fake_spiffs_open_dir(const char *dir, vfs_dir_t *fd) {
    for (int i = 0; i < 8; i++) {
        if (g_dir_prefixes[i][0] == '\0') {
            snprintf(g_dir_prefixes[i], sizeof(g_dir_prefixes[i]), "%s", dir);
            g_dir_cursors[i] = 0; /* each handle lists from the start, like the real drivers */
            fd->handle = (void *)(intptr_t)i;
            return VFS_OK;
        }
    }
    return VFS_ERR_FAIL;
}

static int32_t fake_spiffs_close_dir(vfs_dir_t *fd) {
    g_dir_prefixes[(intptr_t)fd->handle][0] = '\0';
    return VFS_OK;
}

static int32_t fake_spiffs_read_dir(vfs_dir_t *fd, vfs_obj_t *obj) {
    const char *prefix = g_dir_prefixes[(intptr_t)fd->handle];
    size_t plen = strlen(prefix);
    unsigned slot = (unsigned)(intptr_t)fd->handle;
    while (g_dir_cursors[slot] < spiffs_count) {
        fake_obj_t *e = &spiffs_table[g_dir_cursors[slot]++];
        size_t elen = strlen(e->path);
        if (e->is_dir) {
            /* only visible at the root */
            if (plen != 1) continue;
            memset(obj, 0, sizeof(*obj));
            obj->type = VFS_TYPE_DIR;
            snprintf(obj->name, sizeof(obj->name), "%s", e->path + 1);
            return VFS_OK;
        }
        if (elen <= plen || strncmp(e->path, prefix, plen) != 0) continue;
        if (strcmp(prefix, "/") != 0 && e->path[plen] != '/') continue;
        if (strcmp(prefix, "/") == 0 && strchr(e->path + 1, '/') != NULL) continue; /* nested: only via its dir */
        memset(obj, 0, sizeof(*obj));
        obj->type = VFS_TYPE_REG;
        obj->size = e->size;
        snprintf(obj->name, sizeof(obj->name), "%s", e->path + (strcmp(prefix, "/") == 0 ? 1 : plen + 1));
        if (e->meta != NULL) snprintf(obj->meta, sizeof(obj->meta), "%s", e->meta);
        return VFS_OK;
    }
    return VFS_ERR_EOF;
}

static int32_t fake_spiffs_read_file_data(const char *file, void *buff, size_t buff_size) {
    for (unsigned i = 0; i < spiffs_count; i++) {
        if (strcmp(spiffs_table[i].path, file) != 0) continue;
        if (spiffs_fail_read_path != NULL && strcmp(file, spiffs_fail_read_path) == 0) {
            return (int32_t)buff_size - 1; /* short read */
        }
        if (spiffs_table[i].size > buff_size) return VFS_ERR_FAIL;
        memcpy(buff, spiffs_table[i].data, spiffs_table[i].size);
        return (int32_t)spiffs_table[i].size;
    }
    return VFS_ERR_NOOBJ;
}

static int32_t fake_spiffs_write_file_data(const char *file, void *buff, size_t buff_size) {
    if (rb_count >= 16) return VFS_ERR_FAIL;
    snprintf(rb_path[rb_count], sizeof(rb_path[rb_count]), "%s", file);
    memcpy(rb_data[rb_count], buff, buff_size);
    rb_size[rb_count] = buff_size;
    rb_has_meta[rb_count] = false;
    ++rb_count;
    return (int32_t)buff_size;
}

static int32_t fake_spiffs_update_file_meta(const char *file, void *meta, size_t meta_size) {
    for (unsigned i = 0; i < rb_count; i++) {
        if (strcmp(rb_path[i], file) == 0) {
            memcpy(rb_meta[i], meta, meta_size);
            rb_has_meta[i] = true;
            return VFS_OK;
        }
    }
    return VFS_ERR_NOOBJ;
}

static int32_t fake_spiffs_create_dir(const char *dir) { (void)dir; return VFS_OK; }

const vfs_driver_t vfs_driver_spiffs = {.mount = fake_spiffs_mount,
                                        .umount = fake_spiffs_umount,
                                        .format = fake_spiffs_format,
                                        .mounted = fake_spiffs_mounted,
                                        .open_dir = fake_spiffs_open_dir,
                                        .read_dir = fake_spiffs_read_dir,
                                        .close_dir = fake_spiffs_close_dir,
                                        .read_file_data = fake_spiffs_read_file_data,
                                        .write_file_data = fake_spiffs_write_file_data,
                                        .update_file_meta = fake_spiffs_update_file_meta,
                                        .create_dir = fake_spiffs_create_dir};

/* ---- fake LFS driver ---- */

typedef struct {
    char path[VFS_MAX_FULL_PATH_LEN];
    uint8_t data[600];
    size_t size;
    char meta[VFS_MAX_META_LEN];
    bool has_meta;
} lfs_file_t;

static lfs_file_t lfs_files[16];
static unsigned lfs_file_count;
static unsigned lfs_formats, lfs_mounts;
static bool lfs_mounted_flag;
static unsigned lfs_fail_write_nth; /* 0 = off */
static unsigned lfs_write_calls;
static unsigned lfs_fail_read_nth; /* 0 = off */
static unsigned lfs_read_calls;
static size_t lfs_fd_cursor[16];

static int32_t fake_lfs_format() {
    ++lfs_formats;
    lfs_file_count = 0;
    return VFS_OK;
}
static int32_t fake_lfs_mount() {
    ++lfs_mounts;
    lfs_mounted_flag = true;
    return VFS_OK;
}
static int32_t fake_lfs_umount() {
    lfs_mounted_flag = false;
    return VFS_OK;
}
static bool fake_lfs_mounted() { return lfs_mounted_flag; }
static int32_t fake_lfs_create_dir(const char *dir) { (void)dir; return VFS_OK; }

static int32_t fake_lfs_write_file_data(const char *file, void *buff, size_t buff_size) {
    ++lfs_write_calls;
    if (lfs_fail_write_nth != 0 && lfs_write_calls == lfs_fail_write_nth) {
        return VFS_ERR_FAIL; /* failed restore write */
    }
    lfs_file_t *f = NULL;
    for (unsigned i = 0; i < lfs_file_count; i++) {
        if (strcmp(lfs_files[i].path, file) == 0) {
            f = &lfs_files[i];
            break;
        }
    }
    if (f == NULL) {
        if (lfs_file_count >= 16) return VFS_ERR_FAIL;
        f = &lfs_files[lfs_file_count++];
        snprintf(f->path, sizeof(f->path), "%s", file);
    }
    memcpy(f->data, buff, buff_size);
    f->size = buff_size;
    return (int32_t)buff_size;
}

static int32_t fake_lfs_stat_file(const char *file, vfs_obj_t *obj) {
    for (unsigned i = 0; i < lfs_file_count; i++) {
        if (strcmp(lfs_files[i].path, file) == 0) {
            memset(obj, 0, sizeof(*obj));
            obj->type = VFS_TYPE_REG;
            obj->size = lfs_files[i].size;
            snprintf(obj->name, sizeof(obj->name), "%s", file);
            if (lfs_files[i].has_meta) memcpy(obj->meta, lfs_files[i].meta, VFS_MAX_META_LEN);
            return VFS_OK;
        }
    }
    return VFS_ERR_NOOBJ;
}

static int32_t fake_lfs_open_file(const char *file, vfs_file_t *fd, uint32_t flags) {
    (void)flags;
    for (unsigned i = 0; i < lfs_file_count; i++) {
        if (strcmp(lfs_files[i].path, file) == 0) {
            fd->handle = (void *)(intptr_t)i;
            lfs_fd_cursor[i] = 0;
            return VFS_OK;
        }
    }
    return VFS_ERR_NOOBJ;
}

static int32_t fake_lfs_read_file(vfs_file_t *fd, void *buff, size_t buff_size) {
    unsigned i = (unsigned)(intptr_t)fd->handle;
    ++lfs_read_calls;
    if (lfs_fail_read_nth != 0 && lfs_read_calls == lfs_fail_read_nth) {
        return 1; /* short read during verify */
    }
    size_t remain = lfs_files[i].size - lfs_fd_cursor[i];
    size_t n = buff_size < remain ? buff_size : remain;
    memcpy(buff, lfs_files[i].data + lfs_fd_cursor[i], n);
    lfs_fd_cursor[i] += n;
    return (int32_t)n;
}

static int32_t fake_lfs_close_file(vfs_file_t *fd) { (void)fd; return VFS_OK; }

static int32_t fake_lfs_read_file_data(const char *file, void *buff, size_t buff_size) {
    for (unsigned i = 0; i < lfs_file_count; i++) {
        if (strcmp(lfs_files[i].path, file) == 0) {
            ++lfs_read_calls;
            if (lfs_fail_read_nth != 0 && lfs_read_calls == lfs_fail_read_nth) {
                return 1; /* short read during verify */
            }
            size_t n = buff_size < lfs_files[i].size ? buff_size : lfs_files[i].size;
            memcpy(buff, lfs_files[i].data, n);
            return (int32_t)n;
        }
    }
    return VFS_ERR_NOOBJ;
}

static int32_t fake_lfs_update_file_meta(const char *file, void *meta, size_t meta_size) {
    for (unsigned i = 0; i < lfs_file_count; i++) {
        if (strcmp(lfs_files[i].path, file) == 0) {
            memcpy(lfs_files[i].meta, meta, meta_size);
            lfs_files[i].has_meta = true;
            return VFS_OK;
        }
    }
    return VFS_ERR_NOOBJ;
}

const vfs_driver_t vfs_driver_lfs = {.mount = fake_lfs_mount,
                                     .umount = fake_lfs_umount,
                                     .format = fake_lfs_format,
                                     .mounted = fake_lfs_mounted,
                                     .stat_file = fake_lfs_stat_file,
                                     .open_file = fake_lfs_open_file,
                                     .read_file = fake_lfs_read_file,
                                     .close_file = fake_lfs_close_file,
                                     .write_file_data = fake_lfs_write_file_data,
                                     .read_file_data = fake_lfs_read_file_data,
                                     .update_file_meta = fake_lfs_update_file_meta,
                                     .create_dir = fake_lfs_create_dir};

/* ------------------------------------------------------------------ */
/* helpers + tests                                                    */
/* ------------------------------------------------------------------ */

static uint8_t pattern[540];
static uint8_t big[5 * 1024];
static uint8_t meta_payload[16];

static void seed(void) {
    for (unsigned i = 0; i < sizeof(pattern); i++) pattern[i] = (uint8_t)(i * 7 + 3);
    for (unsigned i = 0; i < sizeof(big); i++) big[i] = (uint8_t)(i * 11 + 1);
    for (unsigned i = 0; i < sizeof(meta_payload); i++) meta_payload[i] = (uint8_t)('A' + i % 26);

    fake_obj_t seed_files[] = {
        {"/amiibo", NULL, 0, NULL, 1},
        {"/amiibo/x.bin", pattern, sizeof(pattern), NULL, 0},
        {"/meta.bin", meta_payload, sizeof(meta_payload), "AMIMETA", 0},
        {"/empty.bin", NULL, 0, NULL, 0},
        {"/big.bin", big, sizeof(big), NULL, 0}, /* over the 4 KiB budget: designed skip */
    };
    spiffs_count = 0;
    for (unsigned i = 0; i < sizeof(seed_files) / sizeof(seed_files[0]); i++) {
        spiffs_table[spiffs_count++] = seed_files[i];
    }
    rb_count = 0;
    lfs_file_count = 0;
    lfs_formats = lfs_mounts = 0;
    lfs_write_calls = lfs_read_calls = 0;
    lfs_fail_write_nth = lfs_fail_read_nth = 0;
    spiffs_fail_read_path = NULL;
    memset(g_dir_prefixes, 0, sizeof(g_dir_prefixes));
    memset(g_dir_cursors, 0, sizeof(g_dir_cursors));
}

static int failures;
#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            printf("FAIL %s (line %d)\n", msg, __LINE__);                                                              \
            failures++;                                                                                                \
        } else {                                                                                                       \
            printf("PASS %s\n", msg);                                                                                  \
        }                                                                                                              \
    } while (0)

int main(void) {
    /* A: staging read failure aborts BEFORE any format */
    seed();
    spiffs_fail_read_path = "/meta.bin";
    unsigned formats_before = lfs_formats;
    int32_t rc = vfs_migrate_spiffs_to_lfs();
    CHECK(rc == VFS_ERR_ABORT, "staging failure reports VFS_ERR_ABORT");
    CHECK(lfs_formats == formats_before, "staging failure never formats the legacy region");
    CHECK(spiffs_table[1].size == sizeof(pattern), "legacy data untouched after staging abort");

    /* B: failed restore write rolls back, retry completes */
    seed();
    lfs_fail_write_nth = 2; /* second restore write fails */
    rc = vfs_migrate_spiffs_to_lfs();
    CHECK(rc == VFS_ERR_ABORT, "restore failure reports VFS_ERR_ABORT (rolled back)");
    CHECK(rb_count == 3, "rollback rewrote the staged files (big.bin skipped by design)");
    CHECK(rb_size[0] == sizeof(pattern) && memcmp(rb_data[0], pattern, sizeof(pattern)) == 0,
          "rollback preserves the amiibo dump byte-wise");
    CHECK(rb_size[2] == 0, "rollback recreates the zero-length file");
    CHECK(rb_has_meta[1] && strcmp(rb_meta[1], "AMIMETA") == 0, "rollback preserves metadata");

    lfs_fail_write_nth = 0; /* clear the fault: retry on the next boot */
    rc = vfs_migrate_spiffs_to_lfs();
    CHECK(rc == VFS_OK, "retry after rollback completes");
    CHECK(lfs_formats == 2, "retry formatted the region once more");

    int found_x = -1, found_empty = -1, found_meta = -1;
    for (unsigned i = 0; i < lfs_file_count; i++) {
        if (strcmp(lfs_files[i].path, "/amiibo/x.bin") == 0) found_x = (int)i;
        if (strcmp(lfs_files[i].path, "/empty.bin") == 0) found_empty = (int)i;
        if (strcmp(lfs_files[i].path, "/meta.bin") == 0) found_meta = (int)i;
    }
    CHECK(found_x >= 0 && lfs_files[found_x].size == sizeof(pattern) &&
              memcmp(lfs_files[found_x].data, pattern, sizeof(pattern)) == 0,
          "carried-over dump verified byte-wise");
    CHECK(found_empty >= 0 && lfs_files[found_empty].size == 0, "zero-length file recreated in LFS");
    CHECK(found_meta >= 0 && lfs_files[found_meta].has_meta && strcmp(lfs_files[found_meta].meta, "AMIMETA") == 0,
          "metadata carried over");
    CHECK(lfs_file_count == 3, "oversized file skipped by design");

    printf(failures ? "RESULT: %d failure(s)\n" : "RESULT: all green\n", failures);
    return failures != 0;
}
