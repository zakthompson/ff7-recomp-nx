/* ff7_field_native.h - a field's background tiles (S1c Task 34): the hook around the game's function that takes them. */
#ifndef FF7_FIELD_NATIVE_H
#define FF7_FIELD_NATIVE_H
#ifdef __cplusplus
extern "C" {
#endif

/* After the mods' hext and FFNx's attach, before the game starts: with FF7_PERF hooks the call of the tile function. */
void ff7_field_native_install(void);

#ifdef __cplusplus
}
#endif
#endif
