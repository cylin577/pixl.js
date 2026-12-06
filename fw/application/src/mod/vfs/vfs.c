#include "vfs.h"

#include "vfs_driver_fs.h"
#define VFS_DRIVER {.enabled = true, .p_driver = &vfs_driver_lfs}

typedef struct {
    bool enabled;
    const vfs_driver_t *p_driver;
} vfs_drive_item_t;

static vfs_drive_item_t vfs_drive_items[VFS_DRIVE_MAX] = {
    [VFS_DRIVE_INT] =
        {
            .enabled = false,
            .p_driver = NULL,
        },
    [VFS_DRIVE_EXT] = VFS_DRIVER
};

// Set while a SPIFFS -> LFS migration is deferred: this boot keeps serving the
// legacy SPIFFS so the user data stays visible; the carry-over retries on the
// next boot, when lfs_mount fails on the (still unformatted) region again.
void vfs_migrate_set_pending(bool pending) {
    vfs_drive_items[VFS_DRIVE_EXT].p_driver = pending ? &vfs_driver_spiffs : &vfs_driver_lfs;
}


bool vfs_drive_enabled(vfs_drive_t drive) { return vfs_drive_items[drive].enabled; }

vfs_driver_t *vfs_get_driver(vfs_drive_t drive) { return (vfs_driver_t *)vfs_drive_items[drive].p_driver; }

vfs_driver_t* vfs_get_default_driver() {
    for(uint32_t i=0; i<VFS_DRIVE_MAX; i++ ){
        if(vfs_drive_items[i].enabled){
            return (vfs_driver_t *)vfs_drive_items[i].p_driver;
        }
    }
    return NULL;
}

vfs_drive_t vfs_get_default_drive() {
    for(uint32_t i=0; i<VFS_DRIVE_MAX; i++ ){
        if(vfs_drive_items[i].enabled){
            return i;
        }
    }
    return VFS_DRIVE_MAX;
}
