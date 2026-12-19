# INTENT-MAIL-PILOT — the mail folder as a personal source for the intent ranker

Status: **pilot analysis for issue #449, not a ruling.** This document adds no
behaviour, no offer surface, no REQ id, no SPEC entry and no ABI change. Raw mail
text, addresses and token forms are not in this document, this repository or the
reports; only counts, ratios, timings and the paths of external artefacts are
carried here. Everything derived from the mail stayed on this PC under
`C:/Users/pc/hunmin-measurements/mail-pilot-2026-12-20/` (with `meta.json`).

## 0. Contract

- **Request.** Pilot-analyse the maintainer's mail folder as a personal data
  source for the intent ranker: inventory, own-text extraction, vocabulary
  comparison with the key log and public base set, and one pilot training use on
  this PC's CPU; run the comparison and pilot on the maintainer's own text and on
  all correspondents' text together and report both side by side.
- **Kind of work.** Measurement, documentation and decision-support (not design
  approval, not implementation).
- **Deliverables.** This document, `tools/mail-pilot-counts.py` (takes the mail
  folder as an argument and prints counts only), the external measurement
  directory with `meta.json`, and a pull request whose body says `Refs #449`.
- **Not done.** No change to `libhunmin/`, `frontends/`, the ABI, layout data,
  goldens or any SPEC; no mail text, address or token form in the repository,
  the pull request or this document; no upload, no Linux environment use, no
  access to any other mail source; the key log is evaluation-only; no ruling.
- **Question.** None asked; the choice of any next step is the maintainer's.

Evidence grade: `engine-measured` means a figure computed on this PC from the
named artefact (mail folder snapshot, public token set, key-log snapshot or
fine-tuned weights); it is not a population claim. The grades are
`docs/MODES-MEASUREMENT.md` section 5 rule 7.

## 1. Premise check and folder snapshot

The issue premise says 40 `.eml` files (about 21 MB), body about 116k characters
with about 24k Hangul and about 890 quoted lines, and dates around 2009-2011.
Measured at the snapshot used here (`engine-measured`): **308
files, 184,161,864 bytes**, dates 2009-06-08 to
2012-01-27; body 248,601 characters, 80,875
Hangul, 3,540 quoted lines beginning with `>`. The folder was
being populated by Thunderbird during this session: the file count rose from 90
to 308 between 02:04 and 02:11 local and then stayed at 308. This report uses one
fixed snapshot (SHA-256 `530c98eff976324f669ba970022b2c2b6789e044a04373e1d54274055742834f` over sorted filename, size and
file hash); if the folder grows, rerun the tool.

`docs/INTENT-90-PERCENT.md` is not on this branch (it exists on the unmerged
#445 branch); the section 3 distribution test was reproduced from that branch's
measurement script and method, not from a file at this path.

## 2. Inventory

**Sender domains** (the sender address is never written here):

| sender domain | files |
|---|---:|
| gmail.com | 134 |
| sunmoon.ac.kr | 120 |
| camars.kaist.ac.kr | 29 |
| naver.com | 10 |
| kaist.ac.kr | 5 |
| calab.kaist.ac.kr | 2 |
| hanmail.net | 2 |
| kiise.or.kr | 2 |
| paran.com | 2 |
| hotmail.com | 1 |
| unknown.email | 1 |

There are 32 distinct sender addresses and
104 distinct recipient addresses. **Maintainer-address
inference.** The issue rule is "the sender address that appears most often as a
recipient of the other messages". Among the 32 sender
addresses, the highest-scoring sender address appears as a recipient of other
senders' messages in 152 files, against
71 for the second-highest, but it is the
`From` address of only 1 file. A second sender address
sends 104 files
and shares the inferred address's normalised display name (the only sender with
that display name). The literal rule therefore selects 1
file; taking the shared display name as the same person's second address yields
105 maintainer messages. Both views are reported
throughout: `own` uses the union of 105 messages,
and the literal-rule-only subset is given in the extraction table. Confidence:
high that the literal-rule address belongs to the maintainer (152 incoming
messages), high that the same-display-name sender is the same person (104 sent
messages), but the literal rule alone under-selects sent mail in this folder.

Per-file inventory (index in sorted filename order; no filename, subject,
address or text):

