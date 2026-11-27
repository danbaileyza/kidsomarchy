# Workshop (not started)

The kid-facing app for building things with an AI. The service side is done
in `kidsd` (`workshop.say`, `workshop.tool_results`, `workshop.reset`); see
`docs/ARCHITECTURE.md`.

Plan:

- A Qt Quick window: the kid's project list, a big text box with a microphone
  button (Omarchy's dictation), and replies read aloud for younger kids.
- Runs the four file tools as the kid, confined to `~/Workshop/<project>`:
  resolve paths with `QDir::cleanPath`, refuse `..` and absolute paths, and
  never follow symlinks out of the folder.
- A preview pane: a QtWebEngine view with the same kind of request guard as
  Kids TV, allowing only `file://` inside the project and no network at all.
- Says on screen that it's an AI, not a person.
- "How did you do that?" asks for an explanation of the last change.
