# A window for the builder (0.3.0)

Date: 2026-12-29. Status: approved by the maintainer, 2026-12-29. A fresh reviewer read the draft, and their
points are worked in.

"Decided" marks what the maintainer said or approved in the conversation of 2026-12-29. "My call" marks what the
author of this document filled in: open to correction.

## 1. Intent

Today a player starts the builder in a console window and answers questions in text. The maintainer: "People are
intimidated by the command line and expect an exe or Mac app they can double click on that provides a browse option for
files if they're not found."

0.3.0 gives the builder a window. The build itself does not change: the same steps, the same files on the card, the
same speed in the game.

**It succeeds when** someone who has never used a terminal downloads the package on Windows or a Mac, opens it with a
double-click, and gets the game onto their console without typing anything but, if they choose Wi-Fi, the address.

## 2. Goals, non-goals, anti-goals

**Goals (decided)**
- Double-click to open: an `.exe` on Windows, a signed and notarized app on macOS. No terminal.
- The game folder is found in Steam where possible, else chosen with Browse.
- The SD card's folder is chosen with Browse. The FTP address is typed.
- The window checks for a newer release and links to it.

**Non-goals**
- Updating itself (decided): the link to the latest GitHub release is enough.
- Building on the console (decided): the compiled build's speed is not to be given up.
- A signed Windows program (decided, as proposed): "Windows protected your PC" stays, and the README explains it.
- An installer (decided, as proposed): downloads stay zips.
- FF7 styling (decided, as proposed): a plain, native window, light or dark as the system is.
- Other languages for the window's own text, managing mods or settings from the PC, finding the console on the network
  by itself (my call).

**Anti-goals: failures even if it works**
- A different game file from the window than from the command line.
- A technical message where a player needs a plain one, or a plain one that hides the reason.
- Anything about the player or their PC sent anywhere. The update check asks GitHub for the latest release and nothing
  else.

## 3. Approaches

1. **Qt (PySide6) in the existing Python builder. Picked by the maintainer.** Native file dialogs, at home on all three
   systems, dark mode included, one program. Costs 20 to 40 MB more to download (a guess; to be measured).
2. Tk, which comes with Python: almost no extra size, but it looks dated.
3. A web page in an app window: the most freedom over the look, but it relies on each system's own web component.

Building on the console instead was considered first and rejected by the maintainer: a small translator there could make
slower code than today's compiler.

## 4. What the player sees

### 4.1 The page (decided)

One page, not a wizard:

```
┌ ff7-recomp-nx builder ────────────────────────────┐
│ Version 0.3.1 is available.     [Download page]   │  only when there is one
│                                                   │
│ Your game   …/common/FINAL FANTASY VII  [Browse…] │
│             ✓ Found in Steam                      │
│ Console     (•) Switch   ( ) Switch 2             │
│ Send to     (•) SD card  E:\            [Browse…] │
│             ( ) Wi-Fi (FTP)  [192.0.2.20:5000   ] │
│ Languages   [x] English (always)   [ ] French     │
│             [ ] German  [ ] Spanish               │
│                                           [Build] │
└───────────────────────────────────────────────────┘
```

- **It remembers the answers** (decided), so an update is: open the new version, press Build. The answers stay in
  `last.json` in the builder's data folder, in today's format, and the caches stay where they are: someone who used the
  text questions of 0.2.x finds their answers and keeps their finished work.
- **Build stays off until everything is valid** (decided), and what is wrong is said beside its field.
- **Both targets are remembered** (my call), the SD card's folder and the address, not only the one used last.
- **The first time** (my call): the game as found, English ticked, SD card selected with no folder, and **no console
  selected**, since the wrong console costs a 20-minute build. If Steam holds several copies, the first valid one is
  shown, and Browse chooses another.
- **The game's check** is the builder's own (`check.py`), run off the window's thread since it reads the whole exe. All of
  it runs here: the test for `ff7input.cfg`, today made only once a build has started, joins `check.py`. Its messages go
  beside the field: the 2013 edition, a damaged copy, or no game there. A copy that Steam has but that can't be used is
  named with its reason (today it counts as not found). When nothing is found: how to find
  the folder in Steam (Manage > Browse local files).
