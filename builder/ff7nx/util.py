"""Small helpers the builder's modules share."""
import hashlib

TAIL = 20   # a failed tool's last lines shown in the builder's error


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


class Progress:
    """Calls on_progress(done, total) while the things of the sizes given are done: (0, total) at once, then after each
    add(). What is added on top of the total doesn't count. Once some of it was found done, on_progress also gets
    found=, how much of done that is."""

    def __init__(self, sizes, on_progress):
        self.on_progress, self.done, self.total, self.found = on_progress, 0, sum(sizes), 0
        self.add(0)

    def add(self, n, found=False):
        n = min(n, self.total - self.done)
        self.done += n
        if found:
            self.found += n
        self.on_progress(self.done, self.total, **({"found": self.found} if self.found else {}))


def tail(output, n=TAIL):
    """(how many lines, the last n lines of a tool's output, each as `  | line`)."""
    lines = output.rstrip("\n").splitlines()[-n:]
    return len(lines), "\n".join("  | " + line for line in lines)
