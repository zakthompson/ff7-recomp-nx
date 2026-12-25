"""boosters.cpp's movie_disc (upstream 2.0.74, #163): the disc a field movie is on, from the story moment and the save's disc."""
import os
import re
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BOOSTERS = os.path.join(ROOT, "src", "ffnx_port", "boosters.cpp")

MAIN = r"""
#include <cstdio>
%s
int main() {
    static const int last[4] = { 0, 0x35, 0x3C, 0x1D };   // the discs' lists begin at 0x14 and have 34, 41 and 10 movies
    const auto on = [](int d, int m) { return d >= 1 && d <= 3 && m <= last[d]; };
    // moment, movie: the disc for a save that says 1, 2, 3
    static const int rows[][5] = {
        {538, 0x13, 1, 2, 3}, {538, 0x14, 1, 1, 1}, {538, 0x2D, 1, 1, 1}, {538, 0x3C, 2, 2, 2},
        {664, 0x13, 1, 2, 3}, {664, 0x14, 1, 2, 3}, {664, 0x2D, 1, 2, 1}, {664, 0x3C, 2, 2, 2},
        {700, 0x13, 1, 2, 3}, {700, 0x14, 2, 2, 2}, {700, 0x2D, 2, 2, 2}, {700, 0x3C, 2, 2, 2},
        {1600, 0x13, 1, 2, 3}, {1600, 0x14, 1, 2, 3}, {1600, 0x2D, 1, 2, 2}, {1600, 0x3C, 2, 2, 2},
        {1999, 0x13, 1, 2, 3}, {1999, 0x14, 3, 3, 3}, {1999, 0x2D, 1, 2, 2}, {1999, 0x3C, 2, 2, 2},
    };
    int bad = 0;
    for (const auto &r : rows) for (int d = 1; d <= 3; d++) if (movie_disc(d, r[0], r[1]) != r[1 + d]) {
        printf("FAIL disc %%d, moment %%d, movie 0x%%02X: %%d, not %%d\n", d, r[0], r[1], movie_disc(d, r[0], r[1]), r[1 + d]); bad++;
    }
    // everywhere: a movie some disc has is on the disc it answers (also for a damaged disc number); others leave the disc alone;
    // a save whose disc is the story's is never changed for a movie of that disc
    for (int moment = 0; moment < 2100; moment++) for (int movie = -1; movie < 0x50; movie++) for (int d = 0; d < 6; d++) {
        const int r = movie_disc(d, moment, movie);
        const bool listed = movie >= 0x14 && movie <= 0x3C;
        const int story = moment < 664 ? 1 : moment < 700 ? 0 : moment < 1600 ? 2 : moment < 1999 ? 0 : 3;
        const bool ok = !listed ? r == d : on(r, movie) && !(on(d, movie) && (d == story || !story) && r != d);
        if (!ok && bad++ < 10) printf("FAIL disc %%d, moment %%d, movie 0x%%02X: %%d\n", d, moment, movie, r);
    }
    if (!bad) printf("ok\n");
    return bad != 0;
}
"""


def test_movie_disc(tmp_path):
    cc = os.environ.get("CXX") or shutil.which("clang++")
    if not cc:
        pytest.skip("no clang++")
    m = re.search(r"^int movie_disc\(.*?^}\n", open(BOOSTERS).read(), re.S | re.M)
    assert m, "movie_disc is not in boosters.cpp"
    src, exe = tmp_path / "t.cpp", tmp_path / "t"
    src.write_text(MAIN % m.group(0))
    subprocess.run([cc, "-std=c++20", "-O1", "-g", "-w", str(src), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
