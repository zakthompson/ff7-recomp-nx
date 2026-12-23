/* ff7_fclose.h - the close of a file that was written: flushed first. newlib's fclose holds the lock of its list of open
 * files while it writes what the stream still has, so a slow write to the card there holds up every fopen and fclose of the
 * program. After the flush, only the close itself is made under it. For a stream that was only read it is fclose. */
#ifndef FF7_FCLOSE_H
#define FF7_FCLOSE_H
#include <stdio.h>

/* fclose's result; also EOF when the flush could not write (fclose does not say so again) */
static inline int ff7_fclose_written(FILE *f)
{
    const int lost = fflush(f) != 0 && ferror(f);   /* some systems refuse to flush a read-only stream: no error of the file's */
    const int rc = fclose(f);
    return lost ? EOF : rc;
}
#endif