| # | date | sender domain | body chars | Hangul chars | quoted lines | own |
|---:|---|---|---:|---:|---:|---|
| 1 | 2009-10-16 | sunmoon.ac.kr | 947 | 462 | 0 | no |
| 2 | 2009-10-09 | sunmoon.ac.kr | 810 | 311 | 0 | no |
| 3 | 2009-12-21 | sunmoon.ac.kr | 878 | 404 | 0 | no |
| 4 | 2011-04-07 | sunmoon.ac.kr | 650 | 119 | 0 | no |
| 5 | 2011-04-07 | sunmoon.ac.kr | 340 | 23 | 0 | no |
| 6 | 2011-03-03 | sunmoon.ac.kr | 410 | 76 | 0 | no |
| 7 | 2011-11-09 | sunmoon.ac.kr | 443 | 93 | 0 | no |
| 8 | 2010-03-30 | camars.kaist.ac.kr | 196 | 73 | 0 | no |
| 9 | 2010-11-16 | gmail.com | 80 | 55 | 0 | yes |
| 10 | 2009-11-05 | kaist.ac.kr | 465 | 76 | 0 | no |
| 11 | 2009-11-19 | kaist.ac.kr | 431 | 57 | 0 | no |
| 12 | 2011-05-12 | paran.com | 43 | 0 | 0 | no |
| 13 | 2011-05-13 | paran.com | 43 | 0 | 0 | no |
| 14 | 2011-01-06 | gmail.com | 42 | 0 | 0 | yes |
| 15 | 2010-12-28 | sunmoon.ac.kr | 42 | 0 | 0 | no |
| 16 | 2011-01-06 | sunmoon.ac.kr | 42 | 0 | 0 | no |
| 17 | 2011-11-24 | sunmoon.ac.kr | 42 | 0 | 0 | no |
| 18 | 2011-11-02 | naver.com | 1822 | 571 | 0 | no |
| 19 | 2009-12-09 | gmail.com | 1481 | 529 | 0 | no |
| 20 | 2011-11-19 | gmail.com | 1436 | 566 | 0 | no |
| 21 | 2011-11-20 | gmail.com | 1868 | 634 | 50 | no |
| 22 | 2009-11-05 | gmail.com | 747 | 214 | 0 | yes |
| 23 | 2010-11-17 | gmail.com | 978 | 366 | 0 | no |
| 24 | 2010-01-28 | gmail.com | 872 | 209 | 5 | no |
| 25 | 2009-10-26 | gmail.com | 1068 | 315 | 0 | yes |
| 26 | 2009-09-02 | gmail.com | 1838 | 339 | 0 | yes |
| 27 | 2009-09-22 | camars.kaist.ac.kr | 275 | 111 | 0 | no |
| 28 | 2011-10-11 | gmail.com | 2283 | 668 | 1 | yes |
| 29 | 2010-12-02 | gmail.com | 2392 | 672 | 0 | yes |
| 30 | 2011-06-22 | gmail.com | 337 | 113 | 0 | yes |
| 31 | 2010-06-03 | gmail.com | 1369 | 398 | 58 | yes |
| 32 | 2011-11-19 | gmail.com | 2894 | 485 | 68 | no |
| 33 | 2011-01-06 | gmail.com | 772 | 150 | 0 | yes |
| 34 | 2011-08-31 | sunmoon.ac.kr | 977 | 380 | 0 | no |
| 35 | 2010-06-18 | sunmoon.ac.kr | 1779 | 392 | 0 | no |
| 36 | 2010-05-24 | sunmoon.ac.kr | 716 | 213 | 0 | no |
| 37 | 2009-11-04 | sunmoon.ac.kr | 347 | 23 | 0 | no |
| 38 | 2012-01-10 | sunmoon.ac.kr | 3516 | 1286 | 77 | no |
| 39 | 2009-07-28 | sunmoon.ac.kr | 1037 | 348 | 0 | no |
| 40 | 2011-06-15 | sunmoon.ac.kr | 936 | 304 | 0 | no |
| 41 | 2011-11-22 | sunmoon.ac.kr | 1120 | 231 | 0 | no |
| 42 | 2010-11-30 | sunmoon.ac.kr | 1440 | 374 | 0 | no |
| 43 | 2009-07-28 | camars.kaist.ac.kr | 59 | 4 | 0 | no |
| 44 | 2010-03-15 | sunmoon.ac.kr | 470 | 105 | 0 | no |
| 45 | 2009-11-19 | sunmoon.ac.kr | 440 | 76 | 0 | no |
| 46 | 2010-12-07 | gmail.com | 281 | 104 | 0 | yes |
| 47 | 2011-07-06 | sunmoon.ac.kr | 744 | 279 | 0 | no |
| 48 | 2011-03-03 | sunmoon.ac.kr | 1038 | 525 | 0 | no |
| 49 | 2009-08-24 | sunmoon.ac.kr | 379 | 46 | 0 | no |
| 50 | 2011-09-06 | sunmoon.ac.kr | 699 | 263 | 0 | no |
| 51 | 2009-11-11 | sunmoon.ac.kr | 599 | 204 | 0 | no |
| 52 | 2011-08-16 | gmail.com | 88 | 35 | 0 | yes |
| 53 | 2009-09-14 | camars.kaist.ac.kr | 213 | 136 | 0 | yes |
| 54 | 2011-02-17 | sunmoon.ac.kr | 562 | 175 | 0 | no |
| 55 | 2011-12-23 | sunmoon.ac.kr | 611 | 199 | 0 | no |
| 56 | 2011-04-11 | sunmoon.ac.kr | 776 | 342 | 0 | no |
| 57 | 2010-07-26 | sunmoon.ac.kr | 516 | 149 | 0 | no |
| 58 | 2011-09-16 | sunmoon.ac.kr | 510 | 141 | 0 | no |
| 59 | 2011-04-15 | sunmoon.ac.kr | 424 | 85 | 0 | no |
| 60 | 2009-09-21 | sunmoon.ac.kr | 509 | 113 | 0 | no |
| 61 | 2011-05-03 | sunmoon.ac.kr | 776 | 312 | 0 | no |
| 62 | 2010-03-16 | hanmail.net | 493 | 89 | 0 | no |
| 63 | 2011-05-25 | sunmoon.ac.kr | 468 | 107 | 0 | no |
| 64 | 2010-03-04 | sunmoon.ac.kr | 759 | 307 | 0 | no |
| 65 | 2009-11-04 | sunmoon.ac.kr | 1143 | 592 | 0 | no |
| 66 | 2010-12-15 | sunmoon.ac.kr | 1120 | 584 | 0 | no |
| 67 | 2010-11-17 | sunmoon.ac.kr | 728 | 304 | 0 | no |
| 68 | 2011-11-17 | sunmoon.ac.kr | 884 | 416 | 0 | no |
| 69 | 2011-09-02 | sunmoon.ac.kr | 671 | 251 | 0 | no |
| 70 | 2009-12-16 | gmail.com | 114 | 82 | 0 | yes |
| 71 | 2011-06-09 | gmail.com | 296 | 170 | 0 | yes |
| 72 | 2011-04-08 | gmail.com | 284 | 61 | 0 | yes |
| 73 | 2011-11-23 | sunmoon.ac.kr | 423 | 75 | 0 | no |
| 74 | 2010-04-14 | sunmoon.ac.kr | 1288 | 361 | 0 | no |
| 75 | 2011-12-08 | sunmoon.ac.kr | 683 | 273 | 0 | no |
| 76 | 2009-09-25 | gmail.com | 90 | 47 | 0 | yes |
| 77 | 2011-12-07 | sunmoon.ac.kr | 612 | 204 | 0 | no |
| 78 | 2010-03-09 | sunmoon.ac.kr | 437 | 91 | 0 | no |
| 79 | 2009-07-24 | camars.kaist.ac.kr | 260 | 13 | 0 | no |
| 80 | 2010-01-08 | gmail.com | 108 | 57 | 0 | yes |
| 81 | 2010-01-08 | gmail.com | 108 | 57 | 0 | yes |
| 82 | 2009-06-08 | hanmail.net | 437 | 0 | 0 | no |
| 83 | 2010-10-15 | sunmoon.ac.kr | 412 | 74 | 0 | no |
| 84 | 2011-03-04 | sunmoon.ac.kr | 1040 | 485 | 0 | no |
| 85 | 2010-02-23 | gmail.com | 516 | 203 | 0 | yes |
| 86 | 2010-05-26 | gmail.com | 187 | 101 | 0 | yes |
| 87 | 2010-04-01 | sunmoon.ac.kr | 928 | 417 | 0 | no |
| 88 | 2011-08-17 | sunmoon.ac.kr | 757 | 327 | 0 | no |
| 89 | 2011-04-21 | sunmoon.ac.kr | 772 | 328 | 0 | no |
| 90 | 2009-12-22 | gmail.com | 119 | 73 | 0 | yes |
| 91 | 2010-12-13 | gmail.com | 281 | 184 | 0 | yes |
| 92 | 2009-11-12 | gmail.com | 272 | 98 | 0 | yes |
| 93 | 2010-11-17 | camars.kaist.ac.kr | 798 | 174 | 7 | no |
| 94 | 2009-11-05 | kaist.ac.kr | 1347 | 250 | 29 | no |
| 95 | 2009-12-09 | gmail.com | 1763 | 561 | 143 | yes |
| 96 | 2009-11-19 | gmail.com | 605 | 126 | 24 | yes |
| 97 | 2010-12-07 | gmail.com | 439 | 134 | 15 | no |
| 98 | 2011-03-07 | gmail.com | 1242 | 559 | 59 | yes |
| 99 | 2010-03-09 | gmail.com | 2083 | 204 | 0 | yes |
| 100 | 2011-08-16 | gmail.com | 415 | 136 | 17 | yes |
| 101 | 2011-08-16 | gmail.com | 215 | 76 | 10 | no |
| 102 | 2011-08-16 | gmail.com | 550 | 167 | 32 | no |
| 103 | 2009-09-25 | camars.kaist.ac.kr | 507 | 207 | 0 | no |
| 104 | 2009-10-08 | camars.kaist.ac.kr | 510 | 161 | 0 | no |
| 105 | 2009-10-13 | gmail.com | 559 | 243 | 24 | yes |
| 106 | 2009-10-30 | gmail.com | 1180 | 382 | 51 | yes |
| 107 | 2009-11-04 | gmail.com | 725 | 234 | 32 | yes |
| 108 | 2009-09-30 | camars.kaist.ac.kr | 344 | 169 | 13 | no |
| 109 | 2009-10-14 | camars.kaist.ac.kr | 813 | 265 | 31 | no |
| 110 | 2009-10-15 | camars.kaist.ac.kr | 1076 | 279 | 43 | no |
| 111 | 2009-10-30 | camars.kaist.ac.kr | 930 | 321 | 31 | no |
| 112 | 2009-09-16 | camars.kaist.ac.kr | 457 | 180 | 0 | no |
| 113 | 2011-02-18 | gmail.com | 711 | 209 | 32 | yes |
| 114 | 2011-09-16 | gmail.com | 787 | 239 | 26 | yes |
| 115 | 2011-04-15 | gmail.com | 618 | 137 | 22 | yes |
| 116 | 2009-09-16 | gmail.com | 423 | 173 | 0 | no |
| 117 | 2009-11-09 | sunmoon.ac.kr | 2131 | 725 | 75 | no |
| 118 | 2010-11-17 | gmail.com | 1365 | 536 | 50 | yes |
| 119 | 2010-11-18 | gmail.com | 943 | 380 | 35 | yes |
| 120 | 2010-11-23 | sunmoon.ac.kr | 1480 | 485 | 0 | no |
| 121 | 2011-06-09 | gmail.com | 472 | 204 | 0 | no |
| 122 | 2011-06-09 | gmail.com | 607 | 226 | 39 | yes |
| 123 | 2009-09-28 | camars.kaist.ac.kr | 263 | 71 | 0 | no |
| 124 | 2010-01-27 | gmail.com | 301 | 144 | 5 | no |
| 125 | 2010-02-23 | camars.kaist.ac.kr | 519 | 243 | 0 | no |
| 126 | 2010-02-23 | gmail.com | 766 | 254 | 15 | no |
| 127 | 2010-12-14 | sunmoon.ac.kr | 859 | 277 | 0 | no |
| 128 | 2009-11-12 | gmail.com | 781 | 186 | 36 | yes |
| 129 | 2009-11-12 | naver.com | 521 | 145 | 0 | no |
| 130 | 2009-10-05 | kaist.ac.kr | 375 | 134 | 8 | no |
| 131 | 2009-10-05 | kaist.ac.kr | 959 | 283 | 0 | no |
| 132 | 2010-03-15 | gmail.com | 233 | 25 | 0 | yes |
| 133 | 2011-03-14 | gmail.com | 830 | 179 | 30 | yes |
| 134 | 2011-11-24 | gmail.com | 1264 | 477 | 56 | yes |
| 135 | 2011-11-24 | sunmoon.ac.kr | 1742 | 573 | 0 | no |
| 136 | 2009-11-04 | gmail.com | 244 | 47 | 10 | yes |
| 137 | 2009-09-28 | gmail.com | 885 | 268 | 35 | no |
| 138 | 2009-09-28 | gmail.com | 1034 | 315 | 42 | yes |
| 139 | 2011-11-24 | gmail.com | 776 | 209 | 15 | yes |
| 140 | 2010-12-08 | gmail.com | 338 | 123 | 8 | yes |
| 141 | 2009-09-22 | camars.kaist.ac.kr | 1870 | 278 | 0 | no |
| 142 | 2009-10-19 | camars.kaist.ac.kr | 2110 | 299 | 0 | no |
| 143 | 2009-10-19 | camars.kaist.ac.kr | 1658 | 385 | 26 | no |
| 144 | 2009-09-22 | gmail.com | 1773 | 264 | 26 | no |
| 145 | 2009-10-05 | camars.kaist.ac.kr | 1790 | 263 | 0 | no |
| 146 | 2011-10-13 | gmail.com | 1263 | 350 | 90 | yes |
| 147 | 2009-09-29 | gmail.com | 1706 | 594 | 0 | no |
| 148 | 2009-10-06 | gmail.com | 1007 | 380 | 29 | yes |
| 149 | 2011-08-26 | gmail.com | 920 | 291 | 55 | yes |
| 150 | 2011-06-09 | gmail.com | 1481 | 511 | 100 | yes |
| 151 | 2010-02-24 | gmail.com | 1199 | 491 | 70 | yes |
| 152 | 2011-02-07 | hotmail.com | 1773 | 304 | 0 | no |
| 153 | 2010-02-09 | gmail.com | 778 | 227 | 39 | yes |
| 154 | 2009-09-17 | sunmoon.ac.kr | 1695 | 752 | 26 | no |
| 155 | 2009-09-23 | sunmoon.ac.kr | 960 | 329 | 0 | no |
| 156 | 2010-08-16 | gmail.com | 673 | 176 | 39 | yes |
| 157 | 2010-02-17 | calab.kaist.ac.kr | 1119 | 345 | 0 | no |
| 158 | 2010-12-02 | gmail.com | 2674 | 747 | 0 | no |
| 159 | 2010-12-03 | gmail.com | 466 | 193 | 0 | no |
| 160 | 2010-12-02 | gmail.com | 2873 | 765 | 160 | yes |
| 161 | 2010-12-03 | gmail.com | 220 | 143 | 0 | yes |
| 162 | 2010-12-03 | gmail.com | 646 | 241 | 43 | yes |
| 163 | 2010-12-03 | gmail.com | 1521 | 542 | 74 | yes |
| 164 | 2010-04-20 | gmail.com | 941 | 299 | 52 | yes |
| 165 | 2011-04-07 | gmail.com | 510 | 219 | 40 | yes |
| 166 | 2011-04-25 | gmail.com | 1085 | 297 | 68 | yes |
| 167 | 2011-04-27 | sunmoon.ac.kr | 1646 | 453 | 0 | no |
| 168 | 2009-12-07 | gmail.com | 528 | 119 | 19 | yes |
| 169 | 2011-06-08 | gmail.com | 831 | 240 | 45 | yes |
| 170 | 2009-10-05 | camars.kaist.ac.kr | 371 | 18 | 2 | no |
| 171 | 2009-10-13 | gmail.com | 1392 | 233 | 55 | yes |
| 172 | 2009-10-19 | gmail.com | 1772 | 320 | 61 | yes |
| 173 | 2009-10-30 | gmail.com | 1658 | 317 | 62 | yes |
| 174 | 2009-10-13 | naver.com | 526 | 192 | 0 | no |
| 175 | 2009-09-18 | gmail.com | 2410 | 705 | 82 | yes |
| 176 | 2009-09-08 | sunmoon.ac.kr | 1096 | 406 | 17 | no |
| 177 | 2009-09-08 | sunmoon.ac.kr | 1224 | 454 | 32 | no |
| 178 | 2009-09-11 | sunmoon.ac.kr | 877 | 258 | 17 | no |
| 179 | 2009-09-18 | sunmoon.ac.kr | 2070 | 593 | 63 | no |
| 180 | 2009-09-18 | sunmoon.ac.kr | 2782 | 767 | 63 | no |
| 181 | 2010-06-03 | camars.kaist.ac.kr | 1312 | 389 | 0 | no |
| 182 | 2010-06-03 | camars.kaist.ac.kr | 1323 | 396 | 0 | no |
| 183 | 2010-06-03 | gmail.com | 1208 | 366 | 59 | yes |
| 184 | 2010-06-03 | gmail.com | 1688 | 508 | 82 | no |
| 185 | 2009-10-13 | gmail.com | 315 | 211 | 0 | yes |
| 186 | 2009-10-05 | gmail.com | 722 | 366 | 0 | no |
| 187 | 2010-04-05 | gmail.com | 315 | 136 | 34 | yes |
| 188 | 2012-01-18 | gmail.com | 3942 | 1376 | 100 | yes |
| 189 | 2012-01-21 | gmail.com | 4020 | 1431 | 100 | yes |
| 190 | 2012-01-25 | gmail.com | 4788 | 1652 | 148 | yes |
| 191 | 2012-01-21 | sunmoon.ac.kr | 4209 | 1570 | 81 | no |
| 192 | 2012-01-25 | sunmoon.ac.kr | 4101 | 1506 | 77 | no |
| 193 | 2010-12-01 | gmail.com | 450 | 134 | 19 | yes |
| 194 | 2011-01-06 | gmail.com | 751 | 142 | 26 | yes |
| 195 | 2011-01-06 | sunmoon.ac.kr | 599 | 106 | 0 | no |
| 196 | 2009-10-26 | calab.kaist.ac.kr | 204 | 135 | 0 | no |
| 197 | 2011-05-10 | unknown.email | 48 | 33 | 0 | no |
| 198 | 2009-08-08 | gmail.com | 26 | 12 | 0 | yes |
| 199 | 2009-09-17 | gmail.com | 24 | 18 | 0 | yes |
| 200 | 2009-09-20 | gmail.com | 7 | 5 | 0 | yes |
| 201 | 2009-10-08 | gmail.com | 9 | 6 | 0 | yes |
| 202 | 2009-11-05 | gmail.com | 16 | 12 | 0 | yes |
| 203 | 2009-10-06 | sunmoon.ac.kr | 59 | 20 | 0 | no |
| 204 | 2009-10-08 | sunmoon.ac.kr | 44 | 36 | 0 | no |
| 205 | 2009-09-30 | gmail.com | 24 | 18 | 0 | yes |
| 206 | 2009-09-30 | gmail.com | 42 | 32 | 0 | yes |
| 207 | 2009-09-30 | gmail.com | 20 | 15 | 0 | yes |
| 208 | 2009-10-06 | gmail.com | 8 | 7 | 0 | yes |
| 209 | 2009-12-14 | gmail.com | 10 | 8 | 0 | yes |
| 210 | 2010-09-02 | gmail.com | 22 | 16 | 0 | yes |
| 211 | 2010-09-02 | gmail.com | 19 | 14 | 0 | yes |
| 212 | 2010-09-02 | gmail.com | 10 | 7 | 0 | yes |
| 213 | 2010-09-16 | gmail.com | 40 | 15 | 0 | yes |
| 214 | 2010-09-16 | gmail.com | 30 | 15 | 0 | yes |
| 215 | 2010-09-02 | gmail.com | 5 | 3 | 0 | no |
| 216 | 2010-09-02 | gmail.com | 6 | 4 | 0 | no |
| 217 | 2010-09-09 | gmail.com | 53 | 19 | 0 | no |
| 218 | 2010-09-16 | gmail.com | 49 | 34 | 0 | no |
| 219 | 2012-01-26 | camars.kaist.ac.kr | 1193 | 549 | 0 | no |
| 220 | 2010-03-15 | camars.kaist.ac.kr | 633 | 147 | 0 | no |
| 221 | 2009-09-01 | sunmoon.ac.kr | 875 | 182 | 0 | no |
| 222 | 2011-05-30 | sunmoon.ac.kr | 798 | 319 | 0 | no |
| 223 | 2011-03-14 | sunmoon.ac.kr | 490 | 130 | 0 | no |
| 224 | 2011-11-23 | sunmoon.ac.kr | 914 | 377 | 0 | no |
| 225 | 2009-08-10 | naver.com | 91 | 39 | 0 | no |
| 226 | 2009-09-08 | naver.com | 88 | 35 | 0 | no |
| 227 | 2009-11-04 | naver.com | 77 | 31 | 0 | no |
| 228 | 2010-12-08 | gmail.com | 334 | 164 | 0 | yes |
| 229 | 2011-11-24 | camars.kaist.ac.kr | 381 | 61 | 0 | no |
| 230 | 2009-11-20 | sunmoon.ac.kr | 147 | 106 | 0 | no |
| 231 | 2010-12-08 | gmail.com | 47 | 29 | 0 | no |
| 232 | 2009-09-21 | gmail.com | 645 | 230 | 0 | yes |
| 233 | 2011-04-25 | gmail.com | 142 | 99 | 0 | no |
| 234 | 2011-02-07 | sunmoon.ac.kr | 241 | 154 | 0 | no |
| 235 | 2010-12-29 | sunmoon.ac.kr | 581 | 197 | 0 | no |
| 236 | 2009-10-01 | sunmoon.ac.kr | 612 | 206 | 0 | no |
| 237 | 2010-02-17 | sunmoon.ac.kr | 662 | 236 | 0 | no |
| 238 | 2011-10-05 | sunmoon.ac.kr | 1071 | 450 | 0 | no |
| 239 | 2011-10-12 | sunmoon.ac.kr | 888 | 318 | 0 | no |
| 240 | 2011-10-13 | sunmoon.ac.kr | 634 | 214 | 0 | no |
| 241 | 2009-09-25 | sunmoon.ac.kr | 1097 | 422 | 0 | no |
| 242 | 2009-10-06 | sunmoon.ac.kr | 1388 | 585 | 0 | no |
| 243 | 2009-10-06 | sunmoon.ac.kr | 501 | 119 | 0 | no |
| 244 | 2009-09-18 | sunmoon.ac.kr | 1018 | 344 | 0 | no |
| 245 | 2011-08-24 | sunmoon.ac.kr | 648 | 226 | 0 | no |
| 246 | 2011-08-17 | sunmoon.ac.kr | 1017 | 415 | 0 | no |
| 247 | 2011-05-27 | sunmoon.ac.kr | 1054 | 399 | 0 | no |
| 248 | 2010-10-29 | sunmoon.ac.kr | 710 | 252 | 0 | no |
| 249 | 2012-01-10 | naver.com | 409 | 254 | 0 | no |
| 250 | 2009-11-16 | sunmoon.ac.kr | 493 | 123 | 0 | no |
| 251 | 2010-02-23 | sunmoon.ac.kr | 969 | 449 | 0 | no |
| 252 | 2010-04-30 | sunmoon.ac.kr | 675 | 225 | 0 | no |
| 253 | 2011-04-01 | sunmoon.ac.kr | 1304 | 601 | 0 | no |
| 254 | 2010-02-09 | sunmoon.ac.kr | 548 | 153 | 0 | no |
| 255 | 2011-10-26 | naver.com | 489 | 306 | 0 | no |
| 256 | 2009-09-15 | sunmoon.ac.kr | 1081 | 490 | 0 | no |
| 257 | 2009-11-09 | sunmoon.ac.kr | 603 | 200 | 0 | no |
| 258 | 2012-01-05 | naver.com | 389 | 197 | 0 | no |
| 259 | 2009-11-19 | sunmoon.ac.kr | 757 | 305 | 0 | no |
| 260 | 2010-11-25 | sunmoon.ac.kr | 1009 | 399 | 0 | no |
| 261 | 2010-10-14 | sunmoon.ac.kr | 834 | 343 | 0 | no |
| 262 | 2009-08-25 | sunmoon.ac.kr | 838 | 349 | 0 | no |
| 263 | 2009-10-09 | sunmoon.ac.kr | 969 | 453 | 0 | no |
| 264 | 2010-08-12 | sunmoon.ac.kr | 503 | 136 | 0 | no |
| 265 | 2010-12-02 | sunmoon.ac.kr | 1168 | 443 | 0 | no |
| 266 | 2010-12-08 | sunmoon.ac.kr | 1171 | 430 | 0 | no |
| 267 | 2010-12-13 | sunmoon.ac.kr | 699 | 144 | 0 | no |
| 268 | 2010-04-19 | sunmoon.ac.kr | 630 | 215 | 0 | no |
| 269 | 2009-11-05 | sunmoon.ac.kr | 1058 | 471 | 0 | no |
| 270 | 2009-12-30 | sunmoon.ac.kr | 779 | 329 | 0 | no |
| 271 | 2010-03-22 | sunmoon.ac.kr | 676 | 244 | 0 | no |
| 272 | 2011-04-28 | sunmoon.ac.kr | 602 | 190 | 0 | no |
| 273 | 2011-04-02 | naver.com | 262 | 147 | 0 | no |
| 274 | 2011-04-22 | sunmoon.ac.kr | 721 | 226 | 0 | no |
| 275 | 2009-12-05 | sunmoon.ac.kr | 389 | 58 | 0 | no |
| 276 | 2009-10-19 | sunmoon.ac.kr | 684 | 208 | 0 | no |
| 277 | 2009-12-09 | sunmoon.ac.kr | 1054 | 319 | 0 | no |
| 278 | 2009-12-09 | sunmoon.ac.kr | 1011 | 461 | 0 | no |
| 279 | 2011-06-08 | sunmoon.ac.kr | 561 | 169 | 0 | no |
| 280 | 2009-12-03 | sunmoon.ac.kr | 669 | 238 | 0 | no |
| 281 | 2009-12-07 | sunmoon.ac.kr | 1005 | 373 | 0 | no |
| 282 | 2010-04-26 | sunmoon.ac.kr | 460 | 109 | 0 | no |
| 283 | 2009-12-04 | gmail.com | 73 | 51 | 0 | yes |
| 284 | 2009-10-05 | gmail.com | 116 | 70 | 0 | yes |
| 285 | 2010-03-16 | gmail.com | 12 | 9 | 0 | no |
| 286 | 2009-10-12 | gmail.com | 811 | 113 | 0 | yes |
| 287 | 2011-06-21 | gmail.com | 101 | 42 | 0 | yes |
| 288 | 2010-12-29 | gmail.com | 44 | 30 | 0 | yes |
| 289 | 2011-09-01 | gmail.com | 185 | 98 | 0 | yes |
| 290 | 2009-12-24 | gmail.com | 228 | 139 | 0 | yes |
| 291 | 2009-12-24 | gmail.com | 79 | 52 | 0 | yes |
| 292 | 2011-12-07 | sunmoon.ac.kr | 400 | 66 | 0 | no |
| 293 | 2011-09-01 | gmail.com | 14 | 0 | 0 | no |
| 294 | 2010-09-07 | sunmoon.ac.kr | 630 | 220 | 0 | no |
| 295 | 2009-12-14 | gmail.com | 46 | 30 | 0 | yes |
| 296 | 2010-06-03 | camars.kaist.ac.kr | 901 | 246 | 0 | no |
| 297 | 2009-12-07 | gmail.com | 167 | 114 | 0 | yes |
| 298 | 2010-04-05 | gmail.com | 156 | 97 | 0 | no |
| 299 | 2009-12-09 | camars.kaist.ac.kr | 373 | 20 | 0 | no |
| 300 | 2009-08-31 | camars.kaist.ac.kr | 118 | 12 | 0 | no |
| 301 | 2010-12-01 | gmail.com | 293 | 106 | 0 | yes |
| 302 | 2010-05-26 | gmail.com | 323 | 115 | 0 | yes |
| 303 | 2011-01-06 | gmail.com | 90 | 59 | 0 | yes |
| 304 | 2011-04-29 | gmail.com | 103 | 45 | 0 | yes |
| 305 | 2009-09-25 | gmail.com | 130 | 60 | 0 | no |
| 306 | 2009-07-28 | camars.kaist.ac.kr | 110 | 33 | 0 | no |
| 307 | 2012-01-20 | kiise.or.kr | 4431 | 1630 | 0 | no |
| 308 | 2012-01-27 | kiise.or.kr | 4436 | 1634 | 0 | no |

