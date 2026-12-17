"""The launcher core's console traits (src/launcher/core/console.hpp) agree with the builder's staging."""
import importlib.util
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
