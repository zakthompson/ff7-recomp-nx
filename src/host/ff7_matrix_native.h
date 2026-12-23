/* ff7_matrix_native.h - the engine's matrix functions in native code (FF7_FIELD_NATIVE, S1c Task 35): see ff7_matrix_native.c.
 * The knob is ff7_field_native.h's. */
#ifndef FF7_MATRIX_NATIVE_H
#define FF7_MATRIX_NATIVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { FF7_MX_4X3 = 1, FF7_MX_3X3 = 2, FF7_MX_LIGHT = 4, FF7_MX_BONE = 8, FF7_MX_ALL = 15 };

/* Between two game frames: puts the native functions in place (on) or takes them out, in every mode. Compares the guest's code
 * first. Returns those in place. */
unsigned ff7_matrix_native_arm(int on);
/* Those that stayed lifted when they were last wanted native. */
unsigned ff7_matrix_native_refused(void);

#ifndef __SWITCH__
/* FF7_FIELD_NATIVE_CHECK=<n>: every n-th call of each runs lifted too and is compared. */
void ff7_matrix_native_check(int n);
/* Clears what a call leaves differently, from the state after it (esp: at the call, the return address's): the clock's readings in
 * registers and dead stack, and the dead stack of the functions it called. f: one of FF7_MX_*. */
void ff7_matrix_native_wipe(unsigned f, uint32_t esp);
#endif
#ifdef __cplusplus
}
#endif
#endif
