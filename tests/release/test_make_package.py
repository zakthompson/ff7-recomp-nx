"""tools/release/make_package.py: a player's package (the window, the builder, its LLVM and the engine kits in one zip
per OS, on macOS one app), and tools/release/THIRD-PARTY-NOTICES.md against the licence texts the kit and the package
carry. Fake parts only: no PyInstaller, LLVM or kit is built here.
public-scan: allow-file (the package scan's fixtures are the disk and home paths it refuses)."""
import importlib.util
import io
import os
import plistlib
import re
import shutil
import stat
import subprocess
import sys
import zipfile
import zlib

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.dont_write_bytecode = True   # the tools' folders stay clean


def _load(name, *path):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, *path))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


mp = _load("make_package", "tools", "release", "make_package.py")
make_kit = _load("make_kit", "tools", "nx", "make_kit.py")

WINDOWS_HOST = sys.platform == "win32"
needs_symlinks = pytest.mark.skipif(WINDOWS_HOST, reason="os.symlink needs a privilege on Windows, and the symlink "
                                                         "is what is under test")
V = "0.1.0-rc1"
CONSOLES = ("switch1", "switch2")
ENV = {"HOME": "/home/packer"}   # the packer's home: not this machine's, so the tests' own paths never match


def write(path, data=b"x", mode=None):
    os.makedirs(os.path.dirname(str(path)), exist_ok=True)
    with open(str(path), "wb") as f:
        f.write(data)
    if mode is not None:
        os.chmod(str(path), mode)
    return str(path)


def zip_bytes(members):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in members.items():
            z.writestr(name, data)
    return buf.getvalue()


class Parts:
    """Fake parts for one OS: dist (what PyInstaller makes), llvm (fetch_llvm's), kits, root (README.md, LICENSE, the
    notices, the package's licence texts) and out. window, builder and bundle are the two programs and the folder of
    what they load, in dist."""

    def __init__(self, tmp_path, os_name="linux-x64", version=V, links=False):
        t = tmp_path
        self.os_name, self.version, self.out, self.tmp = os_name, version, str(t / "out"), t
        win, mac = os_name == "windows-x64", os_name == "macos-arm64"
        exe = ".exe" if win else ""
        if mac:
            self.dist = str(t / "dist" / "ff7-recomp-nx.app")
            contents = os.path.join(self.dist, "Contents")
            self.window, self.builder = (os.path.join(contents, "MacOS", n) for n in ("ff7-recomp-nx", "ff7nx-builder"))
            self.bundle, resources = os.path.join(contents, "Frameworks"), os.path.join(contents, "Resources")
            self.plist()
            write(os.path.join(contents, "_CodeSignature", "CodeResources"), b"PyInstaller's seal")
        else:
            self.dist = str(t / "dist")
            self.window = os.path.join(self.dist, "ff7-recomp-nx", "ff7-recomp-nx" + exe)
            self.builder = os.path.join(self.dist, "ff7nx-builder", "ff7nx-builder" + exe)
            self.bundle = resources = os.path.join(self.dist, "ff7-recomp-nx", "files")
        write(self.window, b"bootloader w", 0o755)
        write(self.builder, b"bootloader b", 0o755)
        write(os.path.join(resources, "base_library.zip"), zip_bytes({"os.pyc": b"stdlib"}))
        write(os.path.join(resources, "certifi", "cacert.pem"), b"CERTIFICATE")
        if links and mac:   # as PyInstaller makes them: each half of an app links to the other
            os.makedirs(self.bundle)
            os.symlink("../Resources/base_library.zip", os.path.join(self.bundle, "base_library.zip"))
            os.symlink("../Resources/certifi", os.path.join(self.bundle, "certifi"))
        write(os.path.join(self.bundle, "capstone", "lib", mp.CAPSTONE_LIB[os_name]), b"\x7fELF capstone")
        write(os.path.join(self.bundle, "PySide6", "plugins", "platforms", mp.PLATFORM_PLUGIN[os_name]), b"qpa")
        if os_name == "linux-x64":
            write(os.path.join(self.bundle, "libxcb-cursor.so.0"), b"\x7fELF cursor")
        self.llvm = str(t / "llvm")
        bin_ = os.path.join(self.llvm, "bin")
        if links:   # as fetch_llvm.py unpacks macOS's and Linux's: clang and ld.lld are symlinks
            write(os.path.join(bin_, "clang-23"), b"clang binary", 0o755)
            write(os.path.join(bin_, "lld" + exe), b"lld binary", 0o755)
            os.symlink("clang-23", os.path.join(bin_, "clang" + exe))
            os.symlink("lld" + exe, os.path.join(bin_, "ld.lld" + exe))
        else:
            write(os.path.join(bin_, "clang" + exe), b"clang binary", 0o755)
            write(os.path.join(bin_, "ld.lld" + exe), b"lld binary", 0o755)
        write(os.path.join(self.llvm, "lib", "clang", "23", "include", "stddef.h"), b"/* clang */\n")
        write(os.path.join(self.llvm, "LICENSE.TXT"), b"Apache-2.0 WITH LLVM-exception\n")
        self.kits = [write(t / "kit" / f"kit-{c}-{version}.zip",
                           zip_bytes({"VERSION": f"{version}\n", "CONSOLE": f"{c}\n",
                                      "link/runtime.o": b"runtime block",
                                      "licenses/ffnx/COPYING.TXT": b"GPL-3\n"}))
                     for c in CONSOLES]
        self.kit = self.kits[1]   # the Switch 2 kit: the tests that change one kit change this one
        self.root = str(t / "root")
        for rel, data in (("README.md", b"# ff7-recomp-nx\n"), ("LICENSE", b"GPL-3\n"),
                          ("tools/release/THIRD-PARTY-NOTICES.md", b"# Third-party notices\n"),
                          ("tools/release/licenses/package/python/LICENSE", b"PSF\n")):
            write(os.path.join(self.root, *rel.split("/")), data)

    def plist(self, **changes):
        """The app's Info.plist, as the spec makes it but for changes."""
        keys = {"CFBundleExecutable": "ff7-recomp-nx", "CFBundleShortVersionString": self.version,
                "LSBackgroundOnly": False, **changes}
        return write(os.path.join(self.dist, "Contents", "Info.plist"), plistlib.dumps(keys))

    def _args(self, kw):
        a = dict(dist=self.dist, llvm=self.llvm, kits=self.kits, version=self.version)
        a.update(kw)
        return a["dist"], a["llvm"], a["kits"], a["version"]

    def assemble(self, env=ENV, out=None, **kw):
        return mp.assemble_app(*self._args(kw), out or str(self.tmp / "signed"), root=self.root, env=env)

    def make(self, env=ENV, **kw):
        if self.os_name == "macos-arm64":
            return mp.zip_app(self.sign(self.assemble(env, **kw)), kw.get("version", self.version), self.out, env=env)
        return mp.make_package(self.os_name, *self._args(kw), self.out, root=self.root, env=env)

    @staticmethod
    def sign(app):
        write(os.path.join(app, "Contents", "_CodeSignature", "CodeResources"), b"seal")
        return app

    def nothing_written(self):
        return not any(os.path.exists(d) and os.listdir(d) for d in (self.out, str(self.tmp / "signed")))

    def top(self):
        return "ff7-recomp-nx.app" if self.os_name == "macos-arm64" else f"ff7-recomp-nx-{self.version}-{self.os_name}"

    def inner(self):
        """The folder of everything but the programs (on macOS) or the window's (elsewhere)."""
        return self.top() + ("/Contents/Resources" if self.os_name == "macos-arm64" else "/files")

    def loads(self):
        """bundle's place in the package."""
        return self.top() + ("/Contents/Frameworks" if self.os_name == "macos-arm64" else "/files")

    def programs(self):
        """The two programs' places in the package."""
        if self.os_name == "macos-arm64":
            return [f"{self.top()}/Contents/MacOS/{n}" for n in ("ff7-recomp-nx", "ff7nx-builder")]
        exe = ".exe" if self.os_name == "windows-x64" else ""
        return [f"{self.top()}/ff7-recomp-nx{exe}", f"{self.top()}/files/ff7nx-builder{exe}"]


