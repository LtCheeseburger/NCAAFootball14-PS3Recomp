/* A title's own files over the game's: what a mod loader needs from the file system.
 *
 * The three path translators (sys_fs, cellFs, ppu_fs) each end in a host path. With a layer set, that path
 * goes through path() last, which may put another file in its place. A folder that the layer adds to is listed
 * from open()/next() instead of from the disk. Set it before the guest runs. NULL: nothing changes.
 *
 * A layer may also change the contents of a file without writing to it: file() is asked for each file that is opened to
 * read. What it returns stays valid for good, and read() then gets every read of that file after the disk's own bytes are in
 * place, to put its own over them or behind them. file may be NULL. */
#ifndef PS3EMU_VFS_LAYER_H
#define PS3EMU_VFS_LAYER_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ps3_vfs_layer {
    void        (*path)(char* host, size_t cap);
    void*       (*open)(const char* host_dir);      /* NULL: the layer adds nothing to this folder */
    const char* (*next)(void* list);                /* host path of the next entry, "." and ".." too; NULL at the end */
    void        (*close)(void* list);
    void*       (*file)(const char* host);          /* NULL: this file is as it is on the disk */
    size_t      (*read)(void* file, uint64_t at, void* to, size_t size, size_t got);   /* `got` bytes are in `to`; returns how many are now */
    uint64_t    (*size)(void* file);
} ps3_vfs_layer;
extern const ps3_vfs_layer* ps3_vfs_over;           /* runtime/syscalls/sys_fs.c */
/* Is this guest file there, by the folders that the title's own opens use? Set by the PPU file system; NULL: not known. */
extern int (*ps3_guest_file_there)(const char* guest);    /* libs/network/sceNp.c */
#ifdef __cplusplus
}
#endif
#endif
