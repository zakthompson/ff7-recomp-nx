# tools/caps.sh: back-burner resource caps for the Switch port's Mac host (source it; tools/env.sh does).
# ff7-recomp-nx shares the Mac with more important work, so by default every build and test
# runs few jobs at background QoS (efficiency cores, throttled disk I/O). macOS has no
# dependable per-process memory cap: the job count is the memory lever (~3 jobs keeps a
# build's peak well under 10 GB).
#
#   FF7NX_JOBS        parallel compile jobs (default 3); also exported as CMAKE_BUILD_PARALLEL_LEVEL
#   FF7NX_FOREGROUND  1 = full speed: skip background QoS (pair it with e.g. FF7NX_JOBS=10)
#
# Background QoS is set once, on the shell that sources this, and every child inherits it.
# An interactive shell is left alone, so sourcing env.sh at a prompt never slows the terminal.
if [ "$(uname -s)" = Darwin ]; then
  FF7NX_JOBS="${FF7NX_JOBS:-3}"
  CMAKE_BUILD_PARALLEL_LEVEL="$FF7NX_JOBS"
  export FF7NX_JOBS CMAKE_BUILD_PARALLEL_LEVEL
  case "$-" in
    *i*) ;;
    *) if [ "${FF7NX_FOREGROUND:-0}" != 1 ] && command -v taskpolicy >/dev/null 2>&1; then
         taskpolicy -b -p $$ >/dev/null 2>&1 || true
       fi ;;
  esac
fi
