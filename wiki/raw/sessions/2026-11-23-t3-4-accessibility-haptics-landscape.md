---
title: "T3-4: accessibility names, haptics, landscape — and two wrong first readings"
created: 2026-11-23
updated: 2026-11-23
ingested: 2026-11-23
type: session
status: active
tags: [android, keypad, accessibility, haptics, landscape, kp18, kp19, kp20]
sources:
  - ../../../docs/SPEC-ANDROID-KEYPAD.md
  - ../../../docs/DESIGN-ANDROID-KEYPAD.md
  - ../../../docs/REQ-MAP.md
  - ../../../tests/manual-checklists/android-keypad-accessibility.md
  - https://github.com/scobyseo/hunmin/issues/296
  - https://github.com/scobyseo/hunmin/issues/285
confidence: high
---

# T3-4: accessibility names, haptics, landscape — and two wrong first readings

Issue #296, the last Track 3 lane of 0.4 (#285). Its scope sentence is the
whole requirement source — "Accessibility labels, haptic feedback, and
landscape conventions for the soft keyboard. Follows Android conventions; no
speculation beyond what the lane spec asks" — so the three requirements (KP18,
KP19, KP20 in `docs/SPEC-ANDROID-KEYPAD.md`) are the platform contract plus a
measurement, and every number that is a choice rather than a convention is
marked provisional. The keypad itself came from
[[2026-11-22-t3-3-soft-keyboard-ui]]; the symbol data from
[[2026-11-22-t3-2-symbol-data-and-issue-alignment]].

## The defects, measured before they were fixed

**The announced name was a test hook.** Keycaps carried their device-tier tap
identity as `contentDescription`, so the platform hierarchy — the tree an
assistive service reads — said `content-desc="key:q"`. There was no other
channel to put an identity in, which is why the two had grown into one value.
The fix is a channel split: the identity moves to the node's *view-id resource
name* (`org.hunmin.ime:id/key:q`, printed by uiautomator as `resource-id` and
never spoken), and `contentDescription` becomes the name — the label for a
character key, the action string for a functional one (`⇧` is not a name), the
node's selected state for the armed shift.

**Landscape had no geometry at all.** The picture's 46 dp rows were a portrait
measurement; in landscape five rows plus gaps were 61 % of the display on the
measured AVD, and this service disables the platform's fullscreen-editor
fallback on purpose (a hardware-keyboard choice). Rows now shrink to keep the
grid within half the display, with a 30 dp floor that wins when both cannot
hold.

## The two wrong readings, kept because they were instructive

1. **"The platform gates haptics, so one call is enough."** The first
   measurement counted *records* in `dumpsys vibrator_manager` and saw one with
   the keyboard switch off. `dumpsys` lists **attempts**, not only played
   vibrations — the record was there and its status was `ignored_for_settings`
   because the *other* switch was the one doing the gating. Re-measured with
   our own gate bypassed, one switch at a time:

   | keyboard_vibration_enabled | haptic_feedback_enabled | record |
   |---|---|---|
   | 1 | 1 | `finished`, 105 ms |
   | 0 | 1 | `finished`, 103 ms |
   | 1 | 0 | `ignored_for_settings`, 0 ms |

   So the IME must enforce the keyboard switch itself (the platform ignores it
   for this path) and the platform keeps enforcing touch haptics. Gboard,
   measured the same way, does the mirror image: no *call* at all with the
   keyboard switch off. Both gates now exist, and tier E2 asserts the statuses,
   not the record count.

2. **"The tap identity can live in `text`."** Considered and dropped: the
   dump-visible attributes are exactly what a screen reader consumes, so any
   identity placed there is announced. The only dump-visible channel that is
   not speech is the resource-id name — measured, then used.

## What the device tier measures now

