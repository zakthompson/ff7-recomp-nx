"""Small helpers the builder's modules share."""
import hashlib

TAIL = 20   # a failed tool's last lines shown in the builder's error


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def tail(output, n=TAIL):
    """(how many lines, the last n lines of a tool's output, each as `  | line`)."""
    lines = output.rstrip("\n").splitlines()[-n:]
    return len(lines), "\n".join("  | " + line for line in lines)