## 3. Extraction

Applied to each message: use non-attachment `text/plain`, else strip
`text/html`; remove attachment text, forwarded/original header blocks, quoted
replies (lines beginning with `>` and the block after the first unquoted
`On ... wrote:`, a Korean-language quote header, or `-----Original Message-----`
header), and the block after the last `--` signature separator. Both subsets are
counted with the same steps:

| subset | messages | raw chars (Hangul) | after attachments (Hangul) | after forwarded headers (Hangul) | after quoted replies (Hangul) | final own chars (Hangul) |
|---|---:|---:|---:|---:|---:|---:|
| maintainer (`own`) | 105 | 6,162,143 (24,088) | 76,430 (24,037) | 75,057 (23,692) | 26,188 (9,212) | 24,321 (8,477) |
| all correspondents (`all`) | 308 | 37,814,773 (81,977) | 248,601 (80,875) | 245,833 (80,255) | 143,823 (49,884) | 138,557 (49,085) |
| literal rule address only | 1 | 213 (136) | 213 (136) | 213 (136) | 213 (136) | 213 (136) |

| subset | attachments (parts / bytes / text chars removed) | forwarded blocks / chars removed | quoted lines (lines beginning `>`) / block lines / chars removed | signature blocks / chars removed |
|---|---:|---:|---:|---:|
| `own` | 38 / 65,829,118 / 6,085,713 | 8 / 1,373 | 2,479 / 2,505 / 48,869 | 21 / 1,867 |
| `all` | 128 / 132,927,708 / 37,566,172 | 16 / 2,768 | 3,540 / 4,520 / 102,010 | 35 / 5,266 |

