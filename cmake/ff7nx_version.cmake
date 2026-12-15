# ff7nx_git_describe(<root> <out_var>): the git describe this fork's version comes from (src/nx/CMakeLists.txt turns
# it into VERSION;NACP_VERSION with tools/nx/make_kit.py --version-names). Upstream's v* tags play no part.
#
#   1. a release tag on the commit itself, nx-v<V> without -rc (`--exact-match --exclude "nx-v*-rc*"`): a release is
#      tagged on its tested candidate's commit, so nx-v0.1.0 and nx-v0.1.0-rc1 can name the same commit, and git
#      describe alone would take the newer annotated tag of the two, or an annotated one over a lightweight one (a
#      candidate tagged after the release, a lightweight release tag or a clock skew would give 0.1.0-rc1);
#   2. else `git describe --tags --match "nx-v*" --dirty` (nx-v0.1.0-rc1; after a tag, 0.1.0-3-gabc1234);
#   3. with no nx-v tag yet, the abbreviated hash (`git describe --always --dirty --abbrev=7`): 0.0.0-g<hash>.
# A FATAL_ERROR when none of them gives one. tests/release/test_version_describe.py runs this on throwaway repos.
function(ff7nx_git_describe root out_var)
  set(_tries   # one git command line each, its words joined by |
    "describe|--tags|--exact-match|--match|nx-v*|--exclude|nx-v*-rc*|--dirty"
    "describe|--tags|--match|nx-v*|--dirty"
    "describe|--always|--dirty|--abbrev=7|--exclude=*")
  foreach(_try IN LISTS _tries)
    string(REPLACE "|" ";" _args "${_try}")
    execute_process(COMMAND git -C "${root}" ${_args}
                    OUTPUT_VARIABLE _describe OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc ERROR_QUIET)
    if(NOT _rc AND _describe)
      set(${out_var} "${_describe}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  message(FATAL_ERROR "git describe failed in ${root}: the NRO needs its version (FF7NX_VERSION)")
endfunction()
