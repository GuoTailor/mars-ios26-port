/*
 * apfs, read-write: a volume mounted to be written (the data volume of iOS), the vnode layer over the writer
 * (apfs_fsw.h, apfs_w.h). See apfs_rw.c.
 *
 * apfs_mount (apfs_vfsops.c) hands a mount to this file when it is asked for one that is not read only and names
 * ",rw" among its options; every other vfsop of apfs asks apfs_rw_owns() first and comes here for such a mount.
 */
#ifndef _MISCFS_APFS_APFS_RW_H_
#define _MISCFS_APFS_APFS_RW_H_

#include <sys/mount.h>
#include <sys/vnode.h>

int apfs_rw_mount(mount_t mp, vnode_t devvp, const char *path, int volume, vfs_context_t ctx);
bool apfs_rw_owns(mount_t mp);
int apfs_rw_unmount(mount_t mp, int mntflags, vfs_context_t ctx);
int apfs_rw_root(mount_t mp, vnode_t *vpp, vfs_context_t ctx);
int apfs_rw_vget(mount_t mp, ino64_t ino, vnode_t *vpp, vfs_context_t ctx);
int apfs_rw_vfs_getattr(mount_t mp, struct vfs_attr *fsap, vfs_context_t ctx);
int apfs_rw_sync(mount_t mp, int waitfor, vfs_context_t ctx);

/* Every read-write volume's transaction committed, its files' pages first (the run is ending: loader_return) */
void apfs_rw_sync_all(void);

/* The VQ_* low-space flags of the data volume (the writable space the read-only root shares with it) */
uint32_t apfs_rw_space_flags(void);

/* drivers/board/ufs.c: darwin's system side and data window, for the volumes' shared space */
extern void hakios_ufs_var_space(uint64_t *system_bytes, uint64_t *data_bytes);

/*
 * The space of the one container iOS expects: the system and data volumes share it, so every volume reports the
 * same total and free bytes. Here darwin's system side (the bytes before the data window) plus the writable data
 * container; free is that container's. Before the data volume is mounted, the partition's own sides are used.
 */
void apfs_rw_container_space(uint64_t *total_bytes, uint64_t *avail_bytes);

/* The mounted data volume's container bytes and free bytes (apfs_rw.c); false when none is mounted */
bool apfs_rw_container_used_space(uint64_t *container_bytes, uint64_t *free_bytes);

extern const struct vnodeopv_desc apfs_rw_vnodeop_opv_desc;

#endif /* _MISCFS_APFS_APFS_RW_H_ */
