# input-cost fixtures — one session, two sinks, shaped not captured

`tools/input-cost.py --selfcheck` reads `session.e3.trace` + `session.ui.trace`
and asserts the things no other test covers: that a two-file session pairs on
one session id, that the press counts and `t` spans agree, and that
`--reconstruct` rebuilds the text with the delete rule intact.

`input-cost-selfcheck` is a guard test that runs without a device, so these
files are **hand-assembled**, not captured. That is the point (see
`tests/trace/fixtures/README.md` for the same convention): the file states the
shape, and the shape is what the reader must handle.

## What the session is

Pressing `d k s s u`, backspace inside the composing word, then `u d`, which
leaves **안녕** in the editor. One press (the first `u`) never reaches the
adapter (`outcome: "none"`), which is the 9.4 % class KP27 exists to attribute.

| | |
|---|---|
| session id (`meta.started`) | `2026-12-06T00:00:00Z`, identical in both files |
| ui presses | 9 (8 `engine`, 1 `none`) |
| e3 events | 8 (the dropped press has no engine line, by construction) |
| reconstructed text | `안녕`, 9 strokes vs ideal 6 = +50 % |

## Provenance

- **Events 1–5 and 7–8 are the engine's own output**, produced 2026-12-06 by
  `build/hunmin-sim --data libhunmin/data --layout dubeolsik --keys dkssud
  --trace` (preedit ㅇ / 아 / 안 / commit 안+preedit ㄴ / 녀 / 녕), with the
  repeat of `u` after the delete reusing the same `u` output. The `commit` and
  `preedit` values are copied from that run, not invented.
- **The delete** (e3 line 7, ui `key: "backspace"`, preedit `ㄴ`) is
  hand-added: `hunmin-sim --keys` has no DEL syntax, so the editor-side
  behaviour is asserted by the reconstruction rule, not by the oracle.
- **The dropped press** (ui, `t: 120`, `outcome: "none"`) is hand-added: it is
  the case with no engine answer, so no engine line exists for it.
- **Coordinates** (`x`/`y`/`w`/`h`), `device`, `settings` and the `started`
  value are illustrative. They exercise the fields; they are not measurements
  of a device or its density.

## What it does not represent

A real device session, a real density, a forwarded key (`outcome:
"forwarded"` — its text is the app's, and `reconstruct` does not rebuild it),
or the maintainer's natural usage. The real evaluation is a device session
scored with `--reconstruct`; this fixture only proves the reader.