def modes(zpath):
    with zipfile.ZipFile(zpath) as z:
        return {i.filename: i.external_attr >> 16 for i in z.infolist()}


EVERY_OS = pytest.mark.parametrize("os_name", mp.OSES)


@EVERY_OS
def test_package_layout(os_name, tmp_path, capsys):
    p = Parts(tmp_path, os_name)
    zpath = p.make()
    assert os.path.basename(zpath) == f"ff7-recomp-nx-{V}-{os_name}.zip"
    assert os.listdir(p.out) == [os.path.basename(zpath)]   # no .tmp left
    top, inner, exe = p.top(), p.inner(), ".exe" if os_name == "windows-x64" else ""
    readme = f"{inner if os_name == 'macos-arm64' else top}/README.md"
    with zipfile.ZipFile(zpath) as z:
        names = z.namelist()
        for c, kit in zip(CONSOLES, p.kits):
            assert z.read(f"{inner}/kit/kit-{c}-{V}.zip") == open(kit, "rb").read()
        assert z.read(readme) == b"# ff7-recomp-nx\n"
        assert [z.read(n) for n in p.programs()] == [b"bootloader w", b"bootloader b"]
    assert len(names) == len(set(names)) and all(n.startswith(top + "/") for n in names), names
    # what a player sees first: the app and its readme beside one folder, on macOS the app alone
    beside = {n[len(top) + 1:].split("/")[0] for n in names} - {""}
    assert beside == ({"Contents"} if os_name == "macos-arm64" else {f"ff7-recomp-nx{exe}", "README.md", "files"})
    for want in (f"{p.loads()}/capstone/lib/{mp.CAPSTONE_LIB[os_name]}",
                 f"{p.loads()}/PySide6/plugins/platforms/{mp.PLATFORM_PLUGIN[os_name]}", *(f"{inner}/{n}" for n in (
                     "base_library.zip", "certifi/cacert.pem", f"llvm/bin/clang{exe}", f"llvm/bin/ld.lld{exe}",
                     "llvm/lib/clang/23/include/stddef.h", "llvm/LICENSE.TXT", "LICENSE", "THIRD-PARTY-NOTICES.md",
                     "licenses/python/LICENSE"))):
        assert want in names, want
    m = modes(zpath)
    assert {m[n] for n in (*p.programs(), f"{inner}/llvm/bin/clang{exe}")} == {stat.S_IFREG | 0o755}
    assert m[readme] == stat.S_IFREG | 0o644 and stat.S_ISDIR(m[f"{inner}/llvm/"])
    # the same parts give the same zip
    with zipfile.ZipFile(zpath) as z:   # deflated, but the zips (compressed already) stored
        kinds = {i.filename: i.compress_type for i in z.infolist() if not i.is_dir()}
    for n in (f"kit/kit-switch1-{V}.zip", f"kit/kit-switch2-{V}.zip", "base_library.zip"):
        assert kinds.pop(f"{inner}/{n}") == zipfile.ZIP_STORED
    assert set(kinds.values()) == {zipfile.ZIP_DEFLATED}, kinds
    again = open(zpath, "rb").read()
    os.remove(zpath)
    assert open(p.make(), "rb").read() == again


