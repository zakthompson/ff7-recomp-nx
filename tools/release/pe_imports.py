#!/usr/bin/env python3
"""The DLLs the Windows package needs: every PE file under llvm/bin must import only Windows' own DLLs, and every one of
PyInstaller's bundle those or the bundle's.

usage: pe_imports.py FILE...            each may import Windows' own DLLs alone
       pe_imports.py --bundle FILES     every .exe, .dll and .pyd under the package's files/ (what PyInstaller
                                        collected): they may import each other too, where the program finds them

Each file's imports (and delay-loaded imports) are listed, read with pefile. A DLL that is not part of Windows fails
it: a clean PC may lack it, and clang or ld.lld would not start ("VCRUNTIME140.dll was not found"). The Visual C++
runtime (VCRUNTIME*, MSVCP*, VCOMP*, CONCRT*) in particular is not part of Windows: it comes with the Visual C++
Redistributable, which a player need not have. LLVM's own Windows release links the C runtime statically
(LLVM 23.1.5: clang.exe and lld.exe import ADVAPI32, KERNEL32, OLEAUT32, VERSION, ntdll, and delay-load SHELL32 and
ole32), so the list below holds what it imports and the other DLLs every Windows 10 and 11 has. Python and Qt do need
the runtime, and the bundle brings it. A copy in the wrong folder is none, and where the runtime is installed, as on
GitHub's machines, no test would notice. A frozen program finds a DLL in
  - the folder of the file that needs it;
  - files/ itself: PyInstaller's bootloader and its Qt hook make it known (SetDllDirectory, PATH);
  - for what is in PySide6/, also PySide6/ and shiboken6/. PySide6/__init__.py makes them known: shiboken6/ first
    (add_dll_directory), then it imports shiboken6, then PySide6/ (PATH). So Python, loaded before all that, must do
    without both, and shiboken6 without PySide6/.

Exit codes: 0 every import is Windows' or the bundle's; 1 one is not (or a file is no PE, or a bundle holds none);
64 usage.
"""
import os
import sys

# Windows' own DLLs (System32, in every Windows 10 and 11), lower case without .dll. ucrtbase is the Universal C
# Runtime, part of Windows since Windows 10; msvcrt is Windows' own C runtime (not the Visual C++ one).
SYSTEM_DLLS = frozenset("""
    advapi32 authz bcrypt cabinet cfgmgr32 comctl32 comdlg32 crypt32 d3d11 d3d12 d3d9 d3dcompiler_47 dbghelp dwmapi
    dwrite dxgi gdi32 imagehlp imm32 iphlpapi kernel32 kernelbase mpr msi msvcrt ncrypt netapi32 ntdll ole32 oleaut32
    powrprof propsys psapi rpcrt4 secur32 setupapi shell32 shlwapi ucrtbase uiautomationcore user32 userenv uxtheme
    version winmm ws2_32 wsock32 wintrust wtsapi32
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


def pe_files(folder: str) -> list:
    """Every program and library under the folder, by suffix."""
    return sorted(os.path.join(dp, n) for dp, _, names in os.walk(folder) for n in names
                  if n.lower().endswith((".exe", ".dll", ".pyd")))


def folders(path: str, bundle: str) -> list:
    """Where a frozen program looks for what path, a file of the bundle, imports."""
    out = [os.path.dirname(path), bundle]
    if os.path.relpath(path, bundle).split(os.sep)[0] == "PySide6":
        out += [os.path.join(bundle, "PySide6"), os.path.join(bundle, "shiboken6")]
    return out


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    bundle = argv[:1] == ["--bundle"]
    if not argv or (len(argv) != 2 if bundle else argv[0].startswith("-")):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 64
    held = {}   # a DLL's name -> the folders of the bundle that hold one
    if bundle:
        root = os.path.normpath(argv[1])
        argv = pe_files(root)
        if not argv:
            print(f"{root} holds no .exe, .dll or .pyd: not a bundle")
            return 1
        for path in argv:
            held.setdefault(os.path.basename(path).lower(), []).append(os.path.dirname(path))
    where = "not part of Windows, and not where the program looks" if bundle else "not part of Windows"
    bad = []
    for path in argv:
        try:
            imp, delay = imports(path)
        except Exception as e:   # noqa: BLE001  pefile.PEFormatError, OSError: the file fails, named
            print(f"{path}: not read as a PE file: {e}")
            bad.append(f"{path} (not read)")
            continue
        print(f"{path}: imports {', '.join(imp) or '-'}; delay-loads {', '.join(delay) or '-'}")
        for d in imp + delay:
            at = held.get(d.lower(), [])
            if not system_dll(d) and not (at and set(at) & set(folders(path, root))):
                elsewhere = ", ".join(os.path.relpath(a, root) for a in at)
                bad.append(f"{path} needs {d}" + (f" (it is in {elsewhere})" if at else ""))
    for b in bad:
        print(f"{where}: {b}")
    if bad:
        print("A clean Windows PC may lack these DLLs, and the program would not start. For the Visual C++ runtime "
              "(VCRUNTIME, MSVCP): bundle its DLLs beside the program, with their licence, or use an LLVM build that "
              "links it statically.")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
