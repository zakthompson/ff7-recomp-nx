"""The launcher core is built twice: into the NRO by src/launcher/CMakeLists.txt (ff7_launcher_core) and on the Mac by
tools/test_launcher.sh (CORE_SRCS). Both lists must name the same files, and every src/launcher/core/*.cpp, so a module
the Mac tests can never be missing from the NRO (or the reverse)."""
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CORE = os.path.join(ROOT, "src", "launcher", "core")


def cmake_sources():
    with open(os.path.join(ROOT, "src", "launcher", "CMakeLists.txt"), encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"add_library\(ff7_launcher_core STATIC(.*?)\)", text, re.S)
    assert m, "no add_library(ff7_launcher_core STATIC ...) in src/launcher/CMakeLists.txt"
    return re.findall(r'"\$\{FF7L_CORE\}/([^"]+\.cpp)"', m.group(1))


def harness_sources():
    with open(os.path.join(ROOT, "tools", "test_launcher.sh"), encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"^CORE_SRCS=\((.*?)\)", text, re.S | re.M)
    assert m, "no CORE_SRCS=( ... ) in tools/test_launcher.sh"
    return m.group(1).split()


def test_lists_have_no_duplicates():
    for name, srcs in (("CMakeLists.txt", cmake_sources()), ("test_launcher.sh", harness_sources())):
        assert len(srcs) == len(set(srcs)), (name, sorted(srcs))


def test_cmake_and_harness_name_the_same_sources():
    cm, sh = set(cmake_sources()), set(harness_sources())
    assert cm == sh, {"only in CMakeLists.txt": sorted(cm - sh), "only in test_launcher.sh": sorted(sh - cm)}


def test_every_core_source_is_built():
    on_disk = {f for f in os.listdir(CORE) if f.endswith(".cpp")}
    assert on_disk == set(cmake_sources()), {"not built": sorted(on_disk - set(cmake_sources())),
                                             "missing": sorted(set(cmake_sources()) - on_disk)}
