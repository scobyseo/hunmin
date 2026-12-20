# CANDIDATE-MODEL — on-screen keyboard candidate model, first measurement round

Status: **first measurement round for #456, not a ruling and not an implementation.**
It compares three completion designs and one typo-correction extension on public
held-out documents. No engine, frontend, ABI, layout-data or golden file changed.
The requirement is KP27 in `docs/SPEC-ANDROID-KEYPAD.md` (the on-screen keyboard
candidate model: word completions extended with typo-corrected candidates); the
show/select policy is the open ruling in #308, and the suggestion/outcome record that
personalisation needs is #428. The on-screen layout pair is KP17 (`dubeolsik` +
`us-qwerty`), not `sin3-p2-basic`.

## 1. Scope and what this round measured

- **Completion**: from the dubeolsik keys typed so far in the word in flight,
  propose up to three candidate words. Measured at each key-prefix length (1
  jamo, 2, …), at the empty prefix (word-initial), and at the whole word.
- **Typo correction as an extension of the same model**: generate neighbour-key
  substitutions and one-key omissions over held-out words; report the share
  corrected at the top-1 and top-3 by typo kind, and the false-suggestion rate on
  correctly typed words.
- **Cost**: model size, memory bound and per-keystroke latency on this PC in
  Python and in a small C kernel, with a per-keystroke budget statement for a
  phone. Device latency is not measured in this round (`unverifiable-here`).
- **Not done**: no integration, no suggestion surface, no personalisation, no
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
  prefix it suggests the three most frequent public words.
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

**Suggestions and false suggestions on a correct prefix.** Suggestion rate is the share of
positions whose candidate set is non-empty. False suggestion is the share of suggested
positions whose **top-1** candidate is not the intended word (1 − top-1
precision among suggestions).

| prefix keys | suggestion rate % | lexfreq false % | char n-gram false % | hybrid false % |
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

**False suggestions on correctly typed words** (32,031 unique forms, exact key
sequence, same distance-≤1 candidate set):

| design | suggested % | top-1 correct over all % | top-3 correct over all % | false suggestion among suggestions % |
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
  merely shares the typed prefix; its false-suggestion share among suggestions on a
  correctly typed word is 2.07 % vs 11.93 % for frequency.
- **Empty-prefix/word-initial suggestions are rare hits for all three**: hybrid best
  (1.26 % top-1, 2.17 % top-3), frequency 0.62 / 1.70, char n-gram 0.37 / 1.59.
  The third-order character context only sees the preceding jamo tail, not
  meaning; no design approaches the 90 % acceptance bar here on public text.