@EVERY_OS
def test_programs_are_executable_whatever_the_packer_says(os_name, tmp_path):
    """A Windows disk keeps no such permission."""
    p = Parts(tmp_path, os_name)
    for base in (p.dist, p.llvm):
        for dp, _, fs in os.walk(base):
            for f in fs:
                os.chmod(os.path.join(dp, f), 0o644)
    exe = ".exe" if os_name == "windows-x64" else ""
    m = modes(p.make())
    runs = {*p.programs(), f"{p.inner()}/llvm/bin/clang{exe}", f"{p.inner()}/llvm/bin/ld.lld{exe}"}
    assert {n for n in m if stat.S_ISREG(m[n]) and m[n] & 0o111} == runs


def test_package_leaves_out_what_is_not_its_own(tmp_path, capsys):
    p = Parts(tmp_path)
    write(os.path.join(p.dist, "ff7-recomp-nx", "out", "ff7.nro"))   # a trial run's, beside the window
    with zipfile.ZipFile(p.make()) as z:
        assert not [n for n in z.namelist() if "/out/" in n]
    assert "also holds out: left out" in capsys.readouterr().out


@EVERY_OS
def test_package_refuses_two_files_of_one_name(os_name, tmp_path):
    """A trial run's kit put where the package's goes: one would hide the other. Windows and macOS see no difference
    between small and capital letters."""
    p = Parts(tmp_path, os_name)
    inside = p.bundle if os_name != "macos-arm64" else os.path.join(p.dist, "Contents", "Resources")
    write(os.path.join(inside, "KIT", f"kit-switch1-{V}.zip"))
    with pytest.raises(mp.PackageError, match=f"comes twice.*kit-switch1-{re.escape(V)}"):
        p.make()
    assert p.nothing_written()


@EVERY_OS
@pytest.mark.parametrize("part", ["window", "builder", "bundle", "capstone", "platform plugin", "cacert.pem", "clang",
                                  "ld.lld", "LICENSE.TXT", "kit", "README.md", "LICENSE", "notices", "licenses"])
def test_package_refuses_missing_part(part, os_name, tmp_path):
    p = Parts(tmp_path, os_name)
    exe = ".exe" if os_name == "windows-x64" else ""
    pem = next(os.path.join(dp, "cacert.pem") for dp, _, fs in os.walk(p.dist) if "cacert.pem" in fs)
    path, why = {
        "window": (p.window, "the window"),
        "builder": (p.builder, "the builder"),
        "bundle": (p.bundle, os.path.basename(p.bundle)),
        "capstone": (os.path.join(p.bundle, "capstone"), mp.CAPSTONE_LIB[os_name]),
        "platform plugin": (os.path.join(p.bundle, "PySide6"), mp.PLATFORM_PLUGIN[os_name]),
        "cacert.pem": (pem, "cacert.pem"),
        "clang": (os.path.join(p.llvm, "bin", "clang" + exe), "clang"),
        "ld.lld": (os.path.join(p.llvm, "bin", "ld.lld" + exe), "ld.lld"),
        "LICENSE.TXT": (os.path.join(p.llvm, "LICENSE.TXT"), "LICENSE.TXT"),
        "kit": (p.kits[0], "--kit's zip"),
        "README.md": (os.path.join(p.root, "README.md"), "README.md"),
        "LICENSE": (os.path.join(p.root, "LICENSE"), "LICENSE"),
        "notices": (os.path.join(p.root, "tools", "release", "THIRD-PARTY-NOTICES.md"), "THIRD-PARTY-NOTICES.md"),
        "licenses": (os.path.join(p.root, "tools", "release", "licenses", "package"), "licence texts"),
    }[part]
    (shutil.rmtree if os.path.isdir(path) else os.remove)(path)
    with pytest.raises(mp.PackageError) as e:
        p.make()
    assert "missing" in str(e.value) and why in str(e.value), e.value
    assert p.nothing_written()


# ---- macOS: the app is assembled, signed by someone else, then packed ----

def mac(tmp_path, **kw):
    return Parts(tmp_path, "macos-arm64", **kw)


def test_the_app_is_assembled_whole(tmp_path):
    p = mac(tmp_path)
    app = p.assemble()
    assert app == str(tmp_path / "signed" / "ff7-recomp-nx.app")
    assert os.listdir(tmp_path / "signed") == ["ff7-recomp-nx.app"]
    assert sorted(os.listdir(os.path.join(app, "Contents", "Resources"))) == [
        "LICENSE", "README.md", "THIRD-PARTY-NOTICES.md", "base_library.zip", "certifi", "kit", "licenses", "llvm"]
    assert not os.path.exists(os.path.join(p.dist, "Contents", "Resources", "llvm"))   # --dist is only read
    write(os.path.join(app, "Contents", "left.txt"))
    assert p.assemble() == app and not os.path.exists(os.path.join(app, "Contents", "left.txt"))   # made anew
    with pytest.raises(mp.PackageError, match="--out"):   # it would replace what it reads
        p.assemble(out=os.path.dirname(p.dist))
    assert os.path.isfile(p.window)


def test_what_signing_adds_is_packed(tmp_path):
    """The seal, and the ticket that `stapler staple` puts into the app."""
    p = mac(tmp_path)
    app = p.sign(p.assemble())
    write(os.path.join(app, "Contents", "CodeResources"), b"ticket")
    with zipfile.ZipFile(mp.zip_app(app, V, p.out, env=ENV)) as z:
        assert z.read("ff7-recomp-nx.app/Contents/_CodeSignature/CodeResources") == b"seal"
        assert z.read("ff7-recomp-nx.app/Contents/CodeResources") == b"ticket"


def test_an_app_that_was_not_signed_is_not_packed(tmp_path):
    """PyInstaller's seal, which doesn't cover the whole app, must not pass for the one that is missing. What the
    libraries in it have of their own stays."""
    p = mac(tmp_path)
    write(os.path.join(p.bundle, "QtCore.framework", "Versions", "A", "_CodeSignature", "CodeResources"), b"Qt's")
    app = p.assemble()
    contents = os.path.join(app, "Contents")
    assert not os.path.exists(os.path.join(contents, "_CodeSignature"))
    assert os.path.exists(os.path.join(contents, "Frameworks", "QtCore.framework", "Versions", "A", "_CodeSignature",
                                       "CodeResources"))
    with pytest.raises(mp.PackageError, match="is not signed"):
        mp.zip_app(app, V, p.out, env=ENV)
    assert not os.path.exists(p.out)
    mp.zip_app(p.sign(app), V, p.out, env=ENV)


