#!/usr/bin/env python3
"""The DLLs the Windows package's LLVM needs: every PE file under llvm/bin must import only Windows' own DLLs.

usage: pe_imports.py FILE...

Each file's imports (and delay-loaded imports) are listed, read with pefile. A DLL that is not part of Windows fails
it: a clean PC may lack it, and clang or ld.lld would not start ("VCRUNTIME140.dll was not found"). The Visual C++
runtime (VCRUNTIME*, MSVCP*, VCOMP*, CONCRT*) in particular is not part of Windows: it comes with the Visual C++
Redistributable, which a player need not have. LLVM's own Windows release links the C runtime statically
(LLVM 23.1.5: clang.exe and lld.exe import ADVAPI32, KERNEL32, OLEAUT32, VERSION, ntdll, and delay-load SHELL32 and
ole32), so the list below holds what it imports and the other DLLs every Windows 10 and 11 has.

Exit codes: 0 every import is Windows'; 1 one is not (or a file is no PE); 64 usage.
"""
import sys

# Windows' own DLLs (System32, in every Windows 10 and 11), lower case without .dll. ucrtbase is the Universal C
# Runtime, part of Windows since Windows 10; msvcrt is Windows' own C runtime (not the Visual C++ one).
SYSTEM_DLLS = frozenset("""
    advapi32 bcrypt cfgmgr32 comctl32 comdlg32 crypt32 dbghelp gdi32 imagehlp iphlpapi kernel32 kernelbase mpr msvcrt
    ncrypt netapi32 ntdll ole32 oleaut32 powrprof psapi rpcrt4 secur32 setupapi shell32 shlwapi ucrtbase user32
    userenv uxtheme version winmm ws2_32 wsock32 wintrust
""".split())
# API sets: names Windows resolves itself (api-ms-win-crt-* is the Universal C Runtime's)
SYSTEM_PREFIXES = ("api-ms-win-", "ext-ms-win-")


def system_dll(name: str) -> bool:
    """True for a DLL every Windows 10 and 11 has: SYSTEM_DLLS and the API sets."""
    n = name.lower()
    if n.endswith(".dll"):
        n = n[:-4]
    return n in SYSTEM_DLLS or n.startswith(SYSTEM_PREFIXES)


def imports(path: str):
    """(imported DLLs, delay-loaded DLLs) of the PE file path, as named in it."""
    import pefile
    pe = pefile.PE(path, fast_load=True)
    try:
        pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
                                               pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT"]])
        names = lambda entries: sorted(e.dll.decode("ascii", "replace") for e in entries)  # noqa: E731
        return (names(getattr(pe, "DIRECTORY_ENTRY_IMPORT", [])),
                names(getattr(pe, "DIRECTORY_ENTRY_DELAY_IMPORT", [])))
    finally:
        pe.close()


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if not argv or argv[0].startswith("-"):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 64
    bad = []
    for path in argv:
        try:
            imp, delay = imports(path)
        except Exception as e:   # noqa: BLE001  pefile.PEFormatError, OSError: the file fails, named
            print(f"{path}: not read as a PE file: {e}")
            bad.append(f"{path} (not read)")
            continue
        print(f"{path}: imports {', '.join(imp) or '-'}; delay-loads {', '.join(delay) or '-'}")
        bad += [f"{path} needs {d}" for d in imp + delay if not system_dll(d)]
    for b in bad:
        print(f"not part of Windows: {b}")
    if bad:
        print("A clean Windows PC may lack these DLLs, and the program would not start. For the Visual C++ runtime "
              "(VCRUNTIME, MSVCP): bundle its DLLs beside the program, with their licence, or use an LLVM build that "
              "links it statically.")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