- **The SD card** (my call): any existing folder is accepted, as today. If it holds neither a `switch` nor an
  `atmosphere` folder, a note says that it doesn't look like a Switch's SD card, and Build stays on. Too little free
  space on the card or on the PC is said before the build starts.
- **English is always included** (my call): ticked and locked. The game doesn't start without its files, whatever other
  language is chosen. Today's builder lets a player leave it out, and the console then refuses the card. The command line
  adds it too and says so. Unticking another language later doesn't delete it from the card.
- **Wi-Fi** (my call): the address is checked for its form while typing. Pressing Build first tries to reach the
  console. If it doesn't answer, the player can go back or build anyway and send the files at the end.
- **A small line at the bottom** (my call): the version, a link to the project's page, and Licences, which opens the
  folder with the licence texts.

### 4.2 During the build (decided)

```
┌───────────────────────────────────────────────────┐
│ Step 2 of 4: Building the game for Switch         │
│ ██████████████░░░░░░░░░░░░░░  48%                 │
│ About 10 minutes left in this step                │
│ ▸ Show details                           [Cancel] │
└───────────────────────────────────────────────────┘
```

- **Four steps** (my call): translating the game's code; building the game (compile and link); preparing the files;
  copying to the SD card, or sending over Wi-Fi. A step with nothing to do goes by at once.
- **The bar is one bar for the whole run and never goes back.** The time left is for the
  current step and says so, since nothing in a build tells how fast the card or the Wi-Fi will be (my call). It appears
  once it can be judged from this run, never from a fixed guess.
- **Show details** opens the lines that `builder.log` gets.
- **Cancel** stops everything the build started, within a few seconds. The next build goes on from the finished work,
  as today.
- **The computer stays awake** while a build or a transfer runs. The screen may turn off.
- **While files go to the card,** Cancel asks first and says that the card will be incomplete until they are all there (my
  call). Afterwards the window says the same, with Try again.
- **Closing the window during a build** asks first, then does what Cancel does (my call).
- **A second copy of the program** brings a plain message, not a second build in the same folders (my call).

### 4.3 At the end

- **Done:** what to do next, for the chosen target: eject the card (for the SD card), then hold R while starting a game to
  open the homebrew menu, choose ff7-recomp-nx, press Play.
- **The copy or transfer failed:** the reason, and Try again, which repeats only that part (decided). The address or
  folder can be changed first (my call), as a console's address changes between days.
  **Only files that aren't on the card yet are sent, also after such a change** (my call): the builder leaves a small file
  with a random name in it on the card and knows the card by that. Today a new address or drive letter sends all 3 GB
  again. A card without that file is handled as today.
- **Anything else failed:** the reason in plain words, and a button that opens the log's folder for a bug report
  (decided). A second button returns to the page.

Each known failure has a plain sentence of its own: the disk or card is full, the card was taken out, the console can't
be reached, the server closed the connection, the package is incomplete, the antivirus or system stopped the compiler.
What is not known shows the builder's last error line as it is, with the log button.

### 4.4 The update check (decided)

Once at each start, off the window's thread, it asks GitHub's public API for the repository's latest release. A newer
version shows the banner, and its button opens that release's page in the browser. Offline, refused or unreadable: nothing
appears, and the log says why. Drafts and pre-releases never count. A developer's build (version `dev`) does not ask.
The secure connection has to work in the packaged app on each system, where Python may bring no certificates of its own:
tested from the package, as a failure is silent by design. The request carries no name, no identifier and no more than a generic client name.

## 5. How it is built

**The window runs the build as a separate process: the same command-line builder that scripts use** (my call). So there is
one build path, a crash in it cannot take the window along, Cancel can stop the whole process tree, and "the same file
from both" holds by construction. The window adds nothing to the build but its options.

- **Progress.** The builder gets an option that makes it print, beside its log lines, lines a program can read: the step,
  how far it is, and at the end the kind of failure. Compiling already counts its files and the copy its files; bytes
  are the better measure for the copy, since movies are large. The log's wording is not an interface: the window never
  reads meaning from it.
