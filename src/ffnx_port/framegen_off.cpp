// framegen_off.cpp - frame generation in a build without it (FF7_FRAMEGEN OFF, cmake/ffnx.cmake:
// every platform but Android). framegen.cpp needs Android's AHardwareBuffer and the lsfg engine
// (ffnx_lsfg), neither of which is built; boot (ffnx_boot.cpp) still calls framegen_init.
#include <cstdio>

void framegen_init() {
    std::fprintf(stderr, "[framegen] not in this build (FF7_FRAMEGEN OFF)\n");
}
