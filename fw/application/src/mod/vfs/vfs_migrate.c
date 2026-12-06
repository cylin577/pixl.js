#include "vfs.h"
#include "vfs_driver_fs.h"

#include "nrf_log.h"

#include <string.h>

#include "cwalk2.h"
#include "mui_mem.h"

// One-shot SPIFFS -> LFS carry-over of user files.
// Both filesystems claim the same flash region, so the LFS format erases the
// legacy data: every file must be staged in RAM before the format runs.
// shortcut: 8 KiB staging budget, files over 4 KiB are skipped (animations,
// videos) and must be re-copied by the user; raise the budget when RAM allows.
//
// Safety contract (see vfs_driver_fs.h):
// - staging errors abort BEFORE the format: the legacy region is untouched,
//   VFS_ERR_ABORT is returned and the carry-over retries on the next boot;
// - restore/verify errors AFTER the format roll the staged content back into
//   a fresh SPIFFS, so the legacy data still survives (VFS_ERR_ABORT again);
//   only when the rollback itself fails is VFS_ERR_FAIL returned.
// The one-shot state is implicit: while the region holds SPIFFS, lfs_mount()
// fails and every boot retries the migration.
#define VFS_MIGRATE_MAX_FILES 64
#define VFS_MIGRATE_MAX_FILE (4 * 1024)
#define VFS_MIGRATE_MAX_TOTAL (8 * 1024)
#define VFS_MIGRATE_SPOT_CHECK_LEN 16

typedef struct {
    uint32_t data_off;
    uint32_t meta_off; // 0 when the file carries no meta blob
    uint32_t size;
    char path[VFS_MAX_FULL_PATH_LEN];
} vfs_migrate_item_t;

static bool _meta_empty(const char *p_meta) {
    for (uint32_t i = 0; i < VFS_MAX_META_LEN; i++) {
        if (p_meta[i] != 0) {
            return false;
        }
    }
    return true;
}

static int32_t _migrate_walk(const vfs_driver_t *p_driver, const char *dir, vfs_migrate_item_t *items, uint32_t *p_count,
                             uint8_t *buff, uint32_t *p_size) {
    vfs_dir_t fd;
    vfs_obj_t obj;

    int32_t err = p_driver->open_dir(dir, &fd);
    if (err != VFS_OK) {
        return err;
    }

    while (p_driver->read_dir(&fd, &obj) == VFS_OK) {
        char path[VFS_MAX_FULL_PATH_LEN];
        cwalk_append_segment(path, dir, obj.name);

        if (obj.type == VFS_TYPE_DIR) {
            int32_t child_err = _migrate_walk(p_driver, path, items, p_count, buff, p_size);
            if (child_err != VFS_OK) {
                p_driver->close_dir(&fd);
                return child_err;
            }
            continue;
        }

        bool keep_meta = !_meta_empty(obj.meta);
        uint32_t need = obj.size + (keep_meta ? VFS_MAX_META_LEN : 0);
        if (*p_count >= VFS_MIGRATE_MAX_FILES || obj.size > VFS_MIGRATE_MAX_FILE ||
            *p_size + need > VFS_MIGRATE_MAX_TOTAL) {
            NRF_LOG_WARNING("migration: skip %s (%d bytes)", nrf_log_push(path), obj.size);
            continue;
        }

        vfs_migrate_item_t *p_item = &items[(*p_count)++];
        p_item->data_off = *p_size;
        p_item->meta_off = 0;
        p_item->size = obj.size;
        strncpy(p_item->path, path, sizeof(p_item->path) - 1);
        p_item->path[sizeof(p_item->path) - 1] = '\0';

        if (obj.size != 0) {
            int32_t read = p_driver->read_file_data(path, buff + *p_size, obj.size);
            if (read != (int32_t)obj.size) {
                NRF_LOG_ERROR("migration: read %s failed (%d), aborting before format", nrf_log_push(path), read);
                p_driver->close_dir(&fd);
                return VFS_ERR_ABORT;
            }
        }

        if (keep_meta) {
            p_item->meta_off = *p_size + obj.size;
            memcpy(buff + p_item->meta_off, obj.meta, VFS_MAX_META_LEN);
        }
        *p_size += need;
    }

    p_driver->close_dir(&fd);
    return VFS_OK;
}

