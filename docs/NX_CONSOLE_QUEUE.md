# Console verification queue

Checks that need the real Switch 2 (or Switch 1), queued so that work never waits on the console.
Each entry lists the build to run, the steps, what to look for, and the log lines Claude reads
afterwards over FTP. Run them in order; one launch can often cover several entries.

Claude stages every build into `build/nx-stage` and uploads it once FTP is up. To set up a
check, Claude also sets `sdmc:/ff7-recomp-nx/config/env.txt`.

Status: **open** (not run yet), **passed**, **failed** (with a note), **superseded** (a later
build covers it).

## Open

(none yet: the M3 work is being planned)

## Done

- M2 rounds 1–4 (2026-12-02/03): all passed. See NX_NOTES "M2 console bring-up".
