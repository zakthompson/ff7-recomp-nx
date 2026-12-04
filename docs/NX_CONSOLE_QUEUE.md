# Console verification queue

Checks that need the real Switch 2 (or Switch 1), queued so that work never waits on the console.
Each entry lists the build to run, the steps, what to look for, and the log lines Claude reads
afterwards over FTP. Run them in order; one launch can often cover several entries.

Claude stages every build into `build/nx-stage` and uploads it once FTP is up. To set up a
check, Claude also sets `sdmc:/ff7-recomp-nx/config/env.txt`.

Status: **open** (not run yet), **passed**, **failed** (with a note), **superseded** (a later
build covers it).

## Open

### Q-M4a-1: relaunch probe (one NRO, two modes; `envSetNextLoad`) — open

Retires spec §9 risk 5: does the Switch 2's loader (hbloader under title takeover) honour
`envSetNextLoad`? Code resting on it is marked `PROVISIONAL until Q-M4a-1` (`src/nx/nx_exit.c`,
`nx_main.c`, `nx_platform.c`, `src/ffnx_port/quickmenu.cpp`).

- **Build:** `v2.0.10-137-g86817c1` (game NRO `build/nx-game/ff7-recomp-nx.nro`, staged in
  `build/nx-stage`; the stub launcher's title line shows this version).
- **env.txt** (`sdmc:/ff7-recomp-nx/config/env.txt`): no `FF7NX_RELAUNCH` line for steps 1–6;
  Claude adds `FF7NX_RELAUNCH=0` before step 7 and removes it after.
- **Zak's steps** (start each launch by holding R on a game, title takeover, as usual):
  1. Start FF7 Recomp NX from hbmenu. The stub text shows: `FF7 Recomp NX  v2.0.10-137-g86817c1`,
     "Launcher placeholder: …", `A  Play`, `+  Exit to the homebrew menu`.
  2. Press A. The game reaches the title: note roughly how many seconds that took.
  3. Continue to a field. Quick menu (Minus, then Plus) → **Quit to launcher** (row 7 of 8). The
     stub shows again.
  4. Press A. The game starts.
  5. Quick menu → **Quit to hbmenu** (the last row). hbmenu shows, with no error dialog.
  6. Start again from hbmenu, then press + on the stub. hbmenu shows.
  7. Claude sets `FF7NX_RELAUNCH=0`. Start: the game comes up with no stub. Quick menu → Quit to
     launcher: hbmenu shows.
  8. Claude removes `FF7NX_RELAUNCH=0` and replaces `game/ff7_en.exe` with a 4-byte file. Start,
     then press A. The boot error dialog shows (boot error 72; 71 if the 4-byte file already fails at
     the map step: either proves the path). Dismiss it: the stub shows. Press +.
     Claude restores the exe.
  9. Start again from hbmenu. On the stub, press HOME, then Close software. The app closes with no
     dialog, and the HOME menu stays.
- **What Zak should see:** no system error dialog at any step, apart from step 8's deliberate boot
  error dialog; each Play and Quit to launcher comes back on its own (no trip through hbmenu); steps 5,
  6 and 7 end in hbmenu; step 9 ends on the HOME menu with the app closed.
- **Log lines Claude reads** (`logs/nx.log`, one `==== nx boot ====` block per launch):
  - step 1: `nx: argv: [0] sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro`, `nx: mode launcher (no arguments)`,
    `nx: launcher: the stub launcher (version v2.0.10-137-g86817c1)`;
  - step 2: `nx: launcher: Play`, `nx: exit target requested: play`,
    `nx: next load: envSetNextLoad("sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro", "\"sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro\" --play") rc 0x0`;
    then the next block: `nx: argv: [0] sdmc:/… [1] --play`, `nx: mode game (--play)`,
    `nx: relaunched in N ms (next load: play)`;
  - every launch: the launch check's heap override (`nx: launch check: … heap override N MB`), equal on
    every launch (8991 MB on Zak's title), relaunched ones included;
  - step 3: `nx: exit target requested: launcher`, `… --launcher") rc 0x0`, then `nx: mode launcher (--launcher)`
    and `nx: relaunched in N ms (next load: launcher)`;
  - step 5: `nx: exit target requested: hbmenu`, `nx: exit to hbmenu: Quit to hbmenu, no next load`;
  - step 6: `nx: mode launcher (no arguments)` with no `relaunched` line, `nx: launcher: Exit`,
    `nx: exit to hbmenu: no next load`;
  - step 7: `nx: relaunch off (FF7NX_RELAUNCH=0) …`, `nx: mode game (no arguments)`, then
    `nx: exit to hbmenu: no next load`;
  - step 8: `nx: the game did not start: boot error 72` (or 71), then `nx: next load: envSetNextLoad(…, "\"…\" --launcher") rc 0x0`,
    then `nx: mode launcher (--launcher)`, `nx: launcher: Exit`.
  - step 9: `nx: mode launcher (no arguments)`, then `nx: launcher: the system asked the program to exit`,
    `nx: exit target requested: none` and `nx: exit to hbmenu: no next load` (a clean return to
    hbloader while the system's exit request is pending: the stub leaves by `exit(0)`, not by the
    game mode's `svcExitProcess`; M2-R22).
  - Not expected anywhere: `nx: exit: relaunch impossible (a thread is still running)`, `-> svcExitProcess`.
- **Failed means** (step 9): a system error dialog after Close software, or hbmenu loading into the
  closing app (hbmenu appears, or the app hangs or faults). The nx.log of step 9 looks the same either
  way: the two lines above are written before the return to hbloader, so the failure is on screen,
  not in that block. If the system ended the process before the logs closed, the next start's block
  says `nx: the previous run did not exit cleanly` and reads back its error report
  (`nx: the previous run was ended by the system: …`). The fix would be the game mode's path for a
  pending exit request (M2-R22) in the launcher too.

### Q-M4a-2: TLS spike (route 1 libnx `ssl`, route 2 curl + mbedTLS) — open

Decides how HTTPS works inside our libounce NRO (ruling M4a-R4), for M4b's mod catalogs and downloads.
Code resting on it is marked `PROVISIONAL until Q-M4a-2` (`src/nx/CMakeLists.txt` `FF7NX_TLS`,
`tools/nx/build_switch2.sh --bringup-tls2`, `tools/build_curl_switch2.sh`).

- **Builds:** `v2.0.10-142-g89e72c3`, two bring-up NROs (not the game NRO: Q-M4a-1's
  `/switch/ff7-recomp-nx/` is left alone, so both checks can run in one session, in either order):
  - route 1 (devkitPro's switch-curl 7.69.1 over the system's `ssl` service and its CA store):
    `build/nx-bringup/ff7nx-bringup.nro` → `sdmc:/switch/ff7nx-bringup/ff7nx-bringup.nro`
    (hbmenu: "ff7-recomp-nx bring-up");
  - route 2 (curl 8.14.1 + mbedTLS 2.28.10, curl.se's CA bundle `cacert-2026-12-03.pem` in the NRO's romfs):
    `build/nx-bringup-tls2/ff7nx-bringup-tls2.nro` → `sdmc:/switch/ff7nx-bringup-tls2/ff7nx-bringup-tls2.nro`
    (hbmenu: "ff7-recomp-nx bring-up TLS2"). hbmenu lists one NRO per folder, hence two folders.
- **env.txt:** none. The bring-up reads env.txt but ignores `FF7NX_RELAUNCH`, so whatever Q-M4a-1 left in it
  does not matter.
- **Zak's steps** (Wi-Fi connected; start each launch by holding R on a game, title takeover, as usual):
  1. Start "ff7-recomp-nx bring-up" from hbmenu. Five HTTPS GETs run before the bring-up's first frame: the
     screen stays as it is, normally for a few seconds (at most 5 x 30 s plus the system's name lookups). Don't
     press HOME meanwhile (the applet pump waits for the GETs). When the colours start to cycle, press +. hbmenu
     shows.
  2. Start "ff7-recomp-nx bring-up TLS2" the same way, wait for the colours, press +.
  - If either run shows an error dialog or crashes (route 1 links a library built for libnx into libounce, so a
    crash is a possible outcome), dismiss it, note which run and what it said, and still do the other run.
- **What Zak should see:** nothing to judge on screen: a still screen, then the colour cycle, then hbmenu after +.
- **Log lines Claude reads** (`logs/nx.log`, one `==== nx boot ====` block per launch):
  - the route: `[check] INFO tls: route libnx-ssl, libcurl/7.69.1 …` (route 1) and
    `[check] INFO tls: route mbedtls, libcurl/8.14.1 mbedTLS/2.28.10 zlib/1.3.1` (route 2), then
    `bringup: tls: build v2.0.10-142-g89e72c3; 5 GETs, VERIFYPEER 1, VERIFYHOST 2, NOSIGNAL 1, …`;
  - the init rcs: `[check] INFO tls: socketInitializeDefault rc 0x0`,
    `[check] INFO tls: nifmInitialize(NifmServiceType_User) rc 0x0`,
    `bringup: tls: internet connection rc 0x0: type 1 (1 Wi-Fi, 2 Ethernet), strength N, status 4 (4 connected)`;
    route 2 also `[check] INFO tls: romfsInit rc 0x0`, `bringup: tls: romfs:/cacert.pem: 189475 bytes`,
    `[check] INFO tls: csrngInitialize rc 0x0`; then
    `[check] INFO tls: curl_global_init(CURL_GLOBAL_DEFAULT) rc 0 (No error…)` (route 1's carries its libnx
    backend's own `ssl`/csrng/nifm init);
  - five lines per route, expected:
    `[check] PASS tls catalog: curl 0 http 200 ~119709 bytes in N ms (the body starts "<?xml")`,
    `[check] PASS tls setups: curl 0 http 200 ~3776 bytes in N ms (the body starts "{.  "")`, then three
    refusals, one per part of certificate checking (libnx `ssl` has separate DateCheck, PeerCa and HostName
    bits):
    `[check] PASS tls expired: curl 60 http 0 0 bytes in N ms (the certificate was refused as expected (curl 60))`,
    the same for `tls untrusted` (untrusted-root.badssl.com: the chain) and `tls wronghost` (wrong.host.badssl.com:
    the host name). curl 35 also passes for a refusal;
  - each GET's detail line `bringup: tls <name>: <curl's text>; N redirect(s), last URL …; ssl verify result N;
    first bytes "…"` (catalog: 1 redirect, last URL on `release-assets.githubusercontent.com`), then
    `bringup: tls: done in N ms; curl, nifm and sockets closed again`;
  - the summary `[check] summary: N PASS, 0 FAIL` (any FAIL is listed under it).
- **Decision (M4a-R4):** route 1 if its five `tls` lines PASS; else route 2 if its five PASS; else stop and ask
  Zak. Then Task 3 Step 7 (spec §6.6/§6.7, delete the losing route, NX_NOTES "TLS (M4a)"). These outcomes are
  not a route failure and do not switch to route 2 on their own: rerun that route, or stop and ask Zak:
  - a network-coded FAIL (curl 6, 7 or 28) on one or more GETs, all five included, whatever nifm's status said
    (status 4 with every GET at curl 6 is DNS or the uplink, not TLS): rerun with the network checked;
  - every GET skipped with `no network: GETs not run` (nifm's status was not 4): rerun with Wi-Fi up;
  - a refusal-expected GET that FAILs with a code other than 60/35 while its detail line names the certificate
    (the check did refuse, through another code): Claude reads the curl text and asks Zak before judging.
- **Failed means:**
  - a `[check] FAIL tls …` line not covered above. A refusal GET failing with `certificate verification is off`
    means that route accepted a bad certificate (`expired`: no date check; `untrusted`: no chain check;
    `wronghost`: no host-name check). The verdict text reads "the expired certificate was accepted" for all
    three refusal GETs (to be reworded in Step 7). Route 2 with curl 77 means the CA bundle did not load from romfs;
  - a crash or error dialog: no `tls` lines (or not all five) in that run's block, or the next boot's block says
    `nx: the previous run did not exit cleanly` (with the error report read back). That route fails.

## Done

- M2 rounds 1–4 (2026-12-02/03): all passed. See NX_NOTES "M2 console bring-up".
- M3 console pass (2026-12-03, Switch 2, builds 1-3: v2.0.10-110-g326b23e, v2.0.10-122-gb66bca1, v2.0.10-123-gc236667). Summary in NX_NOTES "M3"; the full console results are in the SDD folder.
- Q-M3-1 (2026-12-03, build 1 v2.0.10-110-g326b23e): passed. Bring-up 50 PASS / 0 FAIL including detach; the game reaps detached threads. Doc fixes: the bring-up NRO lives at `/switch/ff7nx-bringup/ff7nx-bringup.nro` (hbmenu lists one NRO per folder), and it runs until Plus is pressed, not "to an end".
- Q-M3-2 (2026-12-03, build 1): passed. The fatal dialog stayed up; after OK all 21 threads ended and the heap was restored.
- Q-M3-3 (2026-12-03, build 1): passed. Steady 60 FPS in field, battle and menu (p99 <= 18 ms); spikes only at transitions.
- Q-M3-4 (2026-12-03, builds 1-2): passed. Manual save/load (build 1: depth 6560, shims 250/250); scripted launch A (build 2): save 27 MB in 0.6 s, load at the same depth, savemap checksum equal, 5 refusal checks passed, exit 0 after 15.9 s; quickboot `resume 1` loaded slot 1 (build 2, launch B). A state made by another build is refused by design, so resume needs a state from the same build. The savestate script runs during the train-arrival scene (before player control), so its 2 s walk moves nothing (minor, deferred: a wait-for-control step).
- Q-M3-5 (2026-12-03, build 1): passed. DataTest redirect, HextTest including the delayed write, profile; the game offers Save.
- Q-M3-6 (2026-12-03, build 1): passed. Logos and the opening FMV play; `sqlogo.avi` is absent in the Steam install (expected).
- Q-M3-7 (2026-12-03, build 1): passed. Limiter engaged at most once per second, one stall, one underrun, audio fine; HOME during a battle and back OK. Doc fix: HOME uses the system suspend, so no focus-park/paused/resumed lines are logged (do not expect them).
- Q-M3-8 (2026-12-03, build 2): passed. Rumble on the Pro Controller and the handheld Joy-Con (boosters rumble=2).
- Q-M3-9 (2026-12-03): build 2 failed (the overlay drew nothing: FFNx `Overlay::Render` looped on ImGui 1.92.9's always-0 `CmdListsCount`); fixed by nx-0012 (c236667); build 3 (v2.0.10-123-gc236667) passed. Docked 3840x2160 scale 6 and handheld 1920x1080 scale 3, both readable; speed 1-3x, Game menu (Triangle), save/load slot 3, Quit exit(0); FFNx.log `overlay: first frame drawn: 1 draw list(s), 460 vertices ... 2 draw call(s) in view 255`. Known behaviour (final review) then: the menu did not pause the game (in battle the ATB gauges kept filling while it was open). The menu now pauses the game (FF7_QUICKMENU_PAUSE, on by default; NX_NOTES "In-game quick menu"); the pause on the console is Q-M3-15 (open).
- Q-M3-10 (2026-12-03, build 2, docked): passed. 30 minutes: exit 0 after 1825.7 s, 107608 frames, saves 10 / loads 10, heap free 2144-2150 MB (one +4 MB step at minute 26, flat after), threads 9 flat, p50 16.7 ms, p99 19.7-20.9 ms. No battle reached from the slot. Observation: each minute's max frame is ~75-101 ms even without a state cycle (open in NX_NOTES "M3").
- Q-M3-11 (2026-12-03, build 2): passed. The built-in font fix applied once with the test hext neutralised (`[font] letter widths m w M W 8 -> 10`), text overlap gone; 5 saves in a row to slot 1, 0 failures; the Horizon rename returns EEXIST (errno 17) and the helper's fallback logged once.
- Q-M3-12 (2026-12-03): (a) passed on build v2.0.10-131-g1c978eb. Continue from a save in the first reactor (field 124, nmkin_4) started the field music at once (FFNx.log `ff7_field_music_id_to_midi_id: field_music_id=1`, `NxAudioEngine::playMusic: MAKORO`, `ff7_play_midi: music_id=6`). (b) seen on builds 2-3: no music after Continue from an md1stin save until the first battle. That is the original game's behaviour (the exe skips field 0x74 at 0x00613C74), and Zak chose to leave it.
- Q-M3-14 (2026-12-03, build v2.0.10-131-g1c978eb): passed. A state was saved in a battle, then the game was quit and relaunched. Loading it at the title was refused by design. After Continue, the load made the 250 shims at the load's check (`[shims] made 250 (at the load's check; the state lists 250)`), loaded at host stack depth 6560 (saved at 6560) with 0 missing, and went back into the battle. No boot-time shim registrar is needed.
- Q-M3-15 (2026-12-03, build v2.0.10-131-g1c978eb): passed. The menu held the game in the field and in battle: ATB stood still, there was no jump at the close, sound paused and resumed cleanly, and the opening FMV carried on in time (Zak). ff7.log has a `paused`/`resumed` pair for every opening, at 59-60 rounds a second (e.g. `resumed (mode 1 battle) after 1.7 s held (101 rounds)`). Launch 1's ff7.log rotated away, so the FMV step rests on Zak's eyes.
- Q-M3-13 (2026-12-03, build v2.0.10-131-g1c978eb): passed by Zak's ruling. The play session was about 12 minutes over 3 launches, all clean exits (return to hbloader), covering the pause, the battle state after a relaunch, and Continue music. The other gate items had passed on the console earlier the same day (Q-M3-3 frames, Q-M3-4 states, Q-M3-5 mods, Q-M3-9 quick menu and booster, the 30-minute Q-M3-10 soak). Zak waived a by-hand new game to the Sector 7 slums: the soak covers leaks, and frame pacing will be watched in later milestones. Frames in this session: battle 0.37-0.58% over 25 ms (p99 median 17-21 ms). Field 1.0% and 1.85% over 25 ms; most of the latter is five 5 s windows of frames at exactly ~200 ms, cause unknown (open in NX_NOTES "M3"). The frame-log pump's "window took" stayed at or under 0.17 ms.
