#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Inventory and extraction counts for issue #449 (mail pilot).

Reads a folder of `.eml` files and prints counts only. It never prints mail
text, addresses, subjects or filenames: the inferred maintainer address stays
in memory (callers that need it may import `analyze_folder` and write it only
inside the measurement directory outside the repository).

Rules applied for the own-text extraction:
  * body selection: non-attachment text/plain parts, else text/html stripped;
  * attachments: text of parts marked attachment/filename removed and counted;
  * forwarded headers: forwarded/original-message header block removed;
  * quoted replies: lines beginning with `>` and the block after the first
    unquoted `On ... wrote:` (or Korean-style `... wrote:` / `... wrote:`) line;
  * signatures: block after the last `--` signature separator.

The same removal steps run on two subsets: messages sent by the inferred
maintainer address (`own`) and every message in the folder (`all`).
"""
from __future__ import annotations

import argparse
import collections
import datetime
import email
import email.message
import email.policy
import email.utils
import html
import json
import pathlib
import re
import unicodedata

HANGUL_RANGES = (
    (0x1100, 0x11FF), (0x3130, 0x318F), (0xA960, 0xA97F),
    (0xAC00, 0xD7A3), (0xD7B0, 0xD7FF),
)

QUOTED_LINE = re.compile(r"^\s*>")
SIG_SEP = re.compile(r"^--\s*$")
KO_FWD = "\uc804\ub2ec\ub41c\\s*\uba54\uc2dc\uc9c0"
KO_ORIG = "\uc6d0\ubcf8\\s*\uba54\uc2dc\uc9c0"
KO_FWD_HEADER = ("\ubcf4\ub0b8\\s*\uc0ac\ub78c|\ubc1b\ub294\\s*\uc0ac\ub78c|"
                 "\ub0a0\uc9dc|\uc81c\ubaa9")
KO_QUOTE_HEADER = "\ub2d8\uc774\\s*\uc791\uc131|\uc791\uc131"
FWD_MARKER = re.compile(
    rf"^\s*(?:-{{2,}}\s*(?:Forwarded message|{KO_FWD})\s*-*"
    r"|Begin forwarded message:)\s*$",
    re.IGNORECASE,
)
QUOTE_MARKER = re.compile(
    rf"^\s*-{{2,}}\s*(?:Original Message|{KO_ORIG})\s*-*\s*$",
    re.IGNORECASE,
)
FWD_HEADER = re.compile(
    rf"^\s*(?:From|Date|Sent|To|Cc|Bcc|Subject|Reply-To|{KO_FWD_HEADER})\s*:",
    re.IGNORECASE,
)
QUOTE_HEADER_EN = re.compile(r"^\s*On\b.{0,400}?\b(?:wrote|writes)\s*:\s*$", re.IGNORECASE)
QUOTE_HEADER_EN_WRAP = re.compile(r"^\s*On\b")
QUOTE_HEADER_KO = re.compile(
    rf"^\s*(?:\d{{4}}\ub144\s+.*|.*\b(?:wrote|writes)\b.*)?(?:{KO_QUOTE_HEADER})\s*:\s*$"
)

def is_hangul(ch: str) -> bool:
    o = ord(ch)
    return any(lo <= o <= hi for lo, hi in HANGUL_RANGES)


def count_hangul(text: str) -> int:
    return sum(1 for ch in text if is_hangul(ch))


def decode_part(part) -> str:
    try:
        payload = part.get_payload(decode=True)
    except Exception:
        payload = None
    if payload is None:
        raw = part.get_payload()
        if isinstance(raw, list):
            return ""
        return raw if isinstance(raw, str) else ""
    charset = part.get_content_charset()
    candidates = []
    if charset:
        candidates.append(charset)
    candidates += ["utf-8", "cp949", "euc-kr", "latin-1"]
    for cs in candidates:
        try:
            return payload.decode(cs)
        except (LookupError, UnicodeDecodeError):
            continue
    return payload.decode("utf-8", "replace")


def strip_html(text: str) -> str:
    text = re.sub(r"(?is)<(script|style|head)\b.*?</\1\s*>", " ", text)
    text = re.sub(r"(?i)<br\s*/?>", "\n", text)
    text = re.sub(r"(?i)</(?:p|div|tr|li|h[1-6]|table)\s*>", "\n", text)
    text = re.sub(r"(?s)<[^>]+>", "", text)
    text = html.unescape(text).replace("\xa0", " ")
    return text


def normalize_text(text: str) -> str:
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    return text


def addresses_of(header_values) -> list[str]:
    out = []
    for value in header_values or []:
        try:
            pairs = email.utils.getaddresses([str(value)])
        except Exception:
            continue
        for _, addr in pairs:
            addr = (addr or "").strip().strip("<>").strip().lower()
            if "@" in addr:
                out.append(addr)
    return out


def sender_domain(addr: str) -> str:
    return addr.rsplit("@", 1)[-1] if "@" in addr else ""


def parse_message(raw: bytes) -> email.message.Message:
    return email.message_from_bytes(raw, policy=email.policy.default)


def body_and_attachments(msg):
    """Return (main_body, attachment_text, n_attach, attach_bytes)."""
    attachment_texts = []
    plain_parts = []
    html_parts = []
    n_attach = 0
    attach_bytes = 0

    def walk(part):
        nonlocal n_attach, attach_bytes
        if part.is_multipart():
            for child in part.get_payload() or []:
                walk(child)
            return
        disp = (part.get_content_disposition() or "").lower()
        filename = part.get_filename()
        is_attach = disp == "attachment" or bool(filename)
        try:
            payload = part.get_payload(decode=True)
        except Exception:
            payload = b""
        if is_attach:
            n_attach += 1
            attach_bytes += len(payload or b"")
            if part.get_content_maintype() == "text":
                txt = decode_part(part)
                if part.get_content_type() == "text/html":
                    txt = strip_html(txt)
                attachment_texts.append(normalize_text(txt))
            return
        if part.get_content_maintype() != "text":
            return
        ctype = part.get_content_type()
        if ctype == "text/plain":
            plain_parts.append(decode_part(part))
        elif ctype == "text/html":
            html_parts.append(decode_part(part))

    walk(msg)
    if plain_parts:
        main = "\n".join(plain_parts)
    elif html_parts:
        main = "\n".join(strip_html(p) for p in html_parts)
    else:
        main = ""
    main = normalize_text(main)
    attachment_text = normalize_text("\n".join(attachment_texts))
    return main, attachment_text, n_attach, attach_bytes


def remove_forwarded_headers(text: str) -> tuple[str, int, int]:
    """Remove forwarded/original-message header blocks; keep body after blank line."""
    lines = text.split("\n")
    out = []
    removed_chars = 0
    removed_blocks = 0
    i = 0
    while i < len(lines):
        if FWD_MARKER.match(lines[i]):
            removed_blocks += 1
            removed_chars += len(lines[i]) + (1 if i < len(lines) - 1 else 0)
            i += 1
            # remove contiguous header lines and blank separator after marker
            saw_header = False
            while i < len(lines):
                ln = lines[i]
                if FWD_HEADER.match(ln):
                    saw_header = True
                    removed_chars += len(ln) + 1
                    i += 1
                elif saw_header and not ln.strip():
                    removed_chars += 1
                    i += 1
                    break
                else:
                    break
            continue
        out.append(lines[i])
        i += 1
    return "\n".join(out), removed_chars, removed_blocks


def quote_blocks(lines: list[str]) -> list[bool]:
    """Mark lines removed as quoted replies.

    Every line beginning with `>` is removed, and the block from the first
    unquoted `On ... wrote:` / Korean-style quote header / `-----Original Message-----`
    header to the end of the message is removed.
    """
    marked = [QUOTED_LINE.match(ln) is not None for ln in lines]
    start_block = None
    for i, ln in enumerate(lines):
        if QUOTE_MARKER.match(ln):
            start_block = i
            break
        if QUOTE_HEADER_EN.match(ln) or QUOTE_HEADER_KO.match(ln):
            start_block = i
            break
        if QUOTE_HEADER_EN_WRAP.match(ln) and i + 1 < len(lines):
            if re.search(r"\b(?:wrote|writes)\s*:\s*$", lines[i + 1], re.IGNORECASE):
                start_block = i
                break
    if start_block is not None:
        for j in range(start_block, len(lines)):
            marked[j] = True
    return marked


def remove_quoted_replies(text: str) -> tuple[str, int, int, int]:
    lines = text.split("\n")
    quoted_lines = sum(1 for ln in lines if QUOTED_LINE.match(ln))
    marked = quote_blocks(lines)
    kept = [ln for ln, m in zip(lines, marked) if not m]
    removed = [ln for ln, m in zip(lines, marked) if m]
    quoted_chars = sum(len(ln) for ln in removed) + max(0, len(removed) - 1)
    return "\n".join(kept), quoted_chars, quoted_lines, len(removed)


def remove_signature(text: str) -> tuple[str, int, int]:
    lines = text.split("\n")
    idx = None
    for i, ln in enumerate(lines):
        if SIG_SEP.match(ln):
            idx = i
    if idx is None:
        return text, 0, 0
    removed = lines[idx:]
    return "\n".join(lines[:idx]), sum(len(x) for x in removed) + len(removed) - 1, 1


def extract_own_text(msg):
    main, attach_text, n_attach, attach_bytes = body_and_attachments(msg)
    raw = main + (("\n" + attach_text) if attach_text else "")
    after_attach = main
    after_fwd, fwd_chars, fwd_blocks = remove_forwarded_headers(after_attach)
    after_quote, quote_chars, quoted_lines, quote_block_lines = remove_quoted_replies(after_fwd)
    after_sig, sig_chars, sig_blocks = remove_signature(after_quote)
    return {
        "raw_chars": len(raw),
        "raw_hangul": count_hangul(raw),
        "after_attachments_chars": len(after_attach),
        "after_attachments_hangul": count_hangul(after_attach),
        "attachments": n_attach,
        "attachment_bytes": attach_bytes,
        "attachment_chars_removed": len(raw) - len(after_attach),
        "after_forwarded_chars": len(after_fwd),
        "after_forwarded_hangul": count_hangul(after_fwd),
        "forwarded_chars_removed": len(after_attach) - len(after_fwd),
        "forwarded_blocks": fwd_blocks,
        "after_quoted_chars": len(after_quote),
        "after_quoted_hangul": count_hangul(after_quote),
        "quoted_chars": len(after_fwd) - len(after_quote),
        "quoted_lines": quoted_lines,
        "quote_block_lines": quote_block_lines,
        "signature_chars_removed": len(after_quote) - len(after_sig),
        "signature_blocks": sig_blocks,
        "own_chars": len(after_sig),
        "own_hangul": count_hangul(after_sig),
        "text": after_sig,
    }


def parse_date(msg):
    value = msg.get("Date")
    if not value:
        return None, None
    try:
        dt = email.utils.parsedate_to_datetime(str(value))
    except Exception:
        return None, None
    if dt is None:
        return None, None
    if dt.tzinfo is None:
        dt = dt.replace(tzinfo=datetime.timezone.utc)
    return dt.isoformat(), dt.timestamp()


def analyze_folder(folder) -> dict:
    folder = pathlib.Path(folder)
    files = sorted(folder.glob("*.eml"))
    per_file_parse = []
    recipient_counts = collections.Counter()
    sender_files = collections.Counter()
    sender_names = collections.defaultdict(set)
    errors = 0
    for path in files:
        raw = path.read_bytes()
        try:
            msg = parse_message(raw)
        except Exception:
            errors += 1
            per_file_parse.append(None)
            continue
        from_addrs = addresses_of(msg.get_all("From", []))
        from_addr = from_addrs[0] if from_addrs else ""
        try:
            pairs = email.utils.getaddresses([str(x) for x in msg.get_all("From", [])])
        except Exception:
            pairs = []
        for name, addr in pairs:
            a = (addr or "").strip().strip("<>").strip().lower()
            if a == from_addr and (name or "").strip():
                sender_names[from_addr].add(" ".join((name or "").split()).lower())
        recipient_addrs = addresses_of(msg.get_all("To", []) + msg.get_all("Cc", []))
        sender_files[from_addr] += 1
        for addr in set(recipient_addrs):
            if addr != from_addr:
                recipient_counts[addr] += 1
        date_iso, ts = parse_date(msg)
        ext = extract_own_text(msg)
        per_file_parse.append({
            "filename": path.name,
            "from_addr": from_addr,
            "date": date_iso,
            "ts": ts,
            "ext": ext,
            "bytes": len(raw),
        })

    # Infer the maintainer: among addresses that appear as a sender, the one
    # occurring most often as a recipient of other senders' messages.
    sender_candidates = {addr: recipient_counts.get(addr, 0)
                         for addr in sender_files if addr}
    ranked = sorted(sender_candidates.items(), key=lambda kv: (-kv[1], kv[0]))
    maintainer = ""
    maintainer_count = 0
    if ranked:
        maintainer, maintainer_count = ranked[0]
    second_count = ranked[1][1] if len(ranked) > 1 else 0
    maintainer_names = sender_names.get(maintainer, set())
    same_name_senders = sorted(
        a for a in sender_files
        if a and a != maintainer and (sender_names.get(a, set()) & maintainer_names)
    ) if maintainer_names else []
    maintainer_addrs = {maintainer} | set(same_name_senders) if maintainer else set()
    rule_only_rows = []

    rows = []
    inventory = []
    for i, p in enumerate(per_file_parse, 1):
        if p is None:
            inventory.append({"index": i, "error": True})
            continue
        ext = p["ext"]
        is_own = bool(maintainer) and p["from_addr"] in maintainer_addrs
        row = {
            "sender_domain": sender_domain(p["from_addr"]),
            "date": (p["date"] or "")[:10],
            "date_iso": p["date"],
            "ts": p["ts"],
            "from_maintainer": is_own,
            "body_chars": ext["after_attachments_chars"],
            "body_hangul": ext["after_attachments_hangul"],
            "raw_chars": ext["raw_chars"],
            "raw_hangul": ext["raw_hangul"],
            "attachment_chars_removed": ext["attachment_chars_removed"],
            "after_forwarded_chars": ext["after_forwarded_chars"],
            "after_forwarded_hangul": ext["after_forwarded_hangul"],
            "forwarded_chars_removed": ext["forwarded_chars_removed"],
            "after_quoted_chars": ext["after_quoted_chars"],
            "after_quoted_hangul": ext["after_quoted_hangul"],
            "quoted_chars": ext["quoted_chars"],
            "quote_block_lines": ext["quote_block_lines"],
            "signature_chars_removed": ext["signature_chars_removed"],
            "own_chars": ext["own_chars"],
            "own_hangul": ext["own_hangul"],
            "quoted_lines": ext["quoted_lines"],
            "attachments": ext["attachments"],
            "attachment_bytes": ext["attachment_bytes"],
            "forwarded_blocks": ext["forwarded_blocks"],
            "signature_blocks": ext["signature_blocks"],
            "from_addr": p["from_addr"],
            "filename": p["filename"],
            "text": ext["text"],
        }
        rows.append(row)
        inventory.append({
            "index": i,
            "sender_domain": row["sender_domain"],
            "date": row["date"],
            "body_chars": row["body_chars"],
            "body_hangul": row["body_hangul"],
            "quoted_lines": row["quoted_lines"],
            "quoted_chars": row["quoted_chars"],
            "attachments": row["attachments"],
            "from_maintainer": row["from_maintainer"],
            "own_chars": row["own_chars"],
            "own_hangul": row["own_hangul"],
        })

    def aggregate(selected):
        keys = [
            "raw_chars", "raw_hangul", "body_chars", "body_hangul",
            "attachment_chars_removed", "after_forwarded_chars", "after_forwarded_hangul",
            "forwarded_chars_removed", "after_quoted_chars", "after_quoted_hangul",
            "quoted_chars", "signature_chars_removed", "own_chars", "own_hangul",
            "quoted_lines", "quote_block_lines", "attachments", "attachment_bytes",
            "forwarded_blocks", "signature_blocks",
        ]
        out = {"messages": len(selected)}
        for k in keys:
            out[k] = sum(r[k] for r in selected)
        return out

    own_rows = [r for r in rows if r["from_maintainer"]]
    rule_only_rows = [r for r in rows if r["from_addr"] == maintainer]
    dates = sorted(r["date"] for r in rows if r["date"])
    return {
        "files": len(files),
        "errors": errors,
        "total_bytes": sum(p["bytes"] for p in per_file_parse if p),
        "date_min": dates[0] if dates else None,
        "date_max": dates[-1] if dates else None,
        "sender_domains": dict(collections.Counter(r["sender_domain"] for r in rows)),
        "sender_addresses": len(sender_files),
        "recipient_addresses": len(recipient_counts),
        "maintainer_inference": {
            "address": maintainer,
            "same_name_senders": same_name_senders,
            "recipient_message_count": maintainer_count,
            "from_message_count": sender_files.get(maintainer, 0),
            "second_recipient_message_count": second_count,
            "unique_senders": len(sender_files),
            "same_display_name_sender_count": len(same_name_senders),
            "messages_from_rule_address": len(rule_only_rows),
            "messages_from_maintainer": len(own_rows),
            "rule": "sender address occurring most often as recipient of other senders' messages; union with sender addresses sharing its display name",
        },
        "extraction": {
            "own": aggregate(own_rows),
            "own_rule_address_only": aggregate(rule_only_rows),
            "all": aggregate(rows),
        },
        "inventory": inventory,
        "rows_internal": rows,
    }


def public_summary(result: dict) -> dict:
    """Counts-only view (no address, filename, text or token)."""
    returned = {k: v for k, v in result.items()
                if k not in ("rows_internal", "inventory")}
    inf = dict(result["maintainer_inference"])
    inf.pop("address", None)
    inf.pop("same_name_senders", None)
    returned["maintainer_inference"] = inf
    returned["inventory"] = [
        {k: v for k, v in row.items() if k != "error"}
        for row in result["inventory"]
    ]
    return returned


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("folder", help="directory containing .eml files")
    args = ap.parse_args()
    result = analyze_folder(args.folder)
    print(json.dumps(public_summary(result), ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
