# Workshop

The kid-facing app for building games and toys with an AI. The conversation,
the model and the API key live in `kidsd`; this app sends what the kid types,
runs the model's file tools as the kid, and shows the result.

- **Projects** live in `~/Workshop/<project>`. The four tools (`write_file`,
  `read_file`, `list_files`, `show_preview`) go through `ProjectFiles`, which
  opens everything relative to the project folder with `openat2` and
  `RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS`. No path, `..` or symlink (even one
  made after the check) reaches outside. Files are at most 512 KB, 200 per
  project, four folders deep. A single read is capped at 60K characters so a
  batch of results stays under kidsd's 100K limit.
- **The preview** serves the project through its own `workshop://<project>/`
  scheme, never `file://`. A request guard refuses everything else: websites,
  YouTube, WebSockets, other projects, local files. Navigation away is refused
  before it starts; new windows, downloads and permission requests are
  refused; peer-to-peer connections, service workers and `window.open` are
  switched off by a script that runs before the page's own. Nothing is kept
  between runs (off-the-record profile).
- **Proof:** `tests/workshop/preview` loads a hostile page that tries remote
  fetches, a YouTube thumbnail and script, a youtube-nocookie iframe, a
  WebSocket, an event stream, `window.open`, links, `file://` reads, another
  project's files, an encoded `..`, a beacon and WebRTC. None get out, and every
  request the guard let through was the project's own files. The project's own
  `fetch()` works.
- **For the kid:** the app says it's an AI and that a grown-up can read the
  chats; younger kids get bigger text; today's budget shows as "building
  power", not money.

Not yet: read-aloud for early readers, a "How did you do that?" button, and a
proper icon. Development builds take `--dev --root DIR --project NAME --say
TEXT --shot FILE` for trying it without clicking.
