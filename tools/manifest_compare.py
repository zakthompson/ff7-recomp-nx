#!/usr/bin/env python3
"""Compare two FFNx patch manifests (src/ffnx_port/patch_recomp.cpp ffnx_recomp_write_manifest) as the lift sees them.

usage: manifest_compare.py [--exact] a.json b.json
  exit 0  equal: the same hooks (in order), the same code writes (sorted by offset), the same code
          variants (as a set per site) and the same data-write count
  exit 1  they differ: the first difference is printed (section, entry, offset or site, both sides)
  exit 2  a file is missing or is not a manifest

Three kinds of code-write bytes are not compared as exact bytes, because they are not fixed in a manifest and the
lift (tools/run_lift.py manifest_patches) does not use them as fixed either:
  - stepped sites: a code write at an offset listed in that manifest's code_variants with the variants' length.
    patch_recomp.cpp step_fraction / step_alternate rewrite those bytes every frame (q / q+1, even / odd), and the
    watchdog writes the manifest at whatever frame it is; the lift lifts every declared variant (manifest_patches:
    "for cv in m.get('code_variants', [])"). Equal when each side's bytes are among its own declared variants;
    bytes outside that side's declared set are a difference. The variant sets themselves are compared exactly.
  - live dword operands: a 4-byte patch_code_uint / patch_code_dword / patch_code_int (run_lift.py
    DWORD_VALUE_KINDS -> patch_sites; their bytes go into the variant mask "dyn": the lifted code reads the operand
    from memory, so any value works). Heap addresses and shim VAs land here.
  - a 5-byte replace_call_function's rel32 (run_lift.py: "the E8; its rel32 is the hook's business", masked in dyn):
    the opcode byte is compared, the rel32 is not.
Hooks: kind, site and order are compared exactly. A hook's target is masked when it lies outside game .text
[0x00401000, 0x007B6000): those are host shims, whose VA is the FNV hash of "kind|off:<offset>@<build id>"
(src/ffnx_port/shim_ids.cpp) and the build id hashes the code, so every re-lift and rebuild moves every one.
A target inside .text (a replace_call into FFNx-written x86) stays exact: a change there is news.
--exact compares every byte and every hook target as written (the old rule). The "equal" line says how many
writes and hook targets each rule covered.

tools/refresh_manifests_mac.sh --check / --against runs it on each fresh manifest.
"""
import json
import sys

SECTIONS = ("hooks", "code_writes", "code_variants", "data_writes")
TEXT_START, TEXT_END = 0x00401000, 0x007B6000   # game .text; a hook target outside it is a host shim
DWORD_VALUE_KINDS = {"patch_code_uint", "patch_code_dword", "patch_code_int"}   # = tools/run_lift.py


class NotAManifest(Exception):
    pass


def load(path):
    try:
        with open(path, encoding="utf-8") as f:
            m = json.load(f)
    except (OSError, ValueError) as e:
        raise NotAManifest(f"manifest_compare: {path}: {e}") from e
    if not isinstance(m, dict) or set(m) != set(SECTIONS):
        got = sorted(m) if isinstance(m, dict) else type(m).__name__
        raise NotAManifest(f"manifest_compare: {path}: not a manifest (sections {got}, want {list(SECTIONS)})")
    return m


def variant_sets(m):
    """{offset (int): set of byte strings (upper-case hex)} from a manifest's code_variants."""
    sets = {}
    for v in m["code_variants"]:
        sets.setdefault(int(v["offset"], 16), set()).add(v["bytes"].upper())
    return sets


def normalise_writes(m, exact, counts):
    """The manifest's code writes as the lift sees them, sorted; also the writes at stepped sites whose bytes are
    outside their declared variants, as (entry, declared) pairs. counts gets how many writes each rule covered."""
    sets = {} if exact else variant_sets(m)
    out, outside = [], []
    for w in m["code_writes"]:
        off, kind, b = int(w["offset"], 16), w.get("kind", ""), w["bytes"].upper()
        n = dict(w)
        declared = sets.get(off)
        if declared and all(len(x) == len(b) for x in declared):
            if b not in declared:
                outside.append((w, sorted(declared)))
            n["bytes"] = f"<one of {len(declared)} declared variants>"
            counts["stepped"] += 1
        elif not exact and kind in DWORD_VALUE_KINDS and len(b) == 8:
            n["bytes"] = "<live dword operand>"
            counts["dword"] += 1
        elif not exact and kind == "replace_call_function" and len(b) == 10:
            n["bytes"] = b[:2] + "<rel32>"
            counts["rel32"] += 1
        out.append(n)
    out.sort(key=lambda n: (int(n["offset"], 16), n.get("kind", ""), n["bytes"]))
    return out, outside


