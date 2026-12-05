# Architecture

Kids Omarchy is a set of apps and one background service that sit on top of
Omarchy. Accounts, the parent password, screen time and the lock screen come
from upstream Omarchy's kids work (omacom/omarchy #9750, #11196, #16920);
this project adds what upstream doesn't: Kids TV, Workshop and Quests. See
`REVIEW.md` for how we got here.

Everything is C++ and Qt, built with qmake, like Omarchy's own apps. There is
no official Anthropic SDK for C++, so Workshop talks to the Messages API over
plain HTTP (`core/anthropic.cpp`).

## Pieces

```text
                     kid's session (their own Unix account)
  ┌──────────┐  ┌──────────┐  ┌──────────┐
  │ kidstv   │  │ workshop │  │ quests   │      apps the kid uses
  └────┬─────┘  └────┬─────┘  └────┬─────┘
       │ JSON lines over /run/kidsomarchy/kidsd.sock
       ▼             ▼             ▼
  ┌─────────────────────────────────────────┐
  │ kidsd  (system user "kidsd")            │──► api.anthropic.com
  │  who is asking: SO_PEERCRED uid → kid   │    (key held only here)
  │  settings, model allowlist, ledger,     │
  │  Workshop conversations, transcripts    │
  └─────────────────────────────────────────┘
       ▲
       │ edits /etc/kidsomarchy/settings.json
  ┌──────────┐
  │ kidsctl  │  the parent's command (sudo; later `omarchy-parent`)
  └──────────┘
```

| Directory | What |
| --- | --- |
| `core/` | Static library: settings, model catalog and prices, ledger, identity, Workshop conversation, HTTP client |
| `kidsd/` | The daemon |
| `kidsctl/` | Parent settings command |
| `kidstv/` | Kids TV app |
| `workshop/` | Workshop app: chat, confined file tools, sealed preview (see its README) |
| `quests/` | Not started; see its README |
| `data/` | `models.json` (allowlist and prices), the Workshop system prompt, an example settings file |
| `systemd/` | Service unit and sysusers entry |
| `pacman/` | Hook that re-blocks `yt-dlp` after updates |
| `pkgbuild/` | The Arch package (`bin/install`) |
| `tests/` | Qt Test suites; `bin/test` runs them offscreen |

## Trust boundaries

**Kid → kidsd.** The socket is open to every local account, and the daemon
asks the kernel who connected (`SO_PEERCRED`). Each kid has their own
account, so a kid can't pretend to be a sibling, and an account that isn't a
kid in the settings gets `not_a_kid` and nothing else. Accounts below uid 1000
are never kids. This works on stock Omarchy today and doesn't depend on the
upstream PRs landing.

**The conversation lives in the daemon.** The Workshop app sends only what the
kid typed and the results of tool calls the daemon gave it. The system prompt,
tool list, model, effort and history never come from the client, so a kid's
process can't forge earlier turns or add instructions. Tool results must
answer exactly the calls that were issued. History is only appended to.

**Files stay with the kid.** Workshop's file tools (write, read, list,
preview) run inside the Workshop app, as the kid, inside `~/Workshop/<project>`,
opened with `openat2` so nothing outside the folder can be reached.
The preview can show only the project; see `workshop/README.md`.
The daemon never writes into a kid's home; a privileged writer there would be
open to symlink tricks. The one tool the daemon runs itself is
`flag_for_grown_up`, which only records a note for the parent.

**The key.** In production the API key is a systemd credential
(`ImportCredential=kidsomarchy.anthropic-key`, from `/etc/credstore/`),
readable by kidsd alone, while it runs. Kids never see it. With no key, kidsd
still runs (Kids TV works) and Workshop reports that it isn't set up.

**The settings file** `/etc/kidsomarchy/settings.json` is owned by root and
mode 0644, so the daemon's own user can read it. It holds no secrets.

**Money.** Every model a parent can choose is in `data/models.json` with its
price. kidsctl and the daemon refuse anything else, because the daily cap needs
a price. Each response's `usage` is priced (per attempt when a refusal fallback
ran on another model) and added to the kid's ledger; a model the catalog
doesn't know is priced at the highest known rate, and a turn is never charged
less than its top-level `usage`. Haiku 5.5 is priced at its higher
(over-100K-token) rate.

The cap is checked before every API call, and a kid has one Workshop request
in flight at a time across all projects. So the cap can be overshot by at most
one call. A project's conversation stops growing at about 150K tokens (the kid
is asked to start a fresh chat), which keeps one call under about $1 on Opus
5.5 even with nothing cached. In practice caching makes calls far cheaper.

## Workshop and the API