def test_zip_app_refuses_names_that_differ_only_in_case(tmp_path, monkeypatch):
    """A disk that tells them apart can hold both; most Macs' can't, nor can the one these tests may run on."""
    p = mac(tmp_path)
    app = p.sign(p.assemble())
    walk = mp._walk

    def with_a_second(base, arc_base, os_name, entries):
        walk(base, arc_base, os_name, entries)
        entries.append((f"{arc_base}/Contents/Resources/license", os.path.join(app, "Contents", "Info.plist"), "file"))

    monkeypatch.setattr(mp, "_walk", with_a_second)
    with pytest.raises(mp.PackageError, match="LICENSE comes twice"):
        mp.zip_app(app, V, p.out, env=ENV)


def test_linux_brings_the_library_that_qt_needs_for_x11(tmp_path):
    """Ubuntu's desktop doesn't have it: without it no window opens there. PyInstaller takes it from the machine that
    freezes, and says nothing when that has none."""
    p = Parts(tmp_path)
    os.remove(os.path.join(p.bundle, "libxcb-cursor.so.0"))
    with pytest.raises(mp.PackageError, match=r"missing libxcb-cursor\.so\.0"):
        p.make()
    assert p.nothing_written()


@pytest.mark.parametrize("gone,why", [
    ("MacOS/ff7-recomp-nx", "the window"), ("MacOS/ff7nx-builder", "the builder"), ("Info.plist", "Info.plist"),
    ("Resources/llvm/bin/clang", "clang"), ("Resources/llvm/bin/ld.lld", "ld.lld"),
    (f"Resources/kit/kit-switch1-{V}.zip", f"kit-switch1-{V}.zip"), ("Resources/kit", f"kit-switch2-{V}.zip"),
    ("Resources/README.md", "README.md"), ("Resources/LICENSE", "LICENSE"),
    ("Resources/THIRD-PARTY-NOTICES.md", "THIRD-PARTY-NOTICES.md"), ("Resources/licenses", "licence texts"),
    ("Frameworks/capstone", "libcapstone.dylib"), ("Frameworks/PySide6", "libqcocoa.dylib")])
def test_an_app_that_is_not_whole_is_not_packed(gone, why, tmp_path):
    p = mac(tmp_path)
    app = p.sign(p.assemble())
    path = os.path.join(app, "Contents", *gone.split("/"))
    (shutil.rmtree if os.path.isdir(path) else os.remove)(path)
    with pytest.raises(mp.PackageError) as e:
        mp.zip_app(app, V, p.out, env=ENV)
    assert "missing" in str(e.value) and why in str(e.value), e.value
    assert not os.path.exists(p.out)


def test_zip_app_refuses_what_was_changed_after(tmp_path):
    """The app is signed, and more, between the two steps: every refusal holds for the second as well."""
    p = mac(tmp_path)
    app = p.sign(p.assemble())
    with pytest.raises(mp.PackageError, match=rf"VERSION is {re.escape(V)}, not 0\.2\.0|is not kit-switch1-0\.2\.0"):
        mp.zip_app(app, "0.2.0", p.out, env=ENV)
    with pytest.raises(mp.PackageError, match="not a version"):
        mp.zip_app(app, "../x", p.out, env=ENV)
    write(os.path.join(app, "Contents", "Resources", "ff7nx", "x.txt"), b"/home/packer/x")
    with pytest.raises(mp.PackageError) as e:
        mp.zip_app(app, V, p.out, env=ENV)
    assert str(e.value) == ("REFUSED ff7-recomp-nx.app/Contents/Resources/ff7nx/x.txt: holds /home/packer (this "
                            "machine's home folder)")
    with pytest.raises(mp.PackageError, match="missing"):
        mp.zip_app(p.dist, V, p.out, env=ENV)   # PyInstaller's, not assembled
    assert not os.path.exists(p.out)


@pytest.mark.parametrize("changes,why", [
    ({"CFBundleShortVersionString": "0.0.9"}, r"Info\.plist's version is 0\.0\.9, not 0\.1\.0-rc1"),
    ({"CFBundleExecutable": "ff7nx-builder"}, "starts ff7nx-builder, not ff7-recomp-nx"),
    ({"LSBackgroundOnly": True}, "LSBackgroundOnly"),
    ({"NSHumanReadableCopyright": "/home/packer"}, r"REFUSED ff7-recomp-nx\.app/Contents/Info\.plist: holds /home")])
def test_info_plist(changes, why, tmp_path):
    p = mac(tmp_path)
    p.plist(**changes)
    with pytest.raises(mp.PackageError, match=why):
        p.make()
    assert p.nothing_written()


def test_an_unreadable_info_plist(tmp_path):
    p = mac(tmp_path)
    write(os.path.join(p.dist, "Contents", "Info.plist"), b"<plist>")
    with pytest.raises(mp.PackageError, match="Info.plist cannot be read"):
        p.make()


def test_macos_has_no_one_step_package(tmp_path):
    p = mac(tmp_path)
    with pytest.raises(mp.PackageError, match="--assemble"):
        mp.make_package("macos-arm64", p.dist, p.llvm, p.kits, V, p.out, root=p.root, env=ENV)


