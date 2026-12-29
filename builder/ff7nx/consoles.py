"""The consoles the builder and the tools serve: one table (pure; imports nothing from the rest of ff7nx)."""
from dataclasses import dataclass


@dataclass(frozen=True)
class Console:
    key: str          # "switch1" | "switch2"
    title: str        # what the log and the command line call it
    shader_tag: str   # FFNx's <shader>.<varying>.<tag>.<stage>
    shader_set: str   # the shader set's name in messages
    dev_nro: str      # repo-relative: the game NRO tools/nx/build_*.sh --game writes
    dev_build: str    # the developer's build command for that NRO
    player: str       # what the window's player reads


_TABLE = (
    Console("switch1", "Switch 1", ".gles.", "OpenGL ES shaders (*.gles.*)", "build/nx1-game/ff7-recomp-nx.nro",
            "bash tools/nx/build_switch1.sh --game", "Switch"),
    Console("switch2", "Switch 2", ".vk.", "Vulkan shaders (*.vk.*)", "build/nx-game/ff7-recomp-nx.nro",
            "bash tools/nx/build_switch2.sh --game", "Switch 2"),
)
KEYS = tuple(c.key for c in _TABLE)
DEFAULT = "switch2"


def get(key):
    for c in _TABLE:
        if c.key == key:
            return c
    raise ValueError(f"unknown console {key!r} (known: {', '.join(KEYS)})")
