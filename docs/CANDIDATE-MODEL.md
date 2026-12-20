# CANDIDATE-MODEL — on-screen keyboard candidate model, first measurement round

Status: **first measurement round for #456, not a ruling and not an implementation.**
It compares three completion designs and one typo-correction extension on public
held-out documents. No engine, frontend, ABI, layout-data or golden file changed.
The requirement is KP27 in `docs/SPEC-ANDROID-KEYPAD.md` (the on-screen keyboard
candidate model: word completions extended with typo-corrected candidates); the
show/select policy is the open ruling in #308, and the offer/outcome record that
personalisation needs is #428. The on-screen layout pair is KP17 (`dubeolsik` +
`us-qwerty`), not `sin3-p2-basic`.

## 1. Scope and what this round measured

- **Completion**: from the dubeolsik keys typed so far in the word in flight,
  propose up to three candidate words. Measured at each key-prefix length (1
  jamo, 2, …), at the empty prefix (word-initial), and at the whole word.
- **Typo correction as an extension of the same model**: generate neighbour-key
  substitutions and one-key omissions over held-out words; report the share
  corrected at the top-1 and top-3 by typo kind, and the false-offer rate on
  correctly typed words.
- **Cost**: model size, memory bound and per-keystroke latency on this PC in
  Python and in a small C kernel, with a per-keystroke budget statement for a
  phone. Device latency is not measured in this round (`unverifiable-here`).
- **Not done**: no integration, no offer surface, no personalisation, no
  verdict, no new ctest, no English completion, no time-saved measurement.

## 2. Data, split and evaluation list

The split is the round-6 document-level holdout (seed 451, proportion 0.2 for
every document-bearing source): held-out iff
`int(sha256(f"451:{source}:{document_id}")[:16],16)/2^64 < 0.2`. The held-out
Korean documents are 36 `kowiki-sentences` pages, 5 `aihub-sentences` members,
56 `kowiki-intros` records and 1,432 `tldr-ko` pages. The same rule was applied
to extract both sides of the public sentence text (`extract_sentences_split.py`):
**9,180 held-out sentences** and **36,694 training sentences**; training rows
identical to a held-out sentence were skipped (leak guard, 837 skipped rows).
Only public sources were read; no maintainer log or mail was read.

**Evaluation word list.** `heldout-words.jsonl` has **97,994 Korean word
occurrences** (32,031 unique word forms) from the held-out sentences, each with
its sentence prefix (the Hangul words before it in the same sentence) and its
dubeolsik key sequence. Key sequences were derived from
`libhunmin/data/layouts/dubeolsik.json` via Unicode NFD and verified by replaying
all 223,943 lexicon + held-out words through `build/hunmin-sim.exe --batch`:
**0 mismatches**. **OOV** against the training lexicon is 10,668 occurrences
(10.89 %) and 9,450 unique forms (29.5 %).

**Public lexicon.** `ranker-base-split-2026-12-20/train/tokens.tsv` Hangul rows
summed over training sources: **214,493 entries**, total count 638,294,555,
training documents and documentless aggregate frequency lists only (licences and
sources in `docs/INTENT-RANKING.md` §3). Held-out documents contribute nothing
to the lexicon or to the character model. The round-6 form-level leak filter
used for classifier pairs is not applied to the lexicon, because a completion
lexicon must contain common word forms learned from training documents; the
OOV figures above are the cost of that choice. English completion is **omitted**
this round: KP17's on-screen layout pair is dubeolsik + `us-qwerty` (no Hangul
composition on the Latin side), so the Korean candidate model is the KP27
surface and English is secondary.

The measured typo facts from #367/#400 are the motivation for the two typo
kinds: deletion was 16.1 % of presses in a later capture and a vowel-less
syllable ("하는" typed as "한ㄴ") occurred 83 times in one capture; this round
models them as one-key omission and neighbour-key substitution, not as a logged
confusion matrix.

## 3. Designs compared

All three designs share the candidate set: lexicon words whose dubeolsik key
sequence starts with the typed key prefix. Ranking differs:

- **lexicon+frequency**: rank by summed public training count. At the empty
  prefix it offers the three most frequent public words.
- **char n-gram**: an order-3 character n-gram over dubeolsik key symbols
  (33 key symbols + word-boundary space + sentence-start marker; absolute
  discounting D=0.75, unigram smoothing α=0.1), trained on the 36,694 training
  sentences (393,980 Hangul word runs, 3,389,713 tokens, 7,991 triples). It
  ranks candidates by `P(candidate + boundary | sentence prefix, typed prefix)`.
  **The round-5 pretrained transformer was not used**: it was trained on
  `sin3-p2-basic`-rendered text, whose key-to-character rendering differs from
  dubeolsik; using it would need a dubeolsik re-render and retrain. The order-3
  n-gram was trained on dubeolsik from the start and is the character model
  measured here (transformer re-train remains open).
- **hybrid**: a 0.5/0.5 softmax mixture over the candidate set of the char
  n-gram probability and candidate-set frequency; λ=0.5 fixed a priori, not
  tuned on held-out text.

**Typo correction extension.** The candidate set is lexicon words at
key-sequence Levenshtein distance ≤ 1 from the typed sequence (average 1.9
candidates for substitution typos, 2.6 for omissions). The **edit-distance
baseline** ranks by (distance, frequency), so an exact valid word wins. The
**model rankings** use the same distance-≤1 set but rank it by the char n-gram
word log-probability given the sentence prefix, or by the hybrid, with no
explicit edit-cost term. Typo generation assumptions: QWERTY physical-row
adjacency (left/right and directly above/below, no diagonals); a shifted key
keeps shift only when the neighbour has a distinct shifted jamo; omission
deletes one key press (one jamo), split into vowel and consonant deletion.
Sampling: up to 2 typos per word per kind from a deterministic
sha256(word, kind)-seeded sample (64,062 substitution and 64,062 omission
instances over the 32,031 unique held-out forms; 27,618 vowel and 36,444
consonant deletions, counted as sub-kinds of the same omission instances).

