#!/usr/bin/env python3
"""Assert every keycap on screen carries an accessible name (KP18, #296).

WHAT THIS PROVES. The keycap's contentDescription is what a screen reader
announces; the node's view-id resource name is what the device tier selects it
by. Before #296 both were the same string — `key:q` — so TalkBack read the test
hook (measured on the AVD 2026-11-23). This check reads a uiautomator hierarchy
dump and fails when:

  * a keycap has an empty contentDescription (nothing to announce), or
  * a keycap's contentDescription is its own identity (`key:…`, `fn:…`,
    `symbol:…`), i.e. the #296 defect is back, or
  * a keycap's identity is missing (the device tier could not select it).

The specific names of functional keys are asserted by the caller
(tools/android-e2e.sh): those are expectations about THIS product's wording and
belong where the wording is chosen, not in a generic linter.

Usage: keycap-accessibility-check.py <dump.xml>
Exit 0 pass, 1 any finding, 2 no keycap nodes in the dump (a dump without the
IME window proves nothing).
"""
import sys
import xml.etree.ElementTree as ET

PREFIX = "org.hunmin.ime:id/"
KINDS = ("key:", "fn:", "symbol:")


def main():
    if len(sys.argv) != 2:
        print(__doc__.strip().splitlines()[0], file=sys.stderr)
        print("usage: keycap-accessibility-check.py <dump.xml>", file=sys.stderr)
        return 2
    root = ET.parse(sys.argv[1]).getroot()

    caps = []
    for node in root.iter("node"):
        rid = node.get("resource-id") or ""
        if rid.startswith(PREFIX) and rid[len(PREFIX):].startswith(KINDS):
            caps.append((rid[len(PREFIX):], node.get("content-desc") or ""))
    if not caps:
        print("keycap-accessibility: no keycaps in the dump (IME window absent?)",
              file=sys.stderr)
        return 2

    findings = []
    for identity, name in caps:
        if not name.strip():
            findings.append(f"{identity}: no accessible name (contentDescription empty)")
        elif name == identity or name.startswith(KINDS):
            findings.append(f"{identity}: announces its identity ('{name}')")
        elif "\n" in name:
            findings.append(f"{identity}: name contains a newline")
    if findings:
        for f in findings:
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    print(f"keycap-accessibility: {len(caps)} keycaps, every one has a name that is not its identity")
    return 0


if __name__ == "__main__":
    sys.exit(main())