/* devkitA64's device table (sys/iosupport.h), as much of it as src/nx/nx_cardtime.c uses. */
#ifndef FREEZE_HOST_IOSUPPORT_H
#define FREEZE_HOST_IOSUPPORT_H
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>
struct _reent { int _errno; void *deviceData; };
typedef struct {
    const char *name;
    size_t structSize;
    int (*open_r)(struct _reent *r, void *fileStruct, const char *path, int flags, int mode);
    int (*close_r)(struct _reent *r, void *fd);
    ssize_t (*write_r)(struct _reent *r, void *fd, const char *ptr, size_t len);
    ssize_t (*read_r)(struct _reent *r, void *fd, char *ptr, size_t len);
    off_t (*seek_r)(struct _reent *r, void *fd, off_t pos, int dir);
    int (*stat_r)(struct _reent *r, const char *file, struct stat *st);
    int (*fsync_r)(struct _reent *r, void *fd);
    void *deviceData;
} devoptab_t;
extern const devoptab_t *devoptab_list[];
int FindDevice(const char *name);
#endif
