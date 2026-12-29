"""Why a run of the builder ended (its end event, events.py) as the player reads it in the window: a title, a sentence
that says what to do, and which buttons go with them. Plain Python with no Qt, so that it is tested without one.

The window offers Try again, which only sends what is built, after a failure or a stop in the send step, and Build again
where another try before that step may help: the sentences name the button that is there.
"""
from dataclasses import dataclass

from . import events

HOLD_R = "Hold R while you start any game to open the homebrew menu, choose ff7-recomp-nx, and press Play."
NOT_SENT = {"sd": "The files weren't copied to the SD card", "ftp": "The files weren't sent to the console"}
# what a stop before the send step costs. An unfinished translation is thrown away
GOES_ON, STARTS_OVER = "The next build goes on from here.", "The next build starts from the beginning."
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
# for what has no sentence of its own, above the builder's line
WRONG = "Something went wrong. Press {again}; if it happens again, the log has the details for a bug report."
# macOS does not tell a program that it may not use the local network, so it is named as a possible cause
MAC_NETWORK = (" If it still fails, look in System Settings > Privacy & Security > Local Network: this app must be "
               "allowed there.")
MAC_CARD = ("macOS doesn't let this app use the SD card. Allow it in System Settings > Privacy & Security > Files and "
            "Folders, then press {again}.")
WINDOWS_BLOCKED = "Your antivirus or Windows stopped a part of this program. Allow it there, then press {again}."
BLOCKED = "The system stopped a part of this program. Allow it, then press {again}."   # above a message with no step
CARD_REFUSED = "The SD card can't be written to. Check that it isn't locked or read-only, then press {again}."


@dataclass
class Outcome:
    title: str
    text: str
    retry: bool   # Try again: only the send is repeated
    log: bool     # the button that opens the log's folder, for a bug report
    again: bool = False   # Build again: the text says to press it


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
                if sending else STARTS_OVER if step == "translate" else GOES_ON)
        return Outcome("Stopped", text, retry, log=False)

    log = kind not in ("game", "unreachable")
    first = message.splitlines()[0] if message else ""
    detail = ""   # the builder's own words, under the sentence: never rewritten
    if kind == "game" and message:
        text = message
    elif kind == "blocked" and platform == "win32":
        text = WINDOWS_BLOCKED
    elif kind == "blocked" and "press Build again" in message:   # the message is a hint that says what to do
        text = message.replace("press Build again", "press {again}")
    elif kind == "blocked" and message:
        text, detail = BLOCKED, message
    elif kind == "card_refused" and platform == "darwin":
        text, log = MAC_CARD, False
    elif kind == "card_refused":
        text, detail = CARD_REFUSED, first
    elif kind == "unreachable":
        text = TEXTS[kind] + (MAC_NETWORK if platform == "darwin" else "")
    elif kind in TEXTS:
        text = TEXTS[kind]
    else:   # unknown, or a kind that came without its words
        text, detail, log = WRONG, first, True
    build_again = not retry and "{again}" in text
    text = text.replace("{again}", again)   # not format(): a message may hold braces
    title = NOT_SENT[target] if sending else "The build didn't finish"
    return Outcome(title, f"{text}\n\n{detail}" if detail else text, retry, log, build_again)
