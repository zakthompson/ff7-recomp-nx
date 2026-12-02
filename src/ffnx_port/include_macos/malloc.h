// malloc.h for macOS, which has none (<malloc/malloc.h> is Apple's own API). bx's allocator.cpp
// and FFNx's common.cpp include it for malloc/realloc/free only; Android's bionic and the
// Switch's newlib have a real one. cmake/bgfx.cmake and cmake/ffnx.cmake add this directory on
// Apple only.
#pragma once
#include <stdlib.h>