## 4. Completion results (top-1 / top-3 accuracy, %)

Denominator is all word occurrences that reach that prefix length; `empty` is
the word-initial position with the sentence prefix. `whole word` means the
prefix has reached the word's full key length. Full per-length table is
`completion-results.json`.

| prefix keys | N | lexicon+frequency | char n-gram | hybrid |
|---|---:|---:|---:|---:|
| 0 (empty) | 97,994 | 0.62 / 1.70 | 0.37 / 1.59 | 1.26 / 2.17 |
| 1 | 97,994 | 3.31 / 7.45 | 2.65 / 4.55 | 3.00 / 6.21 |
| 2 | 97,994 | 9.79 / 17.98 | 5.50 / 10.65 | 8.30 / 15.85 |
| 3 | 94,169 | 18.54 / 31.77 | 9.75 / 17.72 | 13.96 / 28.46 |
| 4 | 88,800 | 32.61 / 49.87 | 20.20 / 35.94 | 28.64 / 45.50 |
| 5 | 83,290 | 41.38 / 60.16 | 33.90 / 50.09 | 39.30 / 57.97 |
| 6 | 67,024 | 44.56 / 62.97 | 37.76 / 54.95 | 42.60 / 61.39 |
| 7 | 54,132 | 48.00 / 66.57 | 40.91 / 60.30 | 46.68 / 65.13 |
| 8 | 44,219 | 53.13 / 69.54 | 47.58 / 65.54 | 51.78 / 68.53 |
| 9 | 32,482 | 54.56 / 68.38 | 51.26 / 65.92 | 53.76 / 67.81 |
| 10 | 21,818 | 51.35 / 62.86 | 48.67 / 60.94 | 51.03 / 62.45 |
| 11 | 15,109 | 48.44 / 58.17 | 46.63 / 56.58 | 48.24 / 57.81 |
| 12 | 10,025 | 45.07 / 53.30 | 44.20 / 52.47 | 45.13 / 53.37 |
| 13+ | 18,737 | 33.06 / 41.05 | 32.65 / 40.41 | 33.46 / 41.32 |
| whole word | 97,994 | 79.32 / 86.84 | 88.19 / 88.84 | 87.48 / 89.04 |
| all prefixes | 725,793 | 30.31 / 43.53 | 24.35 / 35.79 | 28.35 / 41.51 |

**Offers and false offers on a correct prefix.** Offer rate is the share of
positions whose candidate set is non-empty. False offer is the share of offered
positions whose **top-1** candidate is not the intended word (1 − top-1
precision among offers).

| prefix keys | offer rate % | lexfreq false % | char n-gram false % | hybrid false % |
|---|---:|---:|---:|---:|
| 0 (empty) | 100.00 | 99.38 | 99.63 | 98.74 |
| 1 | 100.00 | 96.69 | 97.35 | 97.00 |
| 2 | 100.00 | 90.21 | 94.50 | 91.70 |
| 3 | 99.99 | 81.46 | 90.25 | 86.04 |
| 4 | 99.79 | 67.32 | 79.76 | 71.30 |
| 6 | 96.95 | 54.04 | 61.05 | 56.06 |
| 8 | 90.07 | 41.01 | 47.17 | 42.51 |
| 12 | 66.29 | 32.02 | 33.33 | 31.93 |
| whole word | 90.06 | 11.93 | 2.07 | 2.86 |
| all prefixes | 95.00 | 68.09 | 74.37 | 70.16 |

## 5. Typo correction results

Share corrected at top-1 / top-3 over all instances of each kind (denominator
includes the 29.5 % of unique held-out forms that are OOV and cannot be
corrected by a lexicon-only model). Conditional rates among in-lexicon intended
words are in the findings below.

| typo kind | instances | intended in lexicon % | typo is a lexicon word % | avg candidates | lexfreq top-1 / top-3 | char n-gram top-1 / top-3 | hybrid top-1 / top-3 |
|---|---:|---:|---:|---:|---:|---:|---:|
| neighbour substitution | 64,062 | 70.5 | 3.0 | 1.93 | 58.54 / 67.28 | 55.14 / 65.76 | 58.72 / 66.95 |
| omission (all) | 64,062 | 70.5 | 3.1 | 2.59 | 47.90 / 64.04 | 39.48 / 59.46 | 44.63 / 62.15 |
| — vowel deleted | 27,618 | 70.2 | 2.6 | 2.46 | 46.61 / 64.01 | 38.11 / 59.00 | 42.97 / 61.94 |
| — consonant deleted | 36,444 | 70.7 | 3.6 | 2.69 | 48.88 / 64.06 | 40.52 / 59.82 | 45.88 / 62.30 |

**False offers on correctly typed words** (32,031 unique forms, exact key
sequence, same distance-≤1 candidate set):

| design | offered % | top-1 correct over all % | top-3 correct over all % | false offer among offers % |
|---|---:|---:|---:|---:|
| lexfreq (distance, frequency) | 78.67 | 70.50 | 70.50 | 10.39 |
| char n-gram | 78.67 | 35.90 | 58.86 | 54.37 |
| hybrid | 78.67 | 43.15 | 61.80 | 45.16 |

## 6. Findings (findings only, no verdict)

- **During partial typing the lexicon+frequency ranking is strongest** at every
  prefix length 1–8; the char n-gram lags most at lengths 2–4 and the hybrid
  sits between them. At length 9 the three are within 1 percentage point of each
  other (53.8–54.6 % top-1).
- **At the whole word the char n-gram is strongest**: 88.19 % top-1 vs 79.32 %
  for lexicon+frequency and 87.48 % for the hybrid, with top-3 within 2.2 points.
  Its boundary probability stops it preferring a longer more frequent word that
  merely shares the typed prefix; its false-offer share among offers on a
  correctly typed word is 2.07 % vs 11.93 % for frequency.
- **Empty-prefix/word-initial offers are rare hits for all three**: hybrid best
  (1.26 % top-1, 2.17 % top-3), frequency 0.62 / 1.70, char n-gram 0.37 / 1.59.
  The third-order character context only sees the preceding jamo tail, not
  meaning; no design approaches the 90 % acceptance bar here on public text.