def test_package_carries_both_kits(tmp_path):
    p = Parts(tmp_path)
    with zipfile.ZipFile(p.make()) as z:
        kits = sorted(n for n in z.namelist() if n.startswith(f"{p.inner()}/kit/") and n.endswith(".zip"))
    assert kits == [f"{p.inner()}/kit/kit-switch1-{V}.zip", f"{p.inner()}/kit/kit-switch2-{V}.zip"]
    # the order the kits are given in does not matter
    # (each file closed before the next make: it writes the same name, and Windows replaces no open file)
    zips = []
    for kits in (p.kits[::-1], p.kits):
        with open(p.make(kits=kits), "rb") as f:
            zips.append(f.read())
    assert zips[0] == zips[1]


def test_package_refuses_one_kit(tmp_path):
    p = Parts(tmp_path)
    with pytest.raises(mp.PackageError, match=r"--kit: kit-switch1-0\.1\.0-rc1\.zip is missing"):
        p.make(kits=[p.kits[1]])
    with pytest.raises(mp.PackageError, match=r"--kit: kit-switch2-0\.1\.0-rc1\.zip is missing"):
        p.make(kits=[p.kits[0]])
    with pytest.raises(mp.PackageError) as e:
        p.make(kits=[])
    assert [l.split(":")[1].strip() for l in str(e.value).splitlines()] == [
        f"kit-switch1-{V}.zip is missing", f"kit-switch2-{V}.zip is missing"]
    assert p.nothing_written()


def test_package_refuses_two_of_one_console(tmp_path):
    p = Parts(tmp_path)
    dup = write(tmp_path / "k2" / f"kit-switch2-{V}.zip", open(p.kits[1], "rb").read())
    with pytest.raises(mp.PackageError) as e:
        p.make(kits=[p.kits[1], dup])
    lines = str(e.value).splitlines()
    assert any(re.match(rf"--kit: kit-switch2-{re.escape(V)}\.zip is given more than once", l) for l in lines), lines
    assert any("kit-switch1-" in l and "missing" in l for l in lines), lines
    # a third kit is refused too, with the extra one named
    third = write(tmp_path / "k3" / f"kit-switch1-{V}.zip", open(p.kits[0], "rb").read())
    with pytest.raises(mp.PackageError, match=r"--kit: kit-switch1-0\.1\.0-rc1\.zip is given more than once"):
        p.make(kits=p.kits + [third])
    other = write(tmp_path / "k4" / "extra.zip", b"x")
    with pytest.raises(mp.PackageError, match=r"--kit extra\.zip is not kit-switch1-"):
        p.make(kits=p.kits + [other])
    assert p.nothing_written()


@pytest.mark.parametrize("which", [0, 1])
def test_package_refuses_another_versions_kit(which, tmp_path):
    p = Parts(tmp_path)
    c = CONSOLES[which]
    keep = p.kits[1 - which]
    other = write(tmp_path / "k2" / f"kit-{c}-{V}.zip", zip_bytes({"VERSION": "0.0.0-gabc1234\n"}))
    kits = [other, keep] if which == 0 else [keep, other]
    with pytest.raises(mp.PackageError, match=r"its VERSION is 0\.0\.0-gabc1234, not 0\.1\.0-rc1"):
        p.make(kits=kits)
    renamed = write(tmp_path / "k3" / f"kit-{c}-0.0.9.zip", open(p.kits[which], "rb").read())
    kits = [renamed, keep] if which == 0 else [keep, renamed]
    with pytest.raises(mp.PackageError, match=rf"--kit kit-{c}-0\.0\.9\.zip is not kit-switch1-0\.1\.0-rc1\.zip or "
                                              rf"kit-switch2-0\.1\.0-rc1\.zip"):
        p.make(kits=kits)
    with pytest.raises(mp.PackageError, match="not a version"):
        p.make(version="../x")


def test_package_refuses_a_kit_of_the_other_console(tmp_path):
    """A switch2 kit renamed kit-switch1-V.zip is refused; a kit with no CONSOLE file is a switch2 kit (P11)."""
    p = Parts(tmp_path)
    renamed = write(tmp_path / "k2" / f"kit-switch1-{V}.zip", open(p.kits[1], "rb").read())
    with pytest.raises(mp.PackageError, match=rf"{re.escape(renamed)}: its CONSOLE is switch2, not switch1"):
        p.make(kits=[renamed, p.kits[1]])
    old = write(tmp_path / "k3" / f"kit-switch2-{V}.zip", zip_bytes({"VERSION": f"{V}\n"}))
    bare1 = write(tmp_path / "k4" / f"kit-switch1-{V}.zip", zip_bytes({"VERSION": f"{V}\n"}))
    with pytest.raises(mp.PackageError, match="its CONSOLE is switch2, not switch1"):
        p.make(kits=[bare1, p.kits[1]])
    assert p.nothing_written()
    assert os.path.isfile(p.make(kits=[p.kits[0], old]))   # no CONSOLE file: a switch2 kit, as named


@EVERY_OS
def test_package_refuses_home_path(os_name, tmp_path):
    p = Parts(tmp_path, os_name)
    pyc = write(os.path.join(p.bundle, "ff7nx", "build.pyc"), b"\0\0/home/packer/repo/builder/x.py\0")
    with pytest.raises(mp.PackageError) as e:
        p.make()
    assert str(e.value) == f"REFUSED {p.loads()}/ff7nx/build.pyc: holds /home/packer (this machine's home folder)"
    assert p.nothing_written()
    os.remove(pyc)
    # /Volumes/ whoever packs; UTF-16LE (Windows binaries' strings); inside the kit's members; in either program
    write(os.path.join(p.llvm, "lib", "clang", "23", "include", "x.h"), b"/* /Volumes/Store/build */")
    write(p.window, "\0/home/packer/AppData\0".encode("utf-16-le"), 0o755)
    write(p.builder, b"/home/packer", 0o755)
    write(p.kits[0], zip_bytes({"VERSION": f"{V}\n", "CONSOLE": "switch1\n",
                                 "link/runtime.o": b"..../home/packer/repo/src/a.c...."}))
    write(p.kits[1], zip_bytes({"VERSION": f"{V}\n", "CONSOLE": "switch2\n",
                                 "link/runtime.o": b"..../home/packer/repo/src/b.c...."}))
    with pytest.raises(mp.PackageError) as e:
        p.make()
    home = "holds /home/packer (this machine's home folder)"
    assert sorted(str(e.value).splitlines()) == sorted([
        *(f"REFUSED {n}: {home}" for n in p.programs()),
        f"REFUSED {p.inner()}/llvm/lib/clang/23/include/x.h: holds /Volumes/ (a macOS disk's path)",
        f"REFUSED {p.inner()}/kit/kit-switch1-{V}.zip (link/runtime.o): {home}",
        f"REFUSED {p.inner()}/kit/kit-switch2-{V}.zip (link/runtime.o): {home}"])


