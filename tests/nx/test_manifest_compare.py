"""tools/manifest_compare.py: two FFNx patch manifests compared as data (code writes in any order)."""
import json
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "manifest_compare.py")

# a made-up manifest in the shape src/ffnx_port/patch_recomp.cpp writes (no game bytes)
BASE = {
    "hooks": [
        {"kind": "replace_function", "site": "0x00401000", "target": "0x7F001000"},
        {"kind": "replace_call_function", "site": "0x00402000", "target": "0x7F001010"},
    ],
    "code_writes": [
        {"kind": "memcpy_code", "offset": "0x00410000", "bytes": "AABBCC"},
        {"kind": "patch_code_byte", "offset": "0x00420000", "bytes": "01"},
        {"kind": "memset_code", "offset": "0x00430000", "bytes": "9090"},
    ],
    "code_variants": [{"offset": "0x00440000", "bytes": "DEADBEEF"}],
    "data_writes": 3,
}


def run(tmp_path, a, b):
    pa, pb = tmp_path / "a.json", tmp_path / "b.json"
    pa.write_text(json.dumps(a))
    pb.write_text(json.dumps(b))
    return subprocess.run([sys.executable, "-I", TOOL, str(pa), str(pb)], capture_output=True, text=True)


def test_equal_reordered(tmp_path):
    other = json.loads(json.dumps(BASE))
    other["code_writes"].reverse()
    r = run(tmp_path, BASE, other)
    assert r.returncode == 0, r.stdout + r.stderr


def test_differs_on_bytes(tmp_path):
    other = json.loads(json.dumps(BASE))
    other["code_writes"][1]["bytes"] = "02"
    r = run(tmp_path, BASE, other)
    assert r.returncode == 1, r.stdout + r.stderr
    assert "0x00420000" in r.stdout


def test_host_shim_hook_target_masked(tmp_path):
    # a shim VA moves with every rebuild (FNV of kind|off@build id): outside .text it is not compared
    other = json.loads(json.dumps(BASE))
    other["hooks"][0]["target"] = "0x7F001020"
    r = run(tmp_path, BASE, other)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "2 host-shim hook targets masked" in r.stdout


def test_hook_target_in_text_still_compared(tmp_path):
    # a replace_call into FFNx-written x86 in .text: its target is exact
    a = json.loads(json.dumps(BASE))
    a["hooks"][1]["target"] = "0x00500000"
    b = json.loads(json.dumps(a))
    b["hooks"][1]["target"] = "0x00500010"
    r = run(tmp_path, a, b)
    assert r.returncode == 1
    assert "hooks" in r.stdout and "0x00402000" in r.stdout


def test_hook_site_and_kind_still_compared(tmp_path):
    other = json.loads(json.dumps(BASE))
    other["hooks"][0]["site"] = "0x00401004"
    assert run(tmp_path, BASE, other).returncode == 1
    other = json.loads(json.dumps(BASE))
    other["hooks"][0]["kind"] = "replace_call_function"
    assert run(tmp_path, BASE, other).returncode == 1


def test_exact_compares_host_shim_hook_target(tmp_path):
    pa, pb = tmp_path / "a.json", tmp_path / "b.json"
    other = json.loads(json.dumps(BASE))
    other["hooks"][0]["target"] = "0x7F001020"
    pa.write_text(json.dumps(BASE))
    pb.write_text(json.dumps(other))
    r = subprocess.run([sys.executable, "-I", TOOL, "--exact", str(pa), str(pb)], capture_output=True, text=True)
    assert r.returncode == 1
    assert "hooks" in r.stdout and "0x00401000" in r.stdout


def test_differs_on_data_writes(tmp_path):
    other = dict(BASE, data_writes=4)
    r = run(tmp_path, BASE, other)
    assert r.returncode == 1
    assert "data_writes" in r.stdout


def test_missing_write(tmp_path):
    other = json.loads(json.dumps(BASE))
    del other["code_writes"][2]
    r = run(tmp_path, BASE, other)
    assert r.returncode == 1
    assert "0x00430000" in r.stdout


def test_unreadable_file_is_exit_2(tmp_path):
    pa = tmp_path / "a.json"
    pa.write_text(json.dumps(BASE))
    r = subprocess.run([sys.executable, "-I", TOOL, str(pa), str(tmp_path / "missing.json")],
                       capture_output=True, text=True)
    assert r.returncode == 2


# a stepped site (patch_recomp.cpp step_fraction): the bytes written at it change every frame among its declared variants
STEPPED = dict(BASE, code_writes=BASE["code_writes"] + [{"kind": "patch_divide_code", "offset": "0x00450000", "bytes": "00"}],
               code_variants=BASE["code_variants"] + [{"offset": "0x00450000", "bytes": "00"},
                                                      {"offset": "0x00450000", "bytes": "01"}])