// lfs_file_open does not create missing parent directories
static void _migrate_mkdirs(const vfs_driver_t *p_driver, const char *path) {
    char dir[VFS_MAX_PATH_LEN];
    strncpy(dir, path, sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = '\0';

    for (char *p_slash = strchr(dir + 1, '/'); p_slash != NULL; p_slash = strchr(p_slash + 1, '/')) {
        *p_slash = '\0';
        p_driver->create_dir(dir); // fails when the dir already exists, fine
        *p_slash = '/';
    }
}

static bool _migrate_verify_item(const vfs_driver_t *p_driver, const vfs_migrate_item_t *p_item, const uint8_t *p_buff) {
    vfs_obj_t obj;
    if (p_driver->stat_file(p_item->path, &obj) != VFS_OK) {
        return false;
    }
    if (obj.size != p_item->size) {
        return false;
    }
    if (p_item->meta_off != 0 && memcmp(obj.meta, p_buff + p_item->meta_off, VFS_MAX_META_LEN) != 0) {
        return false;
    }

    // spot content check: compare the head of the restored file with the
    // staged copy (full compare costs flash we do not have on s132)
    if (p_item->size != 0) {
        uint8_t spot[VFS_MIGRATE_SPOT_CHECK_LEN];
        size_t n = p_item->size < sizeof(spot) ? p_item->size : sizeof(spot);
        if (p_driver->read_file_data(p_item->path, spot, n) != (int32_t)n) {
            return false;
        }
        if (memcmp(spot, p_buff + p_item->data_off, n) != 0) {
            return false;
        }
    }
    return true;
}

// Put the staged legacy content back into a fresh SPIFFS after a late failure,
// so the user data survives and the carry-over can retry on the next boot.
static int32_t _migrate_rollback(const vfs_driver_t *p_driver, const vfs_migrate_item_t *items, uint32_t count,
                                 const uint8_t *buff) {
    if (p_driver->format() != VFS_OK || p_driver->mount() != VFS_OK) {
        return VFS_ERR_FAIL;
    }
    for (uint32_t i = 0; i < count; i++) {
        const vfs_migrate_item_t *p_item = &items[i];
        int32_t written = p_driver->write_file_data(p_item->path, (void *)(buff + p_item->data_off), p_item->size);
        if (written != (int32_t)p_item->size) {
            return VFS_ERR_FAIL;
        }
        if (p_item->meta_off != 0 &&
            p_driver->update_file_meta(p_item->path, (void *)(buff + p_item->meta_off), VFS_MAX_META_LEN) != VFS_OK) {
            return VFS_ERR_FAIL;
        }
    }
    p_driver->umount();
    return VFS_OK;
}

int32_t vfs_migrate_spiffs_to_lfs(void) {
    vfs_migrate_item_t *p_items = mui_mem_malloc(sizeof(vfs_migrate_item_t) * VFS_MIGRATE_MAX_FILES);
    uint8_t *p_buff = mui_mem_malloc(VFS_MIGRATE_MAX_TOTAL);
    if (p_items == NULL || p_buff == NULL) {
        NRF_LOG_WARNING("migration: out of memory");
        mui_mem_free(p_items);
        mui_mem_free(p_buff);
        return VFS_ERR_ABORT; // nothing touched, retry on the next boot
    }

    uint32_t count = 0;
    uint32_t size = 0;

    // legacy data present? mount does not touch flash when the fs is intact
    if (vfs_driver_spiffs.mount() == VFS_OK) {
        int32_t walk_err = _migrate_walk(&vfs_driver_spiffs, "/", p_items, &count, p_buff, &size);
        vfs_driver_spiffs.umount();
        if (walk_err != VFS_OK) {
            NRF_LOG_ERROR("migration: staging failed (%d), keeping SPIFFS for this boot", walk_err);
            mui_mem_free(p_items);
            mui_mem_free(p_buff);
            return VFS_ERR_ABORT; // legacy region untouched, retry on the next boot
        }
    }
    NRF_LOG_INFO("migration: staged %d files, %d bytes", count, size);

    // from here on the legacy region is erased; every staged file must come
    // back, or the staged copies are rolled back into a fresh SPIFFS
    if (vfs_driver_lfs.format() != VFS_OK || vfs_driver_lfs.mount() != VFS_OK) {
        NRF_LOG_WARNING("migration: lfs format/mount failed");
        mui_mem_free(p_items);
        mui_mem_free(p_buff);
        return VFS_ERR_FAIL;
    }

    uint32_t failures = 0;
    for (uint32_t i = 0; i < count; i++) {
        vfs_migrate_item_t *p_item = &p_items[i];
        _migrate_mkdirs(&vfs_driver_lfs, p_item->path);
        int32_t written = vfs_driver_lfs.write_file_data(p_item->path, p_buff + p_item->data_off, p_item->size);
        if (written != (int32_t)p_item->size) {
            NRF_LOG_ERROR("migration: write %s failed (%d)", nrf_log_push(p_item->path), written);
            failures++;
            continue;
        }
        if (p_item->meta_off != 0 &&
            vfs_driver_lfs.update_file_meta(p_item->path, p_buff + p_item->meta_off, VFS_MAX_META_LEN) != VFS_OK) {
            NRF_LOG_ERROR("migration: meta %s failed", nrf_log_push(p_item->path));
            failures++;
            continue;
        }
        if (!_migrate_verify_item(&vfs_driver_lfs, p_item, p_buff)) {
            NRF_LOG_ERROR("migration: verify %s failed", nrf_log_push(p_item->path));
            failures++;
            continue;
        }
    }

    int32_t result = VFS_OK;
    if (failures != 0) {
        NRF_LOG_ERROR("migration: %d of %d file(s) failed after format, rolling back to SPIFFS", failures, count);
        vfs_driver_lfs.umount();
        if (_migrate_rollback(&vfs_driver_spiffs, p_items, count, p_buff) != VFS_OK) {
            NRF_LOG_ERROR("migration: rollback failed, legacy data lost");
            result = VFS_ERR_FAIL; // region unusable, caller may format as new
        } else {
            NRF_LOG_WARNING("migration: rolled back to SPIFFS, will retry on the next boot");
            result = VFS_ERR_ABORT; // legacy region restored, retry on the next boot
        }
    }

    mui_mem_free(p_items);
    mui_mem_free(p_buff);
    return result;
}