def pyinstaller_exe(*blobs):
    """A stand-in PyInstaller executable: a bootloader, each blob zlib-compressed (as its PYZ holds the modules), and
    the CArchive cookie."""
    return b"bootloader\0" + b"".join(zlib.compress(b) + b"\0pad" for b in blobs) + mp.PYI_COOKIE + bytes(80)


def test_package_refuses_a_path_in_a_compressed_module(tmp_path):
    """The frozen _sysconfigdata holds the build Python's install path, zlib-compressed in the app executable: not in
    its bytes, so the scan inflates the executable's zlib streams."""
    p = Parts(tmp_path)
    sysconfigdata = b"build_time_vars = {'BINDIR': '/home/packer/.local/share/uv/python/cpython-3.12/bin'}"
    exe = pyinstaller_exe(b"import os\n" * 50, sysconfigdata)
    assert b"/home/packer" not in exe
    write(p.builder, exe, 0o755)
    with pytest.raises(mp.PackageError) as e:
        p.make()
    assert str(e.value) == (f"REFUSED {p.inner()}/ff7nx-builder (a compressed module, zlib stream 1): holds /home/packer "
                            "(this machine's home folder)")
    write(p.builder, b"bootloader", 0o755)
    write(p.window, pyinstaller_exe(b"import os\n" * 50, b"/Volumes/x"), 0o755)
    with pytest.raises(mp.PackageError, match=r"zlib stream 1\): holds /Volumes/"):
        p.make()


def test_zlib_streams_finds_each_and_skips_lookalikes():
    blobs = [b"first " * 100, b"second", b"x" * 70000]   # the last one longer than a feed
    data = b"\x78\x9c not a stream \x78\xda" + pyinstaller_exe(*blobs) + b"\x78\x01"
    assert list(mp.zlib_streams(data)) == blobs


def test_builder_modules_pass_the_deep_scan(tmp_path):
    """The builder's own modules, as the app carries them (source text and compiled code, zlib-compressed), hold
    neither /Volumes/ nor a home folder: player text names no disk path."""
    import marshal
    base = os.path.join(ROOT, "builder")
    blobs = []
    for dp, _, fs in os.walk(base):
        for f in sorted(fs):
            if f.endswith(".py"):
                src = open(os.path.join(dp, f), "rb").read()
                rel = os.path.relpath(os.path.join(dp, f), base).replace(os.sep, "/")
                blobs += [src, marshal.dumps(compile(src, rel, "exec"))]
    assert len(blobs) > 20
    needs, _ = mp.needles({"HOME": "/home/packer"})
    path = write(tmp_path / "ff7nx-builder", pyinstaller_exe(*blobs))
    assert len(list(mp.zlib_streams(open(path, "rb").read()))) == len(blobs)
    assert mp.scan_file(path, needs) == []


def test_package_home_path_windows_spellings(tmp_path):
    """A Windows packer's home, %USERPROFILE%: either separator, any case, UTF-8 or UTF-16LE."""
    env = {"USERPROFILE": r"C:\Users\Packer"}
    for data in (b"c:/users/packer/AppData", r"C:\USERS\PACKER\x".encode("utf-16-le")):
        p = Parts(tmp_path / str(len(data)), "windows-x64")
        write(os.path.join(p.bundle, "python312.dll"), b"\0" + data + b"\0")
        with pytest.raises(mp.PackageError, match=r"files/python312\.dll: holds C:\\Users\\Packer"):
            p.make(env=env)


def test_package_accepts_third_party_build_paths(tmp_path):
    """R20: devkitPro's maintainer paths in the kit's runtime.o (newlib's __FILE__), and LLVM's and Python's own
    build-machine paths, are third-party: only this machine's home and /Volumes/ are refused."""
    p = Parts(tmp_path)
    write(p.kits[0], zip_bytes({"VERSION": f"{V}\n", "CONSOLE": "switch1\n",
                            "link/runtime.o": b"/home/maintainer/pacman-packages/newlib/src/libc/stdio/vfprintf.c"}))
    write(os.path.join(p.llvm, "bin", "clang"), b"/Users/runner/work/llvm-project/llvm-project/clang/lib", 0o755)
    write(os.path.join(p.bundle, "libpython3.12.dylib"), b"/Users/builder/python/Modules/main.c")
    assert os.path.isfile(p.make())


def test_package_on_a_github_runner(tmp_path, capsys):
    """The runner's home (/Users/runner) is what LLVM's macOS release holds: not looked for there; /Volumes/ is."""
    p = Parts(tmp_path)
    env = {"HOME": "/Users/runner", "GITHUB_ACTIONS": "true", "RUNNER_ENVIRONMENT": "github-hosted"}
    write(os.path.join(p.llvm, "bin", "clang"), b"/Users/runner/work/llvm-project/llvm-project/polly/isl.c", 0o755)
    assert os.path.isfile(p.make(env=env))
    out = capsys.readouterr().out
    assert "is a GitHub runner's" in out and "no file may hold /Volumes/ (UTF-8 or UTF-16LE)" in out
    with pytest.raises(mp.PackageError, match="REFUSED .*holds /Users/runner"):   # off the runner: refused
        p.make(env={"HOME": "/Users/runner"})
    # a self-hosted runner is someone's machine: its home is looked for, whatever the user is called
    with pytest.raises(mp.PackageError, match="REFUSED .*holds /Users/runner"):
        p.make(env=dict(env, RUNNER_ENVIRONMENT="self-hosted"))
    with pytest.raises(mp.PackageError, match="REFUSED .*holds /Users/runner"):
        p.make(env={k: v for k, v in env.items() if k != "RUNNER_ENVIRONMENT"})
    write(os.path.join(p.bundle, "x.pyc"), b"/Volumes/Store/x")
    with pytest.raises(mp.PackageError, match="holds /Volumes/"):
        p.make(env=env)


