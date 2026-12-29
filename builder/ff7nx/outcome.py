"""Why a run of the builder ended (its end event, events.py) as the player reads it in the window: a title, a sentence
that says what to do, and which buttons go with them. Plain Python with no Qt, so that it is tested without one.

The window offers Try again, which only sends what is built, after a failure or a stop in the send step, and Build again
everywhere else: the sentences name the button that is there.
"""
from dataclasses import dataclass

from . import events

HOLD_R = "Hold R while you start any game to open the homebrew menu, choose ff7-recomp-nx, and press Play."
FALLBACK = "Something went wrong. The log has the details."
NOT_SENT = {"sd": "The files weren't copied to the SD card", "ftp": "The files weren't sent to the console"}
# {again}: "Try again" or "Build again"
TEXTS = {
    "package": "Some of this program's files are missing. Unzip the whole download again and start it from there.",
    "disk_full": "This computer's disk is full. Make some space and press {again}: the finished work is kept.",
    "card_full": "The SD card is full. Make some space on it, then press {again}.",
    "card_gone": "The SD card can't be reached any more. Put it back in, then press {again}.",
    "unreachable": ("The console doesn't answer. Check that its FTP app is open, that the address is the one it shows, "
                    "and that both are on the same network."),
    "disconnected": "The connection to the console was lost. Keep its FTP app open and the console awake, then press "
                    "{again}.",
}
# macOS does not tell a program that it may not use the local network, so it is named as a possible cause
MAC_NETWORK = (" If it still fails, look in System Settings > Privacy & Security > Local Network: this app must be "
               "allowed there.")
MAC_CARD = ("macOS doesn't let this app use the SD card. Allow it in System Settings > Privacy & Security > Files and "
            "Folders, then press {again}.")
WINDOWS_BLOCKED = "Your antivirus or Windows stopped a part of this program. Allow it there, then press {again}."


@dataclass
class Outcome:
    title: str
    text: str
    retry: bool   # Try again: only the send is repeated
    log: bool     # the button that opens the log's folder, for a bug report


def describe(end: dict, step: str, target: str, platform: str) -> Outcome:
    """end: the builder's end event, or what there is of one. step: the last step event's name, "" when none came.
    target: "sd" or "ftp". platform: sys.platform's."""
    kind, message = end.get("kind"), end.get("message")
    if not isinstance(kind, str) or kind not in events.KINDS:
        kind = "unknown"
    message = message.strip() if isinstance(message, str) else ""
    sending = step == "send"
    retry = sending and kind != "ok"
    again = "Try again" if retry else "Build again"
    if kind == "ok":
        card = "Eject the SD card and put it in your console. " if target == "sd" else ""
        return Outcome("Done", card + HOLD_R, retry, log=False)
    if kind == "stopped":
        text = ("The files on the card aren't complete, so the game may not start. Press Try again to send the rest."
                if sending else "Stopped. The next build goes on from here.")
        return Outcome("Stopped", text, retry, log=False)

    log = kind not in ("game", "unreachable")
    first = message.splitlines()[0] if message else ""
    if kind == "game":
        text = message
    elif kind == "blocked":   # the message is the hint alone, and it names the button of a build
        text = WINDOWS_BLOCKED if platform == "win32" else message.replace("press Build again", "press {again}")
    elif kind == "card_refused":
        text, log = (MAC_CARD, False) if platform == "darwin" else (first, log)
    elif kind == "unreachable":
        text = TEXTS[kind] + (MAC_NETWORK if platform == "darwin" else "")
    else:
        text = TEXTS.get(kind, first)
    title = NOT_SENT[target] if sending else "The build didn't finish"
    return Outcome(title, text.replace("{again}", again) or FALLBACK, retry, log)
