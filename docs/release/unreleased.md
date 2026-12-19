# Changes since the last release

What the next release carries, for its notes (`docs/RELEASING.md`, step 4 of the release), and the user-facing
documents to update in the docs commit that records the published release (they describe the released build, so
they change when it ships).
Empty this list after the release.

## Since 0.1.0

- **Echo-S's Day Night (and any mod that turns on FFNx's day/night clock) no longer crashes at Play (2026-12-19).**
  FFNx read the clock's addresses from the mod's config as console addresses; they are game addresses. Notes: a fix
  for players; nothing in README to update.
- **Debug watchers stop at the exit (2026-12-16).** With `FF7_WATCHDOG` (or `FF7_MEMDIFF`, `FF7_WATCH`) in
  `config/env.txt`, every Quit ended at the HOME menu and Quit to launcher did not relaunch: the watcher thread never
  ended. The teardown now stops them. Notes: only for testers who set these switches.
- **A crashed game run's log is kept as `logs/ff7.crash.log` (2026-12-16).** ff7.log keeps one run back, so a crash's
  log was gone after two starts. A run closed from HOME (no crash report) is kept as `logs/ff7.closed.log` instead, so
  it does not replace a crash's. At release, update:
  - `README.md` (the bug-report section's log list): add `ff7.crash.log` (the crashed game run's log) and
    `ff7.closed.log` (a game run closed from HOME, such as after a freeze) beside `crash.txt`, and drop "which keeps
    a crash's log after you start the app again" from `ff7.prev.log`;
  - `.github/ISSUE_TEMPLATE/bug_report.yml` (the logs field): the same.
- **A "could not start: cannot reserve the guest window" now says why in nx.log (2026-12-16).** The reservation's
  reason and the alias region's state are logged (`[ffnx] guest_mem said:`, `[ffnx] at the failure:`), and every
  start logs where the window went. Notes: nothing to update for players; mention it under fixes for testers.
- **Debug mode (2026-12-16).** Settings > Troubleshooting > Debug mode (env.txt `FF7_DEBUG=1`) turns on the crash
  diagnostics below and the watchdog. At release, the README's bug-report section and the issue form: "if the game
  crashes, turn on Debug mode, play until it crashes again, and attach logs/trail.crash.txt too".
- **FF7_TRAIL, a crash flight recorder (2026-12-16).** `FF7_TRAIL=1` in `config/env.txt` records where each
  instrumented thread is (bgfx and Vulkan calls, texture and mod file loads, audio) in `logs/trail.txt`; after a crash
  it is kept as `logs/trail.crash.txt`. Notes: for testers chasing a crash; at release, add `trail.crash.txt` to the
  README's bug-report log list and the issue form, as "if you set FF7_TRAIL".