- **A Wi-Fi transfer never leaves half a file under its real name** (my call), as the copy to a folder already doesn't:
  sent under another name, then renamed. Today a transfer that breaks off can leave a cut-off settings file, which later
  transfers keep as the player's own. The console's file system doesn't rename onto an existing file, so the old one goes
  first, and what a break between the two leaves is repaired by the next transfer.
- **There is always a log** (my call), also when the build is refused before it makes its folders, and one for the window
  itself (the update check's reason goes there).
- **Without Qt.** The form's rules (what is valid, what the messages are, the options they make), the progress's
  arithmetic, the update check and `last.json` are plain Python that knows nothing of Qt, so that they are tested without
  a window. `guided.py`'s reusable parts (the data folder, the answers, the path clean-up) move there.
- **The text questions go away** (decided). Started from a terminal with no options, the command-line program prints its
  short help and says that the app beside it has a window. All its options and exit codes stay.

## 6. The packages

- **Names of the zips:** unchanged (`ff7-recomp-nx-<V>-<os>.zip`).
- **Windows and Linux** (decided): the zip's folder holds the app, a readme and one folder with everything else: the
  command-line builder, LLVM, the kits, Qt and the licences.
- **macOS** (decided): the zip holds just the app; everything else is inside it, the readme and the licences too. It is
  signed with the maintainer's Developer ID and notarized as today, and the ticket is stapled to the app, so its first
  start needs no network.
- **The command line's place changes** with this. `docs/BUILDER.md` gives the new paths, and the release notes say so.
- **macOS asks the player for permission** the first time an app reads a removable disk or talks to the local network;
  Terminal had these already. The app says in those prompts why it asks. macOS doesn't tell a
  program that access to the local network was refused, so when a Mac can't reach the console, the message names this as a
  possible cause and says where to allow it. A refused removable disk can be recognised, and is said.
- **Messages that send a player to Terminal** (today's `xattr` advice when macOS stops the compiler) get a way out that
  needs none.
- **Windows:** no console window may flash up, neither the builder's nor a compiler's.
- **Systems:** as today: Windows 10 and 11 (x64), macOS 14 or later on Apple silicon, Ubuntu 22.04 or newer. One Qt
  version is pinned for all of them: **older than 6.12**, which needs macOS 14.4 and is the last with Windows 10 (Qt's
  "Supported Platforms", read 2026-12-29). 6.8 supports all of these systems. Only the Qt parts that the window needs are
  packed.
- **Licences:** Qt and PySide6 are used under the LGPL/GPL, which fits the project's GPL-3.0. Their notices and licence
  texts join the package's, and their sources the release's source archive.
- **Linux stays marked untested** until someone has run it on a real PC.

## 7. How it is checked

- **By program, on all three systems, before a release:** the parts without Qt; the window itself without a screen
  (each state of 4.1 to 4.4, driven by a stand-in for the builder, with success, each failure, Cancel and Try
  again); transfers that break off at any point, and the one after;
  the unzipped package's self-test, which now also opens the window; on macOS Gatekeeper's answer for the app.
- **On the Mac here:** a full first build, a cancel in the middle of compiling and the build after it, and the game file's
  checksum equal to the command line's.
- **By the maintainer, before publishing:** on a Mac and on a Windows PC, from the downloaded zip: open it, choose, build,
  and play the result, once to an SD card and once over Wi-Fi, with one
  Wi-Fi transfer cancelled and tried again. Screenshots of the window come before that, for the look
  and the wording.

## 8. Documents

The README's install section becomes: download, unzip, open, choose, Build, with a picture of the window. The macOS
Terminal steps go. `docs/BUILDER.md` keeps the options, `docs/RELEASING.md` gets the new checks, and the roadmap line
is ticked.

## 9. Left to the builder

The exact names of files, modules and the readable progress lines; the layout inside the one folder; how the process tree
is stopped and the computer kept awake on each system; the weights behind the bar; the wording of the messages, within
section 4; the Qt version, within section 6.