- `tools/keycap-accessibility-check.py`: every keycap has a name, no name is an
  identity, no name is empty (44 keycaps on the picture's text page).
- The functional names, the armed shift's `selected="true"`, and the label
  behind `key:q` are asserted from the same dump.
- `tools/keypad-geometry-check.py` after a real rotation: portrait 121 px rows /
  657 px grid = 27.4 % of 2400; landscape 95 px rows / 527 px grid = 48.8 % of
  1080; names intact; `d`,`k` still compose 아.
- Haptics: a `finished` `category=KEYBOARD` record whose reason is
  `performHapticFeedback` with the switch on, **no record** with it off, and the
  probe key types in both arms.

Tier E2 was red on **master as well** on this host while the work was done (the
AVD runs without KVM — `scoby` is not in the `kvm` group), so the baseline was
checked before believing any red. Two of its flake modes were measured and
fixed rather than retried away: a refused UiAutomation registration made
`dump_ui` return the *previous* screen (a stale hierarchy, worse than none),
and a keycap absent from one dump is not absent from the screen.

## What stays open

The landscape numbers (half the display, 30 dp floor) are provisional and the
maintainer has not ruled on them; a landscape thumb-split and the night palette
are not drawn; whether TalkBack speaks the label child text in addition to the
keycap frame's name cannot be measured on this host (no speech output) and is
listed in `tests/manual-checklists/android-keypad-accessibility.md` instead of
being claimed. Whether to re-enable the platform's fullscreen editor for a soft
keypad session is a separate proposal.

## The landscape split (second request, same lane)

The maintainer asked for one more landscape feature after the first round:

> "landscape mode에서는 한가지 기능이 더 필요해. 가운데에 공간을 두는 기능. 매우 큰
> 장치에서는 엄지 손가락 이동이 힘들어서 양쪽으로 키를 분리하는 게 좋아. 일반적인
> 분할 키보드 방식을 찾아보자. 한국인과 미국인이 선호하는 분할 키보드 방식도
> 달라서, 가운데 있는 키는 양쪽에 분산되어 있는 게 더 효율적이야."

Recorded as KP21. What the work produced, and the two corrections the
measurements forced:

1. **The trigger was wrong first.** The draft used *width* ≥ 600 dp, which would
   have split **every phone in landscape** (914×411 dp has a 914 dp width). The
   honest measure is the SHORT side — Android's `sw600dp` tablet breakpoint —
   which is also what "매우 큰 장치" means. The same measurement showed Gboard on
   the AVD drawing ONE keyboard across a 975 dp landscape display, so a vendor's
   threshold cannot be copied; the platform's tablet class can.
2. **The centre keys are distributed, and the space bar is the centre key.** In
   두벌식 the centre column is ㅅ/ㅛ/ㅎ/ㅠ — two consonants (also the jongseong)
   and two vowels, i.e. syllable edges that combine with the other half; in
   QWERTY it is t/y/g/b, whole letters. A straight cut hands one thumb all of
   that work, so the rule alternates an odd row's middle key by row (`g` left,
   `b` right, comma left) and draws the space bar **once per thumb**. Measured
   on a 975×610 dp display: five split rows, a 396 px centre gap, `g|h` and
   `c|v` boundaries, 45 keycaps (the 44 plus the second space), both space bars
   typing (`"아 "`, then the right space + `s` → `"아  ㄴ"`); on the phone's own
   landscape: 44 keycaps, no gap, one space bar.

The survey obligation ("일반적인 분할 키보드 방식을 찾아보자") is answered in
`docs/DESIGN-ANDROID-KEYPAD.md` §17.1 in two registers: the **measured** Gboard
result above, and **recorded knowledge of the products, explicitly not evidence**
— the vendor pages were tried and not retrieved (Google's page 200 without the
topic, Apple 429, Samsung 404), so no claim about their behaviour is presented as
verified. What the survey does settle is the shape (two halves, centre gap,
per-half space) and that the trigger is a device/user decision, never a bare
width.

Open at hand-over: the gap percentage and its 48–180 dp bounds, which side starts
the alternation, a user toggle below the breakpoint, portrait tablets, and a
per-layout centre assignment (the rule distributes by row, not by what the key
means in each layout — §17.3 has the data a per-layout rule would be decided
against).

