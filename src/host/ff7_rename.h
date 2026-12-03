/*
 * ff7_rename.h - rename that replaces an existing target, on every host.
 *
 * POSIX rename() overwrites the target. Horizon's does not: it fails when the target exists
 * (save states stopped at the 3rd save, the pipeline cache stopped updating). ff7_rename_replace
 * tries rename first, so on POSIX it is exactly rename(). Only when that fails and the target
 * exists does it remove the target and retry, logging once per translation unit the first time.
 * (The target is gone for a moment on that path: callers that cannot lose it use
 * ff7_replace_keep_bak, which keeps the old file as a backup.)
 *
 * Header only (C and C++). A test defines FF7_RENAME_IMPL to a rename that fails over an
 * existing target, to stand in for Horizon.
 */
#ifndef FF7_RENAME_H
#define FF7_RENAME_H
#include <errno.h>
#include <stdio.h>
#include <unistd.h>

/* 1 where rename never overwrites (Horizon); a test defines it to simulate that. */
#ifndef FF7_RENAME_ANY_ERRNO
#ifdef __SWITCH__
#define FF7_RENAME_ANY_ERRNO 1
#else
#define FF7_RENAME_ANY_ERRNO 0
#endif
#endif

#ifndef FF7_RENAME_IMPL
#define FF7_RENAME_IMPL rename
#endif

static inline int ff7_rename_replace(const char *from, const char *to) {
    static int logged;
    if (FF7_RENAME_IMPL(from, to) == 0) return 0;
    int e = errno;
    if (access(from, F_OK) != 0 || access(to, F_OK) != 0) { errno = e; return -1; }   // no source, or no target in the way: a real failure
    /* Only where rename cannot overwrite (Horizon, whatever errno it gives) or the errno says the target exists.
     * Any other failure (EXDEV, EACCES, ENOSPC, EIO ...) deletes nothing: the target may be the only good copy. */
    if (!FF7_RENAME_ANY_ERRNO && e != EEXIST && e != ENOTEMPTY) {
        fprintf(stderr, "[ff7] rename %s -> %s failed (errno %d): target kept\n", from, to, e);
        errno = e;
        return -1;
    }
    if (!logged) {
        logged = 1;
        fprintf(stderr, "[ff7] rename over an existing file fails here (errno %d): removing the target first (%s)\n", e, to);
    }
    if (unlink(to) != 0) { errno = e; return -1; }
    return FF7_RENAME_IMPL(from, to) == 0 ? 0 : -1;
}

/* Put tmp in place of path and keep what was at path as bak: remove the old bak, path -> bak,
 * tmp -> path; if the last step fails, bak -> path puts the old file back. 0 on success (errno
 * is the replace's on failure). path may not exist yet (then there is no bak to make). A failed
 * put-back is logged with both errnos and both paths: path is then missing, the old file at bak. */
static inline int ff7_replace_keep_bak(const char *tmp, const char *path, const char *bak) {
    int had = access(path, F_OK) == 0;
    if (had && ff7_rename_replace(path, bak) != 0) return -1;     // path is untouched
    if (ff7_rename_replace(tmp, path) != 0) {
        const int e = errno;
        if (had && ff7_rename_replace(bak, path) != 0)
            fprintf(stderr, "[ff7] could not put back %s from %s (errno %d) after the replace failed (errno %d): the previous file is at %s\n",
                    path, bak, errno, e, bak);
        errno = e;
        return -1;
    }
    return 0;
}
#endif
