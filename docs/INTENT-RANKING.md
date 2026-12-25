# INTENT-RANKING — one small per-keystroke ranker for issue #424

Status: **consolidated feasibility study and measurement record for issue #424, not a ruling.** It replaces the round-by-round working notes and their three companion documents (consolidated
2026-12-19 under the maintainer's ruling below). It adds no behaviour, candidate window, suggestion surface, record store, REQ id, SPEC entry, ABI, layout-data or golden change. Raw personal text, mail
text and token forms are not in this repository or document; only counts, ratios, timings, thresholds and bibliographic identifiers appear here.

## 1. The question and the maintainer's conditions

**Question.** Can a small per-keystroke ranker suggestion at most one script candidate, only when the input looks typed in the wrong mode, at the maintainer's size and latency limits, and learn locally
from its misses?

**The maintainer's words (verbatim, with dates).** Issue #424, 2026-12-19:

> "뭔가 복잡한 기능을 계속 추가해 가기 보다는, 추론 엔진을 사용하고, 후보창을 사용해서 구현하는 게 낫지 않을까 생각되네?"
>
> "꼭 필요한 시점에 떠야 하고, 그리고 그게 정확해야 해. 여기서 정확이라는 건 아직 비율을 말하기 이르지만 1번으로 제시하는 후보가 90% 이상으로 채택되는 후보여야 하고 그걸 선택하는 비용이 아주 작아야 해. 즉 일상적으로 공백문자를 입력하면 그것이 선택되고, tab이나 다른 키를 사용해서 선택할 일이 거의 없어야 한다는 거지."
>
> "추론 엔진이 작아야 하는 건 맞아. 필요하면 아주 작은 LLM을 만들어도 되지만, 지금 이 PC 환경에서 내가 입력하는 속도에 맞춰서 응답을 할 수 있는 정도의 성능을 갖춰야 해. 매우 어려운 목표지? 그래서 간단한 neural network(CNN 같은 종류)로 표현하거나, table 기반으로 동작할 수 있으면 좋겠지."
>
> "내 생각은 이 방식으로 접근할 수 있을지 좀더 확인해 보고, 그게 적절하다면 다른 티켓들을 수정하는 거야."

Issue #424 addition, 2026-12-19:

> "보여주는 것과 선택하는 것은 기준이 달라야 할 거야. 의도한 것과 다른 모드에서 입력하는 것으로 추정되면 일단 보여줘야 해. 이건 특히 네가 추천한 단어가 사용자의 의도가 아니었을 때, 그것을 인지하고 정정할 수 있는 가능성을 열어두기 때문이야. 처음에는 추천의 정확도가 낮을 거니까, 꼭 필요할 거야."
>
> "그리고 추천이 틀렸던 기록을 기반으로 학습할 수 있는 길도 열어 두어야 할 것 같아. 이건 입력기의 사용 환경에서 지속적으로 개선되는 결과로 이어지기를 바라는 거야."

Issue #424 round-2 ruling, 2026-12-19:

> "그럼 CNN보다는 좀 더 큰 모델을 만들면 어때? 그리고 학습의 소스는 단순히 지금 내 trace만이 아니라 AI Hub 같은 곳에서 가져온 정보를 사용하면 좋겠는데? 특히 command line 이나 프로그래밍 언어 종류는 AI Hub 만으로는 부족할 거야."
>
> "그래. 공개자료로 최대한 해보자. 더 수집할 자료는 없니?"

Linux-compute ruling (round-2 handoff note), 2026-12-19:

> "분석에 cpu나 gpu 활용이 필요하면 리눅스 환경에 연결해서 사용해"

Issue #445, 2026-12-19:

> "90%의 성공률을 만들려면 뭘 해야 할까? 자료를 찾아보고 방법을 제시해봐"
>
> "지금 내가 입력한 그 문장들은 네가 학습한 내용과 굉장히 차이가 있을 수 있어. 그 사실을 인식한 상태에서 방법론을 찾아야 될 거야. 어차피 학습셋과 비교셋이 전혀 다르다면 이건 아무 의미가 없는 거잖아."
>
> "일단 지금까지 내가 사용했던 그 입력들도 평가에는 사용해 그래서. 나한테 그 결과는 알려 줘."

Consolidation ruling, 2026-12-19:

> "하나의 요구사항을 위해 같은 구현에 사용하기 위해 작업한 문서가 여러벌 있는 것은 낭비야. 종합해서 필수적인 정보들로 축약된 문서를 만들어 두자."
>
> "이 작업은 여기까지만".

**Conditions that follow.** Show only when needed; accept the top candidate at 90 % or more; selection costs almost nothing (acceptance rides space, punctuation or the next word, not a separate key);
answer at typing speed on this PC (about 1–2 ms per decision; keys 100–200 ms apart); small engine (table or a small neural network; no service or large model); no prompt sheets. **Show** and
**accept** are separate bars: show errs toward showing when the input looks typed in the wrong mode; accept demands that an suggested candidate kept as typed is right at least 90 % of the time. A local
learning loop records misses. The existing maintainer log is the evaluation set, never training data.

**Evidence grades** (`docs/MODES-MEASUREMENT.md` §5 rule 7): `engine-measured` = measured on this machine from the named artefact (never a population claim); `readable-prior-art` = literature/source
record with read depth stated; `reported` = maintainer experience or product self-report; `unverifiable-here` = this machine cannot measure it.

### 1.1 In-tree prior art (checked first)

Nothing below is copied into new code; facts and shapes only.

