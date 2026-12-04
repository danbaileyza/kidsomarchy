# Kids Omarchy

Omarchy for kids: control without stopping curiosity. Kids get videos a grown-up
picked, with no recommendation feed, a Workshop where an AI builds games and
toys *with* them, and Quests that teach them the computer and then coding.

Built on upstream Omarchy's kids work (child accounts, parent password, screen
time) rather than replacing it. The review of existing projects and the
reasoning is in [`REVIEW.md`](REVIEW.md); the design is in
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md).

## Status

| Piece | State |
| --- | --- |
| `kidsd`, the service kids' apps talk to | Works in development; tested against a fake API |
| `kidsctl`, parent settings | `models`, `show` and `set workshop.*` work |
| Kids Home (opens at a kid's login: Kids TV, Workshop, Websites and Games pages with big tiles, log out) | Built and checked off-screen; not yet seen in a real kid login |
| Kids TV | Plays approved videos with the guard on, tested on this machine |
| Workshop read-aloud (🔊 per reply; automatic for ages 7 and under) | Built and tested with Qt's mock engine; needs `sudo pacman -S flite` |
| Workshop app | Works end to end, including one real Opus 5.5 build ($0.06); the preview is proven sealed by a hostile-page test |
| Quests | Not started |
| Packaging, install | `bin/install` builds a release package (tests run during the build) and installs it; not installed on a real machine yet |
| Kids' browser policy (youtube.com and feeds blocked, or allowlist only) | `kidsctl browser apply` writes it; checked in a real kid account: YouTube blocked, other sites open, the parent unaffected |
| Adding kids and videos | `kidsctl kid add` and `kidsctl video add` (any YouTube link); no playlists, channels or "ask for a video" queue yet |
| No terminal for kids (`desktop.terminal`, off by default, on per kid) | `sudo kidsctl programs apply` blocks the terminal apps per kid, and gives the kid a login shell that refuses a text login (Ctrl+Alt+F3) but still starts the desktop |
| Other browsers (Firefox, Brave, Zen and others) | Blocked for kids by `programs apply`: the browser rules are Chromium's |
| Screen time (`time.daily_minutes` per kid: warnings, then log-out; `kidsctl time add` for extra) | Built; checked with tests and a dry run against this laptop's logind, not yet with a real kid session |
| Transcripts and flags for parents | `sudo kidsctl transcripts [--flags]`; no notification yet |
| `yt-dlp` (installed by Omarchy; what lets `mpv` play YouTube links) | `sudo kidsctl programs apply` blocks it per kid (checked in a real kid account), and a pacman hook keeps it blocked after updates. A kid who downloads their own copy gets around it |

## Build and test

Needs Omarchy's Qt toolchain plus `qt6-webengine`.

```sh
bin/build
bin/test
```

## Install

```sh
bin/install          # builds, tests and installs the package (asks for your password)
```

It shows a progress bar while it builds, then runs `kidsctl setup`, which
looks at what's already done on this computer and lists only the steps that
are left, each explained, with the command to run. Run `kidsctl setup` again
after each step, or any time. The steps, in order:

- **Add each kid:** `sudo kidsctl kid add jamie --name Jamie --age 7`
- **Create their accounts:** ordinary accounts, not admins
- **Turn off automatic login,** so a kid doesn't land in your account
- **Switch to the login screen with names,** so kids can pick their own
- **Add your Anthropic API key** for Workshop (Kids TV works without it)
- **Start the service:** `sudo systemctl enable --now kidsd`
- **Finish Omarchy's setup** inside each kid's account
- **Quiet Omarchy's grown-up notifications:** `sudo kidsctl desktop apply`
- **Turn on the blocks:** `sudo kidsctl browser apply`, `sudo kidsctl programs apply`
- **Add videos:** `sudo kidsctl video add <YouTube link> --title "..." [--kid jamie]`

The package installs `kidsd`, `kidstime`, `kidsctl`, `kidshome`, `kidstv` and `workshop`, the
service and its `kidsd` account, launcher entries, and a pacman hook that
re-applies the blocks after updates. Kids TV and Workshop are release builds:
no `--dev` switches, and they trust only the `kidsd` account.

## Parent settings

```sh
kidsctl models                                   # models you can choose
kidsctl show                                     # each kid's settings
kidsctl set workshop.model claude-opus-5-5       # every kid (the default)
kidsctl set workshop.model claude-sonnet-5-5 --kid sam
kidsctl set workshop.daily_budget_usd 1.00 --kid jamie
kidsctl set workshop.hours 15:00-19:00
kidsctl set workshop.effort high
kidsctl set workshop.refusal_fallback false

kidsctl browser groups                           # what can be blocked
kidsctl set browser.block_groups youtube,youtube-mirrors,feeds
kidsctl set browser.mode allowlist --kid jamie    # only approved sites
kidsctl set browser.allow nasa.gov,ducksters.com --kid jamie
sudo kidsctl browser apply                       # write the Chromium policies (browser.* changes apply this by themselves)
kidsctl browser status

kidsctl set time.daily_minutes 90 --kid alex   # screen time per day (off by default)
kidsctl set time.weekend_minutes 150 --kid alex # weekends (default: the same)
kidsctl time                                     # today's use for each kid
sudo kidsctl time add 30 --kid alex            # extra time, today only
kidsctl set desktop.games gcompris,ktuberling --kid alex   # her Games page (default: every installed game)
sudo kidsctl set desktop.terminal true --kid sam # a terminal for sam (off by default); applied at once
sudo kidsctl programs apply                      # block yt-dlp and other browsers, and terminals where off
kidsctl programs status
```

Settings live in `/etc/kidsomarchy/settings.json`
([example](data/settings.example.json)); pass `--settings` to use another
file.

## What it can't stop

Kids Omarchy is made for younger kids on a shared laptop: it keeps them in
the parts you've chosen, and away from the obvious ways out. It is not a
locked-down machine, and a determined, older kid will find gaps. Known ones:

- **Anything a kid downloads or carries in.** Chromium blocks downloads for
  kids, but a USB stick, or a program fetched some other way, isn't covered.
  Nothing filters the network outside Chromium.
- **Screen time counts time logged in with the screen showing,** including
  time at the lock screen, because Omarchy's lock doesn't tell the system the
  screen is locked. A kid whose time is up can still log in, and is logged
  out within about 30 seconds.
- **Only Chromium has the browser rules.** Other browsers that come with a
  package are blocked; one a kid gets some other way isn't.
- **Your password.** Anyone who knows it can change everything. Keep it to
  yourself, and don't use automatic login (`kidsctl setup` warns about it).
- **The blocks are re-applied after every package update** by a pacman hook.
  If one fails, `kidsctl setup` and `kidsctl programs status` show what's open.

MIT licensed. Not affiliated with Omarchy, 37signals or Anthropic.