# ---- symlinks: LLVM's clang and ld.lld on macOS and Linux ----

@needs_symlinks
@pytest.mark.parametrize("os_name", ["macos-arm64", "linux-x64"])
def test_package_keeps_symlinks(os_name, tmp_path):
    p = Parts(tmp_path, os_name, links=True)
    zpath = p.make()
    top = p.inner()
    m = modes(zpath)
    assert stat.S_ISLNK(m[f"{top}/llvm/bin/ld.lld"]) and stat.S_ISLNK(m[f"{top}/llvm/bin/clang"])
    with zipfile.ZipFile(zpath) as z:
        assert z.read(f"{top}/llvm/bin/ld.lld") == b"lld"   # a symlink's data is its target
        assert z.getinfo(f"{top}/llvm/bin/ld.lld").compress_type == zipfile.ZIP_STORED
        assert z.read(f"{top}/llvm/bin/clang") == b"clang-23"
    if os_name == "macos-arm64":
        lld = tmp_path / "signed" / top / "llvm" / "bin" / "ld.lld"
        assert os.readlink(lld) == "lld" and os.access(lld, os.X_OK)
        assert stat.S_ISLNK(m[f"{p.loads()}/certifi"]) and f"{p.loads()}/certifi/cacert.pem" not in m
    # a player's unzip restores them: ditto (Archive Utility's engine) and Info-ZIP's unzip, where this machine has
    # them; ld.lld keeps its name (lld picks its flavour from argv[0])
    tools = [(t, cmd) for t, cmd in (("ditto", ["ditto", "-x", "-k", zpath]), ("unzip", ["unzip", "-q", zpath, "-d"]))
             if shutil.which(t)]
    if not tools:
        pytest.skip("neither ditto nor unzip here")
    for t, cmd in tools:
        dest = str(tmp_path / f"unzipped-{t}")
        subprocess.run(cmd + [dest], check=True)
        lld = os.path.join(dest, top, "llvm", "bin", "ld.lld")
        assert os.path.islink(lld) and os.readlink(lld) == "lld", t
        assert open(lld, "rb").read() == b"lld binary" and os.access(lld, os.X_OK), t
        assert zipfile.is_zipfile(os.path.join(dest, p.loads(), "base_library.zip")), t


@needs_symlinks
def test_windows_package_stores_link_targets(tmp_path):
    """Explorer's unzip makes no symlinks: the Windows package stores the target's bytes under the link's name."""
    p = Parts(tmp_path, "windows-x64", links=True)
    zpath = p.make()
    top = p.inner()
    m = modes(zpath)
    assert m[f"{top}/llvm/bin/ld.lld.exe"] == stat.S_IFREG | 0o755
    with zipfile.ZipFile(zpath) as z:
        assert z.read(f"{top}/llvm/bin/ld.lld.exe") == b"lld binary"
    assert not [n for n, mode in m.items() if stat.S_ISLNK(mode)]


@needs_symlinks
@pytest.mark.parametrize("target", ["/usr/bin/true", "../../outside", "gone"])
def test_package_refuses_a_stray_symlink(target, tmp_path):
    p = Parts(tmp_path)
    write(tmp_path / "outside", b"not the package's")
    os.symlink(target, os.path.join(p.llvm, "bin", "extra"))
    with pytest.raises(mp.PackageError, match=r"bin[/\\]extra links to "):
        p.make()


@needs_symlinks
def test_an_app_with_a_link_out_of_it_is_refused(tmp_path):
    """Also one that ends in the app's neighbour: a player has only the app."""
    p = mac(tmp_path)
    write(tmp_path / "dist" / "neighbour")
    os.symlink("../../../neighbour", os.path.join(p.bundle, "extra"))
    with pytest.raises(mp.PackageError, match=r"Frameworks/extra links to "):
        p.make()
    os.remove(os.path.join(p.bundle, "extra"))
    app = p.sign(p.assemble())
    write(tmp_path / "signed" / "neighbour")
    os.symlink("../../../neighbour", os.path.join(app, "Contents", "Frameworks", "extra"))
    with pytest.raises(mp.PackageError, match=r"Frameworks/extra links to "):
        mp.zip_app(app, V, p.out, env=ENV)


def test_cli(tmp_path, capsys):
    assert mp.main([]) == 64
    p = Parts(tmp_path)
    os.remove(p.kits[0])
    argv = ["--os", p.os_name, "--dist", p.dist, "--llvm", p.llvm, "--kit", p.kits[0], "--kit", p.kits[1],
            "--version", V, "--out", p.out]
    assert mp.main(argv) == 1
    assert "make_package: missing --kit's zip: " in capsys.readouterr().err
    write(p.kits[0], zip_bytes({"VERSION": f"{V}\n", "CONSOLE": "switch1\n"}))
    assert mp.main(argv) == 0   # both --kit given: made
    assert mp.main(argv[:argv.index("--kit")] + argv[argv.index("--kit") + 2:]) == 1   # one --kit: refused
    assert "make_package: --kit: kit-switch1-" in capsys.readouterr().err


