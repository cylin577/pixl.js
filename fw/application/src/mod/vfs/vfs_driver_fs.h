
#ifndef VFS_DRIVER_FS_H
#define VFS_DRIVER_FS_H

#include "vfs.h"

extern const vfs_driver_t vfs_driver_spiffs;
extern const vfs_driver_t vfs_driver_lfs;

// one-shot SPIFFS -> LFS carry-over run on the first boot after the driver switch
int32_t vfs_migrate_spiffs_to_lfs(void);

// While a migration is pending (staging failed or was rolled back before the
// switch committed), the default driver points back at SPIFFS for this boot;
// the carry-over retries on the next boot. Implemented in vfs.c.
void vfs_migrate_set_pending(bool pending);
#endif