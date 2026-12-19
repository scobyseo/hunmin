# RANKER-DATA — base training data for the first ranker question

Issue #430. This document records the base training set built from the public
sources already on this PC, its licences, its counts, and the sources still
missing. It adds no behaviour, requirement, ABI or layout change; the ranker,
the offer surface and the learning loop are out of scope (#428, #339, #285,
#398).

The question this set answers is the first learning question only:

> **Is this word typed in Hangul or in another mode?**

Every example is one keystroke prefix (a decision point) of a public token,
replayed on the Hangul layout and labelled 0 (Hangul) or 1 (Latin). Korean
tokens come with their Hangul keys from the repository probe; Latin tokens come
with their physical keys from the US layout data and are replayed on the Hangul
layout. **Nobody types supplied text, and no hand-rolled key map exists in the
builder.**

## Build and selfcheck

```sh
python3 tools/build-ranker-base-data.py \
    --aihub-records   <aihub-records-corpus dir> \
    --kowiki-dump     <kowiki-dump dir> \
    --kfreq-dir       <national-institute-2003-freq dir> \
    --round2          <intent-ranking-round2 dir> \
    --out             <output dir outside the repository> \
    --layout sin3-p2-basic --latin-layout us-qwerty \
    --sim <build>/hunmin-sim --data libhunmin/data

python3 tools/build-ranker-base-data.py --selfcheck \
    --sim <build>/hunmin-sim --data libhunmin/data

# Optional document-level public train/evaluation split (issue #424):
python3 tools/build-ranker-base-data.py \
    --aihub-records <aihub-records-corpus dir> --kowiki-dump <kowiki-dump dir> \
    --kfreq-dir <national-institute-2003-freq dir> --round2 <round2 dir> \
    --out <split output dir> --layout sin3-p2-basic --latin-layout us-qwerty \
    --sim <build>/hunmin-sim --data libhunmin/data \
    --context-windows w1,w3,segment --two-channel-keys \
    --holdout-seed 451 --holdout-proportion default=0.2
```

`--holdout-proportion` takes a bare fraction or comma-separated
`source=fraction` entries; document-bearing sources and their document units
are recorded in the generated `meta.json` (Wikipedia pages, AI Hub sentence
documents, tldr pages, manual pages, documentation sections, source files,
dotfiles and Stack Exchange question items). Aggregate frequency lists have no
documents and feed training only. The split build writes `train/` and `eval/`
pair, token and task-label files, a shared `vocab.json`, `train-documents.tsv`
and `holdout-documents.tsv` with each document's sha256, and `leak-check.json`;
`meta.json` records the seed, per-source proportions, document-list hashes and
the leak-check result. `--holdout-proportion` empty keeps the single-set build
byte-identical to the pre-split builder. The selfcheck covers the split option
alongside the existing default, context and two-channel checks.

`--selfcheck` is registered in ctest as `ranker-base-data-selfcheck` (tier-G;
needs `hunmin-sim` and layout data, no corpus, no engine library). The tool
writes `meta.json`, `pairs.tsv`, `vocab.json` and `tokens.tsv` to `--out`; the
output directory is outside the repository. `meta.json` carries the full
inventory written by the tool (path, size, sha256, what it is, licence as
stated by the source, derivative policy, whether the token form list is a
substantial part), the method, exclusions, per-source counts and the gap list.

The builder reads only the four directories passed as arguments. **The
maintainer's own logs are not part of this base set and are not read by the
builder** (personal-data rule); there is no log path argument.

The builder also accepts an optional `--context-windows w1,w3,segment` that
attaches preceding-word context features to each pair from the sentence order
of the public sources; with the option absent (the default) none of the
context columns are written and the output is byte-identical to the round-3
build. The option, its per-word features, its counts and the round-4
measurement using it are recorded in `docs/INTENT-RANKING.md` R4.1.

The optional `--two-channel-keys` flag renders every example's physical key
prefix through both layouts: `char_ids` keeps the NFD Hangul-layout reading and
`latin_ids` carries the NFD Latin-layout (us-qwerty) reading of the same keys,
both indexed by the union vocabulary in `vocab.json`. It can be combined with
`--context-windows` (round 5 uses `w1,w3,segment`). With the flag absent the
default and context-only outputs remain byte-identical to the round-4 builds.
The two-channel pairs and their counts are recorded in `docs/INTENT-RANKING.md`
R5.1.

## Sources and licences

Every file under the four input roots is inventoried by the tool. The nine
round-2 fetched artefacts used for tokens are listed by slug; each round-2
`data/<slug>/meta.json` is the source of the licence quote and URL recorded in
the generated `meta.json`.

| source / files | what it holds | licence as stated by the source or notice | derivative may be committed | token form list is a substantial part? |
|---|---|---|---|---|
| AI Hub 624 / dataset 030: `624-ko.txt` (12,588,072 `form<TAB>count` rows projected from the web corpus), `624-en-mixed.txt`, `624-en.txt`, `624-ko.provenance.json`, raw `030.../TS1.zip`, `119...zip`, `006...zip`, `aihubshell` | Korean frequency list, mixed-English list, provenance, raw web/records/translation archives | **AI Hub data usage policy**: use and training permitted; redistribution/transfer requires approval and is otherwise prohibited (`docs/MODES-MEASUREMENT.md` §4; `624-ko.provenance.json`) | **aggregate counts only**; raw text, token forms and pairs stay outside | **yes** — the provenance records that a re-sorted or re-filtered table is still the dataset reshaped |
| Korean Wikipedia: `kowiki.xml`, `kowiki.xml.bz2`, `wiki_freq.txt`, `wiki_ko_clean.txt`, `wiki_en_mixed.txt`, `stripped.txt`, `stats.txt`, `sin3.txt` | MediaWiki XML dump and earlier-session derived frequency lists | **CC BY-SA 4.0** (and GFDL for some text), Wikimedia Terms of Use (`docs/MODES-MEASUREMENT.md` §4; round-2 `inventory.json`) | **aggregate counts only**; ShareAlike/bulk data stays outside | **yes** — derived text under ShareAlike stays outside |
| National Institute of Korean Language 2003 usage-frequency survey: `kfreq.zip` (8 EUC-KR frequency/alphabetical indexes for word, proper noun, ending and particle), `ranked.txt`, the six index `.txt` files | Korean form/count dictionary indexes | **KOGL Type 1 attribution (제1유형 출처표시)** as recorded in `docs/MODES-MEASUREMENT.md` §4. **No notice or readme is present inside `kfreq.zip`** (8 EUC-KR data files, empty zip comment; checked by the tool), so the archive itself states no additional terms | aggregate counts only in the repository; attribution required for any reuse | **yes** — the survey's frequency indexes are the work itself |
| round-2 `data/tldr/tldr-main.tar.gz` | tldr command pages: English pages (command kind) and `pages.ko` (Hangul) | **CC-BY 4.0** content; **MIT** `scripts/` (`LICENSE.md` quote in `data/tldr/meta.json`) | aggregate counts only; token list may be committed with attribution, kept outside by the repository bulk-data rule | no |
| round-2 `data/man_pages/man-pages-6.20.tar.xz` | Linux manual page synopses and page stems (command tokens only) | **mixed free/open-source per page** (`README.txt`; per-page licences not audited per token) | aggregate counts only; token list stays outside | yes (un-audited per-page terms) |
| round-2 `data/kowiki/kowiki-intros.jsonl` | 271 Korean Wikipedia article intros (Hangul tokens) | **CC BY-SA 4.0** and GFDL (Wikimedia Terms of Use quote in `data/kowiki/meta.json`) | aggregate counts only; stays outside | yes |
| round-2 `data/stackexchange/unix.stackexchange-questions.json`, `stackoverflow-questions.json` | 100 newest questions each, English prose words (dictionary/word kind) | **CC BY-SA 4.0** for post-2018-05-02 contributions (`data/stackexchange/meta.json`) | aggregate counts only; stays outside | yes |
| round-2 `data/python_docs/py-modindex.html` (plus `about.html`, `license.html`) | Python standard-library module index (identifier kind) | **PSF License Version 2**; examples/recipes additionally **0BSD** (`data/python_docs/meta.json`) | aggregate counts only; token list may be committed with notice, kept outside by repository rule | no |
| round-2 `data/rust_docs/std-all.html` | Rust standard-library item index (identifier kind) | **Apache-2.0 OR MIT** (`data/rust_docs/meta.json`) | aggregate counts only; token list may be committed with notice, kept outside by repository rule | no |
| round-2 `data/requests/requests-main.tar.gz` | Python HTTP library source, identifier tokens only | **Apache-2.0** (`data/requests/meta.json`) | aggregate counts only; token list may be committed with notice, kept outside by repository rule | no |
| round-2 `data/flask/flask-main.tar.gz` | Python framework source, identifier tokens only | **BSD-3-Clause** (`data/flask/meta.json`) | aggregate counts only; token list may be committed with notice, kept outside by repository rule | no |
| round-2 `data/dotfiles/dotfiles-main.tar.gz` | shell dotfiles/configuration examples, command/key tokens | **MIT** (`data/dotfiles/meta.json`) | aggregate counts only; token list may be committed with notice, kept outside by repository rule | no |
| round-2 `data/wikimedia_edits/kowiki-recentchanges-500.json` | 500 recent-change records (edit comments, sizes, timestamps) | **CC BY-SA 4.0** / GFDL | aggregate counts only; stays outside | yes — inventoried, **not used** as a training corpus (as in round 2) |
| round-2 provenance/study files: `inventory.json`, scripts, `meta.json` files, `training/*`, `checkpoints/*` | provenance, round-2 code and generated artefacts | provenance/study metadata; source licences recorded per fetched artefact | not training data sources; not committed | n/a |
| round-2 `pydeps/` and `__pycache__/` | Python dependencies / bytecode | outside the data inventory | not data inputs | n/a |

The 18 fetched round-2 files and the three delivered collections are read-only
inputs; nothing from them is copied into the repository, and no token form list
or raw sentence text is committed. The output `tokens.tsv` holds token forms
with counts and stays beside the external output.

## Measured set (2026-12-19, `sin3-p2-basic`; identical on Windows Python 3.13.14 and Linux Python 3.14.4)

Counts written by the tool to the external `meta.json` (`engine-measured`):

| quantity | value |
|---|---:|
| decision points (examples) | **200,556** |
| Hangul | **60,004** (8,236 tokens) |
| Latin — command (`tldr-en`, `man-pages`, `dotfiles`) | **52,786** (7,243 tokens) |
| Latin — identifier (`python-docs`, `rust-std`, `requests`, `flask`) | **51,992** (4,310 tokens) |
| Latin — dictionary word (`stackexchange-unix`, `stackexchange-so`) | **35,774** (5,110 tokens) |
| token forms used in pairs | **24,899** |
| vocabulary (NFD characters, plus pad/unk) | **133** |
| maximum sequence length | **33** characters |
| excluded duplicates across sources | 8,542 tokens |
| excluded empty prefixes | 344 |

Per-source contributions (decision points / tokens used; collected unique token
forms scanned are in `meta.json`): `aihub-ko` 6,746 / 953; `aihub-sentences`
7,799 / 953 (40 members of `030/TS1.zip`); `kowiki-clean` 6,720 / 953;
`kowiki-sentences` 7,245 / 953 (200 dump pages, 19,133 sentences); `kfreq-words`
5,676 / 953; `kfreq-propernouns` 7,078 / 953; `kfreq-particles` 625 / 133;
`kfreq-endings` 2,563 / 480; `kowiki-intros` 8,094 / 953; `tldr-ko` 7,458 / 952;
`tldr-en` 14,255 / 2,326; `man-pages` 16,956 / 2,483; `dotfiles` 21,703 / 2,434;
`python-docs` 2,027 / 285; `rust-std` 560 / 79; `requests` 22,501 / 1,805;
`flask` 26,942 / 2,141; `stackexchange-unix` 17,308 / 2,570;
`stackexchange-so` 18,644 / 2,540.

### Platform independence and missing inputs

A first paired run on Windows (Python 3.13.14) and Linux (Python 3.14.4)
differed by 2 examples (200,558 / 60,006 on Windows vs 200,556 / 60,004 on
Linux; the Latin classes were identical). The cause was not Python version,
line endings, Unicode normalisation, regex/split or the XML reader: the
`tools/build-modes-corpus.py` `strip_wiki()` path needs the optional
`mwparserfromhell` package, which was installed on the Windows host and absent
on the Linux host, so Linux fell through to the stdlib regex strip and counted
2,625 `kowiki-sentences` token counts differently (e.g. 1 vs 2, 4 vs 5) while
all other sources matched. Running the Windows build with `mwparserfromhell`
blocked reproduced the Linux numbers byte-for-byte (`tokens.tsv` and
`pairs.tsv` identical), and comparing 3.13 vs 3.14 on that same code path
produced byte-identical `pairs.tsv`, `tokens.tsv` and `vocab.json`.

The builder now always uses its self-contained deterministic wiki strip
(`strip_wiki_deterministic`, which still uses `tools/build-modes-corpus.py`'s
`read_pages` and `_strip_html`) and never takes the optional-parser branch. It
writes LF on every host. After the change both hosts report **200,556**
examples (Hangul **60,004**) and produce identical `pairs.tsv`, `tokens.tsv`
and `vocab.json` (same sha256 on both). The `mwparserfromhell` branch would have
produced 200,558 / 60,006; that 2-example difference is the recorded residual
between the two strippers, and the builder deliberately fixes one stripper so
the count does not depend on installed packages.

A missing data root or an expected source file (for example `kowiki.xml` when
the first Linux run had no dump) now fails the build loudly: the tool lists
every missing path and exits non-zero before writing any output, and a source
that runs but yields 0 tokens is also refused. The `--selfcheck` covers both a
missing source file and a missing data root and asserts that no output is
written.

Selection is deterministic: each source's tokens are ordered by descending
count then token; sources take turns round-robin within a class; a token is
deduplicated within its class; caps are target 60,000 decision points per
class, at most 12,000 tokens per class and 3,000 per source. Frequency lists
are streamed only over their first 8,000 rows (the files are
frequency-descending; the tool records `descending_verified_in_scan`).

## What the set answers and does not

It answers **word-level mode**: given a token typed in Hangul mode, does its
keystroke prefix look like a Hangul word or like a Latin word mistyped in
Hangul mode. It does **not** represent:

- **domain/register**: Korean sources are encyclopedic Wikipedia text, web-news
  sentences, and terse command help; none is colloquial chat or messenger text.
- **completion**: the set has token-prefix decision points only, no sentence
  context, next-word or completion labels.
- **typed-message distribution or the maintainer's personal vocabulary**: the
  maintainer's logs are not read and are not part of this base set.
- **real-proportion frequencies**: classes and sources are capped and
  round-robined, not weighted by real typing volume.
- **observed wrong-mode events**: Latin tokens are synthetic wrong-mode
  renderings of public tokens.
- **a held-out public validation split**: evaluation remains the maintainer's
  log test split on this machine only.
- **paths, flags and leading-slash forms**: the Latin token pattern
  `[A-Za-z][A-Za-z0-9_'-]{1,23}` excludes leading `/`, path forms and most
  punctuation, the same coverage gap recorded in `docs/INTENT-RANKING.md` R2.5.

## Missing sources and what the maintainer must do

| source | what it adds | what the maintainer must do |
|---|---|---|
| 국립국어원 모두 말뭉치 / 개방형 말뭉치 (National Institute of Korean Language corpus portal) | natural Korean sentences and colloquial text, the thin side of the population | sign in with membership, accept per-corpus terms, download to a folder on this PC and name the folder (the agent cannot create accounts or accept terms) |
| AI Hub typed-style corpora (chat, messenger-like text) | Korean as people actually type it, including shortened forms | log in, obtain use approval under the no-redistribution terms, place the files on this PC and name the folder |
| a typed-message corpus with a redistribution licence | typed Korean that can be shared and redistributed; none of the present collections provides one | name a source and its licence; none was found with a redistribution licence |
| a notice or licence record inside `kfreq.zip` | confirms the survey terms from the archive itself rather than only from the repository record | supply the archive's notice/source page, or confirm the KOGL Type 1 attribution record in `docs/MODES-MEASUREMENT.md` §4 |
| the maintainer's own shell and editor histories | command lines as this person uses them (optional; adapts the model) | optional; kept on this PC under the personal-data rules, never part of the public base set |
