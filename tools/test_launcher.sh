#!/usr/bin/env bash
# The launcher core's Mac harness (M4b): builds tests/launcher/test_*.cpp with the core sources (src/launcher/core),
# pugixml and borealis' nlohmann header into build/launcher-test/ (Apple clang++, C++20, ASan + UBSan: the core never
# touches the guest window), runs each binary and prints "test_launcher: N passed". Compiles and test builds run at most
# $FF7NX_JOBS in parallel, at background QoS (tools/caps.sh).
# Later tasks add their modules to CORE_SRCS and their libraries to LIBS below, mirroring ff7l_link_deps
# (src/launcher/CMakeLists.txt).
# usage: bash tools/test_launcher.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/env.sh"
source "$ROOT/tools/caps.sh"
JOBS="${FF7NX_JOBS:-3}"
CXX="${CXX:-clang++}"
O="$ROOT/build/launcher-test"
mkdir -p "$O/obj" "$O/tmp" "$O/bin"
CORE="$ROOT/src/launcher/core"
CORE_SRCS=(log.cpp cancel.cpp paths.cpp fsutil.cpp settings.cpp)
INCS=(-I"$CORE" -I"$ROOT/src/launcher" -I"$ROOT/src/host" -I"$ROOT/src/nx" -I"$ROOT/tests/launcher"
      -I"$ROOT/external/borealis/library/include" -I"$ROOT/external/deps/pugixml/src")
FLAGS=(-std=c++20 -O1 -g -Wall -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined
       -DFF7_RENAME_IMPL=ff7l_test_rename)
LIBS=()   # the Mac's side of ff7l_link_deps: the Task 3 core needs none

for f in "${CORE_SRCS[@]}"; do [ -f "$CORE/$f" ] || { echo "test_launcher: missing $CORE/$f" >&2; exit 1; }; done
TESTS=()
for t in "$ROOT"/tests/launcher/test_*.cpp; do [ -f "$t" ] && TESTS+=("$t"); done
[ ${#TESTS[@]} -gt 0 ] || { echo "test_launcher: no tests/launcher/test_*.cpp" >&2; exit 1; }

# pugixml, once (third-party: no -Werror, no sanitizers; rebuilt when its source is newer)
PUGI="$ROOT/external/deps/pugixml/src/pugixml.cpp"
if [ ! -f "$O/obj/pugixml.o" ] || [ "$PUGI" -nt "$O/obj/pugixml.o" ]; then
  "$CXX" -std=c++20 -O1 -w -c "$PUGI" -o "$O/obj/pugixml.o"
fi

# the core objects and the tests' objects, FF7NX_JOBS at a time (make's pool: macOS bash 3.2 has no wait -n)
MK="$O/objs.mk"; : > "$MK"
OBJS=(); TOBJS=()
for f in "${CORE_SRCS[@]}"; do OBJS+=("$O/obj/${f%.cpp}.o"); printf '%s: %s\n\t$(CXX) $(FLAGS) -c $< -o $@\n' "$O/obj/${f%.cpp}.o" "$CORE/$f" >> "$MK"; done
for t in "${TESTS[@]}"; do n="$(basename "$t" .cpp)"; TOBJS+=("$O/obj/$n.o")
  printf '%s: %s %s\n\t$(CXX) $(FLAGS) -c %s -o $@\n' "$O/obj/$n.o" "$t" "$ROOT/tests/launcher/check.hpp" "$t" >> "$MK"; done
# headers: any change rebuilds every object (the core is small)
HDRS=("$CORE"/*.hpp "$ROOT"/src/host/ff7_rename.h)
for o in "${OBJS[@]}" "${TOBJS[@]}"; do printf '%s: %s\n' "$o" "${HDRS[*]// /\\ }" >> "$MK"; done
make -s -f "$MK" -j "$JOBS" "${OBJS[@]}" "${TOBJS[@]}" CXX="$CXX" FLAGS="${FLAGS[*]} ${INCS[*]}" \
  || { echo "test_launcher: a compile failed" >&2; exit 1; }

total=0
for i in "${!TESTS[@]}"; do
  n="$(basename "${TESTS[$i]}" .cpp)"
  "$CXX" "${FLAGS[@]}" "${TOBJS[$i]}" "${OBJS[@]}" "$O/obj/pugixml.o" ${LIBS[@]+"${LIBS[@]}"} -o "$O/bin/$n"
  out="$(FF7L_TEST_TMP="$O/tmp" "$O/bin/$n")" || { echo "$out"; echo "test_launcher: $n FAILED" >&2; exit 1; }
  echo "$out" | grep -v '^ok ' || true
  p="$(echo "$out" | sed -n 's/^ff7l_tests passed=\([0-9]*\) failed=0$/\1/p')"
  [ -n "$p" ] || { echo "$out"; echo "test_launcher: $n gave no summary" >&2; exit 1; }
  total=$((total + p))
done
echo "test_launcher: $total passed"