Tier E2 was made runnable on this unaccelerated AVD by three flake fixes found in
the process (retry `focus_editor`, verify `mCurMethodId` before typing, a third
`tap_key` attempt), and one finding was recorded rather than papered over: after
a rebuild, `adb install -r` failed with `INSTALL_FAILED_UPDATE_INCOMPATIBLE` even
though the host APK matched `~/.android/debug.keystore` — the installed copy came
from an earlier build of the same path signed by a different key, with Gradle's
build cache in the middle. The AVD copy was reinstalled; the build-cache/signing
interaction is a maintainer finding.

### Amendment the same day: the palm margin at the edges

> "the ui has too little gap on the edge. so that edge keys tends to be
> unintentionally pressed with my palm touching there."

A split changes the hand posture: the thumb is on the keys and the rest of the
hand is on the display edge, so the picture's 2 dp margin — right for a phone,
where the thumbs hold the edges — is a key under the palm on a tablet. The fix
is a palm margin on each display edge, **split only** (the unsplit grid stays
edge to edge): 6 % of the width, 24–96 dp, added to `KeypadGeometry` and laid out
as a fixed spacer at each end of every split row. The centre gap and the two
margins together make the halves a band the hands rest around.

Measured on the overridden 2560 px tablet display: palm margins **158 px left /
159 px right** (≈60 dp) against the pre-amendment 2.3 dp (6 px), with the centre
gap unchanged at 396 px and both halves still typing. The phone's own landscape
was measured too: no centre gap, one space bar, and no added margin on the right
(7 px); the 134 px on its left is the platform's own inset padding for the
landscape cutout, not ours.

Six percent is a first value chosen to be plainly larger than what it replaces,
**not a measured preference** — palm size and grip decide it, which is why the
manual checklist now has a step for it.

### KP22: the palm margin is not a split property

> "it does in every layout."
> "not just a problem of split keyboard."

The margin shipped inside the split was the wrong shape. The edge contact the
maintainer reported happens in every layout and both orientations, so the margin
became its own requirement (KP22) and now applies to the Hangul page, the English
page and the symbol page, portrait and landscape, split or not.

Then the value was rejected too — "24dp는 너무 커" — and the honest answer to
*why 24* was that it had no criterion of its own: it was the tablet's 6 % of
975 dp clamped to its 24 dp floor on a 411 dp phone, where it ate 12 % of the key
width for nothing measured. So the rule is two values now: **10 dp on a phone**
(twice the picture's 5 dp key gap, which keeps 94 % of the key width; measured
32/33 px to the key box, i.e. 26 px of clear glass) and **6 % of the width,
48–96 dp on a tablet**, where the whole hand is on the glass beside the keys
(measured 158/159 px in the split). The phone-landscape run shows the two
contributions side by side: 160 px on the left (the platform's 134 px cutout
inset plus our 26) and 33 px on the right (ours). One bug came out of the
correction: `screenHeightDp` is the LONG side in portrait, so reading it as the
short side put every portrait phone in the tablet branch and gave it 48 dp — the
measurement caught it immediately (a 50 dp margin where 10 was intended).

Two measurements forced a second change rather than a bigger number. The margin
narrows the keys — a 411 dp phone's 10-across row goes 36.2 → 31.3 dp — and with
the picture's fixed 19/10/9 sp type the label and the corner hint **overlapped**
(`key:2` `2` vs `@`), then the shifted-jamo sublabel did too (`key:q` `ㅃ` vs
`ㅂ`, a 1 px overlap). Both were caught by the overlap guard, not by eye. So the
type scale now derives from the page's narrowest regular key (ratios of the
picture's sizes, clamped to 14/8/7 sp) and a sublabelled key lifts its main label
8 dp clear of the sublabel's ruled bottom-left corner. The condition that governs
is the maintainer's own: "글자가 겹치지만 않는다면".

The trade-off is stated, not hidden: 24 dp per side costs ~13 % of key width on
the densest phone rows, which is already under the 48 dp guidance recorded in
`docs/ANDROID-SYMBOL-INTERACTION.md`. A smaller fraction keeps the keys wider and
protects the edge less; the percentage and both bounds stay provisional, and the
manual checklist now asks for the palm test in every layout plus a "text still
fits" check on the narrowest device.