def test_cli_macos(tmp_path, capsys):
    p = mac(tmp_path)
    out = str(tmp_path / "signed")
    rest = ["--dist", p.dist, "--llvm", p.llvm, "--kit", p.kits[0], "--kit", p.kits[1], "--version", V, "--out", out]
    assert mp.main(["--os", "macos-arm64", "--assemble"] + rest) == 0 and mp.main(["--assemble"] + rest) == 0
    app = p.sign(os.path.join(out, "ff7-recomp-nx.app"))
    assert mp.main(["--zip-app", app, "--version", V, "--out", p.out]) == 0
    assert os.listdir(p.out) == [f"ff7-recomp-nx-{V}-macos-arm64.zip"]
    capsys.readouterr()
    for argv, why in ((["--os", "macos-arm64"] + rest, "two steps"),
                      (["--os", "linux-x64", "--assemble"] + rest, "--assemble is macOS's"),
                      (["--zip-app", app, "--out", p.out], "required: --version"),
                      (["--zip-app", app] + rest, "takes only"),
                      (["--assemble", "--version", V, "--out", out], "required: --dist"), (rest, "--os is required")):
        assert mp.main(argv) == 64, argv
        assert why in capsys.readouterr().err, argv


# ---- the notices ----

def notices():
    with open(os.path.join(ROOT, "tools", "release", "THIRD-PARTY-NOTICES.md"), encoding="utf-8") as f:
        return f.read()


# the licence folders devkitPro ships whole (KIT_LICENSES' "dkp:" folders), with the files they hold today
DKP_FOLDERS = {"libounce/licenses": ("libnx-ISC.txt", "libounce-ISC.txt", "mimalloc-MIT.txt"),
               "portlibs/switch2/share/licenses/ouncevk": ("README.md", "mesa-license.rst", "zlib-license.txt")}


def kit_license_lists():
    """{console: its kit's licence list} (make_kit.KIT_CONSOLES: S1b Task 6)."""
    return {c: kc.licences for c, kc in sorted(make_kit.KIT_CONSOLES.items())}


def fake_license_sources(tmp_path):
    """A fake devkitPro and repo root holding every licence source of both consoles' kits."""
    dkp, root = tmp_path / "dkp", tmp_path / "root"
    for _, src in sorted({e for lst in kit_license_lists().values() for e in lst}):
        if src.startswith(make_kit.DKP_PREFIX):
            rel = src[len(make_kit.DKP_PREFIX):]
            for f in DKP_FOLDERS.get(rel, ("",)):
                write(os.path.join(str(dkp), *rel.split("/"), *([f] if f else [])), f"{rel} {f}\n".encode())
        else:
            write(os.path.join(str(root), *src.split("/")), f"{src}\n".encode())
    return str(dkp), str(root)


def test_notices_list_every_kit_license(tmp_path):
    """Every file in each console's fake kit licenses/ (make_kit's own copy) is named in the notices; every kit licence
    the notices name is one a kit carries (none stale)."""
    dkp, root = fake_license_sources(tmp_path)
    text = notices()
    every = set()
    for console, licences in kit_license_lists().items():
        kit_licenses = tmp_path / console / "licenses"
        copied = make_kit._copy_licenses(dkp, str(kit_licenses), root, licences)
        on_disk = sorted(os.path.relpath(os.path.join(dp, f), str(kit_licenses)).replace(os.sep, "/")
                         for dp, _, fs in os.walk(str(kit_licenses)) for f in fs)
        assert sorted(copied) == on_disk and len(on_disk) == len(set(on_disk)), console
        for rel in on_disk:
            assert f"`licenses/{rel}`" in text, (console, rel)
        every |= set(on_disk)
    assert {"libnx/LICENSE.md", "mesa/license.html", "libdrm/COPYING", "deko3d/LICENSE",
            "nanovg-deko3d/LICENSE"} <= every   # Switch 1's own (P12: the deko3d sample framework's too)
    package = package_licenses()
    named = set(re.findall(r"`licenses/([^`]+)`", text))
    assert named == every | set(package), sorted(named ^ (every | set(package)))


def test_notices_split_the_kit_per_console():
    """The engine kit's section: what both kits carry, then each console's own; FFmpeg's relinking steps per console
    (ledger M6)."""
    text = notices()
    common, s2, s1 = (text.index(h) for h in ("## The engine kit", "## The Switch 2 kit only", "## The Switch 1 kit only"))
    assert common < s2 < s1
    for name in ("### libounce", "### libvulkan (OunceVK", "### SDL3", "nanovg_vulkan"):
        assert s2 < text.index(name) < s1, name
    for name in ("### libnx", "### Mesa", "### libdrm_nouveau", "### deko3d"):
        assert s1 < text.index(name), name
    for step in ("bash tools/build_ffmpeg_nx.sh --switch1", "bash tools/build_ffmpeg_nx.sh --switch2",
                 "bash tools/nx/build_kit.sh --console switch1", "bash tools/nx/build_kit.sh --console switch2"):
        assert step in text, step
    assert "kit-switch1-<version>.zip" in text and "kit-switch2-<version>.zip" in text


def package_licenses():
    base = os.path.join(ROOT, "tools", "release", "licenses", "package")
    return sorted(os.path.relpath(os.path.join(dp, f), base).replace(os.sep, "/")
                  for dp, _, fs in os.walk(base) for f in fs)


def test_notices_list_every_package_license():
    text = notices()
    assert package_licenses()
    for rel in package_licenses():
        assert f"package `licenses/{rel}`" in text or f"`licenses/{rel}`" in text, rel


def test_kit_refuses_a_missing_license(tmp_path):
    dkp, root = fake_license_sources(tmp_path)
    os.remove(os.path.join(root, "external", "FFNx", "COPYING.TXT"))
    with pytest.raises(make_kit.KitError, match=r"licence texts missing: .*COPYING\.TXT"):
        make_kit._copy_licenses(dkp, str(tmp_path / "licenses"), root)
