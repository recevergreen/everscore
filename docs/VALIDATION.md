# everscore 2 — validation checklist

What to check on a Mac and on a Windows PC before relying on the native
build at a game. Work down the list; note anything that looks or behaves
differently from the Python version. When something fails, send the log
files (see **Logs** at the end) — they say what the app found and did.

## Setup

### macOS
1. Unzip `everscore-…-macos.zip` and move `everscore.app` to Applications.
2. The build is not notarized, so macOS blocks the first launch. Either
   right-click the app → **Open** → **Open**, or in Terminal clear the
   quarantine flag from the app and the unzipped folder (the tools in it are
   blocked the same way):
   `xattr -dr com.apple.quarantine /Applications/everscore.app ~/Downloads/everscore-*-macos`
3. When asked, **allow** local network access. Without it the app can't hear
   or reach other everscores. (System Settings → Privacy & Security →
   Local Network, if you said no.)

### Windows
1. Unzip `everscore-…-windows-x64.zip` anywhere (e.g. `C:\everscore`). Keep
   `everscore.exe` and the `media` folder together.
2. SmartScreen may warn about an unrecognized app: **More info → Run anyway**.
3. Windows Firewall asks whether to allow everscore. **Tick both Private and
   Public** — campus networks are often classed as Public, and with only
   Private ticked the PC can send but not receive. (To fix later: Windows
   Security → Firewall → Allow an app through firewall → everscore.)
4. The Prolific USB-serial driver must be installed (it was for the Python
   version).

## Checks

### 1. Startup and look
- [ ] The splash video plays, then the window widens to show the control
      panel. (Windows: if the splash can't be decoded the app skips straight
      to the full window — note it, the log says why.)
- [ ] Starts in **Automatic + Listen** on macOS, **Automatic + Send** on
      Windows.
- [ ] Next to the Python version, the score bug and panel look the same:
      fonts, colors, digit artwork, team names. (Without the athletics fonts
      folder both use Noto Sans.)
- [ ] The ▲ ▼ ⟲ symbols on the buttons show (not empty boxes).

### 2. Scoreboard console (serial)
Console on, in basketball mode, Prolific cable plugged in.
- [ ] Score, clock, period, fouls and shot clock follow the console in
      Automatic + Send.
- [ ] Unplug the cable and plug it back in: updates resume within a few
      seconds.
- [ ] The log shows `receiving console data on …`. If it shows `no Prolific
      adapter found`, the port list above it says what was there instead.

### 3. Network
Sender (usually the Windows PC at the table) in Automatic + Send or Manual;
receiver (Mac) in Automatic + Listen, **Source IP empty**.
- [ ] The receiver follows the sender with no IP typed; the dot turns green.
- [ ] Machines on different subnets of the campus network still connect.
- [ ] With two senders running, a ▾ appears beside Source IP listing both;
      picking one switches to it, "Automatic" goes back.
- [ ] A Python everscore receiver still shows the new sender's feed, and the
      new receiver shows a Python sender's feed.
- [ ] The clock ticks evenly on the receiver (see **Timing** below).

### 4. Manual mode
- [ ] ▲ ▼ ⟲ for scores, fouls/sets and period; the receiver mirrors them.
- [ ] Clock: type MM and SS, Start, Stop; Counting Down and Counting Up.

### 5. Settings page (gear)
- [ ] Soccer / Volleyball / Basketball / Wrestling: artwork and labels
      change; soccer covers the sets column; the shot clock shows in
      basketball only.
- [ ] Presets: Save, pick, Delete; picking restores both teams' names,
      colors, logos and the font.
- [ ] Home/Away Color open the system color picker; Home/Away Logo open a
      file dialog; Team Name Font opens the system font picker.
- [ ] Geoduck Logo / Custom Logo; Select picks an image for the shot-clock
      box (in sports other than basketball).
- [ ] Clear Graphics resets names and logos.
- [ ] Quit and relaunch: settings and presets are kept.
- [ ] First launch on a machine that had the Python version: its colors,
      names and font are imported.

### 6. Projection and NDI
- [ ] Project: a window on the second display (fullscreen), or a 960×540
      window with one display; Esc or Stop closes it.
- [ ] NDI (only if the NDI Runtime is installed on Windows; bundled on
      macOS): an "Everscore" source appears in NDI tools / OBS.

## Timing

**At the console:** quit everscore, then in a terminal in the unzipped
folder:

    macOS:   ./everscore_probe auto --clock --record game.esr
    Windows: everscore_probe.exe auto --clock --record game.esr

Let it run through some live clock (ideally under a minute so tenths show),
then Ctrl-C. It prints every clock change with the gap since the previous
one, and a summary. Keep `game.esr` — it can be replayed later
(`everscore_probe --replay game.esr --clock`).

**On a receiving Mac:** quit everscore there, then run
`python3 clock_timing.py` (in the macOS package) while the sender's clock
runs. It prints the gap between updates as they arrive; Ctrl-C gives the
summary. Evenly spaced gaps (≈100 ms under a minute) with nothing missing is
the goal; gaps snapped to multiples of ~102 ms mean Wi-Fi broadcast delivery,
i.e. direct delivery isn't reaching this receiver.

## Logs

Each run writes a log beside the settings; the run before is kept as
`everscore.previous.log`.

- macOS: `~/Library/Application Support/The Evergreen State College/everscore/everscore.log`
- Windows: `%APPDATA%\The Evergreen State College\everscore\everscore.log`
  (paste that path into Explorer's address bar)
