"""Build test mods for tests/mods/test_mods.cpp (into the directory given):

  test.iro      an IRO archive (version 0x10002) with raw, LZS and LZMA entries and a mod.xml
                using a ConfigOption, a ModFolder with ActiveWhen and a Conditional folder
  folder_mod/   a folder mod overriding one of the same files (priority tests)
  profile_default.xml / profile_alt.xml   profiles choosing the option's two values
  stamp/        the mod cache's stamps and the path index (S1c Task 5): cached.iro (stored, LZS and LZMA entries, the
                cache's own marker names at its root and one in a folder), its profile, and a game folder
  prep_hi.iro / prep_lo.iro, profile_prepare.xml   Prepare's plan (S1c Task 6): with test.iro between them, files one
                mod shadows, Conditionals above unconditional files, a field file (flevel.lgp/) in both
  prep_sizes.iro, profile_prepare_sizes.xml        Prepare's budget: six stored entries of 10..60 bytes
  prep_shaders.iro, profile_prepare_shaders.xml    FFNx shaders the redirect refuses (field shadow; post while kept)
  prep_fair_big.iro / prep_fair_small.iro, profile_prepare_fair.xml   Prepare's fair share (Task 12): 30 stored entries of
                1000 bytes above 10 of 100 bytes

LZMA comes from Python's own encoder, so the reader is checked against an independent
implementation. usage: py -I tests/mods/make_test_mods.py <outdir>
"""
import lzma
import os
import struct
import sys

MOD_XML = """<?xml version="1.0" encoding="utf-8"?>
<ModInfo>
  <ID>00000000-0000-0000-0000-000000000001</ID>
  <Name>Test Mod</Name>
  <Author>FF7Recomp</Author>
  <Version>1.5</Version>
  <ConfigOption>
    <Type>List</Type><Default>0</Default><ID>Style</ID><Name>Style</Name>
    <Option Value="0" Name="Classic"/><Option Value="1" Name="Alternative"/>
  </ConfigOption>
  <Variable Name="Custom">Int:0xDC1000:0xFF</Variable>
  <Conditional Folder="night"><RuntimeVar Var="Time" Values="1..2"/></Conditional>
  <Conditional Folder="perfile"><RuntimeVar ApplyTo="field\\perfile.bin" Var="FieldID" Values="116,117"/></Conditional>
  <Conditional Folder="custom"><Not><RuntimeVar Var="Custom" Values="5"/></Not></Conditional>
  <ModFolder Folder="alt" ActiveWhen="Style = 1"/>
  <ModFolder Folder="base"/>
  <Conditional Folder="cond"><ActiveWhen><Not><Option>Style = 1</Option></Not></ActiveWhen></Conditional>
  <LoadLibrary>plugin.dll</LoadLibrary>
</ModInfo>
"""

LZMA_TEXT = b"LZMA payload " * 200


def lzs_abcabc():
    # literals A B C, then a 6-byte match from ring position 0xFEE (where 'A' went)
    return bytes([0x07, ord('A'), ord('B'), ord('C'), 0xEE, 0xF3])


def lzma_entry(data):
    props_byte = (2 * 5 + 0) * 9 + 3                     # pb=2, lp=0, lc=3
    dict_size = 1 << 16
    filt = [{"id": lzma.FILTER_LZMA1, "lc": 3, "lp": 0, "pb": 2, "dict_size": dict_size}]
    raw = lzma.compress(data, format=lzma.FORMAT_RAW, filters=filt)
    props = bytes([props_byte]) + struct.pack("<I", dict_size)
    return struct.pack("<ii", len(data), len(props)) + props + raw


def write_iro(path, files):
    """files: [(name, flags, stored bytes)] -> IRO 0x10002 (offsets are int64)."""
    data = bytearray(b"\0" * 16)
    entries = []
    for name, flags, blob in files:
        entries.append((name, flags, len(data), len(blob)))
        data += blob
    directory = len(data)
    data += struct.pack("<i", len(entries))
    for name, flags, off, length in entries:
        fn = name.encode("utf-16-le")
        rec = struct.pack("<HH", len(fn) + 4 + 16, len(fn)) + fn + struct.pack("<iqi", flags, off, length)
        data += rec
    data[0:16] = struct.pack("<iiii", 0x534F5249, 0x10002, 0, directory)
    open(path, "wb").write(data)


def field_anim(frames, bones=2):
    return struct.pack("<9I", 1, frames, bones, 1, 0, 0, 0, 0, 0) + b"\0" * (frames * (24 + bones * 12))


