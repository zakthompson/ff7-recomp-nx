"""tools/manifest_compare.py: two FFNx patch manifests compared as data (code writes in any order)."""
import json
import os
import subprocess
import sys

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


def test_differs_on_hook_target(tmp_path):
    other = json.loads(json.dumps(BASE))
    other["hooks"][0]["target"] = "0x7F001020"
    r = run(tmp_path, BASE, other)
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
