// vfs.h - the files the vCPC's discs are made of: a folder of the machine it runs on, or a folder
// inside a hardfile set (hf.c). A path that starts with VF_SET ("<hf>/sys/KERNEL.CYB") is in the set
// that vf_mount opened; every other path is the host's own. vcpc.c reaches its discs only through
// these names, so the same code runs on folders (Windows, Linux, the Pi, macOS, AmigaOS) and on a set.
// © 2026 Cyborg Unicorn Pty Ltd - MIT License
#ifndef VCPC_VFS_H
#define VCPC_VFS_H

#define VF_SET "<hf>"

typedef struct VFile VFile;
typedef struct VDir VDir;
typedef struct { int dir; long size; long mtime; } VStat;

int vf_mount(const char *base, const char *image, char **roms, int nroms);   // 1: the set is open (0: why, on stderr)
int vf_mounted(void);
void vf_sync(void);                         // every changed file that is open written into the set
void vf_unmount(void);                      // vf_sync, then the set closed

VFile *vf_open(const char *path, int write, int create);    // create: made, or emptied if it is there
long vf_size(VFile *f);
long vf_read(VFile *f, long at, void *buf, long n);
long vf_write(VFile *f, long at, const void *buf, long n);
void vf_flush(VFile *f);
void vf_close(VFile *f);
int vf_stat(const char *path, VStat *st);                   // 1 found
VDir *vf_opendir(const char *path);
const char *vf_readdir(VDir *d);                            // a name, NULL at the end
void vf_closedir(VDir *d);
int vf_mkdir(const char *path);                             // 0 done (as mkdir)
int vf_unlink(const char *path);
int vf_rmdir(const char *path);
int vf_rename(const char *from, const char *to);
#endif