- Model: `workshop.model`, default `claude-opus-5-5`, settable machine-wide
  or per kid (`kidsctl set workshop.model claude-sonnet-5-5 --kid sam`).
- Effort: `workshop.effort`, default `medium` (Opus 5.5's own default).
  Thinking is left to the model's adaptive default.
- Refusal fallback: on by default (`fallbacks: "default"` with the
  `server-side-fallback-2026-07-01` beta) so a false-positive decline is
  retried on another model. `kidsctl set workshop.refusal_fallback false`
  turns it off. When the final answer is still a refusal, the project's
  conversation starts over, the kid gets a gentle "let's build something
  else", and the transcript marks it for the parent.
- Caching: automatic (`cache_control` at the top level), so each turn reads
  the conversation so far from cache.
- Requests are non-streaming with `max_tokens` 16000. A cut-off reply gets an
  error result for any half-written tool call and a "carry on" note, and the
  daemon continues. Streaming would make the kid's wait feel shorter and is a
  likely next step.
- Each kid action may cause at most 8 API calls.

**Checked against the real API on 2026-11-27** (Opus 5.5, effort medium, with
the refusal fallback on): the request shape is accepted; a "bouncing ball"
game took two calls and cost $0.044, and the ledger matched the reported
`usage` to the token (`usage.iterations` entries carry `"model": null`, which
is priced at the response's model). With replies forced down to 256 tokens,
cut-off turns with half-written tool calls were echoed back without errors and
the model carried on in smaller files.

The system prompt is `data/workshop-system-prompt.md`, compiled in. It makes
Workshop a building tool, not a companion: it says it is an AI, has no persona
or memory, keeps personal details out, refuses grown-up content, and for
anything worrying tells the kid to talk to a grown-up and flags it.

**For parents:** `sudo kidsctl transcripts` shows today's Workshop
conversations (`--days 7`, `--kid jamie`), and `sudo kidsctl transcripts
--flags` shows only what Workshop flagged for a grown-up and anything it
refused. Nothing notifies the parent yet; check it regularly.

**Anthropic's rules.** The usage policy requires products used by minors to
follow its guidance for organisations serving minors. That guidance asks for AI
disclosure (the prompt and the app), content moderation, and monitoring
(transcripts and flags). API inputs and outputs are deleted within 30 days by
default and aren't used for training (privacy.claude.com, read 2026-11-27).
Also read on 2026-11-27 (summarised, not legal advice):

- **Commercial Terms** (effective 2025-06-17): no age minimum for end users,
  and customers may power products for "end users". But the preamble says
  "Services under these Terms are not for consumer use", and the terms don't
  say how that applies to a parent's own non-commercial tool. That's the
  parent's call. Section D.3 asks customers to tell users that outputs should
  be checked.
- **Guidance for organisations serving minors** (2026-03-16) and **child-safety
  guidance for developers** (2026-06-26): both are written for organisations,
  not families. They list age verification, content moderation and filtering,
  monitoring and reporting, educational guidance for minors, a child-safety
  system prompt, AI disclosure ("must"), and COPPA compliance stated publicly.
  The account can be suspended if these aren't implemented when Anthropic
  asks.
- **What we cover:** accounts restrict Workshop to the kids the parent named
  (in place of age verification), the child-safety system prompt, AI
  disclosure, refusals, transcripts and flags for the parent. **Not yet:** a
  separate content filter on what the kid types and what comes back, a
  parent-facing viewer for transcripts and flags, and in-app guidance for kids.
  A COPPA statement only matters if this is ever offered to other families.

## Kids TV

Checked on this machine (Qt WebEngine 6.11) with the guard on, by saving the
app's window while it ran (`kidstv --dev --play ID --check-end DIR`):
playback, our pause cover, the last seconds of a video, and the jump back to
the shelf at the end all behave as designed. The app enforces:

- The page is ours, loaded from memory with a fixed `https://kidstv.invalid/`
  origin (a name that can never resolve). The main frame accepts that
  in-memory page only right after the app asks to load one; nothing else can
  replace it. The only frame allowed in it is
  `www.youtube-nocookie.com/embed/<id>` for an approved id, with no port,
  login details or playlist parameters.
- Other requests are limited to what a player fetches (scripts, styles,
  images, fonts, media, XHR) from YouTube's player hosts. Workers, plug-ins,
  `<object>`, navigation preloads and unknown request types are refused.
- No navigation anywhere else: youtube.com, channels and links are blocked
  at the request level (`kidstv/src/guard.cpp`), and new windows are refused.
- YouTube's controls are off and the web view takes no input. The app draws
  its own Back and Play/Pause controls on top.
- Whenever the player isn't playing (loading or paused) the app covers it,
  so YouTube's pause screen and its "More videos" never show.
- When a video ends, the app replaces the page straight away and returns to
  the shelf, before the end screen can show suggestions.
- The browsing profile is off the record: no cookies or history are kept.
- A style sheet injected into the player frame (`kidstv/src/hide-overlays.js`)
  fails closed: everything in the frame is invisible except the video and its
  captions. YouTube's control layer (title, channel icon, logo, play/pause
  symbol), the related-videos button with its thumbnails, the recommendations
  panel, end-screen tiles, cards and anything YouTube adds later all stay
  hidden.
- Kids TV only accepts answers from the kidsd service account, checked with
  `SO_PEERCRED`, so a kid can't run a server of their own that serves any
  shelf. `--dev`, `--play` and `--check-end` exist only in development builds
  (`bin/build` defines `KIDSOMARCHY_DEV`; the package build won't).

**What the probe found (2026-11-27).** YouTube's current embedded player
(`ytm-*` components) draws a related-videos button with stacked thumbnails of
other videos during playback, even with `controls=0`, and keeps twelve
recommendations ready in the page. The kids couldn't click them (the player
takes no input), but they could see them. With the fail-closed style sheet, the probe
found nothing visible except the video and captions in 36 checks over two full
runs (play, jump ahead, pause, resume, end) of two different videos. That is a
small sample, so keep rerunning it. `kidstv --dev --play ID --check-end DIR` repeats the check: it
saves the window every two seconds and logs, per overlay, how many are visible.
YouTube renames these elements now and then, so rerun it after YouTube changes
and update the style sheet.

Also seen: the guard blocks Google's anti-bot script
(`www.google.com/js/th/...`) and playback still works. If YouTube starts asking
the player to prove it isn't a bot, that host may need allowing.

## The kids' web browser

Kids TV only helps if the kids' own browser doesn't lead straight back to
YouTube. `kidsctl browser apply` (run with sudo) writes a Chromium policy for
each kid:

- **One file per kid**, `/etc/chromium/policies/managed/kidsomarchy-<user>.json`
  (and the Chrome and Brave folders if those browsers are installed), owned by
  root, group = the kid's own private group, mode 0640. Chromium applies every
  file it can read in that folder, so only that kid's Chromium gets it. kidsctl
  refuses an account whose group is shared with anyone. The file is created
  with its final owner and mode before it gets its content, then renamed into
  place.
- **Omarchy's own policy files stay.** Omarchy's helper only clears files in
  that folder that aren't owned by root, so ours survive its updates.
- **Blocklist mode** (the default) blocks groups from `data/browser-policy.json`:
  `youtube` (including its video and image servers), `youtube-mirrors` and
  `feeds` (TikTok, Instagram, Reddit, Twitch and similar). It can be worked
  around: new sites that replay YouTube keep appearing, and Chromium's URL
  block stops pages opening but, as far as we know, not a page's background
  requests.
- **Allowlist mode** opens only a starter list of kids' sites plus what the
  parent adds (`kidsctl set browser.allow nasa.gov --kid jamie`). It's stricter
  and suits younger kids.
- **Always on:** SafeSearch, YouTube Restricted Mode, family DNS-over-HTTPS
  (Cloudflare Family), no incognito, no sign-in, no extensions at all, no
  developer tools, no downloads, no guest window or extra profiles, no proxy,
  and Google (with SafeSearch) as the address bar's search.
  Developer tools used to stay on (`1`), because `2` also stopped Chromium
  loading the extensions Omarchy's `chromium-flags.conf` asks for, with a
  "Failed to load extension" box on every start. `kidsctl desktop apply` now
  removes that line in kids' accounts, so they're off (`2`).

**Checked live on 2026-11-27** (Chromium 158, Omarchy 4.5): with a root-only
0640 policy blocking example.com in the managed folder, the parent's Chromium
still opened example.com, so it skips a policy file it can't read.

**Checked live in a kid account on 2026-12-04** (a throwaway `testkid`
account made with `useradd -m -U`, so it got Omarchy's default
`chromium-flags.conf`):

- The policy file is root:testkid 0640; testkid can read it, the parent can't.
- In a real Chromium window as testkid, youtube.com shows "This page is
  blocked", with no extension error. pbskids.org loads. A YouTube mirror
  (inv.nadeko.net) fails to load in headless Chromium the same way youtube.com
  does, while pbskids.org loads there.
- The parent's Chromium still opens youtube.com with testkid's file in place.
- `yt-dlp` as testkid: "Permission denied", also through `python3` and for
  reading; `mpv` still runs; the parent's `yt-dlp` still works.

Not checked: which bundled extensions end up loaded for the kid. The kid's
window showed no extensions button, so yt-dlp and whatsapp-slim aren't
running; copy-url may not be either.

**Not covered:** Firefox or Zen if installed (`kidsctl browser status` warns),
browsers a kid could install without root (Flatpak `--user`, an AppImage),
and a copy of `yt-dlp` a kid downloads themselves (see below).
Blocking those needs something below the browser, such as per-account DNS or
firewall rules; that's later work.

## Terminal video players

Omarchy installs `mpv` and `yt-dlp`. From a terminal, `mpv <youtube link>`
plays any video, around both Kids TV and the browser policy: mpv hands the
link to yt-dlp, which finds the video stream.

`sudo kidsctl programs apply` gives `/usr/bin/yt-dlp` (and `youtube-dl`, if
installed) a "no access" ACL entry for each kid's account. Read is denied as
well as run, because yt-dlp is a Python zip app and `python3 /usr/bin/yt-dlp`
would otherwise still work. Nothing changes for other accounts, and entries
someone else added stay: kidsctl records the accounts it blocked in
`/var/lib/kidsomarchy/programs-blocked.json` and only adds or removes those.
If a kid in the settings has no account yet (or names a system account), it
changes nothing and fails, so no kid is quietly left unblocked. `--kid USER`
blocks just that kid.
`kidsctl programs status` lists who is blocked and exits non-zero if a kid
isn't. Upgrading the package replaces the file and drops the entry, so
`pacman/kidsomarchy-programs.hook` runs `kidsctl programs apply` after every
install or upgrade of it.

`mpv` stays usable: kids can still play local videos, and without yt-dlp mpv
can't open a YouTube page.

**Not covered:** a kid who downloads yt-dlp themselves (it's one file) or
installs it with `pip --user`. Closing that needs something below the
programs, such as per-account DNS or firewall rules, and Kids TV, which runs
as the kid, still needs YouTube's video servers. For a 7- or 9-year-old, not
giving them a terminal at all is the stronger step: see "No terminal for
kids" below.

## Independent review (2026-11-27)

Gemini 4 Neon (via `agy`, read-only, on commit `041e8db`) reviewed `core/`,
`kidsd/`, the Kids TV guard and the systemd unit. Fixed, each with a test
where it can be tested:

- Tool results with nothing pending were accepted and sent a malformed,
  unbilled request (a kid's process could repeat it endlessly). Now refused.
- The conversation-size cap is checked for tool results too, and tool results
  are capped at 100K characters per call and summarised in the transcript.
- A failed API call, a blocked follow-up call, or a full context window now
  puts the conversation back exactly as it was, so the kid (or app) can retry.
- Every API call in a kid action re-checks the switch, hours, budget and that
  the kid still exists, not only the first.
- Text and grown-up flags from every API call in a kid action reach the kid
  and the transcript; flags in cut-off replies and repeated flags are kept.
- `model_context_window_exceeded` asks for a fresh chat instead of failing.
- At most 20 projects per kid in memory and 8 connections per account;
  over-long requests drop the connection.
- Validation patterns no longer accept a trailing newline.
- An HTTP 200 cut off mid-body, or with a non-JSON body, is an error.
- The ledger warns if it can't be read or saved, and a clock stepping back a
  day doesn't reset spending. Negative prices are refused.
- The systemd unit adds `UMask=0077`, a system-call filter, memory and task
  limits, and the usual process, clock, kernel-log and IPC protections
  (`systemd-analyze security`: 1.3, "OK").
- The Kids TV guard changes listed above.

Not fixed:

- The embedded player fetches video details from `youtube.com` with XHR, so
  the guard can't tell an approved video's request from another one. The
  defence against the player showing or starting other videos is the hidden
  overlays, the input-less view, the pause cover and the end handling.
- Open projects keep a kid's name and age from when they started, until reset.

## Second review (2026-11-27)

Pi (Codex `gpt-5.6-sol`, high thinking, read-only) reviewed `041e8db..4351f94`:
the Kids TV hiding and trust checks, `kidsctl browser` and `transcripts`, and
the Workshop app. `agy` couldn't run (its sign-in had expired), so this one
wasn't Gemini. Fixed, each with a test:

- When sending tool results failed, the app dropped them, and kidsd refused
  anything else until they came, so only a fresh chat helped. The app now
  keeps the batch and offers "Try again", which resends it without running
  the tools twice. If the kid types instead, switches projects or restarts the
  app, kidsd closes the open calls as lost in the same message as the kid's
  words.
- A browser list setting written as a string (`"block_groups": "youtube"`)
  counted as an empty list and blocked nothing. List settings must now be
  lists of strings, or the settings are refused.
- "Fresh chat" said it had reset even when kidsd answered "busy", and a late
  reply could clear another project's chat. It now checks the answer and the
  project.

## No terminal for kids

`desktop.terminal` is off by default. While it's off for a kid,
`kidsctl programs apply` gives that kid's account the same "no access" entry
on every installed terminal app (Ghostty, Alacritty, Kitty, Foot and others)
and on `xdg-terminal-exec`, which Omarchy's Super+Enter and menu items use to
open one. The pacman hook re-applies it when any of them is upgraded. A
parent turns it on per kid:

```sh
sudo kidsctl set desktop.terminal true --kid sam   # applied at once
```

With it off, Super+Enter and the menu items that open a terminal (updates,
installs, the TUI apps) do nothing for that kid.

A text login (Ctrl+Alt+F3) would be a terminal too, so the kid's login shell
becomes `/usr/lib/kidsomarchy/bash` while it's off, and `/bin/bash` again
when it's on. It runs anything given a command or a script, which is how
SDDM starts the desktop (`$SHELL --login wayland-session ...`), and refuses
an interactive shell. It's named `bash` because SDDM's session script only
treats a shell as bash if its path ends in `/bash`. It's listed in
`/etc/shells` (logins check that) by the package's install script, and the
kids get `/bin/bash` back if the package is removed.

**Not covered:** other ways to run a command. A kid owns their own Hyprland
config (`~/.config/hypr/*.lua`) and could add a key binding that runs one;
text editors such as Neovim can run commands; whether Omarchy's launcher can
run a typed command isn't checked yet. These need knowing where to look,
which is a much higher bar for a 7- or 9-year-old than pressing Super+Enter.

## Third review (2026-12-04)

Pi (as before) reviewed `4351f94..5926e47`: the retry and closed-status work,
the `yt-dlp` block, the developer-tools change and the package. Fixed, each
with a test:

- `kidsctl programs` skipped kids without an account and still succeeded. It
  now fails and changes nothing.
- It removed every per-account entry on `yt-dlp`, including ones an
  administrator added. It now changes only the accounts it recorded.
- `--kid` was ignored by `kidsctl programs`.
- Workshop removed every `**` from replies, which broke code such as
  `side ** 2`. Only bold markers around words are removed now.

## Read-aloud in Workshop

Workshop reads its replies aloud with Qt Speech and an engine on the laptop:
Flite first (`sudo pacman -S flite`, 8 MB, no service, no internet), then
speech-dispatcher. Nothing is sent anywhere to be spoken. Each reply has a
🔊 button; a "Read replies aloud" switch reads new replies by itself, on by
default for kids aged 7 and under (the system prompt already keeps their
replies to three short sentences). Emoji and asterisks are dropped before
speaking, so it doesn't read out "star emoji". Speech is a little slower
than normal. Without an engine there are no buttons. An engine whose plugin
is installed but whose library isn't (Flite's Qt plugin comes with
qt6-speech) reports an error at once and counts as missing; checked on this
laptop. Tested with Qt's mock engine; Flite's real voice not yet heard here.

## Screen time

`time.daily_minutes` (machine-wide, or per kid with `--kid`) is how long a
kid may be logged in each day; `time.weekend_minutes` sets Saturdays and
Sundays apart. No limit unless set.

`kidstime` is a separate service that runs as **root**, because only root may
end another account's session; kidsd stays unprivileged. Every 30 seconds it
asks logind for sessions, and for each kid with a session on this computer's
seat that's on screen (logind's Active: the foreground console) it adds the
time since the last check. A gap over 90 seconds (the laptop asleep) isn't
counted. It warns in the kid's session (notify-send, run as the kid) at 10,
5 and 1 minute left, saying how long is really left; at zero it says "Time's
up for today!" and a minute later runs `loginctl terminate-user`. The time
that was said is noted in the usage file (`sent_home`), so logging in again
that day ends at the next check, within 30 seconds, with no second minute,
and a kidstime restart during the minute keeps what's left of it; extra time
clears it. Today's use is kept in
`/var/lib/kidsomarchy-time/usage.json`, readable by everyone (Kids Home shows
"⏱ 45 min left today") and writable only by root; a new day starts at zero.

`kidsctl time` shows today's use; `sudo kidsctl time add 30 --kid jamie` gives
extra time for today. Both kidstime and kidsctl change the file only while
holding a lock on it, reloading first, so neither can undo the other's
change. A damaged file is never treated as a new day: kidstime stops
counting and logs it, `kidsctl time` reports it, and `kidsctl setup` shows
how to start the day's count again.

The lock file is root's alone (0600): on Linux anyone who can open a file
can `flock` it, and a kid holding the lock would stop the counting. Taking
the lock gives up after 10 seconds rather than waiting forever.
Notifications are started and not waited for, with a 10-second limit, since
`notify-send` runs as the kid on the kid's session bus. Each set of limits
that loads is kept in `limits.json` beside the usage file; if the settings
stop loading (a typo, a damaged models list), those limits stay in force
instead of none. If logind can't be asked who's logged in, that check is
skipped rather than read as "nobody".

**Known limits.** Omarchy's lock screen doesn't tell logind it's locked, so a
locked screen still counts: kids should log out when they're done. Unsaved
work is lost at log-out, which is why the warnings say to save. Checked with
tests and a dry run against this laptop's own logind (it counted the session,
warned, said time's up and would have logged out); the real log-out and the
notifications as a kid haven't run yet.

## Kids Home and a quiet desktop

**Kids Home** (`kidshome`) is what a kid sees after logging in: "Hi Alex!"
and big buttons for Kids TV, Workshop (with "Closed now. Opens at 15:00" and
the like), the browser, and logging out. It starts at every login from
`/etc/xdg/autostart/kidshome.desktop`, asks kidsd who's there, and closes
without showing a window in a grown-up's account or when kidsd isn't running
(about 50 ms). It's also in the launcher as "Home". It only starts fixed
programs; nothing a kid types reaches a command line.

**Websites.** Kids Home's Websites button opens a page of tiles, one per
site: the starter list (PBS Kids, Starfall, Nat Geo Kids, Sesame Street,
Highlights Kids, Storyline Online, Scratch, Code.org, Khan Academy,
Wikipedia) and the sites the parent added for that kid. Each shows the
site's own icon when it loads, or an emoji from `site_info` in
`browser-policy.json`. A click opens the site in the browser; Home opens only
sites on that kid's list, read from the parent's settings for the account
running Home, so a kid can't add their own. The tiles are the same in either
browser mode: in blocklist mode they're suggestions, in allowlist mode
they're the whole list. "Open the browser" opens an empty window.

**Games.** Kids Home's Games button opens the same kind of page for the
games in `data/games.json` (GCompris, Potato Guy, KTurtle, Stellarium,
Marble, SuperTux, SuperTuxKart, Pingus). A game shows only once it's
installed (its program is in `/usr/bin`) and, if the parent set
`desktop.games` for that kid, only if it's on that list. Home starts only
those programs, through `uwsm-app` as Omarchy does. SuperTuxKart can race
online, where lobbies have chat; its tile says "offline", but nothing stops a
kid choosing online play, so leave it off the list for a kid who shouldn't.

**Omarchy's grown-up prompts.** A new Omarchy account shows setup toasts at
its first login (keybindings, git, coding agent, Wi-Fi, fingerprint, updates)
and later reminders after each Omarchy update. `kidsctl desktop apply` (and
`kid add`, for new kids) runs as each kid and switches off the two
update-reminder user services, marks the agent and fingerprint invitations as
done, gives git a name so the git prompt has nothing to ask, and removes the
`--load-extension` line from the kid's `chromium-flags.conf`. That line loads
Omarchy's bundled extensions (copy-url, yt-dlp, WhatsApp); the kid policy
blocks extensions, so a kid's Chromium showed an error for each before
opening. The welcome
(keybindings) and "updates available" toasts of the very first login still
show once: they're part of Omarchy's first-run, which also does setup the
account needs.

## The login screen

Omarchy's login screen (its SDDM theme) has only a password box and always
logs in the last account used, so a kid can't log in by themselves. Kids
Omarchy ships an SDDM theme in the same look that shows everyone's name:
Left/Right, Tab or a click picks one, then the password and Enter. It starts
the same uwsm-managed Hyprland session Omarchy's does. It's switched on by
copying `/usr/share/kidsomarchy/sddm-login.conf` to
`/etc/sddm.conf.d/zz-kidsomarchy-login.conf`, which sorts after Omarchy's
`99-omarchy-login.conf`; deleting it goes back. Checked in an off-screen
harness with stand-in users; not yet on the real login screen. Names come
from each account's full name, which `kid add` and `desktop apply` set.

## Fourth review (2026-12-04)

Pi (as before) reviewed `6327a18..11a9000`: the terminal setting, the setup
guide, `kid add`/`kid remove`/`video add` and the installer. Fixed:

- `kid add`, `kid remove` and `video add` read a damaged settings file as
  empty and could save over it. They now refuse and write nothing (checked by
  hand on a truncated file).
- The quiet installer had dropped installing missing build tools. It now
  installs them first, in the open, before the progress bar.
- A failed password left a kid added with an account nobody could log in to.
  `kid add` now fails until the password is set; running it again asks again.
- The first version's record of blocked accounts is read too (with a test).
- `kidsctl setup` hid the "finish Omarchy's setup" step once the terminal
  was blocked. It now shows it, with the commands to open the terminal for
  that kid for a moment.

## Fifth review (2026-12-04)

Pi (as before) reviewed `3b84125..8f59278`: Kids Home, the quiet desktop,
the login screen and the automatic-login fix. Fixed:

- `kidsctl setup` didn't read the login screen's settings files in SDDM's own
  order (its defaults, then `/etc/sddm.conf.d`, then `/etc/sddm.conf`) and
  named the first file with an `[Autologin]` section, not the one that wins.
  Now it follows SDDM's order (with a test).
- `desktop apply` would have changed a system account, root included, named
  in the settings by mistake. It now refuses anything under uid 1000.
- `desktop apply` leaves a marker only once every change went through, and
  `sudo kidsctl setup` checks for it, so a half-done run shows up.
- `desktop apply --kid` with a name that isn't a kid now fails instead of
  doing nothing quietly.

## Sixth review (2026-12-04)

Pi (as before) reviewed `cfc526e..d45a49f`: the Websites and Games pages
and screen time. Fixed, with tests:

- `time.weekend_minutes same` was refused, and `off` meant "same as
  weekdays". Now `same` follows weekdays and `off` means no limit at weekends.
- kidstime and `kidsctl time add` could each save an old copy of the usage
  file over the other's change, losing extra time. Both now change it under a
  lock, reloading first.
- A damaged usage file was read as a new day, a full allowance, and saved
  over. It's now an error that stops counting and is reported.

## Seventh review (2026-12-04)

Two reviews of the whole setup, both asked what a 7- or 9-year-old could get
around: Fable 5.2 (the advisor), and Gemini 4 Neon through `agy` (read-only,
on `0b61789`, given the threat model but not Fable's findings). Fixed, with
tests where the code allows:

- **Time's up, log in again, another minute, as often as she liked** (both).
  Now `sent_home` in the usage file ends a new session at the next check.
- **A kid could freeze screen time** (agy) by holding the lock file, which was
  0644, or by stalling `notify-send`, which kidstime waited for under the
  lock. The lock is 0600 with a time limit, and notifications aren't waited for.
- **Broken settings lifted every limit** (both). The last limits that loaded
  stay in force. A failed `loginctl` no longer reads as "nobody logged in".
- **Text logins gave a kid without a terminal a shell** (both): the login
  shell above.
- **Missing terminals and other browsers** (agy): WezTerm's `wezterm-gui`,
  Ptyxis, rxvt, st and others; Firefox, Brave, Zen and other browsers, which
  Chromium's rules don't reach, are blocked for every kid.
- **Chromium** (agy): developer tools were allowed (`1` means allowed; it was
  kept on because `2` stopped Omarchy's bundled extensions loading, but
  kidsctl now removes their `--load-extension` line in kids' accounts). The
  copy-url exception went: an unpacked extension's id comes from the public
  key in its manifest, so a homemade extension could take it. Downloads,
  guest windows, extra profiles and proxies are off; search is Google.
- **Settings that didn't take effect** (agy): `kidsctl set browser.*` and
  `set desktop.terminal` now apply at once. The pacman hook runs `browser
  apply` as well, so new rules in an update reach the kids.
- **A blocking step that failed open** (agy): a damaged settings file was
  read as empty, with no kids, which would lift every block; it's now an
  error. One kid without an account stopped every kid being blocked; the
  others are now blocked and the command still fails.
- **`kidsctl setup` said "set up" when it wasn't** (agy): it now checks that
  kidstime is running, not only enabled; that each browser policy file has
  the owner, group and mode Chromium needs, and (with sudo) that it matches
  the settings; autologin written `User = x`; and autologin into a kid's
  account, which a sibling could use by restarting the laptop.
- Smaller: `kid add` refuses an account in `wheel`, counting its main group
  too; the login screen no longer reads a name that isn't there yet.

agy then reviewed those fixes (with the diff in a file, since it may not run
commands in plan mode). Fixed:

- Logging out during the "time's up" minute, before kidstime did, and back in
  started another minute: `sent_home` is now set when "time's up" is said.
- A browser whose `/usr/bin` entry is a link into `/opt` failed and stayed
  open. The block now goes on what the link leads to, if that's a root-owned
  file under `/usr` or `/opt`; Firefox's real program in `/usr/lib` is listed.
- `kid remove` left the kid's shell refusing terminals: `programs apply` gives
  bash back to anyone with Kids Omarchy's shell who's no longer a kid. It
  never switches to that shell unless it's in `/etc/shells`, and the install
  script appends to `/etc/shells` safely. `chsh` is blocked with the terminals.
- The shell refused too little: options that take a value (`--rcfile x`,
  `-o vi`), `+` options and `-i` now count as interactive. It runs with `-p`.
- The pacman hook reported success when `programs apply` failed.
- `kidsctl setup`: asks to start kidstime even before a limit is set; says
  when it can't read the browser rules without sudo; asks for `desktop apply`
  again when a kid's Chromium flags still load Omarchy's extensions (as
  accounts set up before this version do); a non-bash shell gets its own step.
- `kid add` checks for an admin account before asking for a password.
- `ProxyMode` became `ProxySettings`, the current policy name.

Not fixed, and listed in the README: a kid's own downloads or USB stick, the
lock screen counting as screen time, and the 30 seconds before a kid whose
time is up is logged out again. agy's points about `python3 -m yt_dlp` and
symlinked programs don't apply here: Arch's yt-dlp is a single zip app that
kids can't read, and symlinked programs are blocked where they lead.

## Code review (2026-12-05)

A code review of the seventh review's fixes found:

- A kid who had opened and locked the old 0644 `usage.json.lock` kept that
  lock after its mode was changed, and could still stop the counting. The
  lock is now `usage.json.root-lock`, made 0600 by root in a folder only root
  can write to; the old file is removed, so a lock on it holds nothing.
- `browser apply` blocked extensions, and the update hook runs it, but kids
  set up earlier still had Omarchy's `--load-extension` line until the parent
  ran `desktop apply`: an error box for each extension after every upgrade.
  `browser apply` (as root) now removes that line itself, as the kid. Setup's
  check and the removal use the same pattern, so they agree.
- Chrome, Brave, Vivaldi and Edge's `/usr/bin` entries lead to launcher
  scripts; the browsers themselves (under `/opt`) are now blocked too, and
  the real programs of Opera, LibreWolf, Floorp, Zen and Firefox Developer
  Edition.
- A removed kid kept the kid shell when another kid's account was missing or
  `--kid` was given. Former kids get bash back on every apply now.
- Setup and `kid add` advised `gpasswd -d` when wheel is the account's main
  group, which it can't remove; they now give `usermod -g` (with `groupadd`
  first when the account has no group of its own).
- A kidstime restart during the "time's up" minute logged the kid out at once:
  `sent_home` now records when it was said (files from before only say
  `true`, which counts as the minute being over).
- The kid shell let `-eo vi` (an option group ending in `o`) and `-s` start an
  interactive bash. Both are refused.
- A failed write of `limits.json` wasn't retried; it is now, each check.

agy then reviewed those fixes and found:

- Replacing a bad lock file raced with the other writer (two processes could
  each lock a different file). Hence the new name above: nothing replaces it,
  and one that isn't a 0600 file of root's is refused.
- The kid shell checked only the last letter of an option group, and skipped
  one value however many `o`s there were (`-oe vi`, `-oo vi emacs`). It now
  reads each letter as bash does. A bare `-` (bash's end of options, then
  the keyboard) is refused too.
- Firefox, LibreWolf and Floorp's `*-bin` programs, and Zen under
  `/opt/zen-browser`, are blocked too.
- `browser apply` removing the extension line, as the kid, could be made to
  fail or fill the disk by the kid (a huge file, a read-only folder). It now
  skips links and files over 64 KiB, gives sed 10 seconds, and a failure is
  only a warning: the browser rules apply either way. `kidsctl setup` reads
  that file without following links, and no more than 64 KiB of it.
- After a logout, a kid logging in again before the next check stayed for
  most of a minute; now anyone still or again there after the minute is
  logged out at every check. Leaving during the minute ends it in the file
  too, so a restart doesn't give the rest back, and a clock stepping back
  starts the minute again rather than ending it at once.
- `removeAdminCommand` read wheel's members after a second `getgrnam` had
  reused the buffer.
- `limits.json` is retried even while the settings don't load.

## Running it in development

Nothing needs root, and nothing touches the real API:

```sh
bin/test                                    # all tests, offscreen
build/kidsd/kidsd --dev --dev-kid jamie \
  --settings data/settings.example.json --models data/models.json
build/kidstv/kidstv --dev                   # in another terminal
```

`--dev` puts the socket in `$XDG_RUNTIME_DIR` and state in `./dev-state`, and
`--dev-kid` treats your own account as that kid. Without `--key-file` Workshop
reports that it isn't set up; with a key it makes real, billed API calls.
`KIDSTV_DEBUG=1` logs player events and every blocked request.