- **False suggestions are the dominant cost at short prefixes**: on correctly typed
  prefixes whose top-1 is wrong, false suggestions are 97 % at length 1, 54–61 % at
  length 6 and 41–47 % at length 8 (hybrid), falling to 2–12 % at the whole
  word. Candidate fanout is thousands of words at length 1–2; a show/select
  policy (#308) would decide whether to suggest at all.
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
  suggestions and the hybrid's on 45.16 %, because neither has an edit-cost or
  valid-word guard. The baseline is 10.39 % only because it ranks distance 0
  first (its false suggestions are correctly typed OOV words). About 3 % of generated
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
not the person, not colloquial typed Korean, not live suggestions, and not a
population.

## 9. What each design needs from the person's own data (#428)

- **lexicon+frequency**: local word and prefix counts with recency decay and a
  bounded cache; suggestion/outcome records to learn which words the person accepts;
  a time-separated holdout so improvement is measured on later input.
- **char n-gram**: personal n-gram or prefix-cache adaptation, or an on-device
  fine-tune over accepted words; the same suggestion/outcome record.
- **hybrid**: the same two inputs plus calibration of λ and of any show/accept
  threshold on the person's outcomes; no raw text, bounded state, reset/rollback.
- **typo extension**: the layout's observed confusion errors and accepted
  corrections to derive a personal adjacency/deletion matrix (never
  hand-estimated, layout data as the base), plus a valid-word/suggestion guard that
  this round's correct-word false suggestions make necessary; time saved per
  corrected word needs live suggestion and boundary timestamps.
- Every design needs the #428 record fields: model version, surface/layout id,
  suggested candidate hash, showed flag, boundary outcome (kept/dismissed/deleted/
  retyped/ambiguous), and relative timestamps; none of this exists yet.

## 10. What remains open and reproduction

- **Open**: show/select policy and confidence threshold (#308, no verdict here);
  the #428 suggestion record; device latency and memory (`[device]` pending); a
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

**Correctly typed words (32,031 forms).** `U_F`: suggests 78.67 %, avg 3.29 candidates, top1 70.50 %, false suggestion 10.39 %; `U_W`: same set, top1 70.23 %, false suggestion 10.73 %; `W_W`: suggests 75.78 %, avg 2.01 candidates, top1 70.22 %, false suggestion 7.33 %. **Latency (Python, 400/kind, median/p90):** neighbour substitution `U_F` 0.105/0.186 ms vs `W_W` 0.069/0.119 ms; omission 0.095/0.174 vs 0.063/0.113 ms; C kernel weighted ≤1 maps 0.0074/0.0117 ms and 0.0058/0.0099 ms.

**Findings.** Weighting changes both set and ranking: the set differs on 22–29 % of instances (far-key substitution candidates drop; zero-cost shift variants can enter), shrinking average fanout by 24–30 % when it differs. Ranking alone (`U_W`) adds +3.41 pp top-1 on neighbour substitution and +1.46 pp on omission; full weighted `W_W` is 0.38–0.56 pp below `U_W` because added zero-cost shift variants compete with the intended word. Intended-word coverage stays at the 70.5 % in-lexicon ceiling. On correct words the weighted set lowers false suggestions from 10.39 % to 7.33 %, while top-1 over all forms is 0.28 pp lower. Latency stays inside the budget because weighted ≤1 enumerates only neighbour substitutions and 1-edit insert/delete variants.

## R2-B. Two or more edits (`distance <= 2`)

Generated deterministically with the same sha256(word, shape) seed and cap 2 per word per shape: two neighbour substitutions (`two_sub`, 64,062 sampled of 30,855,104 possible), substitution + omission (`sub_om`, 64,062 of 13,001,683), two omissions (`two_om`, 63,908 of 1,373,933; length-2 words cannot produce a non-empty two-omission string). **Round 1 contained none of these shapes** (it had only single neighbour substitution and single omission; no multi-edit, mixed, or two-omission shape). All share the 70.5 % in-lexicon ceiling.

| typo kind | N | avg cands U≤1 / W≤1 / U≤2 / W≤2 | U≤1 top1/3 | U≤2 D1 top1/3 | W≤2 W-cost top1/3 | U≤2 charLM top1/3 |
|---|---:|---|---:|---:|---:|---:|
| neighbour substitution | 64,062 | 1.93 / 1.35 / 23.69 / 8.54 | 58.54 / 67.28 | 58.54 / 67.28 | 61.57 / 68.31 | 19.58 / 37.89 |
| omission | 64,062 | 2.59 / 1.94 / 40.22 / 15.63 | 47.90 / 64.04 | 47.90 / 64.04 | 48.80 / 63.99 | 9.51 / 21.87 |
| two neighbour substitutions | 64,062 | 0.76 / 0.43 / 17.00 / 6.05 | 0.00 / 0.00 | 41.56 / 53.78 | 50.15 / 60.08 | 37.03 / 50.21 |
| substitution + omission | 64,062 | 1.16 / 0.75 / 29.64 / 11.11 | 0.15 / 0.21 | 28.72 / 42.66 | 35.79 / 50.11 | 21.62 / 35.25 |
| two omissions | 63,908 | 2.63 / 1.61 / 57.83 / 22.89 | 0.00 / 0.00 | 17.90 / 29.95 | 20.31 / 33.03 | 12.33 / 22.03 |

**False suggestions on correctly typed words, ≤1 vs ≤2 (32,031 forms; distance ranking / weighted ranking / charLM among suggestions):**

| mode | suggested % | avg cands | top1 over all % | false (distance) % | false (weighted) % | false (charLM) % |
|---|---:|---:|---:|---:|---:|---:|
| U≤1 | 78.67 | 3.29 | 70.50 | 10.39 | 10.73 | 54.37 |
| W≤1 | 75.78 | 2.01 | 70.50 | 6.97 | 7.33 | 38.01 |
| U≤2 | 89.39 | 35.77 | 70.50 | 21.13 | 21.44 | 91.32 |
| W≤2 | 86.59 | 13.68 | 70.50 | 18.58 | 18.90 | 85.60 |

**Latency and memory (C `r2_kernel.c`, 200/kind).** Each deletion index has 13,292,755 entries; the two indexes (exact symbol + physical base) use 425,368,160 bytes at startup; executable 402,944 bytes. Median/p90 ms: `U≤1` maps 0.0072–0.0088 / 0.0125–0.0143, `W≤1` maps 0.0044–0.0060 / 0.0079–0.0098, `U≤2` 0.0056–0.0128 / 0.0150–0.0445, `W≤2` 0.0056–0.0124 / 0.0150–0.0418; correct-word queries 0.0094–0.0111 / 0.0155–0.0347. Python ≤2 latency was not measured in-process (no Python deletion index); ≤1 Python is 0.069–0.105 ms median in R2-A.

**Findings.** ≤2 makes the new shapes reachable: ≤1 corrects 0 % of two-substitution/two-omission and 0.15–0.17 % of substitution+omission, while ≤2 reaches 17.9–41.6 % top-1 (unweighted baseline) and 20.3–50.2 % (weighted baseline), best on two substitutions (50.15 %). The unweighted baseline loses 6–9 pp to weighted cost on equal-cost ties. CharLM on a ≤2 set degrades badly (9.5–19.6 % one-edit, 12.33–37.03 % two-edit) and produces 91.32 % false suggestions on correct words at U≤2; fanout rises from 1.9–2.6 to 17–58 (weighted 6–23), correct-word fanout from 3.29 to 35.77 (weighted 13.68). The C budget holds for ≤2 here (median ≤0.013 ms, p90 ≤0.045 ms with the index built at startup); Python was not measured at ≤2. **Show policy (#308):** 17–58 average candidates (6–23 weighted) cannot be displayed as a list; a distance-aware guard and cap/top-1 policy are prerequisites, and the false-suggestion rise on OOV correctly typed forms is the cost of the wider radius. Device measurement stays pending.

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

**False suggestions on correctly typed prefixes, % among suggestions.** Rows `0, 1, 2, 3, 4, 6, 8, 12, whole, all`: lexfreq 99.38, 96.69, 90.21, 81.46, 67.32, 54.04, 41.01, 32.02, 11.93, 68.09; char n-gram 99.63, 97.35, 94.50, 90.25, 79.76, 61.05, 47.17, 33.33, 2.07, 74.37; M1 91.94, 86.08, 79.51, 72.93, 62.46, 52.13, 40.26, 31.64, 12.43, 62.53; M4 99.64, 96.43, 95.92, 90.83, 74.60, 58.03, 44.42, 32.29, 1.05, 72.64; M5 99.97, 97.85, 93.20, 86.75, 74.85, 57.40, 44.18, 32.50, 4.92, 71.72.

**Typo correction, share corrected top-1 / top-3 (%) over all instances.**

| typo kind | N | D0 key dist | M1 word ctx | M2 noisy | M3 reranker | M4 syll ranker | M4 syll generator | M5 neural |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| neighbour substitution | 64,062 | 58.54 / 67.28 | 60.29 / 67.80 | 61.62 / 68.21 | 64.63 / 69.32 | 58.93 / 67.41 | 24.84 / 39.31 | 55.92 / 65.78 |
| omission (all) | 64,062 | 47.90 / 64.04 | 50.34 / 64.80 | 55.31 / 66.46 | 63.06 / 69.08 | 47.51 / 63.45 | 13.61 / 21.33 | 41.46 / 60.60 |
| — vowel deleted | 27,618 | 46.61 / 64.01 | 48.96 / 64.65 | 55.05 / 66.63 | 63.62 / 69.28 | 45.35 / 63.21 | 11.46 / 17.41 | 39.77 / 60.13 |
| — consonant deleted | 36,444 | 48.88 / 64.06 | 51.39 / 64.91 | 55.50 / 66.32 | 62.64 / 68.92 | 49.15 / 63.63 | 15.25 / 24.30 | 42.75 / 60.96 |

**False suggestions on correctly typed words (distance-≤1 set; 32,031 forms).** Suggested % / top1 over all % / false suggestion among suggestions %: D0 78.67 / 70.50 / 10.39; M1 78.67 / 47.36 / 39.80; M2 78.67 / 63.38 / 19.43; M3 78.67 / 32.77 / 58.34; M4 ranker 78.67 / 70.50 / 10.39; M4 generator 91.92 / 70.50 / 23.31; M5 78.67 / 37.86 / 51.87.

**Findings.** M1 is strongest during partial typing at every prefix 1–12 and at the empty prefix (8.06 % top-1 vs 0.62 % frequency) but over-ranks context on correct words (39.80 % false suggestions). M2 is the best non-reranker typo ranker (61.62 % sub, 55.31 % omission top-1) with lower false suggestions (19.43 %) than LM-only rankers; on exact-prefix completion it equals lexfreq because prefix likelihood is constant. M3 has the best held-out typo accuracy (64.63 / 69.32 and 63.06 / 69.08) but collapses on correct words (32.77 % top-1, 58.34 % false suggestions) because typo-only training taught it to distrust an exact valid typed form. M4 syllable ranking is near the key-distance baseline (58.93 / 47.51 top-1) and its generator has low recall (24.84 / 13.61 top-1; 56 avg candidates on correct words) because syllable distance blurs jamo-level errors. M5 neural slightly beats the Round-1 order-3 char n-gram on typo correction (+0.78 to +1.98 pp top-1; +0.02/+1.14 pp top-3), all-prefix completion (26.87 vs 24.35 top-1) and some prefix false suggestions, but is below it at whole-word completion (85.63 vs 88.19 top-1; false suggestions 4.92 vs 2.07 %) and at the empty prefix. No method reaches a 90 % acceptance bar on public text. Per-method falsification: M1 fails if personal committed-word context does not beat unigram on later input or raises false suggestions; M2 fails if personal confusion counts do not improve top-1 or raise false suggestions; M3 fails if typo-trained false suggestions outweigh correction gain on a later personal holdout (needs a guard); M4 fails if syllable distance does not beat key distance or adds fanout without accuracy; M5 fails if the order-3 n-gram or a small frequency cache matches it on later personal input at lower cost. **#428 needs:** M1 committed-word context counts with recency decay and a holdout period; M2 observed key-confusion/accepted-correction counts (layout data as base, never hand-estimated); M3 labelled accepted corrections plus the #428 suggestion/outcome records to retrain/guard; M4 syllable-level accepted/typed pairs and spelling variants; M5 a bounded on-device adaptation set and update path; all need the shared #428 record fields (model version, surface/layout, suggested-candidate hash, shown flag, boundary outcome, relative timestamps).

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

All new figures are **`engine-measured`** on this PC from the Round-2 artefacts (neural training wall time on the paired Linux GPU host `lancolga-remote` is also `engine-measured`); device latency/memory is **`unverifiable-here`**; prior art remains **`readable-prior-art`** from `docs/INTENT-RANKING.md` §7 (no new literature search). Limits: same public held-out documents and Round-1 typo generation as Round 1, so the 70.5 % in-lexicon ceiling and 10.89 % OOV occurrence rate apply to every method; not live suggestions, not colloquial typed Korean, not the person. No engine/frontend/ABI/layout-data/golden file changed and no ctest was added (verification remains external). Findings only, no verdict. **Open:** show/select policy and candidate count at ≤2 (#308); distance-aware guard/calibration for M3 and charLM on correct words; compressed or lazy ≤2 index build; personal-data split for #428 and device measurement; bounded/pruned M1 word-context counts; C kernels for M4 syllable and M1/M2 completion latency; whether a larger/more-epoch neural model beats the order-3 n-gram at whole-word completion.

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

# Round 4 — sin3-p2-basic primary, dubeolsik comparison (2026-12-20)

Status: **fourth measurement round for #456, findings only, no verdict and no implementation.** The
maintainer ruled (2026-12-20, verbatim):

> "나는 신세벌식p2를 사용해. 그것에 기반해서 진행하고 두벌식에서는 어떤지도 확인하자."

So sin3-p2-basic is the primary layout from this round, with dubeolsik measured on the same
held-out public documents for comparison. The round-5 pretrained transformer was trained on
sin3-p2-basic and is used here as the sin3-p2-basic M5 model; the dubeolsik M5 is the round-2 small
char GRU. Public held-out documents only; no maintainer log, mail or personal text was read. Unless
a row says otherwise, every figure is `engine-measured` on this PC from the artefacts named in §R4-7.
The round-1/2/3 dubeolsik tables remain valid for their own basis; this round changes the primary
layout basis per the ruling and repeats the measurements for both layouts.

## R4-1. Evaluation lists and key counts (A)

Same split identity as rounds 1-2: round-6 document split, seed 451, proportion 0.2, **9,180 held-out
sentences, 97,994 word occurrences, 32,031 unique forms**. The sin3-p2-basic list was produced from
the repository slot table (`tools/jamo-keytable.py build_table('sin3-p2-basic')`, stored as
`jamo-keytable-sin3-p2-basic.json`; no hand key map) and replayed through `build/hunmin-sim.exe
--batch`: **0 mismatches over 32,031 held-out forms and 214,493 lexicon words**. The dubeolsik list is
the unchanged round-1 list. Both lists have identical `(source, sentence_id, word_index, word,
prefix_text)` sequences and the same counts; the sin3-p2-basic list is
`heldout-words-sin3-p2-basic.jsonl` (sha256 `311bfa57…`), dubeolsik `heldout-words.jsonl` (sha256
`6c1aa95d…`).

Key counts per word:

| metric | sin3-p2-basic occurrences | dubeolsik occurrences | sin3-p2-basic unique forms | dubeolsik unique forms |
|---|---:|---:|---:|---:|
| mean | 7.44 | 7.41 | 9.40 | 9.36 |
| median | 7 | 7 | 9 | 9 |
| min / max | 2 / 38 | 2 / 38 | 2 / 38 | 2 / 38 |
| p25 / p75 | 5 / 9 | 5 / 9 | 7 / 11 | 7 / 11 |
| p90 / p95 | 12 / 13 | 12 / 13 | 13 / 15 | 13 / 15 |

Per-occurrence comparison: 94,957 equal, **3,037 sin3-p2-basic longer, 0 shorter**; difference counts
(sin3 − dubeolsik): 0 = 94,957, +1 = 2,967, +2 = 69, +4 = 1. The two layouts have nearly the same
key-count distribution on this list; sin3-p2-basic never needs fewer keys here and sometimes needs
1-2 more.

## R4-2. Completion (B)

Methods per layout: **lexfreq** (public frequency); **alpha** (frequency removed, lexicographic key
tie, Round-3 ablation); **charlm** (order-3 character n-gram over that layout's key symbols, trained
on the same 36,694 public training sentences); **hybrid** (λ=0.5 softmax mixture of charlm and
candidate frequency); **M1** word trigram/bigram backed off to unigram; **M4** syllable edit distance
of the layout-composed prefix to candidate syllables, then frequency; **M5** = dubeolsik: round-2
small char GRU (42,213 params, context first-key table + word score); sin3-p2-basic: round-5
TwoChannelCausalLM transformer (1,052,160 LM params, 4,235,741-byte checkpoint; the round-6 train-only
copy of `pretrain_two_channel_lm.pt`, pretraining corpus excludes held-out documents) used as a
**word-only NFD Hangul-channel log-probability** score (no sentence context; prefix≥1 ranking is exact
given the shared typed prefix). Top-1/top-3 in percent; denominators are occurrences at that position.

**(a) sin3-p2-basic**

| position | lexfreq | alpha | charlm | hybrid | M1 | M4 | M5 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 0 (empty) | 0.62 / 1.70 | 0.00 / 0.00 | 0.39 / 1.13 | 0.39 / 1.72 | 8.06 / 12.25 | 0.36 / 1.38 | 0.39 / 0.40 |
| 2 keys | 10.07 / 17.88 | 3.92 / 4.10 | 5.85 / 10.59 | 7.44 / 15.52 | 20.80 / 29.83 | 4.87 / 14.15 | 4.21 / 11.25 |
| 4 keys | 32.36 / 49.91 | 11.60 / 18.97 | 20.00 / 35.99 | 28.99 / 46.42 | 37.30 / 54.20 | 25.57 / 42.34 | 22.00 / 41.61 |
| 6 keys | 45.55 / 63.48 | 33.59 / 43.57 | 39.72 / 55.99 | 43.92 / 61.99 | 47.34 / 64.68 | 42.39 / 59.55 | 40.82 / 57.87 |
| 25 % | 4.72 / 11.46 | 0.07 / 0.18 | 1.54 / 3.87 | 2.84 / 7.84 | 16.27 / 24.88 | 3.60 / 6.81 | 0.75 / 3.17 |
| 50 % | 23.07 / 44.48 | 2.17 / 6.81 | 7.60 / 26.95 | 15.85 / 40.85 | 31.39 / 51.04 | 9.51 / 37.17 | 6.20 / 32.47 |
| 75 % | 54.12 / 74.62 | 25.13 / 43.03 | 44.31 / 72.67 | 54.49 / 76.59 | 56.41 / 75.77 | 49.17 / 79.08 | 43.86 / 74.92 |
| whole word | 80.43 / 87.08 | 89.11 / 89.11 | 88.36 / 89.05 | 87.63 / 89.07 | 79.70 / 87.13 | 89.11 / 89.11 | 89.11 / 89.11 |
| all prefixes | 31.12 / 44.02 | 20.97 / 27.13 | 25.52 / 36.48 | 29.23 / 42.13 | 36.31 / 49.38 | 27.68 / 40.36 | 25.83 / 38.68 |

**(b) dubeolsik**

| position | lexfreq | alpha | charlm | hybrid | M1 | M4 | M5 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 0 (empty) | 0.62 / 1.70 | 0.00 / 0.11 | 0.39 / 1.13 | 0.39 / 1.13 | 8.06 / 12.25 | 0.36 / 1.38 | 0.03 / 0.42 |
| 2 keys | 9.79 / 17.98 | 3.91 / 3.96 | 5.50 / 10.65 | 8.30 / 15.85 | 20.49 / 29.78 | 4.08 / 13.61 | 6.80 / 11.85 |
| 4 keys | 32.61 / 49.87 | 12.50 / 18.73 | 20.20 / 35.94 | 28.64 / 45.50 | 37.46 / 54.17 | 25.34 / 41.97 | 25.10 / 41.21 |
| 6 keys | 44.56 / 62.97 | 32.44 / 41.92 | 37.76 / 54.95 | 42.60 / 61.39 | 46.41 / 64.20 | 40.68 / 58.48 | 41.30 / 58.29 |
| 25 % | 4.77 / 11.40 | 0.01 / 0.22 | 1.73 / 4.51 | 3.31 / 8.65 | 16.32 / 24.82 | 3.58 / 6.48 | 2.22 / 5.54 |
| 50 % | 22.09 / 42.96 | 1.66 / 6.58 | 6.53 / 24.08 | 14.32 / 38.69 | 30.62 / 49.83 | 5.59 / 32.33 | 12.98 / 32.41 |
| 75 % | 52.67 / 74.07 | 24.07 / 40.52 | 40.23 / 71.09 | 52.93 / 75.75 | 55.13 / 75.20 | 44.17 / 75.75 | 48.35 / 73.11 |
| whole word | 79.32 / 86.84 | 89.11 / 89.11 | 88.19 / 88.84 | 87.48 / 89.04 | 78.86 / 86.94 | 89.11 / 89.11 | 85.63 / 88.83 |
| all prefixes | 30.31 / 43.53 | 20.54 / 26.40 | 24.22 / 35.75 | 28.37 / 41.53 | 35.60 / 48.97 | 26.00 / 38.96 | 26.87 / 38.57 |

Progress positions use `L = clamp(int(key_len * p + 0.5), 1, key_len)` for p = 25/50/75 % (denominator
all 97,994 occurrences, including whole word for short words); absolute 2/4/6-key rows are the same
denominator as the per-length table. OOV against the training lexicon is 10.89 % of occurrences and
29.5 % of unique forms in both layouts.

**False suggestions among suggestions** at selected positions (suggestion rate is the same for every ranking method
because they share the candidate set; sin3-p2-basic / dubeolsik): lexfreq 99.38 / 99.38 at 0 keys,
89.93 / 90.21 at 2, 67.58 / 67.32 at 4, 53.01 / 54.04 at 6, 76.62 / 77.62 at 50 %, 43.00 / 44.61 at
75 %, 10.56 / 11.93 at whole word, 67.20 / 68.09 over all prefixes; charlm 99.61 / 99.61, 94.15 /
94.50, 79.96 / 79.76, 59.02 / 61.05, 92.30 / 93.39, 53.34 / 57.69, 1.74 / 2.07, 73.11 / 74.51; M1
91.94 / 91.94, 79.20 / 79.51, 62.63 / 62.46, 51.15 / 52.13, 68.18 / 68.97, 40.60 / 42.03, 11.38 /
12.43, 61.74 / 62.53; M5 99.61 / 99.97, 95.79 / 93.20, 77.96 / 74.85, 57.88 / 57.40, 93.72 / 86.85,
53.80 / 49.15, 0.91 / 4.92, 72.78 / 71.72. Suggestion rate over all prefixes is 94.90 % / 95.00 %.

**MRU probe** (public held-out stream, reset at source change, every 5th row, mid-word only,
K = 100/500/2000, history before the word):

| layout | position | N | freq top1/top3 | K100 | K500 | K2000 | hit K100/500/2000 |
|---|---|---:|---:|---:|---:|---:|---:|
| sin3-p2-basic | 2 keys | 18,875 | 7.75 / 15.33 | 16.72 / 26.33 | 16.66 / 27.06 | 16.64 / 27.01 | 21.12 / 32.55 / 43.27 |
| sin3-p2-basic | 4 keys | 16,672 | 28.82 / 47.19 | 34.01 / 52.09 | 33.95 / 53.08 | 33.40 / 52.59 | 19.55 / 29.88 / 39.68 |
| sin3-p2-basic | 6 keys | 10,858 | 35.22 / 55.43 | 37.79 / 57.18 | 37.87 / 57.47 | 37.35 / 57.06 | 14.41 / 21.48 / 28.84 |
| sin3-p2-basic | 25 % | 19,599 | 4.66 / 11.52 | 11.85 / 20.96 | 12.38 / 22.11 | 12.52 / 22.39 | 21.97 / 33.95 / 44.87 |
| sin3-p2-basic | 50 % | 19,599 | 23.02 / 44.91 | 29.18 / 50.07 | 29.23 / 50.29 | 28.96 / 49.52 | 21.97 / 33.95 / 44.87 |
| sin3-p2-basic | 75 % | 18,875 | 53.28 / 74.04 | 54.04 / 74.74 | 52.87 / 74.19 | 51.45 / 73.27 | 21.12 / 32.55 / 43.27 |
| dubeolsik | 2 keys | 18,823 | 7.17 / 15.19 | 16.25 / 26.04 | 16.38 / 26.63 | 16.35 / 26.60 | 21.11 / 32.49 / 43.17 |
| dubeolsik | 4 keys | 16,632 | 28.94 / 47.13 | 34.07 / 52.04 | 33.98 / 53.04 | 33.45 / 52.57 | 19.53 / 29.83 / 39.60 |
| dubeolsik | 6 keys | 10,782 | 34.50 / 55.05 | 37.15 / 56.84 | 37.19 / 57.14 | 36.68 / 56.72 | 14.42 / 21.52 / 28.89 |
| dubeolsik | 25 % | 19,599 | 4.68 / 11.35 | 11.79 / 20.76 | 12.25 / 21.87 | 12.33 / 22.11 | 21.97 / 33.95 / 44.87 |
| dubeolsik | 50 % | 19,599 | 22.10 / 43.30 | 28.29 / 48.66 | 28.33 / 48.78 | 28.07 / 48.16 | 21.97 / 33.95 / 44.87 |
| dubeolsik | 75 % | 18,823 | 51.49 / 73.51 | 52.59 / 74.14 | 51.56 / 73.50 | 50.27 / 72.60 | 21.11 / 32.49 / 43.17 |

**Completion findings.** M1 word context is the strongest top-1 method during partial typing at every
reported progress row in both layouts (25/50/75 %: 16.27/31.39/56.41 sin3, 16.32/30.62/55.13
dubeolsik) and at the 2/4/6-key rows. At the whole word M4 (distance 0) and alpha (exact shorter key
first) equal the 89.11 % in-lexicon ceiling in both layouts; M5 reaches 89.11 % on sin3-p2-basic
(word-only transformer) but 85.63 % on dubeolsik (GRU), while M5 is weaker than M1/frequency at
short prefixes (at 50 % progress 6.20 sin3 vs 12.98 dubeolsik; at 2 keys 4.21 vs 6.80). Across
layouts the lexfreq/frequency-and-hybrid ranks track within about 1 pp on most rows (lexfreq top-1
10.07 vs 9.79 at 2 keys, 32.36 vs 32.61 at 4, 45.55 vs 44.56 at 6, 23.07 vs 22.09 at 50 %, 80.43 vs
79.32 at whole word), while sin3-p2-basic char n-gram is higher at most partial rows (5.85 vs 5.50 at
2 keys, 11.19 vs 9.75 at 3 keys, 39.72 vs 37.76 at 6 keys; L4 is 20.00 vs 20.20) and M4 syllable
ranking is higher at 50 % (9.51 vs 5.59) and 75 % (49.17 vs 44.17). The largest layout gaps are in M5
(two different models) and M4 at 50 % progress. MRU more than doubles top-1 at 2 keys in both layouts
(7.75→16.72 sin3, 7.17→16.25 dubeolsik); K=100-2000 changes top-1 by ≤1 pp and the hit rate bounds
it. Frequency ablation (alpha) loses most at 2-4 keys (10.07→3.92, 32.36→11.60 sin3; 9.79→3.91,
32.61→12.50 dubeolsik) and reaches the exact-word ceiling at whole word because the exact key is the
shorter lexicographic string.

## R4-3. Typo correction (C)

Typo generation uses the same physical QWERTY adjacency and sha256(word,kind)-seeded cap 2 per word
per kind as Round 1, on each layout's key alphabet and key-role decomposition. **Observed vowel-less
syllable shape counted**: a generated omission whose composed tokens contain a lone consonant token.
Sin3-p2-basic omission 48.71 % of 64,062 instances (31,204; vowel deletions 46.05 % of 30,691, 14,134),
dubeolsik 54.44 % of 64,062 (34,875; vowel deletions 65.98 % of 27,618, 18,223). Vowel/consonant
deletion counts differ by layout because roles of the same number of key deletions differ
(sin3-p2 has more vowel-role key deletions under this model).

| kind | sin3 N | sin3 in lex % | sin3 avg cand U/W | sin3 vowel-less % | db N | db in lex % | db avg cand U/W | db vowel-less % |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| neighbour substitution | 64,062 | 70.50 | 1.89 / 1.28 | 0.00 (0) | 64,062 | 70.50 | 1.93 / 1.35 | 0.00 (0) |
| omission (all) | 64,062 | 70.50 | 2.48 / 1.72 | 48.71 (31,204) | 64,062 | 70.50 | 2.59 / 1.94 | 54.44 (34,875) |
| — vowel deleted | 30,691 | 69.53 | 2.27 / 1.60 | 46.05 (14,134) | 27,618 | 70.17 | 2.46 / 1.81 | 65.98 (18,223) |
| — consonant deleted | 33,371 | 71.39 | 2.66 / 1.83 | 51.15 (17,070) | 36,444 | 70.74 | 2.69 / 2.04 | 45.69 (16,652) |

Methods: **D0** unweighted ≤1 baseline ranked by distance then frequency (distance 0 first); **UW**
same unweighted set ranked by physical weighted cost; **WW** weighted ≤1 set/cost (substitution cost =
QWERTY key-centre distance / 1.25, insert/delete 1.0; coordinates extended to the punctuation keys `;`
`'` `/` on the same QWERTY rows, letters unchanged); **M2** generalized noisy channel (match 0.96,
substitution 0.03·exp(−dist/0.75) normalised over the layout alphabet, deletion 0.01, insertion
0.01/|alphabet|; shift ignored); **M3** 17-feature logistic reranker trained on training-split typos
(cap 1/word/kind; sin3 49,677 instances / 237,939 rows, db 50,697 / 252,964; train loss 0.0514 /
0.0496) with the two guards: **guard_dist0** puts an exact valid typed lexicon word first, **guard_suppress**
suggests nothing when the typed sequence is a valid lexicon word; **M4** syllable edit-distance ranker;
**M5** as in R4-2; **D_combined** the 5-feature logistic ranker of R4-4 with the same two guards.

Top-1 / top-3 (%) over all instances of each kind:

**(a) sin3-p2-basic**

| method | sub | omission | vowel deleted | consonant deleted |
|---|---:|---:|---:|---:|
| D0 unweighted | 58.62 / 67.33 | 48.18 / 64.52 | 47.17 / 63.98 | 49.11 / 65.02 |
| UW weighted rank | 61.34 / 68.40 | 48.84 / 64.87 | 47.93 / 64.70 | 49.67 / 65.03 |
| WW weighted set | 61.34 / 68.40 | 48.84 / 64.87 | 47.93 / 64.70 | 49.67 / 65.03 |
| M2 noisy channel | 61.37 / 68.14 | 55.75 / 66.88 | 55.24 / 66.47 | 56.21 / 67.25 |
| M3 unguarded | 64.22 / 69.24 | 63.37 / 69.17 | 63.12 / 68.57 | 63.60 / 69.72 |
| M3 + guard dist0 | 62.56 / 68.90 | 61.81 / 68.95 | 61.72 / 68.38 | 61.89 / 69.47 |
| M3 + guard suppress | 62.56 / 66.66 | 61.81 / 66.96 | 61.72 / 66.63 | 61.89 / 67.26 |
| M4 syllable | 58.56 / 67.34 | 48.84 / 64.88 | 49.56 / 65.55 | 48.18 / 64.26 |
| M5 transformer | 56.67 / 66.23 | 41.73 / 60.97 | 40.61 / 60.59 | 42.76 / 61.33 |
| D combined | 64.81 / 69.57 | 53.84 / 67.24 | 53.02 / 66.83 | 54.60 / 67.62 |
| D + guard dist0 | 62.95 / 69.28 | 53.02 / 66.94 | 52.27 / 66.54 | 53.72 / 67.31 |
| D + guard suppress | 62.95 / 66.83 | 53.02 / 65.67 | 52.27 / 65.33 | 53.72 / 65.97 |

**(b) dubeolsik**

| method | sub | omission | vowel deleted | consonant deleted |
|---|---:|---:|---:|---:|
| D0 unweighted | 58.54 / 67.28 | 47.90 / 64.04 | 46.61 / 64.01 | 48.88 / 64.06 |
| UW weighted rank | 61.95 / 68.58 | 49.36 / 64.66 | 49.70 / 65.47 | 49.11 / 64.04 |
| WW weighted set | 61.57 / 68.31 | 48.80 / 63.99 | 49.09 / 64.67 | 48.58 / 63.48 |
| M2 noisy channel | 61.53 / 68.21 | 55.29 / 66.45 | 55.01 / 66.60 | 55.50 / 66.33 |
| M3 unguarded | 64.60 / 69.31 | 62.98 / 69.05 | 63.52 / 69.27 | 62.57 / 68.88 |
| M3 + guard dist0 | 63.23 / 69.02 | 61.28 / 68.81 | 62.02 / 69.12 | 60.73 / 68.57 |
| M3 + guard suppress | 63.23 / 67.16 | 61.28 / 66.65 | 62.02 / 67.24 | 60.73 / 66.20 |
| M4 syllable | 58.91 / 67.40 | 48.15 / 63.54 | 45.54 / 63.24 | 50.12 / 63.76 |
| M5 GRU | 55.92 / 65.78 | 41.46 / 60.60 | 39.77 / 60.13 | 42.75 / 60.96 |
| D combined | 64.77 / 69.54 | 53.96 / 66.94 | 53.67 / 67.15 | 54.17 / 66.78 |
| D + guard dist0 | 63.25 / 69.28 | 53.04 / 66.58 | 52.90 / 66.87 | 53.15 / 66.36 |
| D + guard suppress | 63.25 / 67.27 | 53.04 / 65.22 | 52.90 / 65.75 | 53.15 / 64.81 |

**False suggestions on correctly typed words (32,031 unique forms; unweighted ≤1 avg fanout 3.04 sin3 /
3.29 db, weighted 1.94 / 2.01):**

| method | sin3 suggested % | sin3 top1 all % | sin3 false % | db suggested % | db top1 all % | db false % |
|---|---:|---:|---:|---:|---:|---:|
| D0 unweighted | 78.09 | 70.50 | 9.72 | 78.67 | 70.50 | 10.39 |
| WW weighted set | 75.98 | 70.50 | 7.22 | 75.78 | 70.22 | 7.33 |
| M2 noisy | 78.09 | 63.68 | 18.45 | 78.67 | 63.41 | 19.39 |
| M3 unguarded | 78.09 | 33.21 | 57.47 | 78.67 | 34.68 | 55.92 |
| M3 + guard dist0 | 78.09 | 70.50 | 9.72 | 78.67 | 70.50 | 10.39 |
| M3 + guard suppress | 7.59 | 0.00 | 100.00 | 8.17 | 0.00 | 100.00 |
| M4 syllable | 78.09 | 70.50 | 9.72 | 78.67 | 70.50 | 10.39 |
| M5 neural | 78.09 | 40.60 | 48.00 | 78.67 | 37.86 | 51.87 |
| D combined | 78.09 | 31.47 | 59.70 | 78.67 | 31.19 | 60.36 |
| D + guard dist0 | 78.09 | 70.50 | 9.72 | 78.67 | 70.50 | 10.39 |
| D + guard suppress | 7.59 | 0.00 | 100.00 | 8.17 | 0.00 | 100.00 |

**Distance ≤2 candidate set** (C kernel `r4_kernel.c`, full 224,217 queries per layout; index entries
13,395,481 unweighted / 13,395,481 weighted sin3-p2-basic and 13,292,755 / 13,292,755 dubeolsik; two
indexes use 16 bytes/entry, 428.7 MB / 425.4 MB at startup, executable 402,432 bytes). The C ≤1 rows
reproduce the Python baselines; ≤2 fanout and false suggestions rise sharply while top-1 on these one-edit
shapes does not improve (no two-edit shapes were generated this round). Latency is median / p90 in
ms for retrieval+W-cost ranking; all modes ≤0.04 ms p90 on this PC.

| layout | kind | mode | avg cand | suggested % | top1 W-cost % | false W-cost % | median / p90 ms |
|---|---|---|---:|---:|---:|---:|---:|
| sin3-p2-basic | correct word | U≤1 / W≤1 / U≤2 / W≤2 | 3.04 / 1.94 / 31.96 / 12.19 | 78.09 / 75.98 / 88.93 / 85.99 | 70.50 / 70.50 / 70.50 / 70.50 | 9.72 / 7.22 / 20.73 / 18.02 | 0.0093 / 0.0092 / 0.0106 / 0.0097 |
| sin3-p2-basic | neighbour sub | U≤1 / W≤1 / U≤2 / W≤2 | 1.89 / 1.28 / 21.69 / 7.74 | 73.51 / 72.42 / 83.09 / 80.28 | 61.34 / 61.34 / 61.34 / 61.34 | 16.56 / 15.30 / 26.18 / 23.60 | 0.0068 / 0.0070 / 0.0068 / 0.0068 |
| sin3-p2-basic | omission | U≤1 / W≤1 / U≤2 / W≤2 | 2.48 / 1.72 / 35.58 / 13.06 | 76.40 / 75.06 / 87.39 / 84.92 | 48.84 / 48.84 / 48.84 / 48.84 | 36.07 / 34.93 / 44.11 / 42.49 | 0.0099 / 0.0079 / 0.0080 / 0.0083 |
| dubeolsik | correct word | U≤1 / W≤1 / U≤2 / W≤2 | 3.29 / 2.01 / 35.77 / 13.68 | 78.67 / 75.78 / 89.39 / 86.59 | 70.23 / 70.22 / 70.22 / 70.22 | 10.73 / 7.33 / 21.44 / 18.90 | 0.0124 / 0.0125 / 0.0120 / 0.0133 |
| dubeolsik | neighbour sub | U≤1 / W≤1 / U≤2 / W≤2 | 1.93 / 1.35 / 23.69 / 8.54 | 73.50 / 72.49 / 83.56 / 80.30 | 61.95 / 61.57 / 61.58 / 61.57 | 15.71 / 15.06 / 26.30 / 23.32 | 0.0083 / 0.0083 / 0.0084 / 0.0086 |
| dubeolsik | omission | U≤1 / W≤1 / U≤2 / W≤2 | 2.59 / 1.94 / 40.22 / 15.63 | 76.63 / 75.64 / 87.93 / 85.23 | 49.36 / 48.80 / 48.82 / 48.80 | 35.59 / 35.48 / 44.48 / 42.74 | 0.0100 / 0.0103 / 0.0107 / 0.0107 |

**Typo findings.** Weighted physical cost improves the unweighted baseline on both layouts (sub top-1
58.62→61.34 sin3, 58.54→61.57 db) and lowers weighted false suggestions on correct words (9.72→7.22 sin3,
10.39→7.33 db). M2 noisy channel helps omissions more than substitutions (48.18→55.75 sin3,
47.90→55.29 db) and has lower false suggestions than LM-only rankers. M3 unguarded has the best omission
correction (63.37 / 62.98 top-1) and near-best substitution (64.22 / 64.60), while D combined is the
highest substitution ranker (64.81 / 64.77) and trails M3 on omissions; the guards cost a small
corrected share (M3 sub 64.22→62.56 sin3, 64.60→63.23 db; omissions 63.37→61.81, 62.98→61.28) and
bring unguarded reranker false suggestions on correct words back to the baseline (57.47→9.72 sin3,
55.92→10.39 db). Guard suppress drops suggestions to 7.59 % / 8.17 % (OOV correctly typed forms only), where
every remaining suggestion is wrong (false among suggestions 100 %), so it removes in-lexicon false suggestions but
leaves no correct top-1 on OOV forms. Sin3-p2-basic has slightly lower fanout and slightly higher
correct-word false suggestions than dubeolsik under D0 (9.72 vs 10.39); its M3/D correction rates are
within 0.4 pp of dubeolsik on substitutions and within 0.4-0.6 pp on omissions. The vowel-less
syllable shape is common in both omission streams (46-66 % of vowel-deletion instances) and is not
harder than consonant deletion under these operations (consonant deletions are 49.11/48.58 top-1
baseline; vowel deletions 47.17/46.61).

## R4-4. Combined-signal simple ranker (D)

Five features, trained by logistic regression with L2 1e-3 on training-split generated typos only
(the same 49,677 / 50,697 instances as M3; train loss 0.0621 sin3, 0.0611 db; held-out forms never
trained): **weighted_edit_cost** (weighted physical edit distance for typo correction; for completion
`len(candidate keys) − len(typed prefix)`), **distance0_flag** (candidate key equals typed sequence),
**log_freq** (`log1p` public frequency), **mru_recent_flag** (candidate word in the last K=500 words
of the public stream before this word), **prev_word_context_logp** (`log P_M1(candidate | previous
two words)`). Standardisation mean/std and both standardised and raw-scale weights:

| layout | feature | mean | std | standardised w | raw coef |
|---|---|---:|---:|---:|---:|
| sin3-p2-basic | weighted_edit_cost | 1.2371 | 0.4674 | −1.4399 | −3.0807 |
| sin3-p2-basic | distance0_flag | 0.0167 | 0.1281 | −0.7392 | −5.7685 |
| sin3-p2-basic | log_freq | 3.8847 | 3.8373 | −1.5285 | −0.3983 |
| sin3-p2-basic | mru_recent_flag | 0.0159 | 0.1253 | −0.6776 | −5.4090 |
| sin3-p2-basic | prev_word_context_logp | −14.0950 | 7.2482 | 3.8356 | 0.5292 |
| sin3-p2-basic | bias (standardised) | | | −3.0833 | |
| dubeolsik | weighted_edit_cost | 1.2538 | 0.4756 | −1.2756 | −2.6818 |
| dubeolsik | distance0_flag | 0.0154 | 0.1233 | −0.6429 | −5.2147 |
| dubeolsik | log_freq | 3.8651 | 3.8242 | −1.5121 | −0.3954 |
| dubeolsik | mru_recent_flag | 0.0157 | 0.1241 | −0.6513 | −5.2474 |
| dubeolsik | prev_word_context_logp | −14.2375 | 7.1789 | 3.8010 | 0.5295 |
| dubeolsik | bias (standardised) | | | −3.1399 | |

The negative distance0 raw coefficient is learned from typos (an exact valid typed word is usually a
wrong-word typo), which is why the guards matter; log_freq and context are collinear and their signs
split the two correlated terms. Combined typo correction is in the R4-3 tables (D rows). Combined
completion top-1 / top-3 (%), candidate union = top-30 static-score candidates per prefix plus
context-affected and recent-window candidates matching the prefix; guards as named:

**(a) sin3-p2-basic**

| position | unguarded | guard dist0 | guard suppress | unguarded suggested % | suppress suggested % |
|---|---:|---:|---:|---:|---:|
| empty | 0.40 / 0.62 | 0.40 / 0.62 | 0.40 / 0.62 | 100.00 | 100.00 |
| 2 keys | 2.76 / 4.10 | 4.24 / 7.07 | 0.56 / 0.90 | 100.00 | 10.71 |
| 4 keys | 15.47 / 28.04 | 16.65 / 29.94 | 10.72 / 19.25 | 99.81 | 68.88 |
| 6 keys | 31.75 / 48.13 | 37.39 / 52.68 | 18.24 / 29.05 | 96.92 | 53.45 |
| 25 % | 0.84 / 1.31 | 0.84 / 1.31 | 0.84 / 1.30 | 99.97 | 47.02 |
| 50 % | 7.35 / 16.76 | 3.57 / 16.20 | 3.57 / 9.71 | 98.66 | 53.18 |
| 75 % | 38.66 / 64.34 | 35.62 / 66.98 | 31.94 / 49.85 | 94.96 | 65.46 |
| whole | 59.67 / 69.23 | 89.11 / 89.11 | 0.00 / 0.00 | 89.93 | 0.82 |

**(b) dubeolsik**

| position | unguarded | guard dist0 | guard suppress | unguarded suggested % | suppress suggested % |
|---|---:|---:|---:|---:|---:|
| empty | 0.44 / 0.72 | 0.44 / 0.72 | 0.44 / 0.72 | 100.00 | 100.00 |
| 2 keys | 2.75 / 3.97 | 4.02 / 7.05 | 0.12 / 0.18 | 100.00 | 2.70 |
| 4 keys | 15.72 / 28.19 | 16.88 / 30.15 | 10.74 / 19.07 | 99.79 | 67.40 |
| 6 keys | 30.20 / 47.33 | 36.21 / 52.01 | 17.47 / 27.79 | 96.95 | 51.87 |
| 25 % | 1.03 / 1.57 | 1.01 / 1.56 | 1.01 / 1.53 | 99.97 | 39.99 |
| 50 % | 7.33 / 15.91 | 3.27 / 14.90 | 3.27 / 8.61 | 98.68 | 45.04 |
| 75 % | 37.52 / 62.87 | 32.17 / 65.42 | 28.26 / 44.63 | 95.09 | 59.72 |
| whole | 53.69 / 67.33 | 89.11 / 89.11 | 0.00 / 0.00 | 90.06 | 0.94 |

**Combined ranker findings.** On completion the typo-trained ranker is much weaker than M1/frequency
at partial typing and at the whole word unguarded (53.7-59.7 %) because it learned to distrust the
exact valid typed word; guard dist0 restores the 89.11 % whole-word ceiling and raises 2/4/6-key
top-1 in both layouts, while guard suppress drops suggested rate to 0.8-0.9 % at the whole word (valid
words suppressed) and lowers top-1. On typo correction D combined is the best substitution ranker
(64.81 sin3 / 64.77 db top-1) but M3 remains better on omissions (63.37 vs 53.84 sin3, 62.98 vs
53.96 db); both need the guard on correct words (false suggestions 59.70/60.36 % unguarded → 9.72/10.39 %
with guard dist0).

## R4-5. Cost (E)

State size, memory and PC latency; device latency and phone memory remain `unverifiable-here` and
`[device]` pending. Python tracemalloc covers the model object graph (not the context model or M5
score array); C completion latency is the round-1 `candidate_cost.c` kernel on each layout's packed
files; C typo/≤2 latency is `r4_kernel.c` (one executable 402,432 bytes).

| item | sin3-p2-basic | dubeolsik |
|---|---:|---:|
| lexicon entries / key bytes | 214,493 / 2,146,998 | 214,493 / 2,136,923 |
| lexicon bin bytes | 6,436,870 | 6,426,795 |
| n-gram dense V³ bytes (V) | 119,200 (31) | 171,540 (35) |
| n-gram counts JSON bytes | 135,526 | 148,945 |
| D1 lexfreq state bytes | 3,862,954 | 3,852,879 |
| D2 charlm state bytes | 5,698,098 | 5,740,363 |
| D3 hybrid state bytes | 6,556,070 | 6,598,335 |
| Python tracemalloc peak / current MiB | 101.0 / 86.3 | 101.1 / 86.4 |
| Python traced build s | 21.0 | 24.0 |
| M1 word-context counts JSON bytes | 15,838,778 | 15,838,778 |
| M2 cost table bytes | 524,288 | 524,288 |
| M3 weights bytes (17 features) | 1,376 | 1,432 |
| D combined weights bytes (5 features) | 465 | 465 |
| M5 checkpoint bytes | 4,235,741 | 171,811 |
| M5 precomputed word-score bytes | 857,980 | 857,980 |
| ≤2 C index entries (each of 2) | 13,395,481 | 13,292,755 |
| ≤2 C index bytes (2 indexes) | 428,655,392 | 425,368,160 |
| MRU compact bound K=500 bytes | 6,000 | 6,000 |

Python completion latency ms (median / p90; uncached, model loaded, 30 queries per row, M4 at L0/L1
uses 3 queries; full rows in `cost-round4-*.json`):

| prefix | layout | lexfreq | charlm | hybrid | M1 | M4 | M5 |
|---|---|---:|---:|---:|---:|---:|---:|
| 0 | sin3-p2-basic | 35.74 / 39.01 | 78.64 / 83.02 | 117.48 / 152.78 | 36.56 / 38.73 | 239.15 / 384.62 | 42.27 / 43.85 |
| 0 | dubeolsik | 36.44 / 38.32 | 80.25 / 84.14 | 114.41 / 139.54 | 37.47 / 39.77 | 234.66 / 240.05 | 86.91 / 92.64 |
| 1 | sin3-p2-basic | 4.32 / 6.20 | 6.02 / 8.66 | 10.93 / 15.31 | 4.26 / 6.01 | 18.61 / 36.55 | 4.93 / 6.49 |
| 1 | dubeolsik | 3.74 / 5.37 | 6.01 / 8.80 | 10.83 / 14.91 | 4.18 / 6.41 | 18.20 / 38.20 | 4.94 / 7.00 |
| 2 | sin3-p2-basic | 0.41 / 0.95 | 0.47 / 1.16 | 0.97 / 1.92 | 0.44 / 0.91 | 3.96 / 9.01 | 0.49 / 1.10 |
| 2 | dubeolsik | 0.50 / 1.06 | 0.51 / 1.19 | 1.08 / 2.18 | 0.50 / 1.10 | 3.97 / 8.44 | 0.58 / 1.23 |
| 4 | sin3-p2-basic | 0.020 / 0.066 | 0.011 / 0.039 | 0.028 / 0.093 | 0.024 / 0.079 | 0.136 / 0.668 | 0.014 / 0.043 |
| 4 | dubeolsik | 0.020 / 0.055 | 0.013 / 0.036 | 0.027 / 0.081 | 0.029 / 0.179 | 0.140 / 0.573 | 0.019 / 0.054 |
| whole | sin3-p2-basic | 0.004 / 0.014 | 0.003 / 0.010 | 0.004 / 0.020 | 0.018 / 0.124 | 0.031 / 0.186 | 0.003 / 0.010 |
| whole | dubeolsik | 0.004 / 0.014 | 0.002 / 0.009 | 0.003 / 0.018 | 0.016 / 0.126 | 0.014 / 0.112 | 0.005 / 0.016 |

C completion latency µs (median / p90; `candidate_cost.exe`):

| prefix | layout | D1 lexfreq | D2 charlm | D3 hybrid |
|---|---|---:|---:|---:|
| 0 | sin3-p2-basic | 149.45 / 189.85 | 511.85 / 665.80 | 8,924.90 / 9,542.75 |
| 0 | dubeolsik | 142.35 / 172.00 | 499.35 / 596.70 | 8,835.30 / 9,415.20 |
| 1 | sin3-p2-basic | 17.43 / 23.99 | 27.10 / 36.20 | 962.44 / 1,260.42 |
| 1 | dubeolsik | 16.81 / 23.36 | 25.36 / 35.50 | 922.73 / 1,230.84 |
| 2 | sin3-p2-basic | 2.29 / 4.28 | 2.50 / 4.60 | 107.84 / 232.24 |
| 2 | dubeolsik | 2.71 / 4.63 | 2.90 / 5.44 | 149.01 / 256.51 |
| 4 | sin3-p2-basic | 0.32 / 0.53 | 0.30 / 0.60 | 3.43 / 14.02 |
| 4 | dubeolsik | 0.28 / 0.55 | 0.31 / 0.61 | 3.15 / 10.64 |
| whole | sin3-p2-basic | 0.12 / 0.23 | 0.12 / 0.25 | 0.16 / 2.19 |
| whole | dubeolsik | 0.13 / 0.22 | 0.12 / 0.22 | 0.21 / 2.48 |

Python typo latency ms (median / p90, 400 substitution typos; includes retrieval for each method):

| method | sin3-p2-basic | dubeolsik |
|---|---:|---:|
| D0 unweighted | 0.274 / 0.455 | 0.255 / 0.427 |
| WW weighted ≤1 | 0.234 / 0.407 | 0.250 / 0.438 |
| M2 noisy channel | 0.418 / 0.746 | 0.304 / 0.480 |
| M3 reranker | 0.387 / 0.616 | 0.328 / 0.516 |
| M4 syllable | 0.232 / 0.377 | 0.227 / 0.386 |
| M5 neural | 0.210 / 0.349 | 0.243 / 0.447 |
| D combined | 0.310 / 0.496 | 0.306 / 0.483 |
| all methods together | 0.852 / 1.789 | 0.497 / 0.923 |

**What fits during typing vs idle window (this PC; standing 1-2 ms reference, within-word gap median
109 ms / p90 203 ms from the Round-1 key-log reference).** In C: D1 lexfreq and D2 charlm are below
0.52 ms at every prefix including empty, so they fit during typing on this PC; D3 hybrid is below
0.15 ms at 2+ keys but 0.96 ms median (1.26 ms p90) at 1 key and 8.9 ms at the empty prefix, so the
empty/short-prefix normalisation needs the idle window or a top-N precompute. C typo retrieval +
ranking is ≤0.014 ms median (≤0.04 ms p90) for ≤1 and ≤2, so it fits during typing. In Python, every
completion method except M4 at 2 keys (3.96 / 3.97 ms) is below 1-2 ms from 2 keys onward, but at 0
and 1 keys lexfreq/charlm/hybrid/M1/M5 are 3.7-117 ms and M4 18-239 ms, so Python short-prefix
inference needs the idle window or cached top-N (Python is not the target phone runtime). M1 needs
the 15.8 MB count table or a pruned bound; M5 needs the 858 KB precomputed word-score array (or the
4.24 MB transformer checkpoint / 0.17 MB GRU checkpoint on-demand); M4 has no extra index this round
and is rank-only; D combined needs the 465-byte weights + K=500 MRU window bound; the ≤2 deletion
indexes (425-429 MB) are built offline/at startup. Combined completion latency was not timed
separately, and none of the C kernels for M1/M4/M5 or the combined ranker were built this round.
Device latency and memory remain unmeasured.

## R4-6. Findings across layouts, evidence grades and limits

- **Key counts:** the two layouts are close on the held-out list (mean 7.44 vs 7.41 occurrences,
  median 7 both; unique forms 9.40 vs 9.36), with sin3-p2-basic never shorter and 3,037 occurrences
  (3.1 %) needing 1-2 extra keys. Key-count normalisation (25/50/75 %) and absolute 2/4/6-key rows
  are therefore comparable and both are reported above.
- **Completion accuracy:** M1 word context is the strongest partial-typing signal in both layouts;
  at 50 % progress sin3-p2-basic leads dubeolsik by ~0.7-1.0 pp for frequency/M1/char n-gram, and at
  whole word both reach 89.11 % with an exact-word/distance-0 ranker. The sin3-p2-basic M5
  transformer beats the dubeolsik M5 GRU at whole word (89.11 vs 85.63) and is much weaker at 2-4
  keys (4.21 vs 6.80 at 2 keys, 22.00 vs 25.10 at 4) partly because it has no context-conditioned
  first-key table; M5 is not the best method at partial prefixes in either layout.
- **Candidate fanout/typo:** sin3-p2-basic has slightly smaller unweighted/weighted ≤1 fanout
  (1.89/1.28 vs 1.93/1.35 on substitutions; 3.04/1.94 vs 3.29/2.01 on correct words) and slightly
  fewer language-model-independent false suggestions under the weighted guard (7.22 vs 7.33 %), while its
  vowel-less omission shape is less frequent (46.05 % of vowel deletions vs 65.98 % dubeolsik);
  omission correction rates are within ~0.4 pp across layouts. M3 is the best omission reranker;
  the combined-signal D ranker is the best substitution ranker; both require a distance-0 guard to
  avoid the 55-60 % correct-word false-suggestion collapse.
- **Cost:** sin3-p2-basic has a smaller n-gram table (31³ vs 35³; 119 KB vs 172 KB) and slightly
  larger key bytes (0.3 %), similar D1/D3 state, 101 MiB Python tracemalloc peak in both, slightly
  slower Python M5 at the empty prefix (42.27 vs 86.91 ms, both full-lexicon scans; the dubeolsik
  GRU path applies its context first-key table per word), and a slightly larger ≤2 C index (13.40M
  vs 13.29M entries, 428.7 vs 425.4 MB).
  C completion latency is within ~10 % between layouts at every prefix.
- **Evidence grades:** all measured figures above are `engine-measured` on this PC from the named
  artefacts; the transformer checkpoint was trained earlier on the paired Linux GPU host (its
  training time is `engine-measured` there and reused here, not retrained); device/phone latency and
  memory are `unverifiable-here`; prior art remains `readable-prior-art` with no new literature
  search. Limits: public held-out documents, encyclopedic/news/command-help prose, not the person,
  not colloquial typed Korean, not live suggestions; the transformer M5 is word-only (no sentence
  context); combined completion uses a stated candidate union; no two-edit typo shapes this round.
- **Open (no verdict):** show/select policy and confidence threshold (#308); #428 suggestion/outcome
  record and personal-data holdout; device latency/memory; a context-conditioned transformer M5
  and a sin3-p2-basic small GRU for a like-for-like neural comparison; M4/M1/combined C kernels;
  English completion; pruning/top-N lexicon bounds; whether to keep two layouts' key-level models
  or share word-level state. No engine/frontend/ABI/layout-data/golden file changed; no ctest added.

## R4-7. Artefacts and reproduction

Artefacts are outside the repository, public data only, never personal text:
`C:/Users/pc/hunmin-measurements/456-candidate-model-round4-2026-12-20/` holds `meta.json`
(provenance, layout hashes for both `sin3-p2-basic.json` and `dubeolsik.json`, split identity,
exclusions, evidence grades), the scripts (`r4_common.py`, `01_build_lists.py`,
`02_score_transformer.py`, `03_completion.py`, `04_typo.py`, `04b_combined_completion.py`,
`05_export.py`, `r4_kernel.c`, `06_cost.py`, `07_summary.py`, `08_make_meta.py`), the result JSONs
(`heldout-words-sin3-p2-basic.meta.json`, `completion-round4-*.json`, `mru-round4-*.json`,
`typo-round4-*.json`, `combined-weights-*.json`, `combined-completion-round4-*.json`,
`typo-c-round4-*.json`, `cost-round4-*.json`, `cost-c-completion-*.json`,
`latency-c-typo-*.json`, `model-sizes-round4-*.json`), `summary-tables.md`, the sin3-p2-basic
held-out list, and the packed binaries/query files. **Reproduce** by running the scripts in the
order listed in `meta.json`; the slot table is built by `tools/jamo-keytable.py --layout
sin3-p2-basic --table-out …`, and `r4_kernel.c` is compiled with `llvm-mingw gcc -O2 r4_kernel.c -o
r4_kernel.exe -lm`. The only repository change in this round is this section, the KP27 row status
in `docs/REQ-MAP.md`, and the stale round-1-2 wording in `docs/PLAN-0.5.md` row P05-AC-GATE
(now measurement rounds 1-4). Verification of this documentation change: `python3
tools/docs-lint.py` and `python3 tools/req-map-check.py` both exit 0.

# Prior art — reported typing errors by surface and layout (retrieved 2026-12-20)

Status: metadata/abstract survey, grade **`readable-prior-art`** (no full text read; every
entry says what was read). Retrieved from OpenAlex, Crossref and arXiv on 2026-12-20 with
English and Korean queries by the main agent. Touch-geometry models are surveyed in
`docs/TOUCH-GEOMETRY.md` §5 (dual Gaussian, Bayesian touch, perceived input point, tap
models, capacitive heatmaps) and are not repeated here. This section exists because the
Round-1 typo model assumed only adjacent-key substitution and one-key omission; the
literature reports more error classes, and different ones for the two surfaces.

## Physical keyboard

| report | what it reports (from title/abstract) | identifier | read |
|---|---|---|---|
| D. E. Rumelhart, D. A. Norman 1982, *Simulating a skilled typist: a study of skilled cognitive-motor performance*, Cognitive Science 6(1) | schema-based model of hand/finger control; activation-inhibition among schemata sets the temporal order of keystrokes; doubling errors come from a weak binding in the schema that signals doubling; reproduces major typing phenomena | DOI `10.1207/s15516709cog0601_1` | abstract |
| J. T. Grudin 1983, *Error Patterns in Novice and Skilled Transcription Typing*, in Cognitive Aspects of Skilled Typewriting | error patterns compared between novice and skilled transcription typists | DOI `10.1007/978-1-4612-5470-6_6` | metadata |
| D. R. Gentner, J. T. Grudin et al. 1982, *Studies of Typing from the LNR Typing Research Group* | Chapter 1 is a glossary and a classification of typing errors intended as a standard nomenclature | DTIC report (no DOI) | abstract |
| T. A. Salthouse 1986, *Perceptual, cognitive, and motoric aspects of transcription typing*, Psychological Bulletin 99(3) | reviews 29 empirical phenomena; names "the existence of four major categories of errors" and differences with skill | DOI `10.1037/0033-2909.99.3.303` | abstract |
| J. Clawson, K. Lyons 2008, *Automatic Whiteout++: correcting mini-QWERTY typing errors using keypress timing*, CHI '08 | targets "off-by-one" errors, accidentally pressing a key **adjacent** to the intended one; uses **keypress timing**; corrects up to 32.37 % of errors; dictionary-free; generalises across users, keyboard model, expertise and visibility; corrects mid-word | DOI `10.1145/1357054.1357147` | abstract |
| J. Li, K. Ouazzane et al. 2011, *Patterns identification for hitting adjacent key errors correction using neural network models* | people with motor disability mis-stroke keys; layout, **key distance and time gap** affect performance; time-gap and distance/angle/time-gap models for adjacent-key errors; about 70 % of tests above a basic correction rate; trend across users unstable | DOI `10.5220/0003413700050012` | abstract |
| K. M. Snyder, Y. Ash et al. 2013, *What skilled typists don't know about the QWERTY keyboard*, Attention, Perception & Psychophysics | even skilled typists' explicit knowledge of key positions is limited | DOI `10.3758/s13414-013-0548-4` | metadata |
| J. P. P. Jokinen, S. Sarcar et al. 2017, *Modelling Learning of New Keyboard Layouts*, CHI '17 | model of learning to locate keys: initially visual short-term memory search, then transition to recall-based search; predicts search times and visual search patterns for completely and partially new layouts | DOI `10.1145/3025453.3025580` | abstract |
| X. Jiang, J. P. P. Jokinen et al. 2021, *Learning to type with mobile keyboards: findings with a randomized keyboard*, Computers in Human Behavior | controlled experiment Qwerty vs randomized keyboard on a smartphone; strategies (speed-accuracy trade-off, gaze deployment) depend on accumulated typing experience; improvement comes from visual attention and eye-hand coordination as well as motor learning | DOI `10.1016/j.chb.2021.106992` | abstract |
| A. M. Feit, D. Weir, A. Oulasvirta 2016, *How We Type: Movement Strategies and Performance in Everyday Typing*, CHI '16 | most present-day typists are untrained and self-taught with diverse strategies; self-taught typists can match touch typists; unambiguous key-to-finger mapping is one of three performance predictors | DOI `10.1145/2858036.2858233` | abstract |
| A. M. Anderson et al. 2009, *Analysis of Alternative Keyboards Using Learning Curves*, Human Factors 51(5) | learning curves for alternative keyboards (chord, contoured split, Dvorak, split fixed angle) and their physical, cognitive and perceptual demands | DOI `10.1177/0018720808329844` | abstract |

The four error categories the typing literature names are the edit shapes familiar from
correct spelling (substitution, omission, insertion, transposition); the touchscreen
simulator below (Typoist) generates exactly those four from slips, lapses and mistakes.

## Touchscreen (general, not Korean-specific)

| report | what it reports (from title/abstract) | identifier | read |
|---|---|---|---|
| D. Shi, Y. Zhu et al. 2025, *Simulating Errors in Touchscreen Typing*, CHI '25 | prior typing models cover only motor slips; extends modelling to cognitive mechanisms behind **slips (inaccurate execution), lapses (forgetting), mistakes (incorrect knowledge)**; simulates eye and finger movement generating **insertion, omission, substitution and transposition** errors | DOI `10.1145/3706598.3713153` | abstract |
| D. Shi, Y. Zhu et al. 2024, *CRTypist: Simulating Touchscreen Typing Behavior via Computational Rationality*, CHI '24 | supervisory-control model of visual attention and motor system over a working-memory representation; works from pixels; aligns with human data | DOI `10.1145/3613904.3642918` | abstract |
| K. D. Vertanen, H. Memmi et al. 2015, *VelociTap: Investigating Fast Mobile Text Entry using Sentence-Based Decoding of Touchscreen Keyboard Input*, CHI '15 | sentence-based touchscreen decoder; word delimiter by space, right swipe, or omission; lower error rate than Google's keyboard at same rate; space key most accurate | DOI `10.1145/2702123.2702135` | abstract |
| T. Y. Ouyang, D. Rybach, F. Beaufays, M. Riley 2017, *Mobile Keyboard Input Decoding with Finite-State Transducers* | one FST decoder under strict memory/latency constraints covers literal decoding, autocorrections, word completions and next-word predictions, and post-corrections | arXiv `1704.03987` | abstract |
| S. Ghosh, P. O. Kristensson 2017, *Neural Networks for Text Correction and Completion in Keyboard Decoding* | seq2seq attention for automatic correction and completion under device memory/processor constraints | arXiv `1709.06429` | abstract |
| J. Edelmann, P. Mock et al. 2012, *Towards the Keyboard of Oz: learning individual soft-keyboard models from raw optical sensor data* | touchscreen lacks haptic feedback and is more error-prone; learns **individual** keystroke distributions and a classifier on optical touch-sensor images | DOI `10.1145/2396636.2396662` | abstract |
| T. Chen, Y. Yeşilada 2009, *What input errors do you experience? Typing and pointing errors of mobile Web users*, IJHCS 67(10) | user-experienced typing and pointing errors of mobile web users | DOI `10.1016/j.ijhcs.2009.10.003` | metadata |

## Korean keyboard and touch studies

| report | what it reports (from title/abstract) | identifier | read |
|---|---|---|---|
| 김성민, 김나현, 변웅섭, 최준환 2011, *스마트폰에서 오타율을 줄이기 위한 소프트 키보드 어플리케이션*, 한국정보과학회 학술발표논문집 | 4–5 inch displays and small buttons cause high typo rate; collects the user's input pattern, predicts each button's input probability, dynamically changes button areas; Android Korean soft keyboard; usability evaluation | no DOI (OpenAlex) | abstract |
| 정의태, 연명흠 2012, *한 손 이용 상황에서의 한글 문자 입력 인터페이스 비교*, Journal of Korea Design Forum | compares five Korean virtual keypads (QWERTY, 가나다순, 천지인, 나랏글, 스카이) in one-handed use; measures input speed and **typo frequency** by age, sex, background | no DOI (OpenAlex) | abstract |
| 도성화 2008, *지체부자유아의 한글 자판 입력 특성*, 특수교육 저널: 이론과 실천 | Korean keyboard input of children with physical disabilities; analyses **error characteristics by 받침 position** in 2–3 syllable words and input speed | no DOI (OpenAlex) | abstract |
| Kim Sun Kuk 2009, *한글 세벌식 자판의 세 가지 유형과 남북 통합 설계* | three types of Korean Sebeolsik layouts and a unified design | no DOI (OpenAlex) | metadata |
| 최철, 박세진 2000, *인간공학적 세벌식 키보드의 설계* | human-factors design of a Sebeolsik keyboard | no DOI (OpenAlex) | metadata |
| 강승식, 한광수 2005, *Hangul Input Method for Small Electronic Networking Devices*, Journal of Korea Multimedia Society | Hangul input method for small devices | no DOI (OpenAlex) | metadata |
| S. Kim, J.-J. Kim 2024, *Optimization for 2-set Korean Keyboard Layout Based on Genetic Algorithm Considering Finger Fatigue* | optimises the two-set Korean layout for finger fatigue | DOI `10.5762/kais.2024.25.6.222` | metadata |
| I. Ilinkin, S.-H. Kim 2010, *Evaluation of text entry methods for Korean mobile phones, a user study*, CHI EA '10 | user study comparing Korean mobile text entry methods | DOI `10.1145/1753326.1753633` | metadata |

## Learning, key-location recall and minority layouts

- **Forgetting a key's location is a recall/familiarity failure, not a motor slip.**
  Jokinen et al. 2017 model learning a new or partially new layout as a shift from
  visual search (looking at the keyboard) to recall-based search; Jiang et al. 2021 show
  mobile keyboard performance with a randomized layout improves with accumulated typing
  experience through visual attention and eye-hand coordination; Snyder et al. 2013
  report that even skilled typists' explicit knowledge of key positions is limited; Feit
  et al. 2016 show most typists are self-taught with diverse strategies and that an
  unambiguous key-to-finger mapping is a performance predictor. This is the mechanism
  the maintainer named: a frequently used key is remembered, a rarely used one — a
  compound final (겹받침) or rare jamo in 세벌식 P2 — is forgotten.
- **Korean 세벌식 is a non-standard minority layout, like Colemak or Dvorak.** Searches
  found no study of error rates specific to Sebeolsik P2 (and no typing-error study
  specific to Colemak in the retrieved set). That absence is expected for a minority
  layout and is not evidence that the problem is unimportant; the nearest prior art is
  the general alternative-layout learning literature above (and Dvorak in Anderson et
  al. 2009). The maintainer's note: "세벌식은 표준이 아니라서 마이너해. Colmak과 비슷."
- The same applies to simultaneous-key (rollover/order-swap) errors: the general
  physical-keyboard literature reports keypress timing, double presses and transposition
  (Rumelhart & Norman 1982; Clawson & Lyons 2008; Li & Ouazzane 2011), not a
  Sebeolsik-specific rate. This section records the maintainer's reported cause as
  forgetting the location of a rarely used compound-final key, not a same-consonant
  initial/final key confusion.

## Findings

- **Physical keyboards report several error classes and their mechanisms**:
  substitution, omission, insertion, transposition (Salthouse 1986; Typoist 2025);
  adjacent-key ("off-by-one") errors and **keypress timing** (Clawson & Lyons 2008; Li &
  Ouazzane 2011); doubling errors from schema binding (Rumelhart & Norman 1982).
- **Touchscreen keyboards report different causes**: small keys on a dense screen make
  the **surrounding button** the frequent wrong input (Ong & Kang 2018; 김성민 et al.
  2011); touch position has spread and the tap distribution is individual and partly
  visible in raw sensor data (Edelmann et al. 2012; `docs/TOUCH-GEOMETRY.md` §5);
  errors are classified into motor slips, lapses and mistakes (Typoist 2025). The
  Korean touch-keyboard study predicts a per-button input probability and **changes the
  button areas** (김성민 et al. 2011); one-handed Korean keypad comparison measures typo
  frequency per layout (정의태, 연명흠 2012); 받침 position affects Korean keyboard
  errors in children with physical disability (도성화 2008).
- **Decoders combine one error model with one language model**: VelociTap, the FST
  decoder and the seq2seq corrector all cover correction and completion in one decoder
  under device memory/latency limits (Vertanen et al. 2015; Ouyang et al. 2017; Ghosh &
  Kristensson 2017).
- **No readable prior art was found on rare-key recall errors in Korean layouts**:
  forgetting the location of a rarely used compound final (겹받침) or rare jamo in
  세벌식 P2, or a Sebeolsik-specific rollover rate. The general learning/recall and
  timing literature above supplies the mechanism, not a measured rate for this layout.
  The rate must be measured from the person's own log (counts only, this PC) or stated
  as an assumption and tested for sensitivity.
- **What follows for this candidate model (no verdict)**: the error model
  `P(typed keys | intended word, surface, layout)` needs a class per cause: physical
  adjacency with timing, transposition/rollover, **rare-key location recall** (probability
  falling with the key's usage frequency and rising with time since that key was last
  used), omission/insertion, doubling; touchscreen: keycap-relative touch spread →
  neighbour probability, dropped press outside the keycap, gesture misfire, insertion/
  deletion. Evaluation typo synthesis should generate each reported class, including
  rare-key substitutions drawn from the layout's own frequency distribution, and the
  class weights should come from measured logs where available. The decoder architecture
  (one error model + one language model covering completion and correction) is the one
  the prior art uses.

# Round 5 — error causes by surface and layout: key replay, word-start cascade, rare-key recall (2026-12-20)

Status: **fifth measurement round for #456, findings only, no verdict and no implementation.**
Premise from the maintainer: the typo model must differ by surface and layout, and word-start
errors are much harder. Public held-out documents and public training sentences only; no maintainer
log, mail or personal text was read. All figures are `engine-measured` on this PC from the artefacts
in §R5-7 unless a row names prior art (`readable-prior-art`, already recorded in the prior-art
section above); device latency/memory stay `unverifiable-here`. The split is the same round-6
holdout (seed 451, proportion 0.2: 9,180 sentences, 97,994 occurrences, 32,031 unique forms).

## R5-1. Error classes, generation assumptions and sample sizes (A)

Deterministic sampling: forms ordered by `sha256('5:<layout>:<word>')` hex ascending. Base
classes use the first 1,500 forms (one instance per form); rare-key uses a dedicated first 800
forms containing a rare key; the position set uses the first 400 forms with ≥3 syllables (six
positions each); correctly typed words use the first 1,000 forms; named dubeolsik shapes use
**all** held-out forms containing plain `q` (ㅂ, 7,613 forms) or plain `b` (ㅠ, 1,132 forms).
One-edit search is evaluated on all instances; the ≤2 edit search is evaluated on a deterministic
subset (first 10 per class, 30 for transposition) with the C kernel.

| class | generation assumption | sin3-p2-basic N | dubeolsik N |
|---|---|---:|---:|
| neighbour substitution | sin3: physical QWERTY key-centre neighbours (round-1/2 coordinates extended to `;`, `'`, `/`). dubeolsik: on-screen keycap grid from the KP13 mockup and `KeypadModel.textRows/keyWeight` — row0 digits `1..0` 10 equal keys, row1 `q..p` 10, row2 `a..l` 9, row3 shift(1.4)`z..m`backspace(1.4), row4 lang/sym/`,`/space(4)/`.`/enter; horizontal = immediate key, vertical = adjacent row overlapping ≥25 % of the narrower keycap; digits and space are included. Shift kept only between letter keys, dropped for digit/space/punctuation targets. Two-finger/offset touch is simplified to grid adjacency; gesture misfire is out of scope. | 1,500 | 1,500 |
| transposition | swap two adjacent key presses at a deterministic position (words with ≥2 keys) | 1,500 | 1,500 |
| rare-key recall — primary | rare keys = lowest ceil(0.25·|alphabet|) keys by training-split key frequency (sin3-p2-basic: `' ; h o p q x z`, 8 keys; dubeolsik: 9 keys including rare shifted tense keys plus `b i z`). Pick a rare occurrence in the word; replace by a key drawn frequency-weighted over the other layout keys (training-split counts). Time since last use is not modelled separately. | 800 | 800 |
| rare-key recall — uniform sensitivity | same rare occurrence; replacement uniform over the other layout keys | 800 | 800 |
| omission | delete one key at a deterministic position (vowel/consonant by layout role; vowel-less shape counted as round 4) | 1,500 | 1,500 |
| doubling | repeat one key at a deterministic position | 1,500 | 1,500 |
| named ㅂ→1 | dubeolsik plain `q` (ㅂ) → `1`, digit left inside the syllable/word, on every held-out form containing `q` | n/a | 7,613 |
| named ㅠ→space | dubeolsik plain `b` (ㅠ) → space, a word boundary inside the word, on every held-out form containing `b` | n/a | 1,132 |
| position set | surface neighbour substitution at first/middle/last key and first key of first/middle/last syllable | 2,400 | 2,400 |
| correctly typed | canonical key sequence unchanged | 1,000 | 1,000 |

The named shapes are dubeolsik on-screen shapes; sin3-p2-basic has no KP13 on-screen
keypad geometry (its punctuation keys fall outside the picture's cells).

## R5-2. Key-sequence replay vs output-jamo edit baseline (B)

**Replay freedom verified** before use: the in-process libhunmin replay (`ReplayEngine` via
ctypes) replays every lexicon key sequence (214,493) and every held-out form (32,031) back to
its NFD form on both layouts — 0 mismatches — and 500 deterministic edited Hangul-only sequences
per layout match `hunmin-sim --batch` (0 mismatches). Unmapped keys follow the frontend
boundary-and-pass rule (space: flush composing word then insert space; dubeolsik digit: flush then
insert literal digit). C kernel vs Python mirror: 30/30 query candidate-set matches on both
layouts. The **output-edit baseline** replays the typed sequence, takes the rendered NFD jamo
string, finds lexicon words within jamo Levenshtein ≤1, and ranks by distance then frequency. The
existing **D0/WW** baselines compare the typed key string to lexicon canonical key sequences
(rounds 1-2). **Replay search** applies key edits to the typed sequence, replays each edited
sequence through libhunmin, keeps rendered output that is a lexicon word, and ranks with the
known signals (frequency, MRU K=500 from the public held-out stream, physical weighted cost with
distance-0 guard, M1 word context, D_combined from round 4).

**(a) sin3-p2-basic** — avg candidates per query D0 / WW / OutputEdit / Replay; sequences
replayed per query; top-1 / top-3 %.

| class | cand D0/WW/Out/RP | seq | D0 | WW | OutputEdit | Replay weighted_guard | Replay M1_guard | Replay D_guard | Replay D |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| neighbour sub | 2.02/1.35/1.98/2.04 | 573 | 57.47 / 67.80 | 61.80 / 68.27 | 48.87 / 58.53 | 61.73 / 68.27 | 58.33 / 68.07 | 63.20 / 69.33 | 64.73 / 69.80 |
| transposition | 0.14/0.09/0.10/0.17 | 573 | 0.47 / 0.47 | 0.47 / 0.47 | 0.47 / 0.47 | 0.87 / 0.87 | 0.87 / 0.87 | 0.87 / 0.87 | 0.53 / 0.87 |
| rare-key primary | 1.52/0.42/1.03/1.54 | 606 | 59.25 / 66.50 | 6.62 / 7.50 | 27.88 / 31.87 | 53.12 / 62.50 | 59.62 / 66.62 | 54.25 / 63.00 | 54.62 / 63.00 |
| rare-key uniform | 1.46/0.40/0.96/1.47 | 606 | 60.75 / 66.62 | 9.75 / 10.62 | 31.25 / 34.75 | 54.00 / 63.75 | 61.38 / 66.75 | 54.62 / 64.00 | 54.87 / 64.00 |
| omission | 2.57/1.76/1.58/2.63 | 515 | 48.07 / 64.13 | 48.47 / 65.00 | 11.47 / 15.27 | 47.87 / 64.87 | 49.73 / 64.40 | 53.07 / 66.73 | 54.07 / 67.00 |
| doubling | 0.84/0.76/0.71/0.84 | 631 | 68.87 / 70.20 | 69.20 / 70.20 | 48.53 / 50.40 | 69.07 / 70.20 | 69.07 / 70.20 | 69.80 / 70.40 | 69.87 / 70.40 |

**(b) dubeolsik**

| class | cand D0/WW/Out/RP | seq | D0 | WW | OutputEdit | Replay weighted_guard | Replay M1_guard | Replay D_guard | Replay D |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| on-screen grid sub | 1.92/1.24/1.66/1.92 | 653 | 57.73 / 66.80 | 53.93 / 60.40 | 45.67 / 53.53 | 61.47 / 68.20 | 58.60 / 67.00 | 62.73 / 68.60 | 64.40 / 68.93 |
| transposition | 0.32/0.26/0.18/0.32 | 653 | 1.47 / 1.47 | 1.47 / 1.47 | 1.47 / 1.47 | 1.47 / 1.47 | 1.47 / 1.47 | 1.47 / 1.47 | 0.60 / 1.13 |
| rare-key primary | 1.67/0.57/1.01/1.67 | 670 | 51.62 / 58.63 | 9.12 / 10.25 | 23.38 / 27.38 | 45.38 / 55.50 | 52.50 / 59.00 | 47.38 / 56.62 | 47.88 / 57.00 |
| rare-key uniform | 1.54/0.50/0.92/1.54 | 670 | 52.50 / 59.50 | 7.00 / 7.50 | 24.38 / 28.62 | 47.38 / 57.12 | 53.12 / 60.00 | 48.88 / 58.75 | 49.12 / 58.88 |
| omission | 2.84/2.10/1.59/2.84 | 587 | 46.13 / 63.13 | 47.33 / 63.20 | 11.73 / 15.33 | 47.80 / 63.73 | 47.60 / 63.60 | 51.40 / 65.60 | 52.67 / 66.27 |
| doubling | 0.86/0.79/0.63/0.86 | 719 | 68.47 / 69.93 | 68.73 / 70.00 | 53.80 / 54.73 | 69.07 / 70.00 | 68.53 / 69.93 | 69.27 / 70.00 | 69.33 / 70.00 |

**≤2 key-edit subset** (N=30 transposition; N=10 other classes; avg candidates / top-1 / top-3):
sin3 transposition D0≤2 3.7 / 46.67 / 70.00 vs Replay≤2 weighted_guard 3.8 / 50.00 / 73.33
vs Replay≤2 D_guard 53.33 / 76.67; dubeolsik transposition D0≤2 18.2 / 43.33 / 56.67 vs
Replay≤2 weighted_guard 18.2 / 50.00 / 53.33 vs Replay≤2 D_guard 53.33 / 60.00. Other classes'
≤2 rows are in `eval-*.json`; transposition is the class that needs two edits (one edit moves
<1.5 % top-1).

**Findings (B).** One-edit key replay and the existing D0 key-string baseline produce almost the
same candidate sets (avg candidates 2.04 vs 2.02 sin3 physical, 1.92 vs 1.92 dubeolsik grid;
top-1 differs by <0.7 pp) because the canonical lexicon key sequence is itself a valid replay
sequence. The rendered-output-jamo edit baseline is much weaker on cascading/structural errors
(physical sub 48.87 vs 57.47/61.73; omission 11.47 vs 48.07; transposition 0.47), and it misses
rare-key recalls because replacing a rare key can change the rendered jamo sequence in more than
one edit. The **D combined ranker is best on adjacency, omission and doubling** (64.73/54.07/69.87
sin3; 64.40/52.67/69.33 dubeolsik), but the round-4 weighted-cost signal **hurts rare-key recall**
(WW only 6.62 sin3 / 9.12 dubeolsik because it substitutes only physical neighbours; Replay
weighted_guard 53.12/45.38 vs D0 59.25/51.62) because a forgotten rare key need not be physically
adjacent; frequency/M1 are better for that class. M1 helps omission and rare-key modestly; MRU
gives almost no typo-correction gain over frequency (and slightly lowers guarded top-1 because
recent words are not more likely to be the intended correction here).

## R5-3. Cascade and position (C)

**Surface-neighbour position set** (same 400 words, first/middle/last key and first/middle/last
syllable; layout-key replacement only, excluding dubeolsik digit/space boundary positions).
Cascade is the replay-rendered text vs intended rendering: NFD jamo Levenshtein distance, jamo
length difference, syllable token count difference.

| layout | position | N | mean jamo dist | median | p90 | % dist>1 | mean jamo len diff | % syll token count changed |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| sin3-p2-basic | key first | 400 | 1.095 | 1 | 1 | 6.50 | 0.02 | 6.50 |
| sin3-p2-basic | key middle | 400 | 1.180 | 1 | 2 | 11.00 | 0.07 | 9.00 |
| sin3-p2-basic | key last | 400 | 1.137 | 1 | 2 | 13.75 | 0.12 | 1.50 |
| sin3-p2-basic | syllable first | 400 | 1.075 | 1 | 1 | 5.75 | 0.02 | 5.75 |
| sin3-p2-basic | syllable middle | 400 | 1.093 | 1 | 1 | 6.75 | 0.02 | 4.75 |
| sin3-p2-basic | syllable last | 400 | 1.130 | 1 | 1 | 9.00 | 0.00 | 5.00 |
| dubeolsik | key first | 334 | 1.111 | 1 | 1 | 6.89 | −0.00 | 6.89 |
| dubeolsik | key middle | 358 | 1.128 | 1 | 1 | 8.10 | 0.03 | 6.98 |
| dubeolsik | key last | 382 | 1.113 | 1 | 2 | 11.26 | 0.08 | 9.95 |
| dubeolsik | syllable first | 337 | 1.083 | 1 | 1 | 5.34 | 0.00 | 5.34 |
| dubeolsik | syllable middle | 353 | 1.193 | 1 | 1 | 9.07 | −0.03 | 7.37 |
| dubeolsik | syllable last | 372 | 1.046 | 1 | 1 | 2.42 | −0.00 | 2.42 |

**Cross-slot state-change probe** (replace with a key of a different slot role at the same
positions, both layouts, 400 words): sin3-p2-basic key first/second/third mean jamo distance
2.34 / 2.28 / 1.64, % dist>1 = 84.5 / 81.5 / 63.8; dubeolsik 2.54 / 2.38 / 1.59,
% dist>1 = 100 / 80.2 / 58.5. Early/middle positions therefore damage more rendered jamo than the
last key in **both** layouts when the replacement changes the slot role; this probe does not show
sin3-p2-basic alone cascading (dubeolsik syllable composition also changes segmentation on
cross-slot input).

**Correction by first-error position (surface neighbour set)** — top-1 / top-3 % (false suggestion
among typo suggestions %); candidate fanout D0/Replay.

| layout | position | cand D0/RP | D0 | Replay weighted_guard | Replay MRU_guard | Replay M1_guard | Replay D_guard | Replay D |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| sin3 | key first | 1.10 / 1.10 | 64.25 / 70.50 (13.47) | 66.25 / 70.75 (10.77) | 64.00 / 70.25 (13.80) | 65.00 / 70.50 (12.46) | 67.25 / 71.00 (9.43) | 68.00 / 71.00 (8.42) |
| sin3 | key middle | 0.98 / 0.98 | 65.50 / 70.75 (9.97) | 68.00 / 71.00 (6.53) | 65.50 / 70.75 (9.97) | 66.25 / 70.75 (8.93) | 68.50 / 71.25 (5.84) | 69.25 / 71.25 (4.81) |
| sin3 | key last | 1.12 / 1.19 | 58.00 / 70.50 (20.55) | 61.00 / 71.25 (17.01) | 56.25 / 70.25 (23.47) | 57.25 / 70.25 (22.11) | 61.75 / 71.25 (15.99) | 66.25 / 71.25 (9.86) |
| sin3 | syllable first | 1.09 / 1.09 | 64.50 / 70.75 (12.84) | 67.25 / 70.75 (9.12) | 64.50 / 70.75 (12.84) | 65.00 / 70.75 (12.16) | 68.00 / 71.00 (8.11) | 68.75 / 71.00 (7.09) |
| sin3 | syllable middle | 0.98 / 0.98 | 64.50 / 70.75 (11.03) | 67.75 / 71.25 (6.55) | 64.50 / 70.75 (11.03) | 65.00 / 70.75 (10.34) | 69.00 / 71.00 (4.83) | 69.75 / 71.00 (3.79) |
| sin3 | syllable last | 0.99 / 0.99 | 63.75 / 71.25 (12.67) | 64.75 / 71.25 (11.30) | 63.75 / 71.25 (12.67) | 64.25 / 71.25 (11.99) | 65.75 / 71.25 (9.93) | 67.00 / 71.25 (8.22) |
| db | key first | 0.94 / 0.94 | 60.25 / 64.75 (9.40) | 62.00 / 65.00 (6.77) | 60.25 / 64.75 (9.40) | 60.25 / 64.75 (9.40) | 62.00 / 65.00 (6.77) | 62.75 / 65.00 (5.64) |
| db | key middle | 0.85 / 0.86 | 60.75 / 65.00 (8.65) | 62.50 / 65.00 (6.02) | 60.75 / 65.00 (8.65) | 61.00 / 65.00 (8.27) | 62.75 / 65.00 (5.64) | 62.75 / 65.00 (5.64) |
| db | key last | 1.09 / 1.09 | 52.75 / 64.75 (25.18) | 59.50 / 65.00 (15.60) | 52.00 / 64.75 (26.24) | 52.75 / 64.75 (25.18) | 58.50 / 65.00 (17.02) | 60.50 / 65.00 (14.18) |
| db | syllable first | 0.95 / 0.95 | 59.50 / 64.75 (10.53) | 61.75 / 65.00 (7.49) | 59.50 / 64.75 (10.86) | 59.75 / 64.75 (10.49) | 61.75 / 65.00 (7.49) | 63.25 / 65.00 (5.24) |
| db | syllable middle | 0.88 / 0.88 | 59.75 / 64.75 (12.13) | 63.00 / 65.00 (7.35) | 59.75 / 64.75 (12.13) | 60.50 / 64.75 (11.03) | 63.00 / 65.00 (7.35) | 64.00 / 65.00 (5.88) |
| db | syllable last | 0.92 / 0.92 | 60.00 / 65.00 (13.04) | 62.25 / 65.00 (9.78) | 60.00 / 65.00 (13.04) | 60.25 / 64.75 (12.68) | 62.75 / 65.00 (9.06) | 63.00 / 65.00 (8.70) |

**Findings (C).** On the surface-neighbour position set the **late-key position is the hardest**
(lowest top-1 for every method on both layouts, e.g. sin3 D0 58.00 vs 64.25 first / 65.50 middle;
dubeolsik 52.75 vs 60.25 / 60.75), while the **first key is not harder** than middle/late; the
maintainer's premise that word-start errors are much harder was **not reproduced by this synthetic
position set**. The cross-slot probe does show more rendered-jamo damage at first/middle than last
a key in both layouts, but it does not separate the layouts. Candidate fanout is slightly larger at
last key (1.19 vs 1.10 sin3; 1.09 vs 0.94 dubeolsik), and the D combined ranker gives its largest
gain over D0 at the last key (sin3 +8.25 pp, dubeolsik +7.75 pp) while weighted/M1 give smaller
gains. M1 gives ≤0.8 pp over frequency at these positions and MRU is equal or slightly lower;
D_combined is the strongest method at every position, with the distance-0 guard slightly reducing
top-1 but lowering false suggestions on correct words (see R5-4).

## R5-4. Ranking with guards, false suggestions and the named shapes (D)

**Correctly typed words (N=1,000; suggested % / top-1 all % / false suggestion among suggestions %):**

| method | sin3-p2-basic | dubeolsik |
|---|---:|---:|
| D0 baseline | 78.70 / 71.90 / 8.64 | 78.80 / 70.10 / 11.04 |
| WW baseline | 76.80 / 71.90 / 6.38 | 75.90 / 69.60 / 8.30 |
| OutputEdit baseline | 79.30 / 71.90 / 9.33 | 79.00 / 70.10 / 11.27 |
| Replay freq (unguarded) | 78.80 / 47.30 / 39.97 | 78.80 / 42.90 / 45.56 |
| Replay freq + distance0 guard | 78.80 / 71.90 / 8.76 | 78.80 / 70.10 / 11.04 |
| Replay MRU (unguarded) | 78.80 / 46.90 / 40.48 | 78.80 / 42.60 / 45.94 |
| Replay M1 (unguarded) | 78.80 / 49.40 / 37.31 | 78.80 / 45.50 / 42.26 |
| Replay M1 + guard | 78.80 / 71.90 / 8.76 | 78.80 / 70.10 / 11.04 |
| Replay D (unguarded) | 78.80 / 29.90 / 62.06 | 78.80 / 30.70 / 61.04 |
| Replay D + distance0 guard | 78.80 / 71.90 / 8.76 | 78.80 / 70.10 / 11.04 |
| Replay D + suppress when valid word | 6.90 / 0.00 / 100.00 | 8.70 / 0.00 / 100.00 |

Every unguarded LM/ranker over-suggestions on correctly typed words (37-62 % false among suggestions); the
distance-0 first guard restores the baseline false-suggestion level, and the suppress guard removes
in-lexicon suggestions (suggested 6.90/8.70 % on OOV forms only, where every remaining suggestion is wrong).

**Named shapes (dubeolsik; all forms containing the key):**

| shape | N | candidates D0/Replay | D0 top1/top3 | WW top1/top3 | OutputEdit top1/top3 | Replay weighted_guard | Replay M1_guard | Replay D_guard | Replay D suppress |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| ㅂ→1 (`q`→`1`) | 7,613 | 1.03 / 1.03 | 59.69 / 63.94 | 0.00 / 0.00 | 17.12 / 18.28 | 59.69 / 63.94 | 60.25 / 64.04 | 60.29 / 64.07 | 60.29 / 64.07 |
| ㅠ→space (`b`→space) | 1,132 | 1.06 / 1.06 | 57.07 / 62.63 | 0.00 / 0.00 | 0.00 / 0.00 | 57.07 / 62.63 | 57.33 / 62.72 | 57.69 / 62.90 | 57.69 / 62.90 |

**Findings (D).** ㅂ→1 puts a digit inside the syllable; D0 and key replay recover the intended
word whenever the intended word is in the lexicon and the edit can remove/replace the digit
(59.69/63.94), while the **weighted ≤1 baseline recovers 0 %** because its candidate enumeration
has no substitution edge from a typed non-layout symbol (digit/space) to a layout key (same for
ㅠ→space). The output-edit baseline recovers 17.12 % of ㅂ→1 and 0 % of ㅠ→space because the
boundary/digit and cascade changes are more than one jamo edit away. The suppress-when-valid guard
changes nothing for these shapes (typed digit/space sequence is not a valid lexicon word), and
D_guard is best by 0.6 pp over D0. Among signals for word-start errors, frequency/D0 and
weighted_guard are close, M1/MRU give <1 pp, and D_combined gives +1.8 to +3.0 pp over D0 at
key-first with the distance-0 guard (sin3 67.25 vs 64.25; db 62.00 vs 60.25; unguarded 68.00 and
62.75) with the lowest false-suggestion share; the rare-key class is the counterexample where weighted
cost hurts (R5-2).

## R5-5. Cost (E)

Python and C measurements on this PC; model/replay already loaded, no UI/key decoding. Memory:
the shared NFD jamo exact+deletion index used by the output-edit baseline builds in 9.0 s and
peaks at 419.5 MiB tracemalloc (394.2 MiB current); the replay search adds **0 bytes** of index
(lexicon + engine context only; native libhunmin context memory not separately measured), words
NFD binary 7,069,856 bytes, lexicon bin ~6.4 MB, C kernel executable 381,440 bytes.

| operation | Python median / p90 ms | C median / p90 ms (per-query class) |
|---|---:|---:|
| key-string D0 baseline (1-edit) | 0.140 / 0.207 (sin3), 0.201 / 0.294 (db) | 0.039-0.051 / 0.063-0.083 (all classes) |
| output-edit baseline (replay + jamo ≤1) | 0.042 / 0.096 (sin3), 0.047 / 0.080 (db) | not built in C |
| key replay ≤1 | 6.187 / 10.19 (sin3), 6.199 / 11.94 (db); n=60 | sin3 0.638-0.896 / 1.36-1.71, db 0.748-1.059 / 1.53-1.98 (main classes); named q 1.12 / 2.19, named b 1.11 / 2.49 |
| key replay ≤2 | 1,336 / 4,384 (sin3), 4,324 / 4,415 (db); n=2 | 360-592 / 740-1,113 (sin3 main); 461-794 / 714-1,137 (db main); 760-1,675 / 1,476-2,757 (db named) |
| key-string D0 ≤2 (C) | not measured | 9.2-14.8 / 14.8-24.3 (sin3 main); 11.5-15.2 / 15.3-47.5 (db main) |

**Fits during typing vs idle window (1-2 ms reference on this PC; device pending).** The C key-string
D0 baseline and the output-edit baseline are far under the budget (median ≤0.05 ms) but the
output-edit baseline has lower accuracy on cascading/boundary errors. C key replay ≤1 is at
median 0.64-1.06 ms for main classes (inside 1-2 ms) but p90 is 1.36-1.98 ms and named-shape/db
classes reach p90 2.19-2.49 ms, so its tail needs a top-N/beam bound or the idle window. Python
key replay ≤1 (6.2 ms median) is over budget and is not the target runtime; Python ≤2 (seconds)
and C ≤2 (hundreds of ms to seconds, plus 9-31 ms D0≤2) need the idle window/off-line action.
Device latency and phone memory remain `unverifiable-here` and `[device]` pending.

## R5-6. Evidence grades, limits and artefacts

- **Grades:** all figures above are `engine-measured` on this PC from the artefacts named in
  §R5-7 (public held-out documents only); prior-art facts are `readable-prior-art` from the
  prior-art section above (no new literature search this round); device/phone latency and memory
  are `unverifiable-here`. No engine/frontend/ABI/layout-data/golden code changed and no ctest was
  added; findings only, no verdict.
- **Limits:** error-class frequencies are synthetic generation assumptions, not measured
  personal rates; the on-screen model is keycap-grid adjacency, not per-key/finger touch spread
  or two-finger distributions; rare-key recall uses key-frequency quantile as a proxy and does
  not model time since last use separately; the position set uses one deterministic neighbour
  substitution per position on 400 words and the cross-slot probe is a synthetic state-change
  probe; ≤2 search was measured on a small subset; M3/M5 were not re-run; native engine memory
  was not separately measured. Public encyclopedic/news/command-help prose is not the person and
  not colloquial typed Korean.
- **Open:** class weights from personal logs (counts only, this PC) under the #428 record; on-
  screen per-key/finger offsets and touch spread (KP26/KP25 data); a rare-key signal that does not
  penalise far substitution; a position-aware or top-N-bounded replay search that meets the 1-2 ms
  tail on a phone; device latency/memory; a new ctest is not added (measurements external).

## R5-7. Artefacts and reproduction

Artefacts are outside the repository, public data only, never personal text:
`C:/Users/pc/hunmin-measurements/456-candidate-model-round5-2026-12-20/` holds `meta.json`
(provenance, split identity, both layout hashes, key-frequency/rare-key definitions, sampling,
generation assumptions and exclusions), scripts (`r5_common.py`, `00_verify_replay.py`,
`01_prepare.py`, `r5_replay_kernel.c`, `02_evaluate.py`, `02c_cascade_probe.py`, `03_summary.py`,
`04_make_meta.py`), results (`replay-freedom.json`, `key-frequencies-*.json`, `typos-*.json` /
`typos-*.meta.json`, `queries-*.tsv`, `candidates-*.tsv`, `timing-c-*.json`, `eval-*.json`,
`replay-verify-*.json`, `cascade-probe.json`, `summary-tables.md`, `summary-round5.json`) and the
packed NFD/alphabet/subcost inputs. **Reproduce** by the order in `meta.json`; the C kernel is
compiled with `llvm-mingw gcc -O2 r5_replay_kernel.c -I<repo>/libhunmin/include -L<repo>/build
-lhunmin -lm -o r5_replay_kernel.exe`. The only repository changes in this round are this section,
the KP27 status cell in `docs/REQ-MAP.md`, and the stale rounds-1–4 wording in `docs/PLAN-0.5.md`
row P05-AC-GATE (now rounds 1–5). Verification of this documentation change: `python3
tools/docs-lint.py` and `python3 tools/req-map-check.py` both exit 0.
