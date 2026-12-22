# Web interface design rules

The web interface follows the Orbital Link identity sheet ("Interface" section). This file writes down the rules that the
pages and `src/web/ui/main.css` follow. When you add a page or a control, use the classes here. Do not add inline colours
(`style=`): the host tests reject them.

## Colour

The web UI has its own colour layer under the identity. Burnt orange shows as itself in two places only: the logo segment and
the 2 px mark for the active navigation entry (`--mark`). Orange as a fill is for primary buttons only
(`--btn`). Orange text is for links only (`--link`).

| Token | Use | Dark | Light |
|---|---|---|---|
| `--bg` | Page background | `#18191b` | `#f6f5f2` |
| `--side` | Header and sidebar | `#1e2024` | `#eeede9` |
| `--card` | Cards, tables | `#25292e` | `#fff` |
| `--hover` | Row and menu hover | `#2d3238` | `#e4e2de` |
| `--bd` | 1 px separators and outlines | `#353b43` | `#e2e0da` |
| `--ink` | Primary text | `#e8ebef` | `#272924` |
| `--sub` | Labels, descriptions | `#a1a8b3` | `#5f625b` |
| `--mut` | Section labels, build ID | `#8a93a0` | `#6d7069` |
| `--mark` | Active navigation mark, focus ring. Never text | `#bc552d` | `#bc552d` |
| `--link` | Links, orange text | `#e58b4b` | `#a84617` |
| `--btn` / `--on-btn` | Primary button fill and its label | `#b84e1b` / `#f7f8f8` | `#b84e1b` / `#f7f8f8` |
| `--act` / `--act-ink` | Selected sidebar entry | `#352a22` / `#f0a66f` | `#f2e2d8` / `#93421f` |
| `--ok` | Working state | `#76c7a5` | `#28745a` |
| `--warn` | Degraded state | `#ddb36b` | `#8a6414` |
| `--bad` | Failures and destructive actions | `#de7979` | `#b23b3b` |

The identity sheet gives slightly different light values for some surfaces and `#d45b20` for the brand mark. The values above
are the ones the firmware uses now. Change them only together with the sheet.

`--ok`, `--warn` and `--bad` describe a state. They are never the colour of a normal action.

## Buttons

There are three button kinds, as in the identity sheet. Each form or card has at most one primary button.

| Kind | Look | Markup | Use for |
|---|---|---|---|
| Primary | Orange fill, off-white label | `<input type="submit">`, `<button>` (submits), `<a class="btn">` | The main action of a page or card: Submit, Apply changes, Save, Log in, Upgrade application, Import, Download settings file |
| Secondary | Outline in `--bd`, text in `--ink` | add `class="b2"`, or `<button type="button">` | Other actions next to a primary one, and actions that do not change settings: Cancel, Connect / Disconnect, Download HTML report, Show (password) |
| Destructive | Outline and text in `--bad` | add `class="b3"` | Actions that can make the unit unusable or lose data: Upgrade bootloader, Restart now (the confirmation page of the Restart device menu entry) and Save and restart on the Device role page. Use it for any future factory-reset button too |

- Size: 32 px high, 14 px side padding, 6 px radius, 13 px system font, weight 500.
- A disabled button is drawn at half opacity.
- A settings page shows one primary button at a time: Submit is primary, and once changes wait for Apply changes (which saves and restarts), Submit becomes secondary (`b2`) and Apply changes is the primary one. The notice at the top of the page ("Changes are waiting") links to Apply changes; it is a link, not a second button.
- An option that applies at once (the OpenRRC options under the Audio settings form) is an ON/OFF toggle, not a primary button.
- Never colour a button with `--warn`, `--ok` or `--bad` to show importance. "Apply changes" is a primary button. It is not a warning.
- A link that is not an action ("View log", "Restart now" in text) is a plain link in `--link`, not a button.

## ON/OFF toggles

The I/O page shows each output as a button that toggles it, and the Audio page does the same for Audio stream and the receive playout options, and the Radio page for "Leave radio on after a call". Its label is its state:

- ON: `class="ok"`, an outline and text in `--ok`.
- OFF: `class="bad"`, a neutral outline (`--bd`) and text in `--ink`. OFF is a normal state, so it is not drawn as an error.

## Status text

- Status values are coloured by their first word (`utils.js`): "OK", "Connected", "Excellent" in `--ok`; "Error", "Stalled" in
  `--bad`. Keep error texts starting with "Error" so they get the colour.
- Status dots (`.dot.ok`, `.dot.bad`) and the summary cards use the same tokens.
- An error message is text in `--bad`, weight 500. Do not put it in a coloured box.

## Help text

There is no help frame: the main frame always has the same width. Help goes on the page, next to the controls it is about.

- A hint is a `<p class="sub">` under its section (`enum web_note` in `web_layout.h`, text in `put_note()`). If it needs more
  than one or two sentences, use `put_help()`: the line that helps most stays in view, the rest is behind "More".
- A reference table (typical baud rates, the CW pot LED patterns) is a `<details>` with a `<summary>`, closed by default.
- A section of rarely used text fields can be folded (`fold` in the section table): it is drawn closed while all its fields
  are empty. Only Wi-Fi slots 3 to 8 are folded. Folded fields are still part of the settings form.

## Page size

The server builds a page again for every piece of up to 1 KiB it sends, so the work for a page grows with the square of its size.
The main loop does at most one settings-page render or streaming piece per pass, after servicing the network and RTP.
The console RTP statistics report this work separately as loop step `0106` (web poll).
`test_settings_pages_stay_small` in `test_web_pages` holds each settings page under a fixed size for both roles. If a change
needs more, raise that page's limit on purpose and say why in the commit.

## Layout and type

| Item | Value |
|---|---|
| Header | 56 px, lockup 110 × 26 at left |
| Sidebar | 224 px, rows 34 px. The selected entry has a square 2 px `--mark` bar on its left edge and the `--act` background, with no rounded corners |
| Content | max 1460 px on the card pages |
| Cards | radius 6–7 px, 1 px `--bd` border, no shadows, no gradients |
| Data rows | 38 px |
| Type | system-ui: 26/600 page titles, 15/600 card titles, 13/400–500 body, 11/600 uppercase section labels |
| Monospace | `ui-monospace`, only for IP and MAC addresses, hashes, hex and settings text fields |
| Fonts in flash | none |

## Changing the style sheets

1. Edit `src/web/ui/main.css` or `contents.css`.
2. Run `python3 -I tools/gen_web_assets.py`. It writes the gzip-compressed copies in `src/web/web_ui_gen.h`.
3. Increase the `?v=` number of `main.css` and `utils.js` in `src/web/http_server.c` (`UI_ASSETS`) and in the tests that
   name it, so browsers load the new sheet.
4. Regenerate the golden pages: `OPENRRC_UPDATE_GOLDEN=1 ./test_web_golden` from `test/`, then review the diff.
5. Both packed sheets together must stay at or below 2700 bytes of flash (checked in `test_web_pages`).
