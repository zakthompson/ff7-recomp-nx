import hashlib
import os
import stat

import pytest

from ff7nx.toolchain import Toolchain, ToolchainError, compare, find_toolchain


def fake_dkp(tmp_path, version="15.2.0"):
    dkp = tmp_path / "dkp"
    a64 = dkp / "devkitA64" / "bin"
    tools = dkp / "tools" / "bin"
    a64.mkdir(parents=True)
    tools.mkdir(parents=True)
    for n in ("gcc", "g++", "objcopy", "strip"):
        (a64 / f"aarch64-none-elf-{n}").write_text(f'#!/bin/sh\necho {version}\n')
        (a64 / f"aarch64-none-elf-{n}").chmod(0o755)
    for n in ("nacptool", "elf2nro"):
        (tools / n).write_text("#!/bin/sh\n")
        (tools / n).chmod(0o755)
    lib = dkp / "libounce" / "lib"
    lib.mkdir(parents=True)
    (lib / "libounce.a").write_bytes(b"ounce")
    return dkp


def kit_tc(dkp, gcc="15.2.0", content=b"ounce"):
    return {"gcc": gcc, "sha256": {"libounce/lib/libounce.a": hashlib.sha256(content).hexdigest()},
            "packages": ["devkitA64", "libounce"]}


def test_find_toolchain(tmp_path):
    dkp = fake_dkp(tmp_path)
    tc = find_toolchain({"DEVKITPRO": str(dkp)})
    assert tc.gcc_version == "15.2.0" and tc.devkitpro == str(dkp) and not tc.defaulted
    assert tc.gcc.endswith("aarch64-none-elf-gcc") and tc.elf2nro.endswith("elf2nro")


def test_missing_devkitpro_message(tmp_path):
    with pytest.raises(ToolchainError) as e:
        find_toolchain({"DEVKITPRO": str(tmp_path / "nope")})
    assert f"devkitPro was not found at {tmp_path / 'nope'}" in str(e.value)
    assert "dkp-pacman" in str(e.value)


def test_default_devkitpro_is_visible(monkeypatch, tmp_path):
    monkeypatch.setattr("ff7nx.toolchain.DEFAULT_DEVKITPRO", str(tmp_path / "absent"))
    with pytest.raises(ToolchainError, match="DEVKITPRO is not set, so .*absent was tried"):
        find_toolchain({})


def test_gcc_mismatch_refused(tmp_path):
    dkp = fake_dkp(tmp_path, "14.1.0")
    tc = find_toolchain({"DEVKITPRO": str(dkp)})
    with pytest.raises(ToolchainError) as e:
        compare(tc, kit_tc(dkp, gcc="15.2.0"), False)
    assert "14.1.0" in str(e.value) and "15.2.0" in str(e.value)


def test_gcc_mismatch_allowed_warns(tmp_path):
    dkp = fake_dkp(tmp_path, "14.1.0")
    tc = find_toolchain({"DEVKITPRO": str(dkp)})
    w = compare(tc, kit_tc(dkp, gcc="15.2.0"), True)
    assert len(w) == 1 and "14.1.0" in w[0] and "15.2.0" in w[0]


def test_lib_hash_mismatch_warns(tmp_path):
    dkp = fake_dkp(tmp_path)
    tc = find_toolchain({"DEVKITPRO": str(dkp)})
    assert compare(tc, kit_tc(dkp), False) == []
    w = compare(tc, kit_tc(dkp, content=b"other"), False)
    assert len(w) == 1 and "libounce/lib/libounce.a" in w[0]


def test_missing_lib_warns(tmp_path):
    dkp = fake_dkp(tmp_path)
    tc = find_toolchain({"DEVKITPRO": str(dkp)})
    kit = kit_tc(dkp)
    kit["sha256"]["portlibs/switch/lib/libz.a"] = "0" * 64
    w = compare(tc, kit, False)
    assert len(w) == 1 and "libz.a is missing" in w[0]


def test_gcc_not_runnable_refused(tmp_path):
    dkp = fake_dkp(tmp_path)
    (dkp / "devkitA64" / "bin" / "aarch64-none-elf-gcc").chmod(0o644)
    with pytest.raises(ToolchainError, match="aarch64-none-elf-gcc could not be run"):
        find_toolchain({"DEVKITPRO": str(dkp)})


def test_unreadable_lib_refused(tmp_path):
    dkp = fake_dkp(tmp_path)
    tc = find_toolchain({"DEVKITPRO": str(dkp)})
    lib = dkp / "libounce" / "lib" / "libounce.a"
    lib.chmod(0)
    try:
        with pytest.raises(ToolchainError, match="libounce.a could not be read"):
            compare(tc, kit_tc(dkp), False)
    finally:
        lib.chmod(0o644)
