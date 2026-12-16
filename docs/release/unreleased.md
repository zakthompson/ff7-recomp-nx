# Changes since the last release

What the next release carries, for its notes (`docs/RELEASING.md`, step 4 of the release), and the user-facing
documents to update in the docs commit that records the published release (they describe the released build, so
they change when it ships).
Empty this list after the release.

## Since 0.1.0

- **Debug watchers stop at the exit (2026-12-16).** With `FF7_WATCHDOG` (or `FF7_MEMDIFF`, `FF7_WATCH`) in
  `config/env.txt`, every Quit ended at the HOME menu and Quit to launcher did not relaunch: the watcher thread never
  ended. The teardown now stops them. Notes: only for testers who set these switches.
- **A crashed game run's log is kept as `logs/ff7.crash.log` (2026-12-16).** ff7.log keeps one run back, so a crash's
  log was gone after two starts. At release, update:
  - `README.md` (the bug-report section's log list): add `ff7.crash.log` (the crashed game run's log) beside
    `crash.txt`, and drop "which keeps a crash's log after you start the app again" from `ff7.prev.log`;
  - `.github/ISSUE_TEMPLATE/bug_report.yml` (the logs field): the same.