- **False offers are the dominant cost at short prefixes**: on correctly typed
  prefixes whose top-1 is wrong, false offers are 97 % at length 1, 54–61 % at
  length 6 and 41–47 % at length 8 (hybrid), falling to 2–12 % at the whole
  word. Candidate fanout is thousands of words at length 1–2; a show/select
  policy (#308) would decide whether to offer at all.
- **Typo correction favours the edit-distance baseline on this candidate set**:
  over all instances it corrects neighbour substitutions at 58.54 % top-1 /
  67.28 % top-3 and omissions at 47.90 / 64.04 (lexfreq), above char n-gram
  (55.14 / 65.76 and 39.48 / 59.46) and slightly above hybrid on omissions
  (hybrid is 58.72 / 66.95 on substitutions). Conditional on the intended word
  being in the lexicon, the baseline is 83.0 / 95.4 % for substitutions and
  68.0 / 90.8 % for omissions.
- **Omission is harder than neighbour substitution** (conditional top-1 68.0 %
  vs 83.0 % for the baseline). Vowel deletion and consonant deletion are close
  in this edit model (66.4 % vs 69.1 % conditional top-1), so the observed
  vowel-less-syllable shape is not harder than consonant deletion under these
  two operations.
- **Ranking corrections by a language model alone over-corrects correctly typed
  words**: on correct words the char n-gram's top-1 is wrong on 54.37 % of
  offers and the hybrid's on 45.16 %, because neither has an edit-cost or
  valid-word guard. The baseline is 10.39 % only because it ranks distance 0
  first (its false offers are correctly typed OOV words). About 3 % of generated
  typos land on another valid lexicon word; the baseline then keeps the typed
  word instead of the intended one.
- **Public held-out text says nothing about the person**: the lexicon is 10.89 %
  OOV on held-out occurrences and 29.5 % on unique forms, and the Korean
  sources are encyclopedic, news and terse command-help prose rather than
  colloquial typing. These figures are not acceptance estimates.

## 7. Cost (this PC)

**Model size and memory.** Compact packed arrays for inference:

| item | bytes |
|---|---:|
| lexicon entries | 214,493 |
| key-sequence bytes | 2,136,923 |
| dict display text (UTF-8, optional because the engine composes the word) | 2,524,548 |
| packed state, lexicon+frequency | 3,852,879 (3.67 MiB) |
| packed state, char n-gram (includes precomputed per-word scores) | 5,740,363 (5.47 MiB) |
| packed state, hybrid (char n-gram + frequency) | 6,598,335 (6.29 MiB) |
| dense order-3 probability table (35³ float32) | 171,540 (0.16 MiB) |
| n-gram count JSON | 148,945 |
| Python in-process peak / loaded (tracemalloc) | 101.2 MiB / 86.5 MiB |

The bind is linear in lexicon entries and key bytes; the n-gram table is fixed
at 35³ for this symbol set. Building the Python model takes 4.0 s without
tracemalloc instrumentation. No pruning or quantisation was measured this round.

**Per-keystroke latency** (median / p90, this PC; model loaded, no UI, no key
decoding, no composition; 30 held-out queries per row; full rows 0–12 and whole
word in `cost-python-results.json` and `cost-c-results.json`). Python:

| prefix keys | lexfreq ms | char n-gram ms | hybrid ms |
|---|---:|---:|---:|
| 0 (empty) | 33.88 / 34.83 | 78.74 / 80.61 | 115.95 / 117.49 |
| 1 | 1.91 / 4.26 | 3.78 / 6.35 | 9.25 / 13.62 |
| 2 | 0.218 / 0.444 | 0.292 / 0.579 | 0.966 / 1.737 |
| 3 | 0.037 / 0.106 | 0.050 / 0.136 | 0.134 / 0.388 |
| 4 | 0.007 / 0.022 | 0.009 / 0.028 | 0.023 / 0.084 |
| 6 | 0.002 / 0.009 | 0.003 / 0.011 | 0.006 / 0.027 |
| 8 | 0.001 / 0.002 | 0.001 / 0.003 | 0.002 / 0.006 |
| 12 | 0.001 / 0.002 | 0.001 / 0.003 | 0.002 / 0.005 |
| whole word | 0.001 / 0.006 | 0.001 / 0.007 | 0.002 / 0.016 |

C kernel (`candidate_cost.c`, llvm-mingw gcc -O2, same packed files, same 30
queries per row, QPC timing):

| prefix keys | lexfreq µs | char n-gram µs | hybrid µs |
|---|---:|---:|---:|
| 0 (empty) | 122.4 / 126.1 | 247.9 / 253.2 | 9,622 / 9,797 |
| 1 | 14.8 / 20.8 | 22.3 / 30.9 | 1,087 / 1,553 |
| 2 | 2.21 / 3.91 | 2.57 / 4.26 | 147 / 263 |
| 3 | 0.57 / 1.03 | 0.55 / 1.19 | 26.5 / 62.7 |
| 4 | 0.20 / 0.35 | 0.20 / 0.39 | 3.69 / 12.7 |
| 6 | 0.15 / 0.24 | 0.14 / 0.23 | 0.81 / 4.51 |
| 8 | 0.11 / 0.14 | 0.11 / 0.14 | 0.24 / 0.76 |
| 12 | 0.08 / 0.12 | 0.09 / 0.13 | 0.09 / 0.70 |
| whole word | 0.11 / 0.19 | 0.11 / 0.20 | 0.15 / 2.54 |

Typo correction (Python, retrieval + ranking over the distance-≤1 set, 400
deterministic neighbour-substitution typos): median 0.12–0.13 ms, p90 0.20–0.21
ms across designs; the C kernel was not measured for correction.

**Per-keystroke budget statement.** The previously measured within-word
inter-key gap is median 109 ms and p90 203 ms (`engine-measured`, key-log
round-1 snapshot in `docs/INTENT-RANKING.md` §4.4), and the standing reference
is about 1–2 ms per decision. On this PC the C lexfreq and char n-gram kernels
are below 0.25 ms at every prefix including the empty prefix; the C hybrid
crosses 1–2 ms at prefix length 1 (1.09 ms median, 1.55 ms p90) and takes 9.6 ms
at the empty prefix, because its softmax normalisation scans the whole candidate
range. Python crosses 1–2 ms at prefix length 1 for char n-gram (3.78 ms median)
and hybrid (9.25 ms) and at the empty prefix for all three; it is not the target
runtime for a phone. A phone CPU is slower than this PC by an unmeasured factor,
so the **device measurement remains `unverifiable-here` and `[device]` pending**.

## 8. Evidence grades and limits

All measured figures in this document are **`engine-measured`** on this PC from
the artefacts named in §9; public held-out documents only. Prior-art citations
are **`readable-prior-art`** (kept whole in `docs/INTENT-RANKING.md` §7; no new
literature search this round). Device latency and phone memory are
**`unverifiable-here`**. No code was copied from upstream; all scripts here are
self-written stdlib code. The figures measure public-document generalisation,
not the person, not colloquial typed Korean, not live offers, and not a
population.

## 9. What each design needs from the person's own data (#428)

- **lexicon+frequency**: local word and prefix counts with recency decay and a
  bounded cache; offer/outcome records to learn which words the person accepts;
  a time-separated holdout so improvement is measured on later input.
- **char n-gram**: personal n-gram or prefix-cache adaptation, or an on-device
  fine-tune over accepted words; the same offer/outcome record.
- **hybrid**: the same two inputs plus calibration of λ and of any show/accept
  threshold on the person's outcomes; no raw text, bounded state, reset/rollback.
- **typo extension**: the layout's observed confusion errors and accepted
  corrections to derive a personal adjacency/deletion matrix (never
  hand-estimated, layout data as the base), plus a valid-word/offer guard that
  this round's correct-word false offers make necessary; time saved per
  corrected word needs live offer and boundary timestamps.
- Every design needs the #428 record fields: model version, surface/layout id,
  offered candidate hash, showed flag, boundary outcome (kept/dismissed/deleted/
  retyped/ambiguous), and relative timestamps; none of this exists yet.

## 10. What remains open and reproduction

- **Open**: show/select policy and confidence threshold (#308, no verdict here);
  the #428 offer record; device latency and memory (`[device]` pending); a
  dubeolsik re-render and retrain of the round-5 transformer; English
  completion; order-4 n-gram and pruning/top-N lexicon bounds; a correction
  ranking that keeps a valid-word/distance guard; time saved per corrected word;
  a registered ctest (none added; measurements are external). No row in
  `docs/PLAN-0.5.md` was stale except `P05-AC-GATE`, whose "no REQ" clause was
  updated to point at KP27 and this document; the other autocomplete rows still
  describe future work and were left unchanged.
- **Artefacts** (outside the repository, never containing personal text):
  `C:/Users/pc/hunmin-measurements/456-candidate-model-2026-12-20/` holds
  `meta.json` (provenance, hashes, split identity, exclusions), the scripts
  (`extract_sentences_split.py`, `eval_data.py`, `candidate_common.py`,
  `ngram_model.py`, `model_core.py`, `measure_completion.py`,
  `measure_typo.py`, `export_model.py`, `measure_cost_python.py`,
  `measure_cost_typo.py`, `candidate_cost.c`, `make_meta.py`), the results
  (`completion-results.json`, `typo-results.json`, `model-sizes.json`,
  `cost-python-results.json`, `cost-c-results.json`,
  `cost-typo-python-results.json`) and the public-sentence/word artefacts
  (`sentences-train.jsonl`, `sentences-holdout.jsonl`, `heldout-words.jsonl`).
- **Reproduce**: run the scripts in the order listed in `meta.json` with the
  public source paths recorded there; compile `candidate_cost.c` with
  `llvm-mingw gcc -O2` and run
  `candidate_cost.exe lexicon-dubeolsik.bin ngram-dense.bin latency-queries.tsv cost-c-results.json`.
  The only repository change is this document plus the KP27 map/plan pointers.

# Round 2 — weighted distance, two edits, and alternative rankers (2026-12-20)

Status: **second measurement round for #456, findings only, no verdict and no implementation.** Same held-out evaluation list as Round 1 (split seed 451, proportion 0.2, `heldout-words.jsonl` sha256 `6c1aa95d…`): 9,180 sentences, 97,994 word occurrences, 32,031 unique forms. Public held-out documents and public training sentences only; no maintainer log, mail or personal text was read. All new figures are `engine-measured` on this PC unless a row names the paired Linux GPU; device latency and phone memory stay `unverifiable-here`.

## R2-A. Physical adjacency inside the edit cost

**Exact cost function.** Coordinates are the Round-1 QWERTY model: rows `qwertyuiop / asdfghjkl / zxcvbnm`, column pitch 1, stagger offsets 0.0 / 0.25 / 0.75 key-pitch units (`candidate_common.py`); key-centre distance `d = hypot(Δrow, Δcol)` on the physical key, shift ignored (same key centre, cost 0). Substitution cost is `d / 1.25` (1.25 is the largest of the 55 Round-1 neighbour distances: neighbour substitutions cost 0.80–1.00, non-neighbour >1); insertion and deletion each cost 1.0; acceptance threshold is ≤ 1.0; equal-cost ties go to higher lexicon frequency, then lexicographically smaller key sequence. The weighted candidate set is every lexicon word whose lower-cased physical key sequence has weighted distance ≤ 1.0. `U_F` = Round-1 unweighted ≤1 set ranked by (unweighted distance, frequency); `U_W` = same set ranked by (weighted cost, frequency); `W_W` = weighted set ranked by (weighted cost, frequency).

| typo kind | instances | intended in lex % | U_F top1 / top3 | U_W top1 / top3 | W_W top1 / top3 | avg cand U_F → W_W | set differs % |
|---|---:|---:|---:|---:|---:|---:|---:|
| neighbour substitution | 64,062 | 70.5 | 58.54 / 67.28 | 61.95 / 68.58 | 61.57 / 68.31 | 1.93 → 1.35 | 22.0 |
| omission (all) | 64,062 | 70.5 | 47.90 / 64.04 | 49.36 / 64.66 | 48.80 / 63.99 | 2.59 → 1.94 | 26.1 |
| — vowel deleted | 27,618 | 70.2 | 46.61 / 64.01 | 49.70 / 65.47 | 49.09 / 64.67 | 2.46 → 1.81 | 29.4 |
| — consonant deleted | 36,444 | 70.7 | 48.88 / 64.06 | 49.11 / 64.04 | 48.58 / 63.48 | 2.69 → 2.04 | 23.5 |

**Correctly typed words (32,031 forms).** `U_F`: offers 78.67 %, avg 3.29 candidates, top1 70.50 %, false offer 10.39 %; `U_W`: same set, top1 70.23 %, false offer 10.73 %; `W_W`: offers 75.78 %, avg 2.01 candidates, top1 70.22 %, false offer 7.33 %. **Latency (Python, 400/kind, median/p90):** neighbour substitution `U_F` 0.105/0.186 ms vs `W_W` 0.069/0.119 ms; omission 0.095/0.174 vs 0.063/0.113 ms; C kernel weighted ≤1 maps 0.0074/0.0117 ms and 0.0058/0.0099 ms.

**Findings.** Weighting changes both set and ranking: the set differs on 22–29 % of instances (far-key substitution candidates drop; zero-cost shift variants can enter), shrinking average fanout by 24–30 % when it differs. Ranking alone (`U_W`) adds +3.41 pp top-1 on neighbour substitution and +1.46 pp on omission; full weighted `W_W` is 0.38–0.56 pp below `U_W` because added zero-cost shift variants compete with the intended word. Intended-word coverage stays at the 70.5 % in-lexicon ceiling. On correct words the weighted set lowers false offers from 10.39 % to 7.33 %, while top-1 over all forms is 0.28 pp lower. Latency stays inside the budget because weighted ≤1 enumerates only neighbour substitutions and 1-edit insert/delete variants.

## R2-B. Two or more edits (`distance <= 2`)

Generated deterministically with the same sha256(word, shape) seed and cap 2 per word per shape: two neighbour substitutions (`two_sub`, 64,062 sampled of 30,855,104 possible), substitution + omission (`sub_om`, 64,062 of 13,001,683), two omissions (`two_om`, 63,908 of 1,373,933; length-2 words cannot produce a non-empty two-omission string). **Round 1 contained none of these shapes** (it had only single neighbour substitution and single omission; no multi-edit, mixed, or two-omission shape). All share the 70.5 % in-lexicon ceiling.

| typo kind | N | avg cands U≤1 / W≤1 / U≤2 / W≤2 | U≤1 top1/3 | U≤2 D1 top1/3 | W≤2 W-cost top1/3 | U≤2 charLM top1/3 |
|---|---:|---|---:|---:|---:|---:|
| neighbour substitution | 64,062 | 1.93 / 1.35 / 23.69 / 8.54 | 58.54 / 67.28 | 58.54 / 67.28 | 61.57 / 68.31 | 19.58 / 37.89 |
| omission | 64,062 | 2.59 / 1.94 / 40.22 / 15.63 | 47.90 / 64.04 | 47.90 / 64.04 | 48.80 / 63.99 | 9.51 / 21.87 |
| two neighbour substitutions | 64,062 | 0.76 / 0.43 / 17.00 / 6.05 | 0.00 / 0.00 | 41.56 / 53.78 | 50.15 / 60.08 | 37.03 / 50.21 |
| substitution + omission | 64,062 | 1.16 / 0.75 / 29.64 / 11.11 | 0.15 / 0.21 | 28.72 / 42.66 | 35.79 / 50.11 | 21.62 / 35.25 |
| two omissions | 63,908 | 2.63 / 1.61 / 57.83 / 22.89 | 0.00 / 0.00 | 17.90 / 29.95 | 20.31 / 33.03 | 12.33 / 22.03 |

**False offers on correctly typed words, ≤1 vs ≤2 (32,031 forms; distance ranking / weighted ranking / charLM among offers):**

| mode | offered % | avg cands | top1 over all % | false (distance) % | false (weighted) % | false (charLM) % |
|---|---:|---:|---:|---:|---:|---:|
| U≤1 | 78.67 | 3.29 | 70.50 | 10.39 | 10.73 | 54.37 |
| W≤1 | 75.78 | 2.01 | 70.50 | 6.97 | 7.33 | 38.01 |
| U≤2 | 89.39 | 35.77 | 70.50 | 21.13 | 21.44 | 91.32 |
| W≤2 | 86.59 | 13.68 | 70.50 | 18.58 | 18.90 | 85.60 |

**Latency and memory (C `r2_kernel.c`, 200/kind).** Each deletion index has 13,292,755 entries; the two indexes (exact symbol + physical base) use 425,368,160 bytes at startup; executable 402,944 bytes. Median/p90 ms: `U≤1` maps 0.0072–0.0088 / 0.0125–0.0143, `W≤1` maps 0.0044–0.0060 / 0.0079–0.0098, `U≤2` 0.0056–0.0128 / 0.0150–0.0445, `W≤2` 0.0056–0.0124 / 0.0150–0.0418; correct-word queries 0.0094–0.0111 / 0.0155–0.0347. Python ≤2 latency was not measured in-process (no Python deletion index); ≤1 Python is 0.069–0.105 ms median in R2-A.

**Findings.** ≤2 makes the new shapes reachable: ≤1 corrects 0 % of two-substitution/two-omission and 0.15–0.17 % of substitution+omission, while ≤2 reaches 17.9–41.6 % top-1 (unweighted baseline) and 20.3–50.2 % (weighted baseline), best on two substitutions (50.15 %). The unweighted baseline loses 6–9 pp to weighted cost on equal-cost ties. CharLM on a ≤2 set degrades badly (9.5–19.6 % one-edit, 12.33–37.03 % two-edit) and produces 91.32 % false offers on correct words at U≤2; fanout rises from 1.9–2.6 to 17–58 (weighted 6–23), correct-word fanout from 3.29 to 35.77 (weighted 13.68). The C budget holds for ≤2 here (median ≤0.013 ms, p90 ≤0.045 ms with the index built at startup); Python was not measured at ≤2. **Show policy (#308):** 17–58 average candidates (6–23 weighted) cannot be displayed as a list; a distance-aware guard and cap/top-1 policy are prerequisites, and the false-offer rise on OOV correctly typed forms is the cost of the wider radius. Device measurement stays pending.

## R2-C. Ranking methods other than the character n-gram

Methods on the same held-out list and prefix / distance-≤1 candidate sets unless noted: **M1 word context** — word trigram (absolute discounting D=0.75, backed off to bigram then public training unigram = lexicon frequency), context = preceding Hangul words of the held-out sentence; completion candidates stay restricted to the exact prefix (empty prefix ranks the whole lexicon: 8.06 % top-1 vs 0.62 % frequency). **M2 noisy channel** — `log P(word) + log P(typed|word)`, max-log alignment with match 0.96, substitution 0.03 distributed by `exp(-key_distance/0.75)`, deletion 0.01, inserted specific key 0.01/26, shift ignored; P(word) = public lexicon frequency; for exact-prefix completion the likelihood is constant, so it equals lexfreq. **M3 feature reranker** — logistic regression over 17 features (unweighted/weighted/syllable edit distance, log frequency, lengths, char n-gram, word trigram/bigram log-prob, changed-key distance, substitution/omission/extra/shift-only/vowel/exact flags, typed-is-lexicon), trained only on 50,812 typos from 86,942 training-split forms (252,800 rows, 50,812 positives; Newton fit, L2 1e-3, train loss 0.050; 1,437 bytes weights+standardisation); held-out forms never trained; completion is not applicable under the typo-only training constraint. **M4 syllable distance** — dubeolsik-composed typed key units vs candidate Hangul syllables; lone consonant/vowel clusters are one syllable token (vowel-less syllable = one substitution unit); measured as ranker on the key-distance set and as generator at syllable distance ≤1 (56.07 avg candidates on correct forms). **M5 neural char** — 1-layer char GRU (embedding 32, hidden 96, 42,213 params) trained on 3,389,713 dubeolsik key tokens from public training sentences on the paired Linux GPU (`lancolga-remote`, RTX 3070, torch 2.11.0+cu128, 10 epochs, 10.42 s wall time, final train loss 1.554; held-out excluded); scoring all 214,493 lexicon words took 4.13 s on this PC CPU, context table 0.006 s; score = `log P(first key | context) + Σ log P(next key or final space | within-word prefix)`.

**Completion accuracy, top-1 / top-3 (%).**

| prefix keys | N | lexfreq = M2 noisy | char n-gram R1 | M1 word ctx | M4 syllable | M5 neural |
|---|---:|---:|---:|---:|---:|---:|
| 0 (empty) | 97,994 | 0.62 / 1.70 | 0.37 / 1.59 | 8.06 / 12.25 | 0.36 / 1.38 | 0.03 / 0.42 |
| 1 | 97,994 | 3.31 / 7.45 | 2.65 / 4.55 | 13.92 / 20.43 | 3.57 / 6.41 | 2.15 / 4.49 |
| 2 | 97,994 | 9.79 / 17.98 | 5.50 / 10.65 | 20.49 / 29.78 | 4.08 / 13.61 | 6.80 / 11.85 |
| 3 | 94,169 | 18.54 / 31.77 | 9.75 / 17.72 | 27.07 / 40.32 | 9.17 / 21.18 | 13.25 / 22.72 |
| 4 | 88,800 | 32.61 / 49.87 | 20.20 / 35.94 | 37.46 / 54.17 | 25.35 / 41.97 | 25.10 / 41.21 |
| 6 | 67,024 | 44.56 / 62.97 | 37.76 / 54.95 | 46.41 / 64.20 | 40.69 / 58.43 | 41.30 / 58.29 |
| 8 | 44,219 | 53.13 / 69.54 | 47.58 / 65.54 | 53.81 / 69.76 | 50.06 / 67.60 | 50.27 / 67.82 |
| 12 | 10,025 | 45.07 / 53.30 | 44.20 / 52.47 | 45.32 / 53.46 | 44.89 / 53.42 | 44.75 / 53.01 |
| 13+ | 18,737 | 33.06 / 41.05 | 32.65 / 40.41 | 33.43 / 41.29 | 33.18 / 41.25 | 33.32 / 42.54 |
| whole word | 97,994 | 79.32 / 86.84 | 88.19 / 88.84 | 78.86 / 86.94 | 89.11 / 89.11 | 85.63 / 88.83 |
| all prefixes | 725,793 | 30.31 / 43.53 | 24.35 / 35.79 | 35.60 / 48.97 | 25.99 / 38.96 | 26.87 / 38.57 |

**False offers on correctly typed prefixes, % among offers.** Rows `0, 1, 2, 3, 4, 6, 8, 12, whole, all`: lexfreq 99.38, 96.69, 90.21, 81.46, 67.32, 54.04, 41.01, 32.02, 11.93, 68.09; char n-gram 99.63, 97.35, 94.50, 90.25, 79.76, 61.05, 47.17, 33.33, 2.07, 74.37; M1 91.94, 86.08, 79.51, 72.93, 62.46, 52.13, 40.26, 31.64, 12.43, 62.53; M4 99.64, 96.43, 95.92, 90.83, 74.60, 58.03, 44.42, 32.29, 1.05, 72.64; M5 99.97, 97.85, 93.20, 86.75, 74.85, 57.40, 44.18, 32.50, 4.92, 71.72.

**Typo correction, share corrected top-1 / top-3 (%) over all instances.**

| typo kind | N | D0 key dist | M1 word ctx | M2 noisy | M3 reranker | M4 syll ranker | M4 syll generator | M5 neural |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| neighbour substitution | 64,062 | 58.54 / 67.28 | 60.29 / 67.80 | 61.62 / 68.21 | 64.63 / 69.32 | 58.93 / 67.41 | 24.84 / 39.31 | 55.92 / 65.78 |
| omission (all) | 64,062 | 47.90 / 64.04 | 50.34 / 64.80 | 55.31 / 66.46 | 63.06 / 69.08 | 47.51 / 63.45 | 13.61 / 21.33 | 41.46 / 60.60 |
| — vowel deleted | 27,618 | 46.61 / 64.01 | 48.96 / 64.65 | 55.05 / 66.63 | 63.62 / 69.28 | 45.35 / 63.21 | 11.46 / 17.41 | 39.77 / 60.13 |
| — consonant deleted | 36,444 | 48.88 / 64.06 | 51.39 / 64.91 | 55.50 / 66.32 | 62.64 / 68.92 | 49.15 / 63.63 | 15.25 / 24.30 | 42.75 / 60.96 |

**False offers on correctly typed words (distance-≤1 set; 32,031 forms).** Offered % / top1 over all % / false offer among offers %: D0 78.67 / 70.50 / 10.39; M1 78.67 / 47.36 / 39.80; M2 78.67 / 63.38 / 19.43; M3 78.67 / 32.77 / 58.34; M4 ranker 78.67 / 70.50 / 10.39; M4 generator 91.92 / 70.50 / 23.31; M5 78.67 / 37.86 / 51.87.

**Findings.** M1 is strongest during partial typing at every prefix 1–12 and at the empty prefix (8.06 % top-1 vs 0.62 % frequency) but over-ranks context on correct words (39.80 % false offers). M2 is the best non-reranker typo ranker (61.62 % sub, 55.31 % omission top-1) with lower false offers (19.43 %) than LM-only rankers; on exact-prefix completion it equals lexfreq because prefix likelihood is constant. M3 has the best held-out typo accuracy (64.63 / 69.32 and 63.06 / 69.08) but collapses on correct words (32.77 % top-1, 58.34 % false offers) because typo-only training taught it to distrust an exact valid typed form. M4 syllable ranking is near the key-distance baseline (58.93 / 47.51 top-1) and its generator has low recall (24.84 / 13.61 top-1; 56 avg candidates on correct words) because syllable distance blurs jamo-level errors. M5 neural slightly beats the Round-1 order-3 char n-gram on typo correction (+0.78 to +1.98 pp top-1; +0.02/+1.14 pp top-3), all-prefix completion (26.87 vs 24.35 top-1) and some prefix false offers, but is below it at whole-word completion (85.63 vs 88.19 top-1; false offers 4.92 vs 2.07 %) and at the empty prefix. No method reaches a 90 % acceptance bar on public text. Per-method falsification: M1 fails if personal committed-word context does not beat unigram on later input or raises false offers; M2 fails if personal confusion counts do not improve top-1 or raise false offers; M3 fails if typo-trained false offers outweigh correction gain on a later personal holdout (needs a guard); M4 fails if syllable distance does not beat key distance or adds fanout without accuracy; M5 fails if the order-3 n-gram or a small frequency cache matches it on later personal input at lower cost. **#428 needs:** M1 committed-word context counts with recency decay and a holdout period; M2 observed key-confusion/accepted-correction counts (layout data as base, never hand-estimated); M3 labelled accepted corrections plus the #428 offer/outcome records to retrain/guard; M4 syllable-level accepted/typed pairs and spelling variants; M5 a bounded on-device adaptation set and update path; all need the shared #428 record fields (model version, surface/layout, offered-candidate hash, shown flag, boundary outcome, relative timestamps).

## R2-D. Cost of each new method (this PC; phone/device unmeasured)

| design | extra state (bytes) | Python typo median/p90 ms | Python completion L=1 / L=4 ms | C typo median/p90 ms | C completion L=1 / L=4 ms | fits during typing? |
|---|---:|---:|---:|---:|---:|---|
| R2-A weighted ≤1 | cost table 2,704 + base index derived; lexicon state reused | 0.069 / 0.119 | n/a | 0.0074 / 0.0117 | n/a | yes in C; Python ≤0.12 ms |
| R2-B ≤2 index (two indexes) | 425,368,160 indices; exe 402,944 | not measured | n/a | 0.0056–0.0128 / 0.015–0.045 | n/a | C yes (<0.05 ms); startup/idle build; Python not measured |
| M1 word context | 277,974 bigram + 299,341 trigram counts; JSON 15,838,778 (~4.6 MB sparse packed) | 0.096 / 0.164 | 2.48 / 0.027 (L0 33.9) | not built | not built | only from ~L2 on Python; L0–L1 need cache/idle/top-N |
| M2 noisy channel | 2,704 cost table | 0.146 / 0.245 | 3.35 / 0.014 (L0 33.8) | D1: 14.8 µs / 0.20 µs | D1: 14.8 µs / 0.20 µs | yes in C every prefix; Python L0–L1 over budget |
| M3 reranker | 1,437 weights+standardisation (17 features) | 0.064 / 0.240 | n/a | not built | not built | yes in Python correction on this PC; needs feature stores |
| M4 syllable | d1 packed 13,530,263 (709,274 keys); d2 27,724,630 | ranker 0.100/0.174; generator 0.025/0.670 | 24.49 / 0.114 (L0 95.3) | not built | not built | only from ~L4 on Python; L0–L2 need idle/precomputed top-N or C |
| M5 neural char | checkpoint 171,811 (42,213 params); inference arrays 1,077,785 (S 857,972 + first 5,032) | 0.106 / 0.190 | 3.89 / 0.010 (L0 39.0) | 0.0073 / 0.0151 | 0.0140 / 0.00020 (L0 0.133) | yes in C all prefixes; Python L≥2, L0–L1 over budget |

Detail is in `method-sizes.json`; Python and C kernels use model loaded, no UI/key decoding; M1/M4 C kernels were not built this round; M5 C kernel loads the 1.03 MiB inference arrays. Device latency and phone memory remain `unverifiable-here` and `[device]` pending. C weighted/≤2/M2/M5 answer well under 1–2 ms at every prefix; Python M1/M4/M5 and D1 cross 1–2 ms at the empty prefix and length 1 (M4 also length 2), so those need the idle window (precompute per-prefix/context tables or top-N bounds) on this host; neural training and word scoring are offline/idle work (10.42 s GPU training; 4.13 s CPU scoring).

## R2-E. Evidence grades, limits and artefacts

All new figures are **`engine-measured`** on this PC from the Round-2 artefacts (neural training wall time on the paired Linux GPU host `lancolga-remote` is also `engine-measured`); device latency/memory is **`unverifiable-here`**; prior art remains **`readable-prior-art`** from `docs/INTENT-RANKING.md` §7 (no new literature search). Limits: same public held-out documents and Round-1 typo generation as Round 1, so the 70.5 % in-lexicon ceiling and 10.89 % OOV occurrence rate apply to every method; not live offers, not colloquial typed Korean, not the person. No engine/frontend/ABI/layout-data/golden file changed and no ctest was added (verification remains external). Findings only, no verdict. **Open:** show/select policy and candidate count at ≤2 (#308); distance-aware guard/calibration for M3 and charLM on correct words; compressed or lazy ≤2 index build; personal-data split for #428 and device measurement; bounded/pruned M1 word-context counts; C kernels for M4 syllable and M1/M2 completion latency; whether a larger/more-epoch neural model beats the order-3 n-gram at whole-word completion.

**Artefacts** (outside the repository, public data only, never personal text): `C:/Users/pc/hunmin-measurements/456-candidate-model-round2-2026-12-20/` holds `meta.json` (provenance, hashes, split identity, exclusions), scripts (`r2_common.py`, `measure_A_weighted.py`, `make_queries_B.py`, `r2_kernel.c`, `context_model.py`, `noisy_model.py`, `syllable_model.py`, `neural_lib.py`, `build_neural_corpus.py`, `train_neural_gpu.py`, `neural_score.py`, `export_neural_bin.py`, `r2_neural_cost.c`, `evaluate_completion_methods.py`, `evaluate_typo_methods.py`, `evaluate_reranker.py`, `measure_cost_completion_methods.py`, `measure_method_sizes.py`, `make_meta.py`), results (`weighted-results.json`, `multiedit-results.json`, `latency-c-results.json`, `latency-c-le1-maps.json`, `completion-methods-results.json`, `typo-methods-results.json`, `reranker-results.json`, `method-sizes.json`, `cost-completion-methods-python.json`, `cost-neural-c.json`, `neural-training.json`, `queries-B.meta.json`, logs) and the trained checkpoint/inference arrays (`neural-chargru.pt`, `neural-word-scores.bin`, `neural-inference.bin`). `docs/REQ-MAP.md` row KP27 and `docs/PLAN-0.5.md` row P05-AC-GATE were updated to point at both rounds (P05-AC-GATE's `first measurement round` wording was stale and now reads `measurement rounds 1–2`).

# Round 3 probe — word count (frequency) and MRU (2026-12-20)

Status: **a quick probe by the main agent, not a full round**; public held-out list only
(the Round-1 `heldout-words.jsonl`, same sha256), every figure `engine-measured` on this PC.
Script, log and `meta.json` are under
`C:/Users/pc/hunmin-measurements/456-candidate-model-round3-2026-12-20/`. The maintainer asked
(2026-12-19): "단어의 등장 횟수를 추천 순위에 반영하면 어때?" and "아니면 MRU를 적용할 수도 있겠고."

**Frequency is already the ranking signal of `lexicon+frequency` and the prior of M1, M2 and
M3.** Removing it (alphabetical tie on the same candidate set) costs, on the full held-out list:
completion top-1 at 2 keys 9.80 → 3.91 %, at 4 keys 32.60 → 12.50 %, at 8 keys 53.47 → 43.83 %.
On the typo sample (one quarter of unique forms, intended-OOV excluded; figures conditional and
not comparable to the Round-1 occurrence-weighted table): neighbour substitution 82.06 → 68.51 %
top-1, omission 74.95 → 67.26 %. Frequency without distance ranks correctly typed words only
66.73 % top-1 (versus 100 % with distance 0 first), so distance must stay the first key.
Monotone transformations of count (log, rank) do not reorder one signal; the weight relative to
another score does (Round 1 hybrid λ = 0.5 fixed).

**MRU on a simulated history.** Walking the public held-out stream in order, resetting the
history at source change, mid-word rows only (every 5th row): a candidate seen in the last K words
is ranked before unseen ones by last-seen time, then frequency (MRU), against frequency alone.

| prefix keys | N | freq top1 / top3 | MRU K=100 top1 / top3 | K=500 | K=2000 | target seen in last K (hit %) |
|---|---:|---:|---:|---:|---:|---:|
| 2 | 18,823 | 7.17 / 15.20 | **16.25 / 26.04** | 16.38 / 26.63 | 16.35 / 26.60 | 21.11 / 32.49 / 43.17 |
| 4 | 16,632 | 28.92 / 47.08 | **34.05 / 52.02** | 33.97 / 53.02 | 33.45 / 52.57 | 19.53 / 29.83 / 39.60 |

MRU more than doubles top-1 at 2 keys on this simulated stream. The hit rate bounds what MRU can
do: a target never recently used falls back to frequency. K = 100–2000 changes top-1 by ≤0.6 pp;
larger windows only raise the hit rate, not the precision.

**Limits.** Not a personal-log measurement: the recent history is the held-out public text itself,
which simulates a person's recent input and is the only public-legitimate way to probe it. Real
MRU depends on the person's own history (`#428`), the cost of keeping the recent state was not
measured here (a bounded ring and a lookup map are the obvious shape), MRU for typo correction was
not measured, and the baseline rows here differ from the Round-1 table because mid-word only and
every 5th row. Findings only; no verdict.
