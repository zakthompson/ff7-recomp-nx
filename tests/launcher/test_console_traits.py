"""The launcher core's console traits (src/launcher/core/console.hpp) agree with the builder's staging."""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "builder"))
from ff7nx import stage  # noqa: E402

HPP = open(os.path.join(ROOT, "src", "launcher", "core", "console.hpp"), encoding="utf-8").read()


def test_switch1_scale_cap_matches_staging():
    m = re.search(r"#define FF7L_SWITCH1_SCALE_CAP (\d+)", HPP)
    assert m, "console.hpp has no FF7L_SWITCH1_SCALE_CAP"
    want = int(dict(stage.FFNX_OVERRIDES_FOR("switch1"))["internal_resolution_scale"])
    assert int(m.group(1)) == want == int(stage.FFNX_OVERRIDES_SWITCH1["internal_resolution_scale"])


def _traits(console_enum):
    m = re.search(r"case Console::" + console_enum + r":\s*return \{\s*\"(\d+)\"", HPP)
    assert m, f"console.hpp has no traits for {console_enum}"
    return m.group(1)


def test_renderer_matches_staging():
    for enum, console in (("Switch1", "switch1"), ("Switch2", "switch2")):
        assert _traits(enum) == dict(stage.FFNX_OVERRIDES_FOR(console))["renderer_backend"]


def _field(console_enum, name):
    """One ConsoleTraits field of a console, by the struct's member order."""
    body = re.search(r"struct ConsoleTraits \{(.*?)\};", HPP, re.S)
    assert body, "console.hpp has no struct ConsoleTraits"
    members = re.findall(r"^\s*(?:const char \*|bool |int )(\w+);", body.group(1), re.M)
    m = re.search(r"case Console::" + console_enum + r":\s*return \{([^}]*)\}", HPP)
    assert m, f"console.hpp has no traits for {console_enum}"
    values = [v.strip() for v in m.group(1).split(",")]
    assert len(values) == len(members), (members, values)
    return values[members.index(name)]


def test_small_shadows():
    """S1c Task 24: Switch 1's own shadow map size, and only there (FF7R_LITE_DEFAULT in patches/ffnx/nx-0028)."""
    assert _field("Switch1", "small_shadows") == "true"
    assert _field("Switch2", "small_shadows") == "false"


def test_tells_automatic():
    """FF7_BATTLE_RES (patches/ffnx/nx-0048): only Switch 1 draws battles at the screen's size, so only its game asks whether Resolution is Automatic."""
    assert _field("Switch1", "tells_automatic") == "true"
    assert _field("Switch2", "tells_automatic") == "false"


def test_prepare_mb_default():
    """S1c Task 7: Play prepares the mods by default on Switch 1 (Everything that fits), not on Switch 2 (0)."""
    assert _field("Switch1", "prepare_mb_default") == "kPrepareEverythingMb"
    assert _field("Switch2", "prepare_mb_default") == "0"
    # the function's fallback return has every field too
    tail = re.search(r"\n    \}\n    return \{([^}]*)\};", HPP)
    assert tail and len(tail.group(1).split(",")) == len(re.findall(r"^\s*(?:const char \*|bool |int )\w+;",
                                                                     re.search(r"struct ConsoleTraits \{(.*?)\};", HPP,
                                                                               re.S).group(1), re.M))
