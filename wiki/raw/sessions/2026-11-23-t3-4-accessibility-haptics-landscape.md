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