The raw count includes text attachments before removal, which is why attachment
removal is large; quoted removal is the largest text step after attachments.
All counts are `engine-measured` on the snapshot.

## 4. Vocabulary comparison

Tokenisation is the base builder's: Hangul-syllable runs (NFC, length 1-12) and
Latin `[A-Za-z][A-Za-z0-9_'-]{1,23}` length 2-24. Mail time split for the
distribution test: messages before 2011-01-01 are training, on or after are test
(4,035 own tokens: 3,060
train / 975 test; 20,510
all tokens: 13,226 train /
7,284 test). Public split is the same
deterministic token hash as INTENT-90-PERCENT section 3; key-log split is the
same session split (sessions 0-3 train, 4-6 test).

| subset | tokens | forms | Hangul / Latin forms | forms in key-log eval | share of subset forms | share of key-log eval forms | occurrence share | forms in public | share of subset forms | share of public forms | occurrence share |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `own` | 4,035 | 1,701 | 1,413 / 288 | 95 | 5.58 % | 15.83 % | 7.06 % | 471 | 27.69 % | 2.11 % | 35.81 % |
| `all` | 20,510 | 5,672 | 5,034 / 638 | 169 | 2.98 % | 28.17 % | 5.99 % | 1139 | 20.08 % | 5.09 % | 36.11 % |