def with_write(m, offset, bytes_):
    other = json.loads(json.dumps(m))
    for w in other["code_writes"]:
        if w["offset"] == offset:
            w["bytes"] = bytes_
    return other


def test_stepped_site_variants_equal(tmp_path):
    r = run(tmp_path, STEPPED, with_write(STEPPED, "0x00450000", "01"))
    assert r.returncode == 0, r.stdout + r.stderr
    assert "1 at stepped sites by declared variant" in r.stdout


def test_stepped_site_outside_variants_fails(tmp_path):
    r = run(tmp_path, STEPPED, with_write(STEPPED, "0x00450000", "02"))
    assert r.returncode == 1, r.stdout + r.stderr
    assert "0x00450000" in r.stdout and "not among its declared variants" in r.stdout


def test_stepped_site_variant_sets_differ(tmp_path):
    other = json.loads(json.dumps(STEPPED))
    other["code_variants"] = [v for v in other["code_variants"] if v["bytes"] != "01"]
    r = run(tmp_path, STEPPED, other)
    assert r.returncode == 1
    assert "code_variants" in r.stdout and "0x00450000" in r.stdout


def test_variants_in_another_order_equal(tmp_path):
    other = json.loads(json.dumps(STEPPED))
    other["code_variants"].reverse()
    r = run(tmp_path, STEPPED, other)
    assert r.returncode == 0, r.stdout + r.stderr


LIVE = dict(BASE, code_writes=BASE["code_writes"] + [
    {"kind": "patch_code_dword", "offset": "0x00460000", "bytes": "4014007F"},
    {"kind": "replace_call_function", "offset": "0x00470000", "bytes": "E8A9D29C7E"}])


def test_live_dword_and_call_rel32_masked(tmp_path):
    other = with_write(with_write(LIVE, "0x00460000", "24FDA17F"), "0x00470000", "E87190457F")
    r = run(tmp_path, LIVE, other)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "1 live dword operands and 1 call rel32s masked" in r.stdout


def test_call_opcode_still_compared(tmp_path):
    r = run(tmp_path, LIVE, with_write(LIVE, "0x00470000", "E9A9D29C7E"))
    assert r.returncode == 1
    assert "0x00470000" in r.stdout


def test_exact_compares_every_byte(tmp_path):
    pa, pb = tmp_path / "a.json", tmp_path / "b.json"
    pa.write_text(json.dumps(STEPPED))
    pb.write_text(json.dumps(with_write(STEPPED, "0x00450000", "01")))
    r = subprocess.run([sys.executable, "-I", TOOL, "--exact", str(pa), str(pb)], capture_output=True, text=True)
    assert r.returncode == 1
    assert "0x00450000" in r.stdout


# ---- tools/refresh_manifests_mac.sh: which runs it accepts, and what it checks before any run or copy ----
# The runner, the manifests folder and the work folder are replaced through the script's test seams
# (FF7_REFRESH_RUNNER, FF7_REFRESH_MANIFESTS, FF7_REFRESH_WORK); the fake runner prints a canned
# run_headless_mac.sh output, writes a manifest to FF7_FFNX_MANIFEST and exits with a given code.
REFRESH = os.path.join(ROOT, "tools", "refresh_manifests_mac.sh")
FAKE_RUNNER = """#!/usr/bin/env bash
echo "$*" >> "$FAKE_CALLS"
cat "$FAKE_OUT"
if [ -n "${FAKE_MANIFEST:-}" ]; then cp "$FAKE_MANIFEST" "$FF7_FFNX_MANIFEST"; fi
exit "$FAKE_RC"
"""
TITLE = "[nx-test] title reached after 13000 ms, cursor 1\n"
EXIT3 = "[run_headless_mac] exit 3; log /x/headless-mac-1.log\n"
CURSOR_FAIL = "[run_headless_mac] FAIL: exit 3, not 0 no '[nx-test] cursor'\n"


def refresh(tmp_path, out, rc, manifest=BASE, args=("1", "0"), extra_env=None):
    runner = tmp_path / "runner.sh"
    runner.write_text(FAKE_RUNNER)
    (tmp_path / "out.txt").write_text(out)
    mpath = tmp_path / "fresh.json"
    if isinstance(manifest, str):
        mpath.write_text(manifest)
    else:
        mpath.write_text(json.dumps(manifest))
    mdir, work = tmp_path / "manifests", tmp_path / "work"
    mdir.mkdir(exist_ok=True)
    work.mkdir(exist_ok=True)
    env = dict(os.environ, FF7_REFRESH_RUNNER=str(runner), FF7_REFRESH_MANIFESTS=str(mdir),
               FF7_REFRESH_WORK=str(work), FAKE_CALLS=str(tmp_path / "calls.txt"),
               FAKE_OUT=str(tmp_path / "out.txt"), FAKE_MANIFEST=str(mpath), FAKE_RC=str(rc))
    env.pop("FF7_MANIFEST_STRICT", None)
    env.update(extra_env or {})
    r = subprocess.run(["bash", REFRESH, *args], capture_output=True, text=True, env=env)
    calls = (tmp_path / "calls.txt").read_text().splitlines() if (tmp_path / "calls.txt").exists() else []
    return r, calls, sorted(p.name for p in mdir.iterdir())