def battle_anims(frames):
    out = struct.pack("<I", len(frames))
    for n in frames:
        out += struct.pack("<III", 2, n, 20 + n) + bytes([n & 0xFF]) * (20 + n)
    return out


def write_lgp(path, files):
    data = bytearray(b"\0\0SQUARESOFT" + struct.pack("<I", len(files)))
    at = len(data) + 27 * len(files)
    body = bytearray()
    for name, blob in files:
        data += name.encode().ljust(20, b"\0") + struct.pack("<IBH", at + len(body), 14, 0)
        body += name.encode().ljust(20, b"\0") + struct.pack("<I", len(blob)) + blob
    open(path, "wb").write(data + body)


def make_animation_mods(root):
    """anim/game: the game's LGPs; anim/mods: an archive of 60 FPS animations (stored and LZMA)
    over a folder mod. File number k: k % 3 == 0 has in-between frames (x2), 1 is the same length,
    2 is another animation altogether. Enough of them that the directory is more than one block."""
    for d in ("data/field", "data/battle"):
        os.makedirs(os.path.join(root, "game", d), exist_ok=True)
    mods = os.path.join(root, "mods")
    os.makedirs(os.path.join(mods, "low", "char"), exist_ok=True)

    def name(k):
        return "".join(chr(97 + (k // 26 ** i) % 26) for i in (2, 1, 0))
    def mod_frames(k, n):
        return (n - 1) * 2 + 1 if k % 3 == 0 else n if k % 3 == 1 else n + 2
    char, btl, files = [], [], []
    for k in range(1500):
        n = 5 + k % 11
        char.append((name(k) + "a.a", field_anim(n)))
        blob = field_anim(mod_frames(k, n))
        files.append(("char\\" + name(k) + "a.a", 2 if k % 50 == 0 else 0, lzma_entry(blob) if k % 50 == 0 else blob))
    for k in range(200):
        ns = [5 + (k + i) % 9 for i in range(12)]
        btl.append((name(k)[1:] + "da", battle_anims(ns)))
        files.append(("battle\\" + name(k)[1:] + "da", 0, battle_anims([mod_frames(k, n) for n in ns])))
    for k in range(5000):
        files.append(("field\\texture_with_a_long_enough_name_%05d.dds" % k, 0, b"t%05d" % k))
    write_lgp(os.path.join(root, "game/data/field/char.lgp"), char)
    write_lgp(os.path.join(root, "game/data/battle/battle.lgp"), btl)
    write_lgp(os.path.join(root, "game/data/battle/magic.lgp"), [("x.a00", battle_anims([4]))])
    write_iro(os.path.join(mods, "anims.iro"), files)
    # the folder mod under it replaces one of the archive's animations (test_mods.cpp changes it later)
    open(os.path.join(mods, "low", "char", name(4) + "a.a"), "wb").write(field_anim(40))
    open(os.path.join(mods, "profile.xml"), "w").write(
        '<Profile Language="en">\n  <Mod Path="anims.iro"/>\n  <Mod Path="low"/>\n</Profile>\n')


LIB_ALPHA_XML = """<?xml version="1.0" encoding="utf-8"?>
<ModInfo>
  <ID>AAAAAAAA-1111-0000-0000-000000000001</ID>
  <Name>Alpha Pack</Name>
  <Author>Gen Erator</Author>
  <Version>2.5</Version>
  <Category>Gameplay</Category>
  <Description>Two options and some settings.</Description>
  <Link>https://example.invalid/alpha</Link>
  <ConfigOption>
    <Type>List</Type><Default>1</Default><ID>Look</ID><Name>Look</Name><Description>Which look. Beta Folder required.</Description>
    <Option Value="1" Name="Plain" PreviewFile="preview\\one.png"/><Option Value="2" Name="Fancy" PreviewFile="preview\\two.png"/>
  </ConfigOption>
  <ConfigOption><Type>Bool</Type><Default>0</Default><ID>Extra</ID><Name>Extra</Name></ConfigOption>
  <ModFolder Folder="base"/>
  <FFNxConfig>
    <external_music_path>music/alpha</external_music_path>
    <anisotropic_level look="2" extra="1">4</anisotropic_level>
  </FFNxConfig>
  <Compatibility>
    <Require ModID="CCCCCCCC-1111-0000-0000-000000000003">Needs the Gamma pack</Require>
    <Forbid ModID="DDDDDDDD-1111-0000-0000-000000000004"></Forbid>
    <Forbid ModID="EEEEEEEE-1111-0000-0000-000000000005">clashes with it</Forbid>
  </Compatibility>
  <OrderConstraints><Before>99999999-1111-0000-0000-000000000009</Before><After>FFFFFFFF-1111-0000-0000-000000000006</After></OrderConstraints>
  <LoadLibrary>plugin.dll</LoadLibrary>
</ModInfo>
"""


def make_library_mods(root):
    """library/: mods for the launcher core's tests. alpha.iro (options with previews, FFNxConfig, Compatibility, order
    constraints, an unsupported plugin) and beta_ui (a folder mod, category User Interface) both replace field/shared.bin
    and sfx/1.ogg (beta above alpha wins); broken.iro is not an archive."""
    os.makedirs(os.path.join(root, "beta_ui", "base", "field"), exist_ok=True)
    os.makedirs(os.path.join(root, "beta_ui", "base", "sfx"), exist_ok=True)
    write_iro(os.path.join(root, "alpha.iro"), [
        ("mod.xml", 0, LIB_ALPHA_XML.encode("utf-8")),
        ("preview\\one.png", 0, b"picture one"),
        ("preview\\two.png", 0, b"picture two"),
        ("base\\field\\shared.bin", 0, b"alpha shared"),
        ("base\\sfx\\1.ogg", 0, b"alpha sound"),
        ("base\\field\\only_alpha.bin", 0, b"only alpha"),
    ])
    open(os.path.join(root, "beta_ui", "mod.xml"), "w").write(
        "<ModInfo><ID>BBBBBBBB-1111-0000-0000-000000000002</ID><Name>Beta Folder</Name><Category>User Interface</Category>"
        '<ModFolder Folder="base"/></ModInfo>\n')
    open(os.path.join(root, "beta_ui", "base", "field", "shared.bin"), "wb").write(b"beta shared")
    open(os.path.join(root, "beta_ui", "base", "sfx", "1.ogg"), "wb").write(b"beta sound")
    open(os.path.join(root, "broken.iro"), "wb").write(b"this is not an archive, just text of some length")


def make_stamp_mods(root):
    """stamp/: mods/cached.iro, no mod.xml (the whole archive applies), mods/profile.xml, game/ (the path index's
    game folder). Its root's .ff7r-stamp and .ff7r-prepared are the cache folder's own names: never served."""
    os.makedirs(os.path.join(root, "mods"), exist_ok=True)
    os.makedirs(os.path.join(root, "game"), exist_ok=True)
    write_iro(os.path.join(root, "mods", "cached.iro"), [
        ("field\\raw.bin", 0, b"raw contents"),
        ("field\\abc.bin", 1, lzs_abcabc()),
        ("kernel\\big.bin", 2, lzma_entry(LZMA_TEXT)),
        (".ff7r-stamp", 0, b"ff7r-modcache 1 0 0\n"),
        (".FF7R-Prepared", 0, b"not the launcher's"),
        ("sub\\.ff7r-stamp", 0, b"an ordinary file in a folder"),
    ])
    open(os.path.join(root, "mods", "profile.xml"), "w").write(
        '<Profile Language="en">\n  <Mod Path="cached.iro"/>\n</Profile>\n')


PREP_HI_XML = """<?xml version="1.0" encoding="utf-8"?>
<ModInfo>
  <ID>00000000-0000-0000-0000-000000000011</ID>
  <Name>Prepare High</Name>
  <Conditional Folder="eve"><RuntimeVar Var="Time" Values="3"/></Conditional>
  <ModFolder Folder="main"/>
</ModInfo>
"""


def make_prepare_mods(out):
    """Prepare (S1c Task 6), beside test.iro (the 7thHeaven.var there gives Time and FieldID): prep_hi.iro above test.iro
    above prep_lo.iro. prep_hi's main/field/abc.bin shadows test.iro's (left out of the plan); its eve/ (Time = 3) sits
    above test.iro's unconditional kernel/big.bin (both planned); prep_lo's field/raw.bin is below test.iro's
    unconditional one (left out); flevel.lgp/md1_1.chunk.1 is in prep_hi and prep_lo (both planned: the field loader
    falls back to the mod below)."""
    write_iro(os.path.join(out, "prep_hi.iro"), [
        ("mod.xml", 0, PREP_HI_XML.encode("utf-8")),
        ("main\\field\\hi_big.bin", 0, b"h" * 300),
        ("main\\field\\abc.bin", 0, b"hi abc"),
        ("eve\\kernel\\big.bin", 0, b"eve big"),
        ("main\\flevel.lgp\\md1_1.chunk.1", 0, b"hi md1 field"),
        ("main\\kernel\\hi_lzma.bin", 2, lzma_entry(b"hi lzma " * 50)),
        ("main\\field\\hi_lzs.bin", 1, lzs_abcabc()),
    ])
    write_iro(os.path.join(out, "prep_lo.iro"), [
        ("field\\raw.bin", 0, b"lo raw"),
        ("flevel.lgp\\md1_1.chunk.1", 0, b"lo md1 field"),
        ("field\\lo_only.bin", 0, b"lo only"),
    ])
    open(os.path.join(out, "profile_prepare.xml"), "w").write(
        '<Profile Language="en">\n  <Mod Path="prep_hi.iro"/>\n  <Mod Path="test.iro"/>\n  <Mod Path="prep_lo.iro"/>\n'
        '</Profile>\n')
    write_iro(os.path.join(out, "prep_sizes.iro"),
              [("s\\e%d.bin" % n, 0, bytes([n]) * n) for n in (60, 30, 10, 50, 20, 40)])
    open(os.path.join(out, "profile_prepare_sizes.xml"), "w").write(
        '<Profile Language="en">\n  <Mod Path="prep_sizes.iro"/>\n</Profile>\n')
    # Task 12's fair share: a big mod above a small one (distinct paths: neither shadows the other), each entry's bytes its own
    write_iro(os.path.join(out, "prep_fair_big.iro"),
              [("big\\b%02d.bin" % i, 0, bytes([i]) * 1000) for i in range(30)])
    write_iro(os.path.join(out, "prep_fair_small.iro"),
              [("small\\s%02d.bin" % i, 0, bytes([100 + i]) * 100) for i in range(10)])
    open(os.path.join(out, "profile_prepare_fair.xml"), "w").write(
        '<Profile Language="en">\n  <Mod Path="prep_fair_big.iro"/>\n  <Mod Path="prep_fair_small.iro"/>\n</Profile>\n')
    # a shader mod: its field shadow shaders are never served (#96), its post ones not while kept (#132)
    write_iro(os.path.join(out, "prep_shaders.iro"), [
        ("shaders\\FFNx.field.shadow.frag", 0, b"a mod's shadow"),
        ("shaders\\FFNx.post.smooth.frag", 0, b"a mod's post"),
        ("shaders\\FFNx.lighting.frag", 0, b"a mod's lighting"),
        ("FFNx.field.shadow.vert", 0, b"at the root: shaders/ under the watched folder"),
    ])
    open(os.path.join(out, "profile_prepare_shaders.xml"), "w").write(
        '<Profile Language="en">\n  <Mod Path="prep_shaders.iro"/>\n</Profile>\n')


def main():
    out = sys.argv[1]
    make_stamp_mods(os.path.join(out, "stamp"))
    make_library_mods(os.path.join(out, "library"))
    make_animation_mods(os.path.join(out, "anim"))
    os.makedirs(out, exist_ok=True)
    write_iro(os.path.join(out, "test.iro"), [
        ("mod.xml", 0, MOD_XML.encode("utf-8")),
        ("base\\field\\raw.bin", 0, b"raw contents"),
        ("base\\field\\abc.bin", 1, lzs_abcabc()),
        ("base\\kernel\\big.bin", 2, lzma_entry(LZMA_TEXT)),
        ("base\\Textures\\shared.png", 0, b"from iro base"),
        ("alt\\field\\raw.bin", 0, b"alt contents"),
        ("cond\\field\\cond.bin", 0, b"conditional contents"),
        ("ignored\\x.bin", 0, b"not in any active folder"),
        ("night\\field\\raw.bin", 0, b"night contents"),
        ("perfile\\field\\perfile.bin", 0, b"perfile contents"),
        ("custom\\field\\custom.bin", 0, b"custom contents"),
        # hext: the root always counts for hext (not for files), active folders do, inactive not
        ("hext\\shared.txt", 0, b"root shared\r\n1000=01\r\n"),
        ("base\\hext\\shared.txt", 0, b"base shared\n1000=02\n"),
        ("night\\hext\\n.txt", 0, b"night\n1001=AA\n"),
        ("alt\\hext\\alt.txt", 0, b"alt only\n1002=BB\n"),
    ])
    open(os.path.join(out, "7thHeaven.var"), "w").write("Time=Byte:0xDC08EB\nFieldID=Short:0xCC15D0\n")
    make_prepare_mods(out)
    fm = os.path.join(out, "folder_mod", "Textures")
    os.makedirs(fm, exist_ok=True)
    open(os.path.join(fm, "Shared.png"), "wb").write(b"from folder mod")
    os.makedirs(os.path.join(out, "folder_mod", "hext"), exist_ok=True)
    open(os.path.join(out, "folder_mod", "hext", "F.txt"), "wb").write(b"folder mod\n1000=03\n")
    for name, extra in (("profile_default.xml", ""), ("profile_alt.xml", '<Option ID="style" Value="1"/>')):
        open(os.path.join(out, name), "w").write(
            '<Profile Language="en">\n'
            f'  <Mod Path="folder_mod"/>\n'
            f'  <Mod Path="test.iro">{extra}</Mod>\n'
            '</Profile>\n')
    # <OrderConstraints><Before>: "theme_mod" must be above "base_ui" (Finishing Touch over
    # Enhanced Stock UI), so the profile listing base_ui first is corrected and theme_mod's hext
    # goes last (comments and stray text between the entries, as in Finishing Touch's mod.xml)
    # and <Compatibility><Setting>: while theme_mod's option t is 1 (its default), base_ui's
    # option view must be 5, which activates base_ui's folder v5 (Forbid 3 alone would pick 1)
    view = ('<ConfigOption><Type>List</Type><Default>3</Default><ID>view</ID><Name>View</Name>'
            '<Option Value="1" Name="One"/><Option Value="3" Name="Three"/><Option Value="5" Name="Five"/></ConfigOption>'
            '<ModFolder Folder="v5" ActiveWhen="view = 5"/>')
    os.makedirs(os.path.join(out, "base_ui", "v5", "hext"), exist_ok=True)
    open(os.path.join(out, "base_ui", "v5", "hext", "v.txt"), "wb").write(b"view 5\n2002=55\n")
    # ffnx_<key> conditions read <mods>/../game/FFNx.toml; a key it lacks counts as 0
    view += ('<ModFolder Folder="ws"><ActiveWhen><And><Option>ffnx_aspect_ratio = 2</Option>'
             '<Option>ffnx_not_there = 0</Option></And></ActiveWhen></ModFolder>'
             '<ModFolder Folder="w43"><ActiveWhen><Not><Option>ffnx_aspect_ratio = 2</Option></Not></ActiveWhen></ModFolder>')
    for f, b in (("ws", b"ws\n2003=66\n"), ("w43", b"43\n2004=77\n")):
        os.makedirs(os.path.join(out, "base_ui", f, "hext"), exist_ok=True)
        open(os.path.join(out, "base_ui", f, "hext", "w.txt"), "wb").write(b)
    os.makedirs(os.path.join(out, "..", "game"), exist_ok=True)
    open(os.path.join(out, "..", "game", "FFNx.toml"), "w").write(
        '# FFNx\n[section]\naspect_ratio = 2 # widescreen\nrenderer_backend = 5\nmod_path = "mods/Textures"\nfullscreen = true\n')
    for name, ident, compat, hext in (
            ("base_ui", "aaaaaaaa-0000-0000-0000-000000000001", view, b"base ui\n2000=11 22\n"),
            ("theme_mod", "bbbbbbbb-0000-0000-0000-000000000002",
             "<OrderConstraints> ==ui== <Before>AAAAAAAA-0000-0000-0000-000000000001</Before>"
             "<!--<Before>cccccccc-0000-0000-0000-000000000003</Before>-->"
             "<After>dddddddd-0000-0000-0000-000000000004</After></OrderConstraints>"
             "<ConfigOption><Type>Bool</Type><Default>1</Default><ID>t</ID><Name>Theme</Name></ConfigOption>"
             "<Compatibility><Setting><MyID>T</MyID><MyValue>1</MyValue>"
             "<ModID>aaaaaaaa-0000-0000-0000-000000000001</ModID><TheirID>View</TheirID><Require>5</Require></Setting>"
             "<Setting><MyID>t</MyID><MyValue>0</MyValue>"
             "<ModID>aaaaaaaa-0000-0000-0000-000000000001</ModID><TheirID>view</TheirID><Require>1</Require></Setting>"
             "</Compatibility>", b"theme\n2000=33\n")):
        os.makedirs(os.path.join(out, name, "hext"), exist_ok=True)
        open(os.path.join(out, name, "mod.xml"), "w").write(
            f"<ModInfo><ID>{ident}</ID><Name>{name}</Name>{compat}</ModInfo>\n")
        open(os.path.join(out, name, "hext", "p.txt"), "wb").write(hext)
    open(os.path.join(out, "profile_compat.xml"), "w").write(
        '<Profile Language="en">\n  <Mod Path="base_ui"/>\n  <Mod Path="theme_mod"/>\n</Profile>\n')
    open(os.path.join(out, "lzma_expected.bin"), "wb").write(LZMA_TEXT)


if __name__ == "__main__":
    main()