def hooks_view(m, exact, counts):
    """The manifest's hooks, with a target outside game .text (a host shim VA) masked unless exact."""
    out = []
    for h in m["hooks"]:
        n = dict(h)
        if not exact and "target" in n:
            try:
                t = int(n["target"], 16)
            except (TypeError, ValueError):
                t = None
            if t is not None and not TEXT_START <= t < TEXT_END:
                n["target"] = "<host shim>"
                counts["hooks"] += 1
        out.append(n)
    return out


def where(entry):
    for k in ("offset", "site"):
        if k in entry:
            return f"{k} {entry[k]}"
    return "?"


def first_list_difference(name, a, b):
    """The first differing entry of two lists of dicts, as a printable line, or None."""
    for i in range(max(len(a), len(b))):
        ea = a[i] if i < len(a) else None
        eb = b[i] if i < len(b) else None
        if ea == eb:
            continue
        at = where(ea if ea is not None else eb)
        return f"{name}[{i}] at {at}: a {json.dumps(ea)} | b {json.dumps(eb)}"
    return None


def compare(a, b, exact=False, counts=None):
    """The first difference between manifests a and b as a line, or None when they are equal."""
    counts = counts if counts is not None else {}
    counts.update(stepped=0, dword=0, rel32=0, hooks=0)
    d = first_list_difference("hooks", hooks_view(a, exact, counts), hooks_view(b, exact, {"hooks": 0}))
    if d:
        return d
    if exact:
        d = first_list_difference("code_variants", a["code_variants"], b["code_variants"])
    else:
        key = lambda v: (int(v["offset"], 16), v["bytes"].upper())
        va = [{"offset": v["offset"], "bytes": v["bytes"].upper()} for v in sorted(a["code_variants"], key=key)]
        vb = [{"offset": v["offset"], "bytes": v["bytes"].upper()} for v in sorted(b["code_variants"], key=key)]
        d = first_list_difference("code_variants (sorted)", va, vb)
    if d:
        return d
    wa, outa = normalise_writes(a, exact, counts)
    wb, outb = normalise_writes(b, exact, {"stepped": 0, "dword": 0, "rel32": 0, "hooks": 0})
    for side, outside in (("a", outa), ("b", outb)):
        if outside:
            w, declared = outside[0]
            return (f"code_writes at offset {w['offset']}: side {side}'s bytes {w['bytes']} are not among its declared "
                    f"variants {declared}")
    d = first_list_difference("code_writes (sorted by offset)", wa, wb)
    if d:
        return d
    if a["data_writes"] != b["data_writes"]:
        return f"data_writes: a {a['data_writes']} | b {b['data_writes']}"
    return None


def main(argv):
    args = argv[1:]
    exact = "--exact" in args
    args = [x for x in args if x != "--exact"]
    if len(args) != 2:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    try:
        a, b = load(args[0]), load(args[1])
    except NotAManifest as e:
        print(e, file=sys.stderr)
        return 2
    counts = {}
    d = compare(a, b, exact, counts)
    if d is None:
        rule = ("every byte exact (--exact)" if exact else
                f"{counts['hooks']} host-shim hook targets masked, {counts['stepped']} at stepped sites by declared variant, {counts['dword']} live dword operands and "
                f"{counts['rel32']} call rel32s masked as the lift does")
        print(f"equal: {args[0]} == {args[1]} ({len(a['hooks'])} hooks, {len(a['code_writes'])} code writes: {rule}; "
              f"{len(a['code_variants'])} variants, {a['data_writes']} data writes)")
        return 0
    print(f"differ: a = {args[0]}, b = {args[1]}{' (--exact)' if exact else ''}")
    print(f"first difference: {d}")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