def test_refresh_passing_run_writes_new_manifest(tmp_path):
    r, calls, written = refresh(tmp_path, TITLE + "[run_headless_mac] exit 0; log /x/l.log\n", 0)
    assert r.returncode == 0, r.stdout + r.stderr
    assert calls == ["--ffnx"]
    assert written == ["ffnx_manifest_l1.json"]


def test_refresh_accepts_cursor_step_failure(tmp_path):
    r, _, written = refresh(tmp_path, TITLE + EXIT3 + CURSOR_FAIL, 1)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "accepted for the manifest" in r.stdout
    assert written == ["ffnx_manifest_l1.json"]


def test_refresh_refuses_cursor_failure_under_strict(tmp_path):
    r, _, written = refresh(tmp_path, TITLE + EXIT3 + CURSOR_FAIL, 1, extra_env={"FF7_MANIFEST_STRICT": "1"})
    assert r.returncode == 1, r.stdout + r.stderr
    assert written == []


def test_refresh_refuses_unmoved_cursor(tmp_path):
    # the cursor line is there (1 -> 1) and only the exit code failed: not the cursor-step failure the script accepts
    out = TITLE + "[nx-test] cursor 1 -> 1\n" + EXIT3 + "[run_headless_mac] FAIL: exit 3, not 0\n"
    r, _, written = refresh(tmp_path, out, 1)
    assert r.returncode == 1, r.stdout + r.stderr
    assert written == []


def test_refresh_refuses_other_failures_beside_the_cursor(tmp_path):
    out = TITLE + EXIT3 + "[run_headless_mac] FAIL: exit 3, not 0 no '[nx-test] cursor' no NxAudioEngine::playMusic trace in FFNx.log\n"
    r, _, written = refresh(tmp_path, out, 1)
    assert r.returncode == 1, r.stdout + r.stderr
    assert written == []


def test_refresh_refuses_failure_before_the_title(tmp_path):
    r, _, written = refresh(tmp_path, EXIT3 + CURSOR_FAIL, 1)
    assert r.returncode == 1, r.stdout + r.stderr
    assert written == []


@pytest.mark.parametrize("sig", ["SIGSEGV", "SIGBUS", "SIGILL", "SIGFPE", "SIGABRT"])
def test_refresh_refuses_crash_report(tmp_path, sig):
    out = TITLE + f"host: caught {sig} at 0x1234\n" + EXIT3 + CURSOR_FAIL
    r, _, written = refresh(tmp_path, out, 1)
    assert r.returncode == 1, r.stdout + r.stderr
    assert sig in r.stderr
    assert written == []


def test_refresh_refuses_timeout(tmp_path):
    out = (TITLE + "[run_headless_mac] timed out after 300 s (FF7_RUN_TIMEOUT)\n"
           "[run_headless_mac] exit 142; log /x/l.log\n"
           "[run_headless_mac] FAIL: exit 142, not 0 no '[nx-test] cursor'\n")
    r, _, written = refresh(tmp_path, out, 1)
    assert r.returncode == 1, r.stdout + r.stderr
    assert "timed out" in r.stderr
    assert written == []


def test_refresh_refuses_malformed_fresh_manifest(tmp_path):
    r, _, written = refresh(tmp_path, TITLE + "[run_headless_mac] exit 0; log /x/l.log\n", 0,
                            manifest='{"hooks": []}')
    assert r.returncode == 1, r.stdout + r.stderr
    assert "ffnx_manifest_l1" in r.stderr and "not a manifest" in r.stderr
    assert written == []


@pytest.mark.parametrize("args", [("1", "1"), ("1", "0 1"), ("1", "3")])
def test_refresh_aspect_is_0_or_2_only(tmp_path, args):
    r, calls, written = refresh(tmp_path, "", 0, args=args)
    assert r.returncode == 64, r.stdout + r.stderr
    assert calls == [] and written == []


@pytest.mark.parametrize("args", [("1 9", "0"), ("1 2", "0 5")])
def test_refresh_validates_lists_before_any_run(tmp_path, args):
    r, calls, written = refresh(tmp_path, "", 0, args=args)
    assert r.returncode == 64, r.stdout + r.stderr
    assert calls == [] and written == []