Reference counts: the public base has 24,899
selected rows and 22,357 unique
selected forms; the key-log evaluation split has 875
slots and 600 unique forms (its slots are
present in public selected forms 53.26 %).
All 1,701 own forms
appear in the all-correspondents set (29.99 %
of the all set's forms). No forms were mixed-script or other-script.

**Distribution-separation test** (same features, data and optimizer as
INTENT-90-PERCENT section 3: hashed character 1-3 grams in 4,096 buckets plus
script/length/case/digit/punctuation flags and bias, logistic regression AdamW
120 epochs, batch 256, seed 424; each side balanced to the smaller side per
split; held-out rows are mail test and the other side's test):

| comparison | train rows per side | test rows per side | balanced accuracy | AUC | other-side accuracy | mail-side accuracy | Hangul accuracy (n) | Latin accuracy (n) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| own vs public | 3060 | 975 | 85.03 % | 92.25 % | 80.92 % | 89.13 % | 78.05 % (1016) | 92.61 % (934) |
| all vs public | 13226 | 5063 | 82.54 % | 90.35 % | 83.88 % | 81.20 % | 74.76 % (5634) | 92.30 % (4492) |
| own vs key log | 1465 | 875 | 82.29 % | 87.32 % | 85.83 % | 78.74 % | 81.12 % (1467) | 88.34 % (283) |
| all vs key log | 1465 | 875 | 79.37 % | 85.67 % | 84.69 % | 74.06 % | 78.45 % (1522) | 85.53 % (228) |

The section 3 public-vs-log reference was 84.90 % balanced accuracy and 0.923
AUC. `own` vs public lands at 85.03 % / 0.923, `all` vs public at 82.54 % /
0.904; `own` vs key log is 82.29 % / 0.873 and `all` vs key log 79.37 % / 0.857.
The mail is therefore distinguishable from both public and key-log token
distributions well above chance, and the all-correspondents set is less separated
from both than the maintainer's own mail (it contains more shared forms). This
is a distribution finding, not a model score.

## 5. Pilot use

**Threshold and amount.** A minimum of 10,000 sentence-derived key-level pairs per
subset was set before training as the floor for a meaningful fine-tune (about one
eighth of the 79,926-pair round-2 public base, and enough to cover the mail token
forms across prefixes). Both subsets clear it. `own`: 24,800
pairs from 3,484 token occurrences and
1,654 forms (21,605 Hangul /
3,195 Latin; 50
empty prefixes skipped; max prefix length 26 /
27). `all`:
142,704 pairs from 18,989 token
occurrences and 5,561 forms
(124,123 Hangul / 18,581 Latin;
407 empty prefixes skipped; max
prefix length 33 /
34). Every pair's physical keys were
rendered through both `sin3-p2-basic` and `us-qwerty` by the same builder path as
round 5; all pair characters are inside the round-5 216-character vocabulary.

**Training.** Round-5 two-channel 1M transformer (pretrained public checkpoint,
1,024,866 parameters), CPU 8 threads, 1 epoch,
batch 128, learning rate 2e-4, AdamW weight decay 0.01, class-weighted cross
entropy, seed 424. `own`: 109.4 s training
(136.2 s wall), epoch train accuracy
97.11 %, full-pass accuracy
97.87 %. `all`: 718.1 s
training (877.8 s wall), epoch train accuracy
99.04 %, full-pass accuracy
99.33 %. Both fine-tuned checkpoints stay in the
measurement directory; nothing was trained on the key log.

**Evaluation** on the round-2 key-log snapshot, sessions 4-6
(6,103 decision points,
56 wrong-mode points; same points and
split as rounds 2-5; evaluation only, `engine-measured`):

| model | shown P at 0.20 | show rate at 0.20 | wrong-mode recall at 0.20 | shown P at 0.50 | accepted P at 0.90 | accepted at 0.90 | accept rate at 0.90 | wrong-mode recall at 0.90 | top-1 accuracy | max offered at P >= 50 % (recall) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| public pretrained (round 5) | 11.79 % | 3.20 % | 41.07 % | 17.60 % | 22.22 % | 72 | 1.18 % | 28.57 % | 97.76 % | 10 (8.93 %) |
| public scratch (round 5) | 11.59 % | 3.39 % | 42.86 % | 18.85 % | 24.32 % | 74 | 1.21 % | 32.14 % | 97.84 % | 12 (10.71 %) |
| fine-tuned on own mail | 8.54 % | 4.03 % | 37.50 % | 14.29 % | 22.22 % | 81 | 1.33 % | 32.14 % | 97.53 % | 12 (10.71 %) |
| fine-tuned on all correspondents | 11.11 % | 3.10 % | 37.50 % | 14.63 % | 20.24 % | 84 | 1.38 % | 30.36 % | 97.66 % | 30 (26.79 %) |

Same-script / other-script accepted precision at 0.90: public pretrained
53.33 % /
14.04 %,
public scratch
56.25 % /
15.52 %,
fine-tuned own
36.36 % /
16.95 %,
fine-tuned all
29.63 % /
15.79 %.

**Pilot finding.** One CPU epoch on mail pairs did not improve the overall
accepted precision at 0.90: fine-tuned `own` matches the public pretrained
baseline at 22.22 %, fine-tuned `all` is 20.24 %, and both have lower shown
precision at 0.20 (8.54 % / 11.11 % vs 11.79 %) and lower wrong-mode recall at
0.20 (37.50 % / 37.50 % vs 41.07 %). Fine-tuned `all` raises the largest offered
set that reaches 50 % accepted precision from 10 points (8.93 % recall) to 30
points (26.79 % recall); same-script accepted precision at 0.90 falls from
53.33 % to 29.63 %. Training accuracy (97-99 %) far exceeds evaluation
top-1 accuracy, consistent with fitting the mail register rather than
transferring the key-log distribution; this is a finding, not a verdict.

## 6. What this source can and cannot represent

- **Can represent:** the maintainer's real Hangul wording and Korean-English
  mixed phrasing in 2009-2012 administrative/academic mail; the correspondents'
  additional wording; a larger set of sentence contexts than the key log, all
  rendered through both layouts.
- **Cannot represent:** typed chat or command-line typing (this is formal mail
  prose); wrong-mode typing events (mail has no keystroke labels, so every pair's
  label comes from the token's script); editor or application hints; the
  maintainer's current vocabulary after 2012; other people or other registers;
  live offer/accept behaviour. The fine-tune also cannot add characters outside
  the round-5 vocabulary (none of the mail pair characters were outside it).
- **Privacy limit:** the text, addresses, derived pairs and weights cannot be
  shared or committed, so reproducing this analysis requires the same local
  folder; only counts and scripts are shareable.

## 7. Privacy confirmation and reproduction

- All mail files were read only on this PC; no other mail source or account was
  used; the Linux environment was not used for any step.
- Derived text (`extracted.jsonl`, `own-text.txt`, `all-text.txt`), pair files,
  fine-tuned weights, scripts and `meta.json` live only under
  `C:/Users/pc/hunmin-measurements/mail-pilot-2026-12-20/`; the repository gains
  this document and `tools/mail-pilot-counts.py`. The tool takes the folder as an
  argument and prints counts only; it never prints an address, filename, subject
  or text.
- Checks performed before hand-off: `git diff --name-only` shows only the
  document and tool; `git diff` and this document contain no email address and no
  Hangul token from the mail; the tool output was inspected as the counts JSON;
  the folder snapshot hash (530c98eff976324f669ba970022b2c2b6789e044a04373e1d54274055742834f) matched before and after
  measurement; no upload, push of mail data or Linux call occurred. The key log
  was read only by the evaluation harness.
- Reproduce inventory/extraction counts:

```sh
python3 tools/mail-pilot-counts.py <mail-folder>
```

The vocabulary separation, pair build, fine-tune/evaluation and metadata scripts
are listed in the measurement directory's `meta.json`; they take the local
paths as arguments and write only under the measurement directory.
