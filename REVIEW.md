# Kids Omarchy: review of existing projects and what we should build

> The current design is [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md). This
> review is kept as the record of why. Some details changed in building:
> components are C++/Qt apps and a daemon running as its own system user,
> not Omarchy shell plugins and a root service.

Written 2026-11-27. I read both repositories at the commits below; I did not run either one.

- **A:** [markcuda/omarchy-kids-mode](https://github.com/markcuda/omarchy-kids-mode) at `5572e51`
- **B:** [jfuerwentsches/omarchy-kids](https://github.com/jfuerwentsches/omarchy-kids) at `2643e17`
- Local Omarchy for comparison: 4.5.0-3

## TL;DR

Neither repository is a good base to fork. Both have been inactive since September. More
importantly, **upstream Omarchy is now building the foundation both of them were reinventing**:

| Upstream PR | What it does | State (2026-11-27) |
| --- | --- | --- |
| [omacom/omarchy#9750](https://github.com/omacom/omarchy/pull/9750) | Child install: kid password plus parent password; kid removed from `wheel`; `sudo omarchy-parent <feature>` dispatcher; Wi-Fi asks the parent; consoles masked | Open, 36 commits, updated 2026-11-26 |
| [omacom/omarchy-iso#146](https://github.com/omacom/omarchy-iso/pull/146) | Installer asks "Who is this computer for? Me / Child / Another owner" | Draft |
| [omacom/omarchy#11196](https://github.com/omacom/omarchy/pull/11196) | Screen time: a root daemon counts minutes and locks the screen at zero, with a parent PIN and optional math problems that earn minutes | Open, stacked on #9750 |
| [omacom/omarchy#16920](https://github.com/omacom/omarchy/pull/16920) | Several people per machine, including child accounts | Open |
| [omacom/omarchy#12488](https://github.com/omacom/omarchy/pull/12488) | 15 kid themes | Draft |

The #9750 description says "the web filter is its own PR", so web filtering is also planned upstream.

**Recommendation:** don't fork either repo. Build our own project as **Omarchy plugins and packages
that sit on top of upstream's child profile**. Concentrate on what nobody is building: a curated
video library, a safe builder agent, and tutorials. Borrow A's research and its Chromium-policy
ideas, and B's kiosk launcher ideas (both are MIT). Leave accounts, passwords, screen time and the
lock screen to upstream, so we aren't maintaining a security boundary that conflicts with the
upstream one.

---

## Repo A: markcuda/omarchy-kids-mode

**Model:** one shared family machine. The parent keeps their full account, and each kid gets a real
Unix account with root-owned enforcement. It is a 27-command bash toolkit plus Quickshell/QML
surfaces and an SDDM login portal, with per-kid LUKS slots. Age bands are 3-5, 6-8, 9-12 and 13+.

**Size:** the "148k lines" figure counts screenshot PNGs. The real code is about 28k lines of shell,
3k of QML, 1.6k of Python and 0.4k of Lua, plus about 21k lines of Markdown. That is 581 commits by
one author between 2026-09-01 and 2026-09-21, with dependabot activity since.

### Pros

- **The most serious thinking anywhere on this problem.** `SPEC.md` has explicit invariants: fail
  closed, honest UI, never leave a machine unbootable. `research/` holds seven well-sourced papers
  covering prior art, hardening, DNS and browser safety, apps per age, pedagogy and the law on AI and
  kids. That research is worth reading whatever we decide.
- **The right security model for a shared machine.** Each kid has a real account. Policy is owned
  by root, not by the kid. The parent password is checked against the parent's own account by a
  root daemon with rate limits.
- **A good Chromium policy design.** Per-band managed policy files are readable only by that band's
  group. They force SafeSearch and YouTube Restricted Mode, use family DNS-over-HTTPS, disable
  incognito, devtools and extensions, and support a walled-garden allowlist for younger bands.
- **Sensible age-band defaults** for screen time, bedtime, starter app packs (GCompris, Tux Paint,
  TurboWarp, Luanti, Sonic Pi, Thonny) and three desktop levels.
- **Honest about status:** the README lists only what has been verified live.

### Cons

- **Stalled.** It was paused at the author's request on 2026-09-11 and has about 200 unmerged
  branches.
- **Self-reported gaps in its central features.**
  - Screen-time lock enforcement is "defective", and the details are kept private.
  - The "Time's Up" overlay runs in the kid's own session: `pkill quickshell` dismisses it for any
    band that has a terminal.
  - Pause isn't built.
  - The parent-password exit is described as "a courtesy, not a lock".
- **Boot-level risk.** Installing the package rebuilds the boot image. There is an open,
  human-held decision because a power cut during a rebuild could leave a single-image laptop
  unbootable.
- **Hard to resume.**
  - The handoff points at `.local/recovery/` files that aren't in the repo.
  - The repo was moved and its issues renumbered, so #98, #109 and #204 in the docs don't match the
    tracker, which has 22 issues.
  - The test setup assumes the author's own MacBook Air reached over Tailscale.
- **Drifting from upstream.**
  - It pins Omarchy v4.0.2. We run 4.5.0, which now ships its own
    `install/helpers/browser-policy.sh` that manages the same `/etc/chromium/policies/managed`
    directory.
  - It touches SDDM, PAM, LUKS and Limine, which are exactly the areas upstream #9750 and #16920
    are now changing.
- **Very heavy.** It is a huge bash codebase with a lot of process documentation. Owning it means
  owning all of it.
- **Rules out the builder agent we want.** Its rule is "nothing leaves the machine", and its research
  explicitly recommends against any AI chat feature.

## Repo B: jfuerwentsches/omarchy-kids

**Model:** a dedicated child PC plus a parent PC. A Rust agent on the child PC is driven over SSH
by a Qt/C++ control centre and a Quickshell bar widget on the parent's machine. Age tiers are
mini (5-7), midi, maxi and teen. About 4.8k lines of Rust and C++ plus shell. 53 commits between
2026-08-27 and 2026-09-03. Some design notes are in German, and the source of truth is a private
vault note.

### Pros

- **Remote parent control from the parent's own desktop**, which is a nice idea: see whether the
  child is online, unlock apps, and adjust time from a bar widget.
- **A clean kiosk tier for little kids.** A full-screen icon grid needs no reading. Every Omarchy
  binding is stripped except `Super+Space`, the bar and its menu are hidden, TTYs are masked,
  Omarchy's adult first-run prompts are suppressed, and power-off has a confirmation.
- **Multiple themes per tier**, with original artwork that isn't licensed from any franchise.
- **Real engineering hygiene for its size:** packaged as Arch packages, CI, a written threat model,
  and a security audit whose findings were fixed.
- **Small enough to read in an afternoon.**

### Cons

- **"Not usable yet"**, in its own words. Only the mini (5-7) tier exists. The other three tiers
  haven't been started.
- **Weak enforcement by design.** The policy daemon runs as the child's own user, with config in the
  child's `~/.config`. The threat model accepts that any process running as the child can call
  `Unlock` and `SetTier`. That is fine for a 5-year-old and useless for a 10-year-old who has a
  terminal.
- **Needs two machines** and SSH pairing, which doesn't fit a single shared family laptop.
- **No web filtering, no YouTube handling, and no creative or coding tiers yet.**
- **Stalled since 2026-09-03.** The design lives in private notes.
- **Overwrites the user's `hyprland.lua` wholesale**, and the C++ control centre is a lot of
  machinery for what is mostly configuration.

## Side by side

| | A: kids-mode | B: omarchy-kids | Upstream (open PRs) |
| --- | --- | --- | --- |
| Machine model | Shared, one account per kid | Dedicated child PC plus parent PC | Child install, or several users per install |
| Enforcement | Root-owned (with gaps) | Child's own user | Root-owned |
| Screen time | Built, lock defective | Agent, at user level | #11196, root daemon |
| Web filter | Chromium policy, family DNS | None | Planned as a separate PR |
| Creative and coding | Starter packs | Mini tier only | None |
| AI builder | Rejected | None | None |
| Tutorials | Key-teaching mascot planned | None | None |
| Activity | Paused 2026-09 | Stopped 2026-09 | Active 2026-11 |

---

## What a kids Omarchy should offer

The aim is control without killing curiosity: no endless feeds, but plenty of ways to make things.

### 1. Foundation (use upstream, don't rebuild)

These come from upstream:

- the child profile and parent password (#9750)
- screen time with "ask for more" and bedtime (#11196)
- accounts for several kids (#16920)
- themes (#12488)

Our work is to test them, file issues and contribute fixes upstream. Add our own work only where
upstream leaves a gap. The **web filter** is the likeliest gap: we can adapt A's Chromium managed
policy design, with family DoH, SafeSearch, YouTube Restricted Mode, no incognito or devtools, and a
walled-garden allowlist for younger kids. If upstream ships its own filter, we contribute this work
there instead.

### 2. Curated video: "Kids TV" (no doom-scrolling)

Chromium's URL allowlist can't do this well. It works per domain and path. YouTube is a single-page
app, so clicking a recommendation changes the page without a real navigation. Even Restricted Mode
still shows the recommendation feed, Shorts and autoplay. **I haven't tested whether a Chromium URL
filter can match an individual video ID inside YouTube's single-page navigation; that needs testing
before we rely on it.** The robust design avoids youtube.com entirely:

- **A parent-curated library.** The parent approves a channel, playlist or single video from their
  own account. A root-side job downloads the videos with `yt-dlp` into a local library, with no
  ads, no comments and no recommendations, and they also play offline.
- **The kid gets a big-tile player** (Quickshell or QML) showing only the approved videos. There is
  no autoplay; at the end of a video it returns to the shelf. Optional limits: N videos per day, or
  minutes that count toward screen time.
- **"Ask for a video"**: the kid pastes or requests something, and it goes to the parent's approval
  queue, the same pattern as A's "Ask a parent".
- **Streaming fallback:** a privacy-enhanced embed (youtube-nocookie) inside a locked local page,
  for parents who don't want to download.
- Kept separate: `youtube.com` stays blocked in the browser for younger bands.

Things to check: YouTube's terms of service on downloading. Per-video streaming through embeds is
the fallback that complies.

### 3. "Workshop": an AI that builds things with the kid

This is the main thing that sets us apart, and it needs the most careful design. A's research
summarises the climate well: Common Sense Media, the FTC, California SB 243, and the Character.AI
settlements. The rule that follows is: **a building tool, not a friend.**

- **Its only job is to build things:** games, animations and web toys made from HTML and JS, Scratch
  or TurboWarp projects, Python turtle, Sonic Pi tunes, and stories with pictures. The kid describes
  an idea (voice input through Omarchy's existing dictation, or typing). The agent builds it in a
  sandboxed project folder and shows it running, and the kid iterates on it.
- **No companion behaviour.**
  - It has no human name or persona and no memory between projects.
  - It doesn't chat about feelings. It deflects personal topics with "ask a grown-up" and follows a
    crisis protocol.
  - It reminds the kid to take breaks, and it says plainly that it is an AI.
- **A tight sandbox.**
  - It can only write inside `~/Workshop/<project>`.
  - It has no shell outside that folder, no web browsing, no installs and no network access from
    what it generates.
  - The kid previews projects in a local viewer.
- **The parent holds the key.** The API key lives in a root-owned proxy, not in the kid's account.
  The proxy sets daily token and spending caps and a kids system prompt the kid can't change.
- **The parent can see everything.** Transcripts and projects are visible in the parent panel. The
  kid can see "what my grown-ups can see", an idea from A.
- **"Explain how you did it" mode** turns each build into a small lesson, so the kid learns rather
  than just ordering things.
- Suggested ages are 8 and up, off by default, with the parent choosing to enable it. Omarchy
  already has an `omarchy agent` group for coding agents, which is a natural integration point.

**Decision for you:** this puts us in the online, data-processing business, which brings COPPA and
GDPR-K into scope; A avoided that on purpose. We need a position on which provider to use, data
retention, and whether transcripts ever leave the machine.

### 4. Tutorials: "Quests"

Neither repo covers this, so it's new design.

- **Learn the computer:** short in-OS quests such as "open the launcher", "move a window" and
  "take a screenshot", which gradually unlock desktop levels (Level 1, 2, 3 in A's model). Getting
  better at using the computer earns more freedom.
- **Learning paths by age:**
  - GCompris and typing (KTouch) for younger kids
  - TurboWarp/Scratch and Hedy (a gradual programming language) next
  - then Python with Thonny, Sonic Pi, Luanti modding, and web pages
- **Linked to Workshop:** "build it yourself" follow-ups after the agent makes something.
- **Progress and badges stored on the machine**, visible to the parent, with no leaderboards and no
  streak pressure.
- **Optional "learn first" screen-time earning**, like upstream #11196's math problems and Amazon's
  "Learn First".

### 5. Creative starter apps

Use A's band-based packs as data: Tux Paint, Krita, Pixelorama, LMMS, Sonic Pi, Blender (older
kids), Luanti, TurboWarp, Kdenlive and Kiwix (offline Wikipedia).

### 6. Parent experience

- One "Kids" entry in the Omarchy menu: add a kid, choose an age band, then make choices on simple
  A-or-B screens (A's wizard design).
- Approval queues for more time, videos and websites.
- A weekly summary that stays on the machine.
- B's idea of controlling everything from the parent's own desktop bar is worth keeping for later.

---

## Proposed approach

1. **Start fresh** in this directory as a set of Omarchy plugins and packages:
   - `kids-tv`
   - `kids-workshop`
   - `kids-quests`
   - `kids-web` (only if upstream doesn't cover the web filter)
   - `kids-packs`
2. **Develop against a VM** running the upstream #9750 and #11196 branches, so our work sits on the
   profile upstream is likely to ship.
3. **Reuse, with attribution (both MIT):**
   - from A: research, the Chromium policy JSON, band data and wizard UX
   - from B: the kiosk launcher pattern and the first-run suppression

## Decisions (2026-11-27)

1. **Hardware: support both.** That means a shared laptop with one account per kid, and one laptop
   per kid. On upstream this is the child install (#9750) plus several users per machine (#16920).
   Every feature we build has to work per account and must not assume one kid per machine.
2. **Ages: set per kid.** The first targets are 7 and 9. We build the 6-8 and 9-12 bands first.
   The age band picks the defaults, and the parent can override any of them.
3. **Video: streaming is fine. The aim is no recommendations.**
   - Kids TV plays parent-approved videos through youtube-nocookie embeds, with `rel=0`.
   - It uses the IFrame API's `ended` event to go straight back to our own shelf. At the end of a
     video the kid never sees YouTube's end screen or suggestions, and there is no autoplay.
   - `youtube.com` itself stays blocked in the kids' browser policy.
   - The parent approves a single video, a playlist or a channel. New uploads from an approved
     channel appear on the shelf; they aren't recommendations.
   - No downloading, so the terms-of-service question goes away.
4. **Workshop: cloud AI is recommended.** Details are under "Workshop AI recommendation" below.

## Workshop AI recommendation

**Use a cloud model, called through a small proxy on the kid's machine, with the key and limits
held by the parent.**

**Why cloud and not local:**

- At ages 7 and 9 the build has to work on the first try, or they lose interest.
- Running a model locally on an ordinary laptop is slow, and it is much weaker at writing a whole
  working game in one go.
- Local stays an option for later. The proxy hides which provider is behind it.

**Model:** Claude via the Anthropic API.

- The default would be Claude Opus 5.5, at $4 per million input tokens and $20 per million output
  tokens.
- Sonnet 5.5 is a cheaper option at $2 / $10, if you'd rather trade some quality for cost. That's
  your call.
- Disclosure: I'm Claude, so treat this as one option. The proxy stays provider-neutral so you can
  compare others.

**Rough cost:** a build session of about 50k input and 10k output tokens on Opus is roughly
$0.40. This is an estimate, not a measurement. A parent-set daily cap per kid, for example $1,
keeps it bounded.

**Architecture:**

1. **`kids-workshopd`** is a root-owned service that holds the API key. The kid's account can't
   read the key.
   - It enforces a daily spending cap per kid and the allowed hours.
   - It adds a fixed kids system prompt that the kid can't change. The prompt:
     - limits the agent to building things
     - gives it no persona
     - tells it to deflect personal topics with "ask a grown-up"
     - says plainly that it is an AI
   - It writes transcripts that the parent can read.
2. **The Workshop app**, in the kid's session:
   - The kid speaks or types an idea.
   - The agent writes only into `~/Workshop/<project>` and produces HTML, canvas or JS games and
     toys, plus Scratch-style projects later.
   - A local preview window runs the project with no network access.
   - For the 7-year-old, replies are read aloud and kept short.
3. **The agent's tools** are only: write a file in the project, read a project file, and run the
   preview. There is no shell, no web search and no package installs.
4. **"How did you do that?"** turns any build into a short lesson, which links Workshop to Quests.

**To verify before building:**

- Anthropic's current usage policy on products that minors use.
- Its data-retention terms for API traffic.

In our setup the parent is the account holder and supervises.
