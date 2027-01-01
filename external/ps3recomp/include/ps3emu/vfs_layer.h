/* A title's own files over the game's: what a mod loader needs from the file system.
 *
 * The three path translators (sys_fs, cellFs, ppu_fs) each end in a host path. With a layer set, that path
 * goes through path() last, which may put another file in its place. A folder that the layer adds to is listed
 * from open()/next() instead of from the disk. Set it before the guest runs. NULL: nothing changes. */
#ifndef PS3EMU_VFS_LAYER_H
#define PS3EMU_VFS_LAYER_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ps3_vfs_layer {
    void        (*path)(char* host, size_t cap);
    void*       (*open)(const char* host_dir);      /* NULL: the layer adds nothing to this folder */
    const char* (*next)(void* list);                /* host path of the next entry, "." and ".." too; NULL at the end */
    void        (*close)(void* list);
} ps3_vfs_layer;
extern const ps3_vfs_layer* ps3_vfs_over;           /* runtime/syscalls/sys_fs.c */
#ifdef __cplusplus
}
#endif
#endif