- **`docs/MODES-PRIOR-ART.md` §1–§4** records the candidate-vs-commit prior art: Mozc, Rime, ibus-hangul and fcitx5-hangul; predictions are candidates, never a rewrite; the composing word's in-place candidate list is the existing hanja path; Rime handles a mixed Latin shape by a pattern; `Tab` has a host job in the surveyed systems and our Linux host behaviour with a candidate list open was not measured; none of the three Korean IMEs had an automatic script switch. This study does not duplicate those source readings.
- **`docs/USABILITY-0.4-PLAN.md` §1.3, §4, §5, §8, §9** fixes the constraints: no cross-product comparison, local-only personal logs, one person/small sample; candidate-family catalogue; candidate selection cost can flip the sign of a saving (MacKenzie 2002, full-text model); aggressive suggestions can worsen average time (Quinn & Zhai 2016, abstract); Gboard's published metrics and their limits (§8.3); no absolute pass line was found (§8); personalisation and lightweight language-ID are design inputs (§9), with privacy and revert rules.
- **`docs/TOUCH-GEOMETRY.md` §1–§5** covers where presses land and the personal offset prior art; it is about touch-target geometry, not script ranking, and does not supply an intent-precision measurement.
- **`docs/ANDROID-KOREAN-IME-SURVEY.md` §1–§6** records the open-source Android keyboards' composition, symbol pages and candidate/picker surfaces (fcitx5-android is the closest thin-frontend architecture). It found no Hangul intent ranker and no per-application hint source.
- **`docs/SPEC-MODES.md`** fixes the current judgement: `english_valid` is an English dictionary lookup, `hangul_valid` is a syllable-structure test; `ReqMode8` switches only when exactly one side is valid, otherwise keeps the current mode; `ReqMode9` is the three-key guard; `E6` / the measured 2026-11-24 `judge_hold` record the per-key display flips (the conditional ticket is #295). This study does not propose changing those requirements.
- **`docs/PLAN-0.5.md` §2** already carries `P05-LID`, `P05-TYPO`, `P05-AC-GATE`, `P05-AC-POLICY`, `P05-AC-LEX`, `P05-AC-UI` and `P05-T2-CARRY`; it records LDE and fastText LID.176 as `readable-prior-art` (abstract/metadata). No new row is added here: #424 is the open question and the ruling gate; if the approach is adopted, the existing rows' gates are rewritten by the maintainer.
- **Existing tools** that supply the vocabulary used here: `tools/personal-log-words.py` (accepted word = intent; judged rewrite undone), `tools/personal-log-flips.py` (flip counter and replay), `tools/modes-dict-probe.py` (dictionary coverage and memory pricing) and `tools/input-cost.py` (press cost). The #367 measurement record established that the Android capture has no clock and no `judged` field.

What is new in this study is the per-keystroke measurement on the Windows capture and the candidate/ranker comparison below; the in-tree prior art is not re-measured or copied.

## 2. The data protocol as ruled

- **Public documents train and evaluate the public base.** The round-6 split is held out **by document before any token or pair is built**: seed 451, proportion 0.2 for every document-bearing source;
  39,509 training documents and 9,907 held-out documents; 123,228 training pairs and 134,715 held-out pairs; leak check PASS (12,940 training-pair token forms against 85,123 held-out document token
  forms, overlap 0; selected evaluation token forms 15,801, overlap 0; 29,873 candidate token forms filtered out of training). The six aggregate frequency-list sources have no documents and feed
  training only. A held-out document and its token forms are never trained on (round-6 split counts `engine-measured`).
- **The personal record serves personalization only.** The maintainer's log is never trained into the public base. Round
  2's local adaptation on sessions 0–3 and the earlier three-arm comparison were dropped when the log was ruled evaluation-only; rounds 3–6 read no personal log. Round 7 updates personal state in time
  order on sessions 0–3 and freezes it for evaluation on sessions 4–6; the base is never retrained.
- **Today's evaluation set:** the maintainer's Windows personal-key log at round-2 snapshot SHA-256
  `05ccec2e…` (24,575 events, 7 sessions), sessions 4–6: **6,103 decision points and 56 wrong-mode points** (28 each direction). The log has no `judged`/`lang` fields and no suggestion events; the offline
  label is the script of the word the person finally kept (`engine-measured` on the round-2 snapshot).
- **Held-out rule for new data:** separate a later time slice before training, train only on earlier time, never train on the evaluation
  slice, re-draw the held-out slice as data accumulates (an old slice becomes training only after a newer, later slice is set aside), and carry the model version with every suggestion record and evaluation
  run. Reset, rollback and OFF restore the previous snapshot; ambiguous outcomes update nothing.

## 3. How the model is built

### 3.1 Data sources and licences

Licence facts were read from each source (publisher page, `LICENSE` or API licence record; `readable-prior-art` for the reading, `engine-measured` for what was fetched). Fetched files and `meta.json`
provenance stay **outside the repository**; no token list, raw sentence or derived text is committed.

| source | what is used | licence as stated by the source | use here |
|---|---|---|---|
| AI Hub 624 / 119 / 030 | Korean frequency list, mixed-English list, sentences | usage policy (https://aihub.or.kr/intrcn/guid/usagepolicy.do?currMenu=151&topMenu=105; maintainer ruling 2026-12-21, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1): with source attribution data may be used for non-profit research/development and derivative works may be distributed; raw originals must not be redistributed | aggregate counts and derived candidate data only; source attribution recorded, raw corpora stay outside and are never committed/packaged |
| Korean Wikipedia dump | sentences, frequency list | CC BY-SA 4.0 and GFDL | aggregate counts only; ShareAlike stays outside |
| National Institute of Korean Language 2003 usage-frequency survey (`kfreq.zip`) | form/count indexes | KOGL Type 1 attribution (제1유형 출처표시) per `docs/MODES-MEASUREMENT.md` §4; no notice in the archive | aggregate counts only |
| tldr pages | command pages, English and `pages.ko` | CC-BY 4.0 content; MIT `scripts/` | aggregate counts only |
| man-pages 6.20 | command/synopsis tokens only | mixed free/open-source per page | token counts only; per-page terms not audited per token |
| Korean Wikipedia intros (271 articles) | Hangul tokens | CC BY-SA 4.0 and GFDL | aggregate counts only |
| Stack Exchange API sample (`unix`, `stackoverflow`) | English prose words | CC BY-SA 4.0 for post-2018-05-02 contributions | aggregate counts only |
| Python documentation (stdlib module index) | identifier tokens | PSF License 2; examples additionally 0BSD | aggregate counts only |
| Rust standard-library documentation | identifier tokens | Apache-2.0 OR MIT | aggregate counts only |
| `psf/requests` | identifier tokens | Apache-2.0 | aggregate counts only |
| `pallets/flask` | identifier tokens | BSD-3-Clause | aggregate counts only |
| `mathiasbynens/dotfiles` | command/key tokens | MIT | aggregate counts only |
| `krdict` (already in tree) | dictionary table | CC BY-SA 2.0 KR | isolated ShareAlike directory; not re-downloaded |

Excluded: KLDP (no reuse permission found), PyPI/npm/crates metadata (no bulk-dataset licence), OpenJDK (GPL-2.0), Wikimedia edit histories (inventoried, not used). A notice inside `kfreq.zip` and a
licence ruling on weights derived from CC-BY-SA sources remain `unverifiable-here`. AI Hub data is used under the 2026-12-21 ruling above: derivative aggregate counts/candidate data are distributable with source attribution, while raw originals are not redistributed or committed. The National Institute of Korean Language portal corpora (gated membership/login) and a redistributable typed-message corpus were not obtained; Korean sources are encyclopedic text, web-news sentences and terse command help, not colloquial chat.

The single-set base has **200,556 decision points** (`60,004` Hangul; `52,786` Latin command; `51,992` Latin identifier; `35,774` Latin word), **24,899 token forms**, **133 NFD characters** (135 ids
with pad/unk), maximum prefix **33** (`engine-measured`). Selection is deterministic (descending count then token, round-robin across sources, caps 60,000 points and 12,000 tokens per class, 3,000
tokens per source). The builder uses a deterministic wiki strip, writes LF, fails loudly on a missing source, and is byte-identical on the measured Windows and Linux hosts. The set does **not**
represent colloquial/typed distribution, real proportion frequencies, sentence context in the single-set build, a public validation split (the split build supplies one), observed wrong-mode events
(Latin tokens are synthetic wrong-mode renderings), or paths, flags and leading-slash forms (token pattern `[A-Za-z][A-Za-z0-9_'-]{1,23}`).

### 3.2 Pair construction, inputs, designs, training and split

`tools/build-ranker-base-data.py` builds pairs without anyone typing supplied text and with no hand-rolled key map: Latin tokens get physical keys from `libhunmin/data/layouts/us-qwerty.json` and are
replayed on `sin3-p2-basic` with `hunmin-sim --batch`; Korean tokens are typed through `tools/jamo-keytable.py` / `tools/modes-metrics.py` and verified by `hunmin-sim --batch`. Each example is one
keystroke prefix after the prefix has any letter/Hangul, rendered as canonical NFD Hangul-layout prefix and labelled 0 Hangul / 1 Latin. The label is the script of the word the person finally kept;
mixed-script and no-script slots are excluded.

- **Two-channel keys (`--two-channel-keys`, round 5):** `char_ids` is the NFD Hangul-layout reading and `latin_ids` the NFD `us-qwerty` reading of the same physical key sequence; both index the union
  vocabulary. Both channels are non-empty on all 200,556 pairs; Hangul max 33 chars / 133 distinct, Latin max 35 / 67, union 186 (+ pad/unk) (`engine-measured`).
- **Segment context (`--context-windows w1,w3,segment`,
  round 4):** w1 is the immediately preceding word; w3 the last three words with distance; `segment` every word since the last line break or sentence-ending punctuation. Per-word features are script
  (Hangul/Latin/mixed/symbol/none), length bucket (none/len1-2/len3-5/len6+) and kind (command-like/identifier-like/prose/punctuation/none); line breaks and `. ! ? 。 ！ ？` reset the segment. One
  context is attached per selected form (most frequent immediate-previous signature in the same source, ties lexicographic). 148,864 pairs (74.2 %) have a preceding word; 101,658 three w3 positions;
  86,666 four or more segment words; 17,699 of 22,356 selected forms have context (`engine-measured`).
- **Inputs present and absent:** the model sees the prefix (one or two channels) and segment context. The current
  logged mode is not a model input; it is used only at decision time to turn `p_latin` into `p_other = P(final kept script != current logged mode)`. Personal history/prefix lexicon, application or
  domain identity, editor hints, key timing and shift state are absent from the capture (`unverifiable-here`).

| design | state / parameters | training note (`engine-measured` on this PC unless noted) |
|---|---|---|
| prefix table | round-3 88,686 entries (2 counts each); round-4 keys `(context signature, prefix)`; round-1 prototype 256 KiB, 4.82 ns | smoothed `p_latin = (latin + prior)/(total + 1)` + longest-prefix fallback; 0.16 s |
| linear scorer | round-3 158 features + bias = 159 weights (1,516 B); round-1 prototype 17 float32 = 68 B, 7.12 ns | logistic regression over structural, character-presence and hidden-prefix features; 40.89 s |
| character CNN | round-1 1,441 params / 5,764 B (818.67 ns); round-3 1,514; round-5 two-channel 2,322 | embedding, kernel-3 conv, max-pool, dense; 24.30 s (round 3); 8 epochs 43.31 s / 49.56 s wall on GPU (round 5) |
| 1M character transformer | round-3 1,013,378; round-5 two-channel 1,024,866 (backbone 1,024,256; pretraining LM 1,052,160) | causal transformer with KV cache; round-3 3 epochs 1,292.30 s CPU; round-5 3 epochs 99.33 / 114.62 s (scratch) and 95.95 / 111.25 s (pretrained) train/wall on GPU |
| 10M / 100M transformer | round-2 10,709,762 / 99,356,162 params; 42.84 / 397.42 MB fp32 | timed/memory only; **not trained or accuracy-evaluated** (`unverifiable-here`) |

Round 1 prototypes ran on this PC with synthetic inputs/weights and exclude feature extraction, dictionary I/O, model loading, composition and UI. Round 2 trained on this PC's CPU (1M transformer
383.7 s, CNN 10.3 s on 79,926 pairs); its GPU check hit an NVML driver/library mismatch. From round 4's ruling to use the paired Linux environment, public-only training ran on `lancolga-remote`'s RTX
3070 (PyTorch 2.11.0+cu128; this PC used PyTorch 2.16.0+cpu): round-4 w3/segment transformers (w3 78 s; four runs ~4.5 min wall), round-5 pretraining and three neural runs, and round-6 neural training
and pretraining. Only public pairs, public sentences, scripts and model code crossed; the maintainer's log, mail and derived personal data never did. Round-5 pretraining used 47,189 public sentences
(3,602,049 Hangul-channel and 3,696,425 Latin-channel chars; 2 epochs; next-char loss 2.2045 → 1.8181, accuracy 35.74 % → 45.77 %); round-6 pretraining used training-document sentences only (47,047
sentences; 265,637 sequences; 2 epochs 66.7 s train / 69.5 s wall). All evaluation, round-7 simulation and latency ran on this PC's CPU; no cross-device difference was measured. Class weighting is `n
/ (2 * n_class)` in the loss (and table counts), never applied to the test set.

**Split protocol.** The log split is by session, never within a session: sessions 0–3 train (rounds 2 and 7), sessions 4–6 evaluate (6,103 points, 56 wrong-mode) on the same round-2 snapshot; round 1
used an earlier snapshot (5,680 test points, 24 wrong-mode). Round-6 public document units: `kowiki-sentences` ns0 page, `kowiki-intros` intro record, `aihub-sentences` `TS1.zip` JSON member, `tldr-en`/`tldr-ko` `.md` page, `man-pages` tar member, `python-docs` module-index row, `rust-std` item entry, `requests`/`flask` `.py` member, `dotfiles` file member, `stackexchange-unix`/`stackexchange-so` question item. A document is held out when `int(sha256(f"{seed}:{source}:{document_id}")[:16], 16) / 2^64 < proportion[source]`.

## 4. Measurements that matter

### 4.1 Public held-out scores (round 6, `engine-measured`)

Held-out split (seed 451, proportion 0.2, document holdout; N = 134,715 prefixes); full curves are in `round6-eval-results.json`.

| task / design | macro P | macro R | micro acc | P@50 % | Rmacro@100 % |
|---|---:|---:|---:|---:|---:|
| **Task 1 script** (hangul 60,004 / latin 74,711): table | 92.51 % | 93.03 % | 92.45 % | 97.40 % | 93.02 % |
| Task 1: linear | 98.03 % | 98.27 % | 98.15 % | 99.99 % | 98.26 % |
| Task 1: CNN | 98.93 % | 99.07 % | 99.01 % | 100.00 % | 99.07 % |
| Task 1: transformer 1M scratch | 98.68 % | 98.82 % | 98.76 % | 100.00 % | 98.82 % |
| Task 1: transformer 1M pretrained | 98.73 % | 98.89 % | 98.82 % | 100.00 % | 98.89 % |
| **Task 2 Latin kind** (command 36,808 / identifier 23,264 / prose 14,639): table | 50.80 % | 52.73 % | 50.75 % | 54.49 % | 52.73 % |
| Task 2: linear | 57.25 % | 58.69 % | 56.17 % | 67.37 % | 58.69 % |
| Task 2: CNN | 62.40 % | 63.88 % | 61.14 % | 75.27 % | 63.88 % |
| Task 2: transformer 1M scratch | 61.74 % | 62.61 % | 58.60 % | 70.64 % | 62.61 % |
| Task 2: transformer 1M pretrained | 60.85 % | 62.44 % | 59.64 % | 71.38 % | 62.44 % |
| **Task 3 segment kind** (command-line 51,494 / code 23,264 / prose 59,957): table | 59.86 % | 63.20 % | 61.73 % | 69.60 % | 63.20 % |
| Task 3: linear | 67.55 % | 68.58 % | 68.60 % | 85.53 % | 68.58 % |
| Task 3: CNN | 73.49 % | 74.74 % | 74.51 % | 91.14 % | 74.74 % |
| Task 3: transformer 1M scratch | 73.82 % | 73.34 % | 74.15 % | 89.44 % | 73.34 % |
| Task 3: transformer 1M pretrained | 71.54 % | 72.41 % | 72.29 % | 86.45 % | 72.41 % |

Task 1 per-class full-coverage P/R (hangul / latin): CNN 98.16/99.63 and 99.70/98.50; transformer pretrained 97.82/99.57 and 99.65/98.22 (all `engine-measured`). Task 1 Latin rows are synthetic wrong-mode renderings of public tokens; Task 2 labels are source-kind labels, not human annotations; Task 3 labels are document/source group labels (every segment in one document shares a label). A public
score says how a design generalises to unseen public documents; it does not measure the person, suggestion acceptance, personalization, live latency, colloquial chat register or real typing frequencies.

### 4.2 Maintainer-log reference figures (rounds 2–5 and the mail pilot, `engine-measured`)

Round 1 used the earlier 23,895-event snapshot (5,680 test points, 24 wrong-mode points, 0.42 %; 6 Hangul→Latin, 18 Latin→Hangul). On that split always-Hangul majority gets 97.38 % top-1 at 100 %
suggestion (5,531/5,680); linear mismatch accept precision was 10.27–11.63 %; show threshold 0.20 gave show rate 2.82 % and shown precision 10.62 % (17/160, 17 of 24 covered); 2,587 BackSpace/Delete events
in 23,895 events (10.8 %) and 1,408 deletions inside 335 slots (median 3) are the existing correction baseline, not suggest-attributable (`engine-measured`).

Rows below use the 6,103-point / 56-wrong-mode split; `rec@.20`/`rec@.50` = wrong-mode recall at show 0.20/0.50; `shown P@.20`/`P@.50` = shown-candidate precision; `accept P@.90` = accepted precision
at accept 0.90. The majority-Hangul baseline is 96.40 % top-1 (5,883/6,103).

| round / reference point (design) | rec@.20 | shown P@.20 | shown P@.50 | accept P@.90 |
|---|---:|---:|---:|---:|
| Round 2 public base, transformer 1M (79,926 pairs) | 53.57 % | 2.35 % | 5.88 % | 12.67 % |
| Round 2 public base + 1 local epoch on sessions 0–3 (superseded by evaluation-only protocol) | 44.64 % | 12.44 % | 17.65 % | 22.33 % |
| Round 3 base-trained transformer 1M (200,556 pairs) | 51.79 % | 2.23 % | 4.89 % | 12.75 % |
| Round 4 class-weighted segment transformer 1M | 51.8 % | 9.1 % | 11.6 % | 19.2 % |
| Round 5 two-channel segment transformer 1M, scratch | 42.9 % | 11.6 % | 18.9 % | 24.3 % |
| Round 5 two-channel segment transformer 1M, pretrained | 41.1 % | 11.8 % | 17.6 % | 22.2 % |
| Mail pilot: public pretrained (round 5) baseline | 41.07 % | 11.79 % | 17.60 % | 22.22 % |
| Mail pilot: fine-tuned on maintainer's own mail | 37.50 % | 8.54 % | 14.29 % | 22.22 % |
| Mail pilot: fine-tuned on all correspondents' mail | 37.50 % | 11.11 % | 14.63 % | 20.24 % |

Round-3 other designs (`rec@.20` / `shown P@.20` / `P@.50` / `accept P@.90`): table 62.50 / 1.29 / 3.91 / 15.48 %; linear 51.79 / 2.33 / 4.07 / 11.92 %; CNN 46.43 / 1.98 / 3.72 / 10.96 % (all `engine-measured`). Round 4 class weighting raised shown precision across designs (accept P@.90 stayed 7–20 %) and split the test by preceding-word script: 4,803 same-script points with 17 wrong-mode points,
1,300 other-script points with 39; on the other-script split the round-4 best row reached 46.2 % recall, 7.8 % shown P@.20 and 14.6 % accept P@.90. Round 5's same-script accepted precision (53.3–56.2
% on 14–16 points) rests on those 17 points; other-script accept P@.90 stayed 3.3–15.5 %. Round-5 accept P@.90 suggested 1.18–1.38 % of points (72–84 accepted of 6,103). No row reaches the 90 % accept
bar.

### 4.3 Personalization before/after (round 7, `engine-measured`)

Base: frozen public round-5 two-channel segment-class-weighted pretrained 1M transformer (checkpoint SHA-256 `7253d28b…`); updates from sessions 0–3 (1,465 committed words: 16 / 740 / 367 / 342),
evaluation frozen on sessions 4–6 (6,103 points, 56 wrong-mode). Fixed design constants were chosen before scoring sessions 4–6 (not tuned on them).

| design | rec@.20 | shown P@.20 | rec@.50 | shown P@.50 | accept P@.90 | accepted | top-1 |
|---|---:|---:|---:|---:|---:|---:|---:|
| control (no personalization) | 41.07 % | 11.79 % | 39.29 % | 17.60 % | 22.22 % | 72 | 97.76 % |
| vocabulary + recency features | 41.07 % | 12.37 % | 39.29 % | 17.05 % | 21.62 % | 74 | 97.69 % |
| cache interpolation | 42.86 % | 10.08 % | 37.50 % | 18.58 % | 22.06 % | 68 | 97.92 % |
| small personal layer | 41.07 % | 14.11 % | 37.50 % | 17.65 % | 22.97 % | 74 | 97.82 % |
| script prior | 41.07 % | 16.91 % | 35.71 % | 20.41 % | 28.99 % | 69 | 98.13 % |

Cold start (earlier sessions applied in order 0 = control, 1 = session 0, …, 4 = sessions 0–3): script prior is the only arm that moves with the first session — shown P@.20 16.91 / 17.42 / 16.91 /
16.91 % and accept P@.90 27.14 / 28.17 / 28.57 / 28.99 % at 1–4 sessions; other arms stay near the control curve (`engine-measured`). The 56 wrong-mode points move one step at a time (one point = 1.79
% recall). Designs: exact-word table bound 2,048 entries plus prefix table 8,192 (observed 903 words, 1,681 prefixes); decayed prefix cache bound 4,096 entries (decay 0.99/commit, observed 1,681);
small layer 304 weights + 1 bias (1,220 B) on frozen hidden states, online SGD; script prior two decayed script masses + commit count (20 B; observed mass 97.38 Hangul / 2.62 Latin; public-pair Latin
prior 0.7008). All update at a word boundary and decide during typing with no idle window; the figures favour script prior (finding, not ruling).

### 4.4 Latency, memory and inter-key gap on this PC (`engine-measured`)

| item | memory / state | measured time |
|---|---|---|
| round-1 table / linear / CNN prototypes | 256 KiB / 68 B / 5,764 B fp32 | 4.82 ns / 7.12 ns / 818.67 ns median (20k warm-up, 7 trials; 1M, 1M, 100k decisions/trial) |
| round-2 transformer 1M (1,011,714 params) | 4.05 MB fp32; KV 81,920 / 163,840 B ctx 16 / 32 | 1.087 / 1.064 ms median at ctx 8 / 16 (ctx 1: 1.029) |
| round-2 transformer 10M / 100M | 42.84 / 397.42 MB; KV 294,912/589,824 and 1,376,256/2,752,512 B | 5.219 / 4.939 ms and 26.537 / 26.561 ms at ctx 8 / 16 (ctx 1: 5.100 / 27.671) |
| round-3 trained 1M (1,013,378) | checkpoint 4,080,141 B; KV ctx 16: 81,920 B | 0.890 / 0.894 / 0.993 ms median at ctx 1 / 8 / 16 |
| round-5 two-channel 1M (1,024,866) | checkpoint 4,129,702 B; KV ctx 16 / 35 both channels 163,840 / 358,400 B | median 2.002 ms, p90 2.441, p95 2.621, min 1.413; prefilled ctx 1/8/16 medians 2.441/3.075/2.122 |
| round-7 personal kernels | vocabulary+recency 240.00 KiB; cache 96.00 KiB; small layer 1.19 KiB; script prior 20 B | decision 117.5 / 19.2 / 210.0 / 59.7 ns; update 24.8 / 75.4 / 636.0 / 3.3 ns |

Round-2/3 latency used a pre-filled KV cache, 7 trials × 30 steps/context; round-5 reused both-channel KV caches with longest-common-prefix reuse; segment context precomputed outside timing; model
loading, tokenisation, feature extraction and UI excluded. Round-7 C prototype used synthetic inputs, 7 trials, 300,000 decisions and 50,000 updates/trial, state initialisation outside timing,
excluding the frozen base forward pass (2.00 ms median for the round-5 model on this PC). The 1–2 ms budget is met by the single-channel round-3 1M (0.89–0.99 ms) and only at the median by the round-5
two-channel 1M (2.00 ms; p90 2.44 ms above 2 ms). Round-2 10M/100M exceed it by about 2.5–5× and 13–27×.

**Inter-key gap** (round-1 snapshot): all consecutive within-session events (n = 23,888) median 110 ms, p90 359 ms, p95 687 ms, p99 4,594 ms, max 1,430,453 ms; active gaps ≤5,000 ms (n = 23,671)
median 110, p90 343; within-word key-to-key (n = 14,387) median **109 ms**, p90 **203 ms**, p95 359 ms, p99 1,640 ms. The 100–200 ms budget reference matches the within-word median/p90; a 1–2 ms
decision is a tiny fraction of that gap. Round-1 corrections were 2,587 BackSpace/Delete in 23,895 events (10.8 %); the gap distribution includes pauses and is not a population claim.

## 5. What was learned (findings, not verdicts)

- **Public data and the maintainer's typing are different distributions.** A balanced domain classifier (hashed character 1–3 grams in 4,096 buckets plus script/length/case/digit/punctuation flags;
  logistic regression, AdamW 120 epochs) separates public selected token forms from the maintainer's: **84.9 % balanced accuracy, 92.3 % AUC**; public-side test 76.0 %, log-side 93.8 %; Hangul-only
  79.5 % (n = 1,127), Latin-only 94.7 % (n = 623); majority baseline 50.0 %; log forms also in public selected forms 50.0 % train, 53.3 % test (`engine-measured` on 1,465 train / 875 test slots;
  diagnostic, not a model score). Mail separation: own mail vs public 85.03 % / 92.25 % AUC (all correspondents vs public 82.54 % / 90.35 %), own mail vs key log 82.29 % / 87.32 %, all mail vs key log
  79.37 % / 85.67 % (`engine-measured`). Public base is Latin-heavy (70.1 %) while the log test split is 96.4 % Hangul; in round 3, 48 of 56 wrong-mode canonical prefixes were present in the public
  base yet missed — vocabulary/register mismatch, not only unseen prefixes; 8 of 24 wrong-mode points of length 1–2 NFD characters were missed by every design, and both directions were missed.
- **More public data and pretraining did not move the maintainer-log figures.** Growing 79,926 → 200,556 pairs left the round-3 1M transformer's recall@.20 at 53.57 → 51.79 % and shown P@.20 at 2.35 →
  2.23 %; accept P@.90 stayed 11.9–15.5 % across four designs (`engine-measured`). Pretraining on 47,189 public sentences (2 epochs, loss 2.2045 → 1.8181) gave slightly higher in-sample accuracy
  (99.31 % vs 99.18 %) but lower held-out log shown P@.50 (17.6 vs 18.9 %), accept P@.90 (22.2 vs 24.3 %) and recall than the scratch two-channel model; that measures this setup, not pretraining in
  general (`engine-measured`). Round-6 public Task 1 accuracy (98.0–99.0 %) is therefore not evidence of transfer to the maintainer's wrong-mode path.
- **Precision–coverage: 90 % only at a tiny suggestion
  rate.** Recomputed per-point probabilities from round-4 weights on the 6,103/56 split (public data only) show the class-weighted segment 1M transformer **never reaches 90 % accepted precision**:
  maximum 30.0 % at 3 wrong-mode points of 10 suggested (threshold 0.99998986, suggestion rate 0.164 %, recall 5.4 %, 3/56) and never reaches 50 % either; at accept 0.90 accepted precision is 19.2 % (120
  accepted, 1.97 % suggestion, 23/56, recall 41.1 %), at show 0.20 shown precision 9.1 % (318 shown, 5.21 % suggestion, 29/56, recall 51.8 %) (`engine-measured`). Across all 24 round-4 models only two touch 90
  %: `w1, unweighted, table` at 3 suggested points (3/3, 0.05 % suggestion, 3/56) and the class-weighted segment table reaches 50 % at 9 suggested points (5/56, 0.15 %). Round 5 reaches 50 % only for 12
  accepted points (scratch; 0.197 % suggestion, 6/56, recall 10.7 %), 10 (pretrained; 0.164 %, 8.9 %) or 4 (CNN; 0.066 %, 2/56, 3.6 %). With 56 wrong-mode points in 6,103 (0.92 % base rate), abstaining
  further can only shrink coverage to a handful of points; the offline label is the final kept script, not live acceptance.
- **The mail pilot did not lift accepted precision.** Snapshot: 308 `.eml`
  files, 184,161,864 bytes, dates 2009-06-08 to 2012-01-27; body 248,601 chars, 80,875 Hangul, 3,540 quoted lines; own 105 messages (literal rule selects 1; same-display-name sender adds 104), all
  308. After extraction own = 24,321 chars (8,477 Hangul), all = 138,557 (49,085 Hangul); own 4,035 tokens / 1,701 forms (1,413 Hangul / 288 Latin), all 20,510 / 5,672; own forms in key-log eval 5.58
  % (95), in public 27.69 % (471) (`engine-measured`). Pilot pairs: own 24,800 from 1,654 forms, all 142,704 from 5,561; round-5 two-channel 1M fine-tune, CPU 8 threads, 1 epoch: own 109.4 s (136.2
  wall), all 718.1 s (877.8 wall). Accepted P@.90: own 22.22 %, all 20.24 % (at/below the 22.22 % public pretrained baseline); shown P@.20 fell (8.54 / 11.11 % vs 11.79 %) and recall fell (37.50 % vs
  41.07 %); all mail raised the largest suggested set reaching 50 % precision from 10 to 30 points (26.79 % recall) while same-script accepted precision at 0.90 fell 53.33 % → 29.63 % (`engine-measured`). Training accuracy 97–99 % far exceeded evaluation top-1 (97.5–97.7 %), consistent with fitting the mail register. Mail is formal 2009–2012 prose: not chat or command-line typing, no
  keystroke/wrong-mode labels, no current vocabulary or editor hints/live suggestions; text, addresses, pairs and weights cannot be shared.
- **In-IME personalization is cheap and bounded, not enough
  alone.** Round-7's four designs add sub-microsecond kernels (19–210 ns decision, 3–636 ns update) and at most 240 KiB bounded local state, no GPU, no separate environment, no base retrain; the
  frozen base forward pass (2.00 ms) dominates (`engine-measured`). Script prior changes shown P@.20 11.79 → 16.91 %, shown P@.50 17.60 → 20.41 %, accept P@.90 22.22 → 28.99 % (recall@.20 unchanged
  41.07 %, recall@.50 39.29 → 35.71 %), far from 90 % on 56 wrong-mode points; the other arms move less (`engine-measured`).
- **Methods ranked toward the 90 % bar** (ordering is analysis, not a
  decision; no row is selected or ruled out; cost includes engineering, privacy, data-collection wait and latency; cited measurements are `engine-measured`):

| rank | method | expected effect on accepted precision | cost | falsifier / next measurement |
|---:|---|---|---|---|
| 1 | Train on new suggestion/key data from the person, time-separated holdout, starting from public base | moves training distribution to the person's outcomes; mismatch shows the distributions separate | data-collection wait (#428 suggestion record + key log); local training/storage; privacy; rollback/OFF | later held-out curve stays below 90 % (or reaches it only at negligible suggestion/recall) even with enough suggestions; split earlier train / later held-out, report per version with intervals |
| 2 | Post-hoc calibration + conformal selective prediction | explicit error/coverage guarantee; cheap; current data can only abstain (max 30 % at 10 suggestions) | low: temperature/isotonic calibration + split-conformal set on time-separated data; needs accepted suggestions per risk level | guarantee holds but suggested set empty/negligible recall, or accepted precision stays below guarantee; measure coverage, accepted precision at 90 % risk, suggested count, recall, ECE |
| 3 | Show both readings and let the person choose (non-modal physical preview; two chips on screen) | removes the 90 % auto-accept requirement; correctness is the person's selection | frontend work on both surfaces; suggestion event + timing instrumentation; UX; key/chord (Tab has a host job) or explicit accept key | selection/glance + recovery exceeds current correction cost, or alternative ignored; measure time-to-accepted-word, selection/glance time, accepted share, dismissal/repair vs OFF |
| 4 | Richer local features (vocabulary/prefix cache, recency, exact history) with a small model | targets remaining misses in the maintainer's own vocabulary, short prefixes and unseen context | low inference; moderate feature extraction and local hash/lexicon management; privacy (keyed hash only) | accepted precision stays below 90 % or wrong-mode recall near zero, or overfits later sessions; compare with/without features on new time-separated data, ablate |
| 5 | Application identity / editor hints / domain context | could separate prose, terminals and URLs where script prior differs; value unmeasured (`unverifiable-here`) | frontend/engine plumbing, privacy review per field, cross-surface coverage; fields absent now | curve does not improve over no-hint model, or gain disappears within apps/keyboards; add fields to a later capture, re-run curve by app class/hint state |
| 6 | Explicit selection key / candidate list (defer to the person) | like rank 3 with key/chord selection; high accuracy at one key per selection | medium: key/chord on every frontend + candidate window; Tab conflicts and Linux list-open unmeasured | key cost/conflict causes ignoring or larger slowdown than repair, or accepted-suggestion share too small; measure key cost/task time vs no-suggestion and show-both |
| 7 | Larger model / more public data alone | 200,556 pairs did not move log recall/precision over 79,926; 10M/100M exceed 1–2 ms; public register differs | high training/compute and latency; still needs in-domain and new evaluation data | adding in-domain public data does not reduce classifier gap or improve time-separated accepted precision; re-measure mismatch and curve on the same new evaluation |
| 8 | Rule/dictionary/majority-script baseline | 97.38 % top-1 on the round-1 split only because Hangul is 97.38 % of points; not a wrong-mode detector (recall/precision near zero) | very low; already in engine/autoswitch | if goal is overall top-1 the majority prior exceeds 90 %; if goal is wrong-mode suggests it fails by construction; keep as OFF/majority baseline reporting wrong-mode recall beside overall top-1 |

## 6. What is open

- **The suggestion record (#428)** is the first gap: without live suggestion events there is no acceptance, dismissal or glance measurement, and the offline final-kept script is only a proxy. The #428 ruling
  sets: no raw text; a per-installation keyed hash for token identity; outcome of each suggestion; fixed numeric features; bounded ring storage (not a growing log); ingestion at the next boundary or a
  timer; recency weighting/decay; reset and rollback; no upload/export. Each record must carry at least: session id and monotonic time; model/rule version; surface and layout ids; logged mode; the
  fixed numeric features scored; suggested candidate identity as a keyed hash; showed flag; outcome at the next boundary (kept as typed, dismissed, deleted/retyped, mode-switched, unknown/ambiguous);
  and relative timestamps of suggestion and next boundary key so selection/glance can be priced later. The local learning loop (design only; nothing implemented, retrained or collected) appends a bounded
  ring buffer, updates at a clear boundary outcome (regularised logistic/SGD for linear; bounded count increment/decrement with decay for the table; periodic on-device fine-tune for a CNN; ambiguous
  outcomes update nothing), keeps the previous snapshot and a monotonic version, exposes reset-to-seed and OFF, and rolls back if rolling accepted precision falls below 90 % or wrong accepts/undo
  exceed a configured limit. Improvement is measured on later input, per version, vs OFF, previous version and majority baseline: rolling accepted precision, show rate, share shown that would have
  been right, dismissal/undo cost, wrong-mode recall, correction cost and net time to final accepted text. A new held-out set with about 100 wrong-mode points would need on the order of 10⁴ decision
  points at the 0.92 % base rate; accepted suggestions needed to certify 90 % precision are more still, and the existing 56 cannot certify it with useful confidence.
- **Data the next step needs:** the #428 suggestion record plus the personal key log that follows it, both device-local, never uploaded; a later time slice separated before training; the gated Korean corpora or a redistributable typed-message corpus if public data is extended; editor/application hints and key timing only after a capture records those fields. Open ticket wording changes if the approach is adopted (recorded, not
  edited): #339 re-framed around show/accept policy; #307 domain modes become optional ranker context/history features or recommendations; #308 autocomplete shares the ranker's show/accept policy and
  suggestion record; #295's display-flip wording becomes a candidate-show/dismissal expectability measurement or closes as "no display flip to measure", conditional on #339.
- **Limits of every measurement
  so far:** (1) small wrong-mode sample — 56 of 6,103 in rounds 2–7 (one point = 1.79 % recall), 24 of 5,680 in round 1; the curve moves sharply on a few points; (2) offline proxy, not live acceptance
  — no candidate window, suggestion events, glance/reading/selection or suggestion-attributable recovery time (`unverifiable-here`); (3) one person, one machine, one capture — no population claim and no
  absolute pass line; logs 4–6 are evaluation-only; (4) public scores measure public-document generalisation, not the person — source-derived labels, selection-capped classes, one seed 451, synthetic
  wrong-mode Latin renderings, no colloquial chat register, no live latency/suggestions; (5) mail is formal 2009–2012 prose, lacks keystroke/wrong-mode labels and current vocabulary, and cannot be shared;
  (6) editor/application hints, domain identity, personal history, key timing and shift state are absent from the captures (`unverifiable-here`); (7) Android captures have no per-record `t`, no `mode`
  and no `meta.started` (0 of 150 sessions time-attributable per the #367 record), so they were not used for time split or timing; (8) 35 mixed-script and 87 no-script slots were excluded from round 1
  because the binary label is undefined for them; (9) CNN accuracy/precision and online-learning improvement were not trained/run; 10M/100M were timed only; round-2 GPU use was blocked by an NVML
  mismatch and no cross-device comparison was measured; (10) a licence ruling on weights derived from CC-BY-SA sources is `unverifiable-here`. No verdict is recorded here; adoption, engine choice,
  thresholds and ticket rewrites are the maintainer's rulings.

## 7. How to reproduce

All artefacts and their `meta.json` files (hashes, counts, method, exclusions, licence notes) live **outside the repository** on this PC under `C:/Users/pc/hunmin-measurements/`: round 1 `intent-ranking-2026-12-19/`, round 2 `intent-ranking-round2-2026-12-19/`, round 3 `intent-ranking-round3-2026-12-19/`, round 4 `intent-ranking-round4-2026-12-19/` + `ranker-base-context-2026-12-19/`, round
5 `intent-ranking-round5-2026-12-19/` + `ranker-base-keylevel-2026-12-19/`, round 6 `intent-ranking-round6-2026-12-20/` + `ranker-base-split-2026-12-20/`, round 7 `intent-ranking-round7-2026-12-20/`,
#445 `intent-90-2026-12-19/`, mail pilot `mail-pilot-2026-12-20/`. The raw log and mail folder stay on this PC and are not copied there; a personal path is never hardcoded in a committed tool.

```sh
# builder selfcheck (ctest ranker-base-data-selfcheck)
python3 tools/build-ranker-base-data.py --selfcheck \
    --sim <build>/hunmin-sim --data libhunmin/data

# public split build (seed 451, 0.2 per document source; the single-set base
# omits --holdout-seed/--holdout-proportion and is byte-identical to round 5)
python3 tools/build-ranker-base-data.py \
    --aihub-records <aihub-records-corpus> --kowiki-dump <kowiki-dump> \
    --kfreq-dir <nikl-2003-freq> --round2 <round2-dir> \
    --out <output-dir-outside-repo> --layout sin3-p2-basic \
    --latin-layout us-qwerty --sim <build>/hunmin-sim --data libhunmin/data \
    --context-windows w1,w3,segment --two-channel-keys \
    --holdout-seed 451 --holdout-proportion default=0.2
```

Round scripts take paths as arguments and live in their measurement directories with `meta.json` beside each result: `measure_intent.py`, `latency-prototype.c`, `fetch_public_data.py`,
`build_training_pairs.py`, `train_public.py`, `eval_local.py`, `train_round3.py`, `eval_round3.py`, `train_round4.py`, `train_round4_gpu.py`, `eval_round4.py`, `extract_pretrain_sentences.py`,
`build_pretrain_corpus.py`, `pretrain_round5_gpu.py`, `train_round5_gpu.py`, `eval_round5.py`, `extract_pretrain_sentences_split.py`, `train_round6_neural.py`, `train_round6_classical.py`,
`eval_round6.py`, `simulate_round7.py`, `personal_cost_prototype.c`, `curve_round4.py`, `mismatch_classifier.py`, `tools/mail-pilot-counts.py <mail-folder>`. The builder reads no personal log; only
`eval_local.py`, `eval_round*.py` and `simulate_round7.py` read it, on this PC, as a path argument; no personal text is written to any result. The document checks are `python3 tools/docs-lint.py
--build-dir build` and `python3 tools/req-map-check.py`.

### Literature (43 unique sources, kept whole)

All rows carry grade `readable-prior-art`; read depth: 10 full text (8 PDF read for this study + 2 in-tree full-text records), 32 abstract-only, 1 metadata-only. Duplicate rows across the two surveys
are merged at the deeper read depth. No code was copied and no corpus was downloaded into the repository.

| # | authors | year | title | venue | identifier | read depth | grade |
|---:|---|---:|---|---|---|---|---|
| 1 | I. S. MacKenzie | 2002 | KSPC (Keystrokes per Character) as a Characteristic of Text Entry Techniques | MobileHCI 2002, LNCS 2411, pp. 195–210 | DOI `10.1007/3-540-45756-9_16` | full text (in-tree record) | readable-prior-art |
| 2 | P. Quinn, S. Zhai | 2016 | A Cost-Benefit Study of Text Entry Suggestion Interaction | CHI 2016 | DOI `10.1145/2858036.2858305` | abstract | readable-prior-art |
| 3 | Q. Roy, S. Berlioux, G. Casiez, D. Vogel | 2021 | Typing Efficiency and Suggestion Accuracy Influence the Benefits and Adoption of Word Suggestions | CHI 2021 | DOI `10.1145/3411764.3445725` | abstract | readable-prior-art |
| 4 | T. Li, P. Quinn, S. Zhai | 2023 | C-PAK: Correcting and Completing Variable-Length Prefix-Based Abbreviated Keystrokes | ACM TOCHI | DOI `10.1145/3544101` | abstract | readable-prior-art |
| 5 | R. Rosenfeld | 1994 | A hybrid approach to adaptive statistical language modeling | HLT 1994 workshop | DOI `10.3115/1075812.1075827` | abstract | readable-prior-art |
| 6 | J. T. Goodman | 2001 | A bit of progress in language modeling | Computer Speech & Language 15(4) | DOI `10.1006/csla.2001.0174` | abstract | readable-prior-art |
| 7 | A. Fowler, K. Partridge, C. Chelba, X. Bi, T. Ouyang, S. Zhai | 2015 | Effects of Language Modeling and its Personalization on Touchscreen Typing Performance | CHI 2015 | DOI `10.1145/2702123.2702503` | abstract | readable-prior-art |
| 8 | Y. Zhang, Y. Zhang, H. Sun, Y. Wang, G. Sivek, S. Zhai | 2024 | Neural Search Space in Gboard Decoder | EMNLP 2024 Industry Track | DOI `10.18653/v1/2024.emnlp-industry.93` | full text (PDF) | readable-prior-art |
| 9 | G. Sivek, M. Riley | 2022 | Spatial Model Personalization in Gboard | Proc. ACM HCI 6 (MobileHCI) | DOI `10.1145/3546737` | full text (in-tree record) | readable-prior-art |
| 10 | S. V. Gothe, S. Ghosh, S. Mani, G. Bhanodai, A. Agarwal, C. Sanchi | 2021 | Language Detection Engine for Multilingual Texting on Mobile Devices | arXiv | arXiv `2101.03963` | abstract | readable-prior-art |
| 11 | M. Lui, T. Baldwin | 2014 | Accurate Language Identification of Twitter Messages | LASM 2014 workshop (EACL) | DOI `10.3115/v1/w14-1303` | abstract | readable-prior-art |
| 12 | A. Jaech, G. Mulcaire, S. Hathi, M. Ostendorf, N. A. Smith | 2016 | Hierarchical Character-Word Models for Language Identification | SocialNLP 2016 | DOI `10.18653/v1/w16-6212` | abstract | readable-prior-art |
| 13 | L. Burchell, A. Birch, N. Bogoychev, K. Heafield | 2023 | An Open Dataset and Model for Language Identification | ACL 2023 Short Papers | DOI `10.18653/v1/2023.acl-short.75` | abstract | readable-prior-art |
| 14 | A. Joulin, E. Grave, P. Bojanowski, T. Mikolov | 2016 | Bag of Tricks for Efficient Text Classification | arXiv | arXiv `1607.01759` | abstract | readable-prior-art |
| 15 | C. Chow | 1970 | On optimum recognition error and reject tradeoff | IEEE Transactions on Information Theory | DOI `10.1109/TIT.1970.1054406` | abstract | readable-prior-art |
| 16 | Y. Geifman, R. El-Yaniv | 2017 | Selective Classification for Deep Neural Networks | NeurIPS 2017 | arXiv `1705.08500` | abstract | readable-prior-art |
| 17 | J. Xin, R. Tang, Y. Yu, J. Lin | 2021 | The Art of Abstention: Selective Prediction and Error Regularization for Natural Language Processing | ACL-IJCNLP 2021 | DOI `10.18653/v1/2021.acl-long.84` | abstract | readable-prior-art |
| 18 | E. Horvitz | 1999 | Principles of mixed-initiative user interfaces | CHI 1999 | DOI `10.1145/302979.303030` | abstract | readable-prior-art |
| 19 | A. Niculescu-Mizil, R. Caruana | 2005 | Predicting good probabilities with supervised learning | ICML 2005 | DOI `10.1145/1102351.1102430` | abstract | readable-prior-art |
| 20 | V. Vovk, A. Gammerman, G. Shafer | 2005 | Algorithmic Learning in a Random World | Springer | DOI `10.1007/b106715` | metadata only | readable-prior-art |
| 21 | C. Guo, G. Pleiss, Y. Sun, K. Q. Weinberger | 2017 | On Calibration of Modern Neural Networks | ICML 2017 | arXiv `1706.04599` | abstract | readable-prior-art |
| 22 | D. Madras, T. Pitassi, R. Zemel | 2018 | Predict Responsibly: Improving Fairness and Accuracy by Learning to Defer | NeurIPS 2018 | arXiv `1711.06664` | abstract | readable-prior-art |
| 23 | H. Mozannar, D. Sontag | 2020 | Consistent Estimators for Learning to Defer to an Expert | ICML 2020 | arXiv `2006.01862` | abstract | readable-prior-art |
| 24 | A. N. Angelopoulos, S. Bates | 2021 | A Gentle Introduction to Conformal Prediction and Distribution-Free Uncertainty Quantification | arXiv | arXiv `2107.07511` | abstract | readable-prior-art |
| 25 | E. Bondi, R. Koster, H. Sheahan, M. Chadwick, et al. | 2021 | Role of Human-AI Interaction in Selective Prediction | arXiv | arXiv `2112.06751` | abstract | readable-prior-art |
| 26 | A. Fisch, T. Jaakkola, R. Barzilay | 2022 | Calibrated Selective Classification | arXiv | arXiv `2208.12084` | abstract | readable-prior-art |
| 27 | W. Jitkrittum, N. Gupta, A. K. Menon, H. Narasimhan, et al. | 2023 | When Does Confidence-Based Cascade Deferral Suffice? | NeurIPS 2023 | arXiv `2307.02764` | abstract | readable-prior-art |
| 28 | J. C. Cresswell, Y. Sui, B. Kumar, N. Vouitsis | 2024 | Conformal Prediction Sets Improve Human Decision Making | ICML 2024 | arXiv `2401.13744` | abstract | readable-prior-art |
| 29 | H. Liang, L. Peng, J. Sun | 2024 | Selective Classification Under Distribution Shifts | arXiv | arXiv `2405.05160` | abstract | readable-prior-art |
| 30 | M. Takahashi, T. Shinchu, K. Yoshimura, K. Shudo | 1996 | Processing homonyms in the Kana-to-Kanji conversion | COLING 1996 | DOI `10.3115/993268.993384` | abstract | readable-prior-art |
| 31 | Y. Ichimura, Y. Saito, K. Kimura, H. Hirakawa | 2000 | Kana-kanji conversion system with input support based on prediction | COLING 2000 | DOI `10.3115/990820.990870` | abstract | readable-prior-art |
| 32 | H. Tokunaga, D. Okanohara, S. Mori | 2011 | Discriminative Method for Japanese Kana-Kanji Input Method | WTIM@IJCNLP 2011 | ACL Anthology `W11-3502` | full text (PDF) | readable-prior-art |
| 33 | Y. Gumizawa, K. Yamamoto | 2018 | Analysis of Japanese Word Sense Disambiguation through Kana-Kanji Conversion | Journal of Natural Language Processing | DOI `10.5715/jnlp.25.255` | abstract | readable-prior-art |
| 34 | Z. Zhang, Y. Huang, H. Zhao | 2019 | Open Vocabulary Learning for Neural Chinese Pinyin IME | ACL 2019 | DOI `10.18653/v1/P19-1154` | full text (PDF) | readable-prior-art |
| 35 | M. Tan, Y. Dai, D. Tang, Z. Feng, et al. | 2022 | Exploring and Adapting Chinese GPT to Pinyin Input Method | ACL 2022 | DOI `10.18653/v1/2022.acl-long.133`; arXiv `2203.00249` | full text (PDF) | readable-prior-art |
| 36 | A. Sarhangzadeh, T. Watanabe | 2024 | Alignment-Based Decoding Policy for Low-Latency and Anticipation-Free Neural Japanese Input Method Editors | Findings of ACL 2024 | DOI `10.18653/v1/2024.findings-acl.479` | full text (PDF) | readable-prior-art |
| 37 | A. Hard, K. Rao, R. Mathews, S. Ramaswamy, et al. | 2018 | Federated Learning for Mobile Keyboard Prediction | arXiv | arXiv `1811.03604` | full text (PDF) | readable-prior-art |
| 38 | K. Tanaka-Ishii | 2006 | Word-based predictive text entry using adaptive language models | Natural Language Engineering | DOI `10.1017/s1351324905004080` | abstract | readable-prior-art |
| 39 | B. Krause, E. Kahembwe, I. Murray, S. Renals | 2017 | Dynamic Evaluation of Neural Sequence Models | ICML 2017 | arXiv `1709.07432` | abstract | readable-prior-art |
| 40 | S. Yoon, H. Yun, Y. Kim, G. Park, K. Jung | 2017 | Efficient Transfer Learning Schemes for Personalized Language Modeling using Recurrent Neural Network | arXiv | arXiv `1701.03578` | full text (PDF) | readable-prior-art |
| 41 | L. Shao, S. Mantravadi, T. Manzini, A. Buendia, et al. | 2020 | Examination and Extension of Strategies for Improving Personalized Language Modeling via Interpolation | NLI 2020 (ACL workshop) | DOI `10.18653/v1/2020.nli-1.3` | abstract (PDF) | readable-prior-art |
| 42 | C. Welch, C. Gu, J. K. Kummerfeld, V. Pérez-Rosas, et al. | 2022 | Leveraging Similar Users for Personalized Language Modeling with Limited Data | ACL 2022 | DOI `10.18653/v1/2022.acl-long.122` | full text (PDF) | readable-prior-art |
| 43 | S. Lee, J. Lee, G. Lee | 2019 | Diagnosing and Coping with Mode Errors in Korean-English Dual-language Keyboard | CHI 2019 | DOI `10.1145/3290605.3300255` | abstract (in-tree record) | readable-prior-art |

**What the precedents say about 90 %:** where top-1 reaches 90 % it is on large in-domain text/models and complete words or sentences — kana-kanji 92.2 % precision / 92.4 % recall on 39,764 human-annotated BCCWJ sentences with word/class n-gram features (Tokunaga et al.), 94.58 % precision / 6.04 % CER but 48.6 % exact-sentence accuracy on 4.8M training samples (Sarhangzadeh & Watanabe), and a
simulated touchscreen decoder at 94.3 % word accuracy rising to 95.4 % with LM personalization (Fowler et al.). Where top-1 is below 90 %: older homonym disambiguation 79.6 %, Chinese Pinyin GPT 76.55
% perfect / 22.22 % abbreviated (best 84.78 % / 37.06 %), online Pinyin top-1 MIU 71.32 % (top-5 89.7 %), and Gboard next-word recall 12.5–15.8 % (its live decoder reports a 4.5–7 % residual Words
Modified Ratio, not top-1 conversion). This case is a per-typed-prefix binary Hangul-vs-Latin decision on a physical keyboard, under a 0.92 % wrong-mode base rate, with a public training register
different from the maintainer's and an evaluation-only log; the readable set contains no result on that per-keystroke binary physical-keyboard decision.
