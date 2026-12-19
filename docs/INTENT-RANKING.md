# INTENT-RANKING — feasibility of one small per-keystroke ranker

Status: **feasibility study for issue #424, not a ruling.** Whether hunmin adopts
the approach, and how the open tickets below are rewritten if it does, are the
maintainer's rulings after this study. This document adds no behaviour, no
candidate window, no REQ id, no SPEC entry, and no ABI change. Raw personal text
is not in this document, this repository, or the reports; only counts, ratios,
timings and bibliographic identifiers are carried here.

## 0. Contract

- **Request.** Measure whether a small per-keystroke ranker can offer at most one
  script candidate only when it is likely right, at the maintainer's size and
  latency limits, using only the maintainer's existing captures; compare candidate
  engine designs; record literature and product prior art; and design a local
  learning loop from misses.
- **Kind of work.** Measurement, documentation and decision-support (not design
  approval, not implementation).
- **Deliverables.** This document and a pull request whose body says `Refs #424`
  (the maintainer closes a feasibility issue after ruling). Prototypes and
  measurement artefacts live outside the repository with `meta.json` beside each
  artefact.
- **Not done.** No change to `libhunmin/`, `frontends/`, the ABI, layout data,
  goldens or any SPEC; no new window or setting; no retraining or shipping a
  model; no new logs collected; no prompt sheets; no edits to the other tickets;
  no verdict.
- **Question.** None asked; the adoption decision is the maintainer's ruling on
  #424.

### Evidence grades

The four grades are `docs/MODES-MEASUREMENT.md` §5 rule 7:
`engine-measured`, `readable-prior-art`, `reported`, `unverifiable-here`. Here
`engine-measured` marks a figure measured on this machine from the named artefact
(the log analysis or the C prototype; it is never a population claim), as in the
#367 measurement record. `readable-prior-art` marks a literature abstract or
full-text record with its read depth stated. `reported` marks the maintainer's
own experience or a product/vendor self-report. `unverifiable-here` marks a fact
this machine cannot measure (commercial product internals, live candidate-window
behaviour, editor hints absent from the capture).

## 1. The maintainer's words (issue #424, 2026-12-19, verbatim)

> "뭔가 복잡한 기능을 계속 추가해 가기 보다는, 추론 엔진을 사용하고, 후보창을 사용해서 구현하는 게 낫지 않을까 생각되네?"

> "꼭 필요한 시점에 떠야 하고, 그리고 그게 정확해야 해. 여기서 정확이라는 건 아직 비율을 말하기 이르지만 1번으로 제시하는 후보가 90% 이상으로 채택되는 후보여야 하고 그걸 선택하는 비용이 아주 작아야 해. 즉 일상적으로 공백문자를 입력하면 그것이 선택되고, tab이나 다른 키를 사용해서 선택할 일이 거의 없어야 한다는 거지."

> "추론 엔진이 작아야 하는 건 맞아. 필요하면 아주 작은 LLM을 만들어도 되지만, 지금 이 PC 환경에서 내가 입력하는 속도에 맞춰서 응답을 할 수 있는 정도의 성능을 갖춰야 해. 매우 어려운 목표지? 그래서 간단한 neural network(CNN 같은 종류)로 표현하거나, table 기반으로 동작할 수 있으면 좋겠지."

> "내 생각은 이 방식으로 접근할 수 있을지 좀더 확인해 보고, 그게 적절하다면 다른 티켓들을 수정하는 거야."

Addition (2026-12-19, maintainer):

> "보여주는 것과 선택하는 것은 기준이 달라야 할 거야. 의도한 것과 다른 모드에서 입력하는 것으로 추정되면 일단 보여줘야 해. 이건 특히 네가 추천한 단어가 사용자의 의도가 아니었을 때, 그것을 인지하고 정정할 수 있는 가능성을 열어두기 때문이야. 처음에는 추천의 정확도가 낮을 거니까, 꼭 필요할 거야."

> "그리고 추천이 틀렸던 기록을 기반으로 학습할 수 있는 길도 열어 두어야 할 것 같아. 이건 입력기의 사용 환경에서 지속적으로 개선되는 결과로 이어지기를 바라는 거야."

The constraints that follow, as stated in the issue: appear only when needed;
top candidate accepted 90 % or more; selecting costs almost nothing (acceptance
rides space/punctuation/next word, not a separate key); answers at typing speed
on this PC (about 1–2 ms per decision, keys 100–200 ms apart); small engine
(table-based or a small neural network, nothing needing a service or large
model); no prompt sheets. The addition separates **show** (err toward showing when
the input looks typed in the wrong mode) from **accept** (stricter bar: an offered
candidate taken as typed should be right 90 % or more) and asks for a local
learning loop from misses.

## 2. In-tree prior art (checked first)

Nothing below is copied into new code; facts and shapes only.

- **`docs/MODES-PRIOR-ART.md` §1–§4** already records the candidate-vs-commit
  prior art: Mozc, Rime, ibus-hangul and fcitx5-hangul; predictions are
  candidates, never a rewrite; the composing word's in-place candidate list is the
  existing hanja path; Rime handles a mixed Latin shape by a pattern; `Tab` has a
  host job in the surveyed systems and our Linux host behaviour with a candidate
  list open was not measured; none of the three Korean IMEs had an automatic
  script switch. This study does not duplicate those source readings.
- **`docs/USABILITY-0.4-PLAN.md` §1.3, §4, §5, §8, §9** fixes the constraints:
  no cross-product comparison, local-only personal logs, one person/small sample;
  candidate-family catalogue; candidate selection cost can flip the sign of a
  saving (MacKenzie 2002, full-text model); aggressive suggestions can worsen
  average time (Quinn & Zhai 2016, abstract); Gboard's published metrics and their
  limits (§8.3); no absolute pass line was found (§8); personalisation and
  lightweight language-ID are design inputs (§9), with privacy and revert rules.
- **`docs/TOUCH-GEOMETRY.md` §1–§5** covers where presses land and the personal
  offset prior art; it is about touch-target geometry, not script ranking, and
  does not supply an intent-precision measurement.
- **`docs/ANDROID-KOREAN-IME-SURVEY.md` §1–§6** records the open-source Android
  keyboards' composition, symbol pages and candidate/picker surfaces (fcitx5-android
  is the closest thin-frontend architecture). It found no Hangul intent ranker and
  no per-application hint source.
- **`docs/SPEC-MODES.md`** fixes the current judgement: `english_valid` is an
  English dictionary lookup, `hangul_valid` is a syllable-structure test;
  `ReqMode8` switches only when exactly one side is valid, otherwise keeps the
  current mode; `ReqMode9` is the three-key guard; `E6` / the measured 2026-11-24
  `judge_hold` record the per-key display flips (the conditional ticket is #295).
  This study does not propose changing those requirements.
- **`docs/MODES-MEASUREMENT.md` §1.6** fixes intent as the word finally accepted
  and discomfort as the path to it (engine rewrite then undone); §2.5 defines the
  flip unit; §5 rule 7 supplies the evidence grades; §6 records what retired
  material does not settle. **`docs/trace-spec.md`** defines the personal-key
  dialect (`in`, `commit`, `preedit`, `judged`, `mode`, `lang`, `t`, `flush`); the
  Windows capture used here predates some fields, and the Android capture carries
  no `t`/`mode`/`started`.
- **`docs/PLAN-0.5.md` §2** already carries `P05-LID`, `P05-TYPO`,
  `P05-AC-GATE`, `P05-AC-POLICY`, `P05-AC-LEX`, `P05-AC-UI` and `P05-T2-CARRY`;
  it records LDE and fastText LID.176 as `readable-prior-art` (abstract/metadata).
  No new row is added here: #424 is the open question and the ruling gate; if the
  approach is adopted, the existing rows' gates are rewritten by the maintainer.
- **Existing tools** that supply the vocabulary used here:
  `tools/personal-log-words.py` (accepted word = intent; judged rewrite undone),
  `tools/personal-log-flips.py` (flip counter and replay),
  `tools/modes-dict-probe.py` (dictionary coverage and memory pricing) and
  `tools/input-cost.py` (press cost). The #367 measurement record established that
  the Android capture has no clock and no `judged` field.

What is new in this study is the per-keystroke measurement on the Windows capture
and the C latency prototypes; the prior-art survey and the measurement vocabulary
are reused rather than re-derived.

## 3. Literature and product search

Method: searches and metadata verification against OpenAlex, Crossref and arXiv
on 2026-12-19; every identifier below was checked against the resolver on that
date. Read depth is what was actually read for this study unless the row says
`in-tree` (a full-text read already recorded in an in-tree document, reused here).
No code was copied and no dataset or licence-bearing corpus was downloaded.

| # | area | source (author, year, title, venue) | identifier | read depth | grade | what it gives this study |
|---|---|---|---|---|---|---|
| L1 | (a) keystroke saving / selection cost | I. Scott MacKenzie, 2002, *KSPC (Keystrokes per Character) as a Characteristic of Text Entry Techniques*, MobileHCI 2002, LNCS 2411, pp. 195–210 | DOI `10.1007/3-540-45756-9_16` | full text (model), in-tree record `docs/USABILITY-0.4-PLAN.md` §8.2; metadata re-verified | `readable-prior-art` | keystroke-saving models and the basis for pricing selection cost; candidate count >2 on a keypad turned net loss in the in-tree record |
| L2 | (a) | Philip Quinn, Shumin Zhai, 2016, *A Cost-Benefit Study of Text Entry Suggestion Interaction*, CHI 2016 | DOI `10.1145/2858036.2858305` | abstract | `readable-prior-art` | suggestion assertiveness trades keyboard actions against attention/evaluation; more aggressive suggestions can worsen average time |
| L3 | (a) | Quentin Roy, Sébastien Berlioux, Géry Casiez, Daniel Vogel, 2021, *Typing Efficiency and Suggestion Accuracy Influence the Benefits and Adoption of Word Suggestions*, CHI 2021 | DOI `10.1145/3411764.3445725` | abstract | `readable-prior-art` | suggestion accuracy interacts with typing efficiency and device; desktop differs from tablet/phone |
| L4 | (a) | Tianshi Li, Philip Quinn, Shumin Zhai, 2023, *C-PAK: Correcting and Completing Variable-Length Prefix-Based Abbreviated Keystrokes*, ACM TOCHI | DOI `10.1145/3544101` | abstract | `readable-prior-art` | variable-length prefix abbreviations priced against a 1.3M n-gram / 164k-word keyboard; shows the n-gram memory scale a prefix-expansion design carries |
| L5 | (b) prediction / personalisation | Ronald Rosenfeld, 1994, *A hybrid approach to adaptive statistical language modeling*, HLT '94 workshop | DOI `10.3115/1075812.1075827` | abstract | `readable-prior-art` | adaptive language modelling with a selective unigram cache, conditional bigram cache and static trigram; cache-based adaptation is established prior art |
| L6 | (b) | Joshua T. Goodman, 2001, *A bit of progress in language modeling*, Computer Speech & Language 15(4) | DOI `10.1006/csla.2001.0174` | abstract | `readable-prior-art` | combinations of caching, higher-order n-grams, skipping, Kneser-Ney and clustering; the memory/quality trade-off is a known design axis |
| L7 | (b) | Andrew Fowler, Kurt Partridge, Ciprian Chelba, Xiaojun Bi, Tom Ouyang, Shumin Zhai, 2015, *Effects of Language Modeling and its Personalization on Touchscreen Typing Performance*, CHI 2015 | DOI `10.1145/2702123.2702503` | abstract | `readable-prior-art` | closed-loop touchscreen typing evaluation with a large background LM and a personalisation method; personalisation of the LM is a measured product-side technique |
| L8 | (b) product | Yanxiang Zhang, Yuanbo Zhang, Haicheng Sun, Yun Wang, Gary Sivek, Shumin Zhai, 2024, *Neural Search Space in Gboard Decoder*, EMNLP 2024 Industry Track | DOI `10.18653/v1/2024.emnlp-industry.93` | abstract | `readable-prior-art` | Gboard Decoder swaps an n-gram search space for a neural LM under device-size constraints; the product team reports gains, not independent reproduction |
| L9 | (b) product | Gary Sivek, Michael Riley, 2022, *Spatial Model Personalization in Gboard*, Proc. ACM HCI 6 (MobileHCI) | DOI `10.1145/3546737` | full text, in-tree record `docs/USABILITY-0.4-PLAN.md` §8.2–§8.3; metadata re-verified | `readable-prior-art` | per-user Gboard adaptation and its published metrics; the in-tree record also states which quality/selection/latency metrics are and are not reported |
| L10 | (c) character n-gram LID / lightweight selector | Sourabh Vasant Gothe, Sourav Ghosh, Sharmila Mani, Guggilla Bhanodai, Ankur Agarwal, Chandramouli Sanchi, 2021, *Language Detection Engine for Multilingual Texting on Mobile Devices*, arXiv:2101.03963 | arXiv `2101.03963` | abstract | `readable-prior-art` | LDE fuses character n-grams with a logistic-regression selector and reports 25.91 µs average mobile inference, 94.5 % / 98 % accuracy on code-switched data; the authors' abstract figures, not reproduced here |
| L11 | (c) | Marco Lui, Timothy Baldwin, 2014, *Accurate Language Identification of Twitter Messages*, LASM 2014 workshop (EACL) | DOI `10.3115/v1/w14-1303` | abstract | `readable-prior-art` | off-the-shelf language identification on short, noisy messages; short text and spelling variation are the known weakness |
| L12 | (c) | Aaron Jaech, George Mulcaire, Shobhit Hathi, Mari Ostendorf, Noah A. Smith, 2016, *Hierarchical Character-Word Models for Language Identification*, SocialNLP 2016 | DOI `10.18653/v1/w16-6212` | abstract | `readable-prior-art` | character and contextualised word representations for short social-media text; code-switching is called out |
| L13 | (c) | Laurie Burchell, Alexandra Birch, Nikolay Bogoychev, Kenneth Heafield, 2023, *An Open Dataset and Model for Language Identification*, ACL 2023 Short Papers | DOI `10.18653/v1/2023.acl-short.75` | abstract | `readable-prior-art` | open 201-language LID model, 0.93 macro-F1 and 0.033 % false-positive rate in the authors' report; still a general language-ID model, not a Hangul-vs-Latin keystroke decision |
| L14 | (c) | Armand Joulin, Edouard Grave, Piotr Bojanowski, Tomas Mikolov, 2016, *Bag of Tricks for Efficient Text Classification*, arXiv:1607.01759 | arXiv `1607.01759` | abstract | `readable-prior-art` | fastText's linear bag-of-n-grams baseline is orders of magnitude cheaper than deep models; the prior art behind the "small table/linear selector" direction |
| L15 | (d) abstention | C. Chow, 1970, *On optimum recognition error and reject tradeoff*, IEEE Transactions on Information Theory | DOI `10.1109/TIT.1970.1054406` | abstract | `readable-prior-art` | optimal rejection rule and error/reject tradeoff; the foundation of confidence-threshold abstention |
| L16 | (d) | Yonatan Geifman, Ran El-Yaniv, 2017, *Selective Classification for Deep Neural Networks*, NeurIPS 2017 | arXiv `1705.08500` | abstract | `readable-prior-art` | a selective classifier can target a desired risk level by rejecting instances; coverage vs risk is the formal shape of "offer or stay silent" |
| L17 | (d) | Ji Xin, Raphael Tang, Yaoliang Yu, Jimmy Lin, 2021, *The Art of Abstention: Selective Prediction and Error Regularization for Natural Language Processing*, ACL-IJCNLP 2021 | DOI `10.18653/v1/2021.acl-long.84` | abstract | `readable-prior-art` | selective prediction for NLP; compares confidence estimators and shows confidence quality matters separately from raw accuracy |
| L18 | (d) | Eric Horvitz, 1999, *Principles of mixed-initiative user interfaces*, CHI 1999 | DOI `10.1145/302979.303030` | abstract | `readable-prior-art` | mixed-initiative timing and uncertainty: acting/showing should weigh the cost of a wrong action against the benefit of being right |

**Product search.** The in-tree `docs/MODES-PRIOR-ART.md` source readings of
Mozc, Rime, ibus-hangul and fcitx5-hangul stand and are not repeated here.
Published product-side evidence found in this pass is L8 (Gboard Decoder),
L9 (Gboard personalisation) and the Gboard metrics discussion in
`docs/USABILITY-0.4-PLAN.md` §8.3. First-party documentation from SwiftKey,
Apple, Samsung or Gboard on their exact showing/acceptance thresholds was not
retrieved in this pass; claims about those settings are `unverifiable-here`, not
inferred from product marketing. The L10 authors report mobile IME context, but
the paper is treated as literature, not as a shipping-product audit. No product
claims are used as measurements.

What the literature establishes for the design space: selection/attention cost is
real and can cancel keystroke savings (L1–L3); adaptive/cache language models and
personalisation have a long history with an explicit memory/quality trade-off
(L5–L9); lightweight character n-gram plus linear-selector LID is credible at
microsecond latency on mobile but its reported accuracy is on longer
multilingual text, not a two-script word-in-flight decision (L10–L14); and
abstention is a risk/coverage trade-off with no universal accuracy threshold
that can replace measuring the local cost of a wrong offer and the local baseline
(L15–L18). No Korean-specific per-keystroke intent-ranker result was found in the
readable set.

## 4. Candidate engines compared as designs

The three designs are compared, not chosen. Latency was measured on this PC with
a standalone C inference prototype (`latency-prototype.c`, external, compiled with
`gcc 16.2.0 -O2 -Wall -Wextra`), on an AMD Ryzen 7 7840U (8 cores / 16 logical
CPUs), using `QueryPerformanceCounter`, 20,000 warm-up decisions, 7 trials each,
and median of the 7 trials; table and linear ran 1,000,000 decisions per trial,
the CNN 100,000. Inputs and weights were synthetic; the measurement is inference
only — feature extraction from the engine/editor, dictionary I/O, composition and
UI are excluded. The method and `meta.json` are beside the artefact outside the
repository.

| engine | parameters | memory | measured latency on this PC (`engine-measured`, prototype) | data needed | measured precision / offer on the log (`engine-measured`) | revert path |
|---|---|---|---|---|---|---|
| **table lookup + hand-set rule** | 16,384-slot open-addressed table (16 B/slot); rule is fixed constants | 256 KiB table | median **4.82 ns** (min 4.80, max 4.88) per decision | hand-authored prefix/word script table plus the fixed rule; no training loop; existing `en-US.json` and a Hangul word/prefix list if used | test split at score threshold 4: **offer rate 13.89 %, top-1 precision 99.11 %**; at threshold 0: offer 100 %, precision 84.45 %; Latin offered at threshold 4: 12, 41.67 % precision (see §6.3) | table is a versioned data artefact outside the ABI; remove/replace the table file or turn the feature flag OFF; no engine rewrite |
| **linear scorer over fixed features** | 16 features + bias = **17 float32 weights** in the latency prototype (68 B); the log scorer used 14 named features + bias = 15 weights | **68 B** weights (feature constants/dictionaries separate) | median **7.12 ns** (min 6.69, max 8.41) per decision | fixed feature list (dictionary membership in each script, syllable-structure validity, prefix/word history, recency; editor hint and application are not in this capture); weights trained on the person's earlier log; shipped `en-US.json` (118,150 entries) for Latin membership | natural prior, threshold 0.95: **offer rate 97.43 %, top-1 precision 98.14 %**, 0 Latin offered; threshold 0.5: offer 100 %, precision 97.54 %, 15 Latin offered (80 % of them right); equal-class-weight diagnostic, threshold 0.9: offer 10.42 %, precision 95.78 %, 45 Latin offered (48.89 % right) (§6.3) | swap or delete the versioned local weight file; reset to the seed snapshot; feature flag OFF; no ABI change |
| **small character CNN** (embedding 128×8, conv1d 8→16 kernel 3, max-pool, dense 16→1) | **1,441** float32 parameters (1024 embedding + 384 conv + 16 conv bias + 16 dense + 1 dense bias) | **5,764 B** fp32; 16-character sequence | median **818.67 ns** (min 805.32, max 829.96) per decision, i.e. about 0.82 µs | character/jamo sequences plus final-kept script labels from the person's log; much more labelled data than the 1,465 training slots here, especially Latin examples; quantisation optional | **not trained in this study**; synthetic weights only, so no precision/offer figure is claimed for the CNN | versioned local model file + feature flag OFF; keep previous model snapshot and reset to seed; no ABI change |

**Latency against the budget.** The maintainer's limit is about 1–2 ms per
decision (1,000,000–2,000,000 ns). All three prototypes are orders of magnitude
below it (`engine-measured`, prototype inference only): the table is ~4.8 ns, the
linear scorer ~7.1 ns and the CNN ~819 ns. On this PC the within-word inter-key
gap has median 109 ms and 90th percentile 203 ms (`engine-measured`, §6.2), so
even the CNN is about 0.0008 ms, roughly 0.0004 % of the median gap; the 1–2 ms
budget itself is ~100–200× the median gap. The unknown part is not the arithmetic
of these designs but feature extraction, dictionary lookup, model loading and UI
rendering; none of that is included in the prototype number.

**Data and revert notes.** The table and linear designs can be reverted by
removing/replacing a small versioned data file or weights file and turning the
feature OFF; neither needs an ABI symbol or a core branch. The CNN has the most
parameters and the most data risk (`engine-measured` training-split counts here
are only 1,465 word slots, of which 18 are Latin; test has 25 Latin slots of 823),
and its training/inference path is heavier to revert because a model file and
feature version must be kept together — a previous snapshot and reset-OFF path
are therefore mandatory if it is ever tried. Editor hint and application features
are listed as intended inputs in the issue, but neither is present in the
existing personal-key capture; their value is `unverifiable-here` until a
surface supplies them (TSF's input-scope work is a separate lane, and the issue's
out-of-scope line forbids a behavior change here).

**What the measured precision/offer says (finding, not verdict).** On the test
split, Hangul is **97.38 %** of the 5,680 decision points (5,531/5,680) and
**96.96 %** of the 823 word slots (798/823) (`engine-measured`). An always-Hangul
rule therefore already has 97.38 % top-1 precision at 100 % offer rate on these
decision points. The natural linear scorer mostly learns that prior: at
threshold 0.95 it offers on 97.43 % of points with 98.14 % top-1 precision and
offers no Latin point; at threshold 0.5 it offers all points with 97.54 %
precision and catches only 12 of 149 Latin points (15 offered, 80 % right;
Latin recall 8.05 %). The equal-class-weight diagnostic can raise Latin offers
but its Latin precision is only 48.89 % at threshold 0.9 (45 offered; 22 right)
and overall precision 95.78 % at 10.42 % offer rate. The hand-set table rule at
threshold 4 has 99.11 % overall precision at 13.89 % offer rate because it
abstains on most ambiguous prefixes, while its Latin offered precision is
41.67 % (12 offered, 5 right). These figures are an upper-bound style offline
estimate from completed words, not a live acceptance rate; they show that on this
capture the 90 % number is carried by the Hangul class prior, not by a working
Latin detector.

## 5. Show criterion, accept criterion, learning loop

The maintainer's addition separates two decisions that one threshold would
conflate. The design below keeps them separate; the measured numbers are from the
test split (5,680 decision points; sessions 4–6) with the natural linear scorer
unless stated, and each is `engine-measured` on this capture.

### 5.1 Show criterion

A candidate is offered only as a **non-modal other-script reading** of the word
in flight. Let `p_other = P(intended script != current logged mode)` be the
scorer's probability that the final kept word is in the opposite script from the
mode that produced the keys so far. Show when `p_other >= show_threshold` with a
low threshold, so the ranker errs toward showing while it is young. The offered
candidate is the other-script reading; it "would have been right" exactly when
the word the person finally kept is in that other script.

Wrong-mode exposure in this test split is rare: **24 of 5,680 decision points
(0.42 %)** have final kept script different from the logged mode (6
Hangul→Latin, 18 Latin→Hangul; `engine-measured`). The show sweep is therefore
honest about a small positive population:

| show threshold | show rate | shown points | shown right | share of shown that would have been right | wrong-mode points covered | grade |
|---|---:|---:|---:|---:|---:|---|
| 0.01 | 24.79 % | 1,408 | 21 | 1.49 % | 21 / 24 | `engine-measured` |
| 0.05 | 4.54 % | 258 | 20 | 7.75 % | 20 / 24 | `engine-measured` |
| 0.10 | 3.24 % | 184 | 17 | 9.24 % | 17 / 24 | `engine-measured` |
| 0.20 (illustrative low bar) | 2.82 % | 160 | 17 | 10.62 % | 17 / 24 | `engine-measured` |
| 0.50 | 2.57 % | 146 | 15 | 10.27 % | 15 / 24 | `engine-measured` |

The two numbers the addition asks for, at the illustrative low show threshold
0.20, are **show rate 2.82 %** and **share of shown candidates that would have
been right 10.62 %** (17/160; `engine-measured`). Lowering the threshold to 0.01
raises coverage but lowers shown precision to 1.49 %; the sweep is the trade-off,
not a ruling.

**Cost of a wrong offer.** Declared shape: a show is a preview beside the
composing word, not an insertion and not a mode change; continuing to type (or
space) dismisses it without a selection key, so the declared key cost of a wrong
show is **0 selection keystrokes plus one glance**. The glance/attention cost is
not measurable from this capture: it has no display/offer events and no candidate
window ever existed (`unverifiable-here`). If a wrong candidate is *accepted*
instead, the repair is deletion + retyping; the capture gives context, not an
offer-attributable cost: **2,587** BackSpace/Delete events in 23,895 events
(10.8 %), **1,408** inside 335 labeled word slots, median **3** deletions per
affected slot (`engine-measured`, all existing corrections, not caused by this
ranker since no offers existed). No glance-time or one-selection-key cost is
estimated here.

### 5.2 Accept criterion

Accept (the offered other-script reading is taken as typed on space/punctuation/
next word, i.e. without Tab or a dedicated selection key) uses a stricter bar:
an accepted candidate should be right at least 90 % of the time, and that bar
must be validated on the offer population. On the test split with the show
threshold fixed at 0.20, the linear scorer's accept sweep on the mismatch path is:

| accept threshold | accepted points | accept rate | accepted precision | share of shown accepted | grade |
|---|---:|---:|---:|---:|---|
| 0.50 | 146 | 2.57 % | 10.27 % | 91.25 % | `engine-measured` |
| 0.90 | 129 | 2.27 % | 11.63 % | 80.63 % | `engine-measured` |
| 0.95 | 112 | 1.97 % | 11.61 % | 70.00 % | `engine-measured` |

No accept threshold reaches 90 % accepted precision on the training split's
mismatch path either (`engine-measured`; the selected threshold is `none`). This
is consistent with the 24-point wrong-mode base rate: the capture's logged mode
already matches the final kept word on 99.58 % of decision points (`engine-measured`), so the
mismatch offers are mostly false alarms and the present capture cannot demonstrate
the 90 % accept bar on the path where the candidate is needed. On the *general*
top-1 script offer path the linear scorer is above 90 % precision
(97.54–98.14 % across confidence 0.5–0.95; §6.3) only because the Hangul prior is
97.38 % — that is not the same statement as a 90 % wrong-mode accept rate.
Acceptance must ride the keys already in use: space, punctuation or moving to the
next word takes the offered text; Tab is never required in this design, and the
cost of a separate selection key was not measured (`unverifiable-here`; no
candidate window in the capture).

### 5.3 Learning loop from misses

Design only; nothing was implemented, retrained or collected, and no record is
added to the tree. The loop stays on the device and obeys
`docs/USABILITY-0.4-PLAN.md` §4 (personal data local, no export, no raw log in
the repository, off/reset path required).

- **Record per offer (device-local, bounded ring buffer).** Append one local
  record per offered candidate in the per-user application data directory, not in
  the repository and never uploaded: session/local time bucket, model version,
  feature vector (the fixed numeric features plus a local hash/opaque key for
  word/prefix entries, never plain text exported), current mode, offered script
  candidate, `p_other`, whether it was shown and whether it was auto-accepted,
  and the next action classified from the following keys/boundary: kept (space or
  continued typing with the offered reading), dismissed (continued in the other
  reading / space without accepting), deleted/retyped, switched mode, explicitly
  selected, or unknown/ambiguous. The label is the accepted word's final script
  at the next boundary, exactly the `docs/MODES-MEASUREMENT.md` §1.6 model. Cap the buffer (for example a
  rolling window of offers) and provide clear/off controls; no security-field
  events are recorded.
- **How an update is made.** At a word boundary with a clear outcome, update the
  local weights or table entries with a bounded step: for the linear scorer a
  regularised logistic/SGD step with capped learning rate and weight range,
  with class-balanced or replay weighting so the Hangul prior does not drown the
  rare Latin/correction examples; for the table design bounded increment/decrement
  of prefix/word counts with decay and a maximum entry count; for the CNN design
  periodical on-device fine-tuning (or last-layer-only updates) from the local
  sequence record, with compute budget and a user-triggerable retrain because it
  is the most expensive to update and revert. Ambiguous outcomes update nothing.
- **Revert.** Before each update keep the previous weights/table snapshot and a
  monotonically increasing model version; expose reset-to-seed and feature OFF;
  automatically roll back to the previous snapshot if rolling accepted precision
  falls below 90 % or wrong accepts/undo rate exceeds the configured limit. The
  model/version marker travels with every offer record so a regression can be
  attributed to a version, and no update leaves the machine.
- **How improvement is measured.** On later input, not the update batch itself:
  per-version rolling precision of *accepted* offers (the ≥90 % bar), show rate,
  share of shown candidates that would have been right, dismissal/undo cost,
  wrong-mode recall, and correction cost, compared with OFF, with the previous
  model version and against the majority-script baseline; a time split (train on
  earlier local records, test on later ones, as in §6.3) runs continuously on the
  device. An update is kept only if accepted precision stays above the bar and
  net time to final accepted text does not regress; the measurement cannot be
  validated until a candidate window and its offer events exist.

## 6. Log measurements (this PC, existing captures only)

### 6.1 Capture, unit and time split

The Windows personal-key capture supplied for #424 was analysed at its
2026-12-19 snapshot (`windows.trace`, snapshot SHA-256 `c2090256…`,
23,902 lines; `engine-measured` on this capture). It is **7 meta sessions**,
**23,895 events**, from session starts 2026-12-18T15:03:14Z through
2026-12-19T04:05:01Z; the layout is `sin3-p2-basic` with `us-qwerty` Latin. No
new log was collected and no prompt sheet was used. The Android captures under
the #367 measurement directory were inspected and not used for time split or
timing: `e3.trace`/`ui.trace` have no `t` on any record, no `mode`, and no
`meta.started` (pre-KP27 shape; 0 of 6,862 engine records carry `t` or `mode`;
`engine-measured` inspection, matching the #367 record).

Word slots were segmented at boundary keys (space, Enter, function keys,
delete outside composition, and consumed punctuation that commits the word).
A slot's label is the script of the word the person finally kept; slots with
mixed script (35) or no script at all (87) were excluded, leaving **2,288
labeled slots**: **2,245 Hangul** and **43 Latin** (`engine-measured`). One
decision point is each typed key inside a labeled slot after its prefix has any
letter/Hangul (71 punctuation/number-only points skipped), giving **16,124
decision points** (`engine-measured`). The time split is by session, not within
a session: **train = sessions 0–3** (2026-12-18T15:03:14Z through
2026-12-19T01:54:39Z; 1,465 labeled slots: 1,447 Hangul, 18 Latin; 10,444
decision points: 10,337 Hangul, 107 Latin), **test = sessions 4–6**
(2026-12-19T01:59:08Z onward; 823 labeled slots: 798 Hangul, 25 Latin; 5,680
decision points: 5,531 Hangul, 149 Latin) (`engine-measured`). The linear scorer
is logistic regression over 14 named features plus bias (15 weights total)
trained only on the train split; the table score is a fixed hand-set
linear rule over the same feature classes; the equal-class-weight linear scorer
is a diagnostic, not a deployable calibration. Train vocabulary built from the
person's earlier slots is 890 Hangul word forms and 13 Latin word forms
(`engine-measured`); the shipped English dictionary has 118,150 entries and
266,787 distinct prefixes (`engine-measured` from `libhunmin/data/modes/en-US.json`).

No raw text, typed word or key string is in the result JSON or this document.

### 6.2 Inter-key gap distribution

Gaps are differences of the monotonic `t` (milliseconds) between consecutive
records within each of the 7 sessions; cross-session boundaries are excluded.
Percentiles are nearest-rank (`engine-measured`, this capture).

| series | n | median | 90th percentile | 95th | 99th | max |
|---|---:|---:|---:|---:|---:|---:|
| all consecutive events within a session | 23,888 | **110 ms** | **359 ms** | 687 ms | 4,594 ms | 1,430,453 ms |
| active gaps (≤5,000 ms) | 23,671 | **110 ms** | **343 ms** | 578 ms | 2,172 ms | 4,985 ms |
| within-word key-to-key | 14,387 | **109 ms** | **203 ms** | 359 ms | 1,640 ms | 304,453 ms |

The budget reference in the issue (keys 100–200 ms apart) matches the within-word
median **109 ms** and 90th percentile **203 ms**; the all-event active 90th
percentile is 343 ms. Even a 1–2 ms decision is therefore a tiny fraction of a
typical gap, so the prototype arithmetic (§4) is not the feasibility bottleneck;
the gap distribution includes long pauses (max 1,430,453 ms) and is not a
claim about other people.

### 6.3 Top-1 script decision: precision and offer rate

All rows are on the **test split** (sessions 4–6, 5,680 decision points; 149
Latin / 5,531 Hangul; `engine-measured`). "Offer" means the ranker outputs its
top-1 script reading when its confidence (maximum class probability for the
linear scorer, absolute score for the table) is at least the stated threshold;
"precision" is the share of offered points whose top-1 script equals the
person's final kept word's script. The majority baseline has **97.38 %**
precision at 100 % offer rate (word-level 798/823 = 96.96 %).

| engine / setting | threshold | offer rate | top-1 precision | Latin offered | Latin offered precision | grade |
|---|---|---:|---:|---:|---:|---|
| majority Hangul | — | 100 % | 97.38 % | 0 | — | `engine-measured` |
| table hand rule | score 0 | 100 % | 84.45 % | 890 | 8.76 % | `engine-measured` |
| table hand rule | score 4 | 13.89 % | 99.11 % | 12 | 41.67 % | `engine-measured` |
| linear, natural prior | 0.50 | 100 % | 97.54 % | 15 | 80.00 % | `engine-measured` |
| linear, natural prior | 0.90 | 99.03 % | 97.85 % | 2 | 50.00 % | `engine-measured` |
| linear, natural prior | 0.95 | 97.43 % | 98.14 % | 0 | — | `engine-measured` |
| linear, equal-class diagnostic | 0.80 | 39.37 % | 92.26 % | 203 | 24.14 % | `engine-measured` |
| linear, equal-class diagnostic | 0.90 | 10.42 % | 95.78 % | 45 | 48.89 % | `engine-measured` |

At a 0.95 threshold the natural linear scorer achieves **97.43 % offer rate and
98.14 % top-1 precision**; at 0.90 it achieves **99.03 % and 97.85 %**; at 0.50
it achieves **100 % and 97.54 %** (`engine-measured`). Those numbers are above
the maintainer's 90 % acceptance figure but are dominated by the Hangul share:
Latin recall at threshold 0.50 is 12/149 = 8.05 %, and at 0.90 it is 1/149 =
0.67 % (`engine-measured`). The hand-set table rule's threshold 4 gives 99.11 %
precision at a 13.89 % offer rate, with 5/149 = 3.36 % Latin recall
(`engine-measured`). Word-level results are similar (823 test slots: natural
linear threshold 0.90 offers on 816/823 = 99.15 % with 797/816 = 97.67 %
precision, 1 Latin offered; equal-class diagnostic threshold 0.90 offers on
161/823 = 19.56 % with 161/161 = 100 % precision, 4 Latin offered;
`engine-measured`). The train/test split is by time and session, so a
same-session repetition cannot leak into the test figures; per test session at
threshold 0.90 the natural scorer's offer/precision is session 4 99.06 %/96.84 %,
session 5 98.71 %/97.39 %, session 6 99.37 %/98.98 % (`engine-measured`).

### 6.4 Why the Latin class is hard in this capture

Only 43 of 2,288 labeled slots (test 25/823) are Latin (`engine-measured`), and the Latin-typed
material in this capture is often short/uppercase strings that are absent from
the shipped dictionary or seen only once. The linear features can tell a
well-formed Hangul prefix from random letters weakly at early prefixes, but
prefix membership in the English dictionary is common for many Hangul key
sequences too; the 890-word/13-word train vocabulary gives little Latin history.
That is an observation about this capture, not a claim that a ranker cannot be
built: more logged material, per-prefix calibration, case/shift features, or an
editor/application hint would change the feature set (§4), and none is measured
here.

## 7. What the log cannot tell

- **Live acceptance rate of an offered candidate.** There was no candidate
  window and no offer event in the capture; the snapshot records only
  `in`, `commit`, `preedit`, `mode`, `t` and `consumed` (no `judged`, no `lang`,
  no offer/shown/selected/dismissed field). The offline label is the final kept
  word, which is an upper-bound-style proxy, not the acceptance rate of a shown
  candidate in use. `unverifiable-here` until a candidate window or instrumented
  offer event exists.
- **The 90 % accept bar on the wrong-mode path.** Only 24 of 5,680 test points
  (0.42 %) have final kept script different from the logged mode, and shown
  precision is 10.62 % at show threshold 0.20; no accept threshold reached 90 %
  on train (`engine-measured`). This capture cannot validate a 90 % accept bar for wrong-mode offers.
  The general top-1 precision is high only because Hangul is 97.38 % of decision
  points; the majority baseline already gets 97.38 % (`engine-measured`).
- **Cost of a glance, a Tab/selection key, or display flips caused by offers.**
  No display/offer timestamps exist; the declared 0-key dismiss and one-glance
  cost is a design statement, not a measurement. No new session, prompt sheet or
  candidate window was created.
- **Editor hint and application identity.** They are absent from the personal-key
  dialect/capture and from the existing Android capture, so their contribution is
  `unverifiable-here`. The engine also currently receives only `(base, shift)` in
  the trace vocabulary; a hint path is a separate frontend/spec subject.
- **Android timing and per-session split.** The Android files under the #367
  measurement directory have no per-record `t`, no `mode`, and no `meta.started`;
  the #367 record measured 0 of 150 sessions time-attributable (`engine-measured`).
  They were therefore not used for inter-key gaps or a time split; only the
  Windows capture provides those (`engine-measured` inspection).
- **Population claims and per-person generality.** One person, one machine, one
  capture; the train vocabulary is 890 Hangul forms and 13 Latin forms. No
  absolute pass line or "minimum accuracy to beat typing" is derivable from this
  capture alone; it needs a paired before/after time measurement with a real
  offered candidate, as `docs/USABILITY-0.4-PLAN.md` §5/§8 already says.
- **CNN accuracy/precision and online learning improvement.** The CNN prototype
  has synthetic weights and only measured latency; no CNN precision or learning
  loop update was trained or run. The proposed learning loop needs offer records
  and a candidate window that do not exist yet.
- **Mixed-script tokens and non-script slots.** 35 mixed-script slots and 87
  no-script slots were excluded because the binary Hangul-vs-Latin label is
  undefined for them; their treatment belongs to the design ruling, not this
  measurement.
- **What this does not decide.** Every figure here is a measurement input. Whether
  to adopt the ranker, which engine if any, whether Table/linear/CNN, how the
  show/accept thresholds are set, and how the tickets are rewritten remain the
  maintainer's ruling.

## 8. Open tickets whose wording would change if the approach is adopted (not edited)

If the maintainer adopts the intent-ranking approach, these open tickets would
need wording changes; this study lists them and does not edit them.

- **#339 — `[engine] T2 design comparison: hint / explicit trigger / stem+particle`.**
  The three-design comparison would be re-framed around the ranker's show/accept
  policy: the "hint" arm becomes the non-modal show path with the 90 % accept bar,
  "explicit trigger" becomes non-auto selection, and the case set reports show
  rate, shown precision and wrong-mode coverage in addition to `T*`/U2.
- **#307 — `[engine] domain modes: analyze explicit working modes and command-line support`.**
  Domain modes would become optional context/history features or recommendations
  feeding the single ranker (one rule, one state) rather than a new mode state or
  ABI surface; the options A–D would be rewritten around what context the ranker
  consumes and how it is reverted.
- **#308 — `[engine] autocomplete during typing: scope, data source, and change surface`.**
  Its unresolved "when to show / what to suggest / how many / selection" questions
  would be stated as one shared candidate policy with the ranker: show vs accept
  thresholds, single candidate, one local lexicon/history source, and the offer
  record that the learning loop needs, instead of a separate autocomplete policy.
- **#295 — `[0.4] T2-3 G3 expectability`.**
  Because the ranker's show is a non-modal candidate and not a mid-word rewrite,
  #295's display-flip wording ("mid-word flip count at equal pool share",
  `judge_hold`) would become either a candidate-show/dismissal expectability
  measurement (no rewrite, no flip) or close as "no display flip to measure",
  conditional on #339's ruling; the flip-rate and `judge_hold` gate wording would
  no longer apply.

## 9. Reproduce

Artefacts and their `meta.json` files are outside the repository in the
`intent-ranking-2026-12-19/` measurement directory, beside the maintainer's
captures (raw text stays on this machine and is not in the repository):

```sh
# log measurements (log path is an argument, never hardcoded)
python3 <measurement-dir>/measure_intent.py --log <windows.trace> \
    --sim build/hunmin-sim.exe --data libhunmin/data \
    --en-dict libhunmin/data/modes/en-US.json \
    --out <measurement-dir>/intent-measurements.json

# latency prototype (synthetic inputs and weights; no personal data)
<measurement-dir>/latency-prototype.exe 100000
```

The document check is `python3 tools/docs-lint.py` (this worktree's document
check; pass `--build-dir build` when a configured build directory exists).

## Round 2 (2026-12-19) — public data, larger model, local adaptation

Status: **second-round measurement for issue #424, not a ruling.** This section
adds no behaviour, candidate window, REQ id, SPEC entry or ABI change; it changes
no ticket. Round-1 sections above are unchanged. Raw personal text stays on this
machine; this document, the PR and the reports carry counts, ratios, timings and
bibliographic/provenance identifiers only. The round-2 artefacts live outside the
repository with a `meta.json` beside each artefact.

### R2.0 The maintainer ruling (issue #424, 2026-12-19, verbatim)

> "그럼 CNN보다는 좀 더 큰 모델을 만들면 어때? 그리고 학습의 소스는 단순히 지금 내 trace만이 아니라 AI Hub 같은 곳에서 가져온 정보를 사용하면 좋겠는데? 특히 command line 이나 프로그래밍 언어 종류는 AI Hub 만으로는 부족할 거야."

> "그래. 공개자료로 최대한 해보자. 더 수집할 자료는 없니?"

Linux-compute ruling quoted from the round-2 handoff note (2026-12-19):

> "분석에 cpu나 gpu 활용이 필요하면 리눅스 환경에 연결해서 사용해"

Scope as stated in the issue: (A) a data inventory with verified licences;
(B) training pairs built without anyone typing, using the repository replay
tools; (C) a character transformer with KV cache at about 1, 10 and 100 million
parameters, measured on this PC and evaluated on the round-1 test split; (D) a
public-data base model with one on-device adaptation step. No accounts were
created and no terms were accepted on the maintainer's behalf; no data with
ShareAlike terms or bulk corpora were put in the repository; no upstream code
was copied (behaviour facts and self-written prototypes only).

### R2.1 A — Data inventory with verified licences

The full machine-readable inventory, including the exact quote and URL where each
licence was read, is external `inventory.json`; every fetched directory has a
`meta.json` written by `fetch_public_data.py`. Licence facts below were read from
the source itself (publisher page, repository `LICENSE`, or API licence record),
with grade `readable-prior-art` for that source reading; measurements of what was
downloaded are `engine-measured` on this PC.

| source | category / contains | size / where it lives | licence as stated by the source (where read) | usable here | why / account step |
|---|---|---|---|---|---|
| tldr-pages | shell + Korean command descriptions; English and `pages.ko` Markdown pages | `tldr-main.tar.gz` 7,280,439 B + `LICENSE.md`; outside repo | **CC-BY 4.0** content, **MIT** `scripts/` (`tldr` `LICENSE.md`: "This work is licensed under the Creative Commons Attribution 4.0 International License (CC-BY)") | yes | public tarball, no account; attribution kept in meta |
| man-pages 6.20 | Linux manual pages sections 1–8 (command/option/synopsis tokens) | tarball 1,914,692 B + `README.txt`; outside repo | **mixed free/open-source per page** (`README`: "Several free/open source licenses. See the <LICENSES/> directory, and the comment at the top of each source file") | yes, identifier/synopsis tokens only | kernel.org tarball, no account; not used as prose because per-page licence varies |
| ko.wikipedia (category intros) | 271 Korean article intros from 9 deterministic categories (83,421 chars) | `kowiki-intros.jsonl` 236,431 B; outside repo | **CC BY-SA 4.0** and GFDL (`foundation.wikimedia.org` Terms of Use: text submitted is licensed CC BY-SA 4.0 and GFDL) | yes, outside repo (ShareAlike) | MediaWiki API, no account; intro-only sample, not a random/representative corpus |
| Wikipedia edit histories | latest 500 namespace-0 recentchanges records (edit comments, sizes, timestamps, ids; no diffs) | `kowiki-recentchanges-500.json` 130,462 B; outside repo | **CC BY-SA 4.0** / GFDL (same Wikimedia Terms URL) | yes for inspection (ShareAlike) | API sample only; not used as training corpus in this pass |
| Stack Exchange API sample | 100 newest-activity questions with bodies each from `unix.stackexchange` and `stackoverflow` | two JSON files, 275,044 B + 232,931 B; outside repo | **CC BY-SA 4.0** for post-2018-05-02 contributions (`stackoverflow.com/help/licensing`: "Content contributed on or after 2018-05-02 (UTC) is distributed under the terms of CC BY-SA 4.0") | yes, outside repo (ShareAlike) | public API without key/account; one page, not a data dump; code blocks inside posts may carry their own terms |
| Python documentation (stdlib module index) | `py-modindex.html` module names + `about.html`/`license.html` provenance | HTML files 89,581 + 16,651 + 95,023 B; outside repo | **PSF License Version 2; examples/recipes additionally 0BSD** (`docs.python.org/3/about.html`: "This page is licensed under the Python Software Foundation License Version 2. Examples, recipes, and other code in the documentation are additionally licensed under the Zero Clause BSD License.") | yes | public docs, no account |
| Rust standard library documentation | `std/all.html` item index names | HTML 144,634 B; outside repo | **Apache-2.0 OR MIT** (`rust-lang.org/policies/licenses`: "The Rust Programming Language and all other official projects, including this website, are generally dual-licensed: Apache License, Version 2.0 MIT license") | yes | public docs, no account |
| psf/requests | Python HTTP library source; identifier tokens only | tarball 3,333,709 B + licence file; outside repo | **Apache-2.0** (`api.github.com/repos/psf/requests/license`: "Apache License 2.0"; LICENSE "Apache License Version 2.0, January 2004") | yes | public tarball, no account; no code copied into tools |
| pallets/flask | Python framework source; identifier tokens only | tarball 740,087 B + licence file; outside repo | **BSD-3-Clause** (GitHub license API: BSD 3-Clause "New" or "Revised" License; LICENSE "Redistribution and use in source and binary forms...") | yes | public tarball, no account; no code copied |
| mathiasbynens/dotfiles | configuration/dotfile examples; keys and command tokens | tarball 43,265 B + licence file; outside repo | **MIT** (GitHub license API: MIT License; LICENSE "Permission is hereby granted, free of charge...") | yes | public tarball, no account; no code copied |
| 국립국어원 모두의 말뭉치 (National Institute of Korean Language corpus portal) | Korean corpora requested through the portal | not downloaded | portal terms + per-corpus conditions; terms page (`corpus.korean.go.kr/boards/termsInfo.do`) says major services require membership ("누리집의 주요 서비스를 이용할 수 있는 자격은 회원에게만 주어집니다") | needs account | **manual step:** sign in, accept per-corpus terms, then download outside the repo; no account/terms accepted here |
| 국립국어원 누리집 public materials | site materials under 공공누리 (KOGL) types 0–4 and AI type | not downloaded | **공공누리 types + AI 유형**; copyright policy page (`korean.go.kr` `page_id=P000189`): use permitted under Copyright Act Art. 24-2 with per-item KOGL type; AI유형 = "인공지능 학습 가능" | possible per item (not fetched here) | public policy permits use; no specific corpus selected; per-item KOGL type must be checked (type 4 prohibits commercial/derivative use) |
| AI Hub 624 / 119 (and other AI Hub corpora) | Korean records / web data, including the mixed-script web data this repo already cites | not downloaded (bulk, approval-gated) | **AI Hub data usage policy**: redistribution/transfer requires approval ("제공 받은 AI데이터 등을 수행기관 등과 한국지능정보사회진흥원의 승인을 받지 않은 다른 법인, 단체 또는 개인에게 열람하게 하거나 제공, 양도, 대여, 판매하여서는 안됩니다"); commercial sale requires separate consultation (`aihub.or.kr` `usagepolicy.do`) | needs account | **manual step:** 회원가입/login, prior data approval per `tools/fetch-aihub.sh`, then outside repo only; no account/terms accepted |
| 한국어기초사전 via spellcheck-ko/korean-dict-nikl | Korean dictionary dump / existing krdict table | existing in-tree table; dump outside repo (368 MB XML) | **CC BY-SA 2.0 KR** (`libhunmin/data/krdict/LICENSE.md`) | yes, already in-tree (ShareAlike isolated) | ShareAlike data stays in its isolated directory / outside repo; not re-downloaded |
| KLDP forum/blog/wiki (kldp-772) | repository-recorded typed Korean posts rating corpus | not on this machine | **no reuse permission found** (`docs/MODES-GATES.md` records no licence/terms/copyright notice on checked pages) | excluded | no reuse permission in the earlier probe; not re-fetched or used |
| PyPI simple package index | HTML package-name index; observed ~50.2 MB for one GET (probe only) | not kept | **no single dataset licence**; PSF ToS (`policies.python.org/pypi.org/Terms-of-Service/`) says "You retain ownership of and responsibility for Your Content" and per-package licences vary | excluded | no explicit bulk-dataset licence; not used in training |
| npm registry / package metadata | JSON package metadata; per-package `license` field | sampled endpoint only, no fixed dump | **per-package metadata; no dataset licence in npm Terms** (`docs.npmjs.com/policies/terms/`) | excluded | no explicit bulk-data licence; not used in training |
| crates.io index | crate metadata index (README: sparse HTTP API + git repository) | not downloaded | **no licence field** returned by GitHub API for `rust-lang/crates.io-index`; per-crate licences vary | excluded | no explicit index licence; not used in training |
| OpenJDK class library source (`openjdk/jdk`) | OpenJDK source repository; API names live in source tree | not downloaded | **GPL-2.0** (`api.github.com/repos/openjdk/jdk/license`: "GNU General Public License v2.0"; LICENSE "The GNU General Public License (GPL) Version 2, June 1991") | excluded for this pass | copyleft source; code identifiers covered by Python/Rust docs and permissive OSS; no download |
| 국립국어원 2003 usage-frequency survey | Korean form/count frequency list used in earlier rounds | not on this machine (no local copy found) | **Type 1 attribution (제1유형 출처표시)** as recorded in `docs/MODES-MEASUREMENT.md` §4; source file itself not fetched | not obtained | no direct public file URL located in this pass; manual follow-up; repository record only |

**Fetched artefact list, size and SHA-256** (`engine-measured`; 18 files, all
outside the repository; every `data/<slug>/` directory also carries `meta.json`
written by `fetch_public_data.py`):

```
size_bytes  sha256                                                            file
1572        826498c9793c53709035760c33bd6681e48380d34031320447febe675420ef4d  data/tldr/LICENSE.md
7280439     1adcd7b9e9637980004170b785b680e2cba644243c1a78c2508fd1765fc9bdfc  data/tldr/tldr-main.tar.gz
1914692     180f0d16a2142dd9671760ac0afeadcc25e861f695eb420293e1206a87ca083f  data/man_pages/man-pages-6.20.tar.xz
3870        f2e1352b9d3cdf7b1b0b6e020fa1709ceb5c7c300146ba8498e00d8623e6fa0f  data/man_pages/README.txt
236431      cc3f4196e879583674bd2573a33a86eeb70c003188e9eb0aa453bc928dfa0857  data/kowiki/kowiki-intros.jsonl
130462      5a9e650e1abc33d66a3953a7703fe655bb94ba07e0c5591fbe49e878a6bd2083  data/wikimedia_edits/kowiki-recentchanges-500.json
275044      3c8190c677a5fe38f3e72178bdb91304d6383f62312df4a30cd48182b7c7082b  data/stackexchange/unix.stackexchange-questions.json
232931      74bb21fdb47fc8951fdb308b1b37a981d6fa39651915d4e3bb379036ce8590b6  data/stackexchange/stackoverflow-questions.json
89581       55acef58346b6e5439617371298fda0669bbcbb09ed0594d1116d70d3e789711  data/python_docs/py-modindex.html
16651       7596a08b2149ebd89e247811856b674026f28ebfea5a91046144f0db5e5dba38  data/python_docs/about.html
95023       b8017743dce11a757851c450f94c024b2562169e39cbcd21a13cd72c139861db  data/python_docs/license.html
144634      68995763f6767a983aa9b3cebc7a161f9fdc59fc0e02fba965dbf46d3d7d44ce  data/rust_docs/std-all.html
10142       09e8a9bcec8067104652c168685ab0931e7868f9c8284b66f5ae6edae5f1130b  data/requests/LICENSE.repo.txt
3333709     264c330fd982b7c9235ae9e1756c56df7dc8413d2a054d48069cbdeebe10d679  data/requests/requests-main.tar.gz
1475        489a8e1108509ed98a37bb983e11e0f7e1d31f0bd8f99a79c8448e7ff37d07ea  data/flask/LICENSE.repo.txt
740087      71ce28b1543be3fbbd58774f1c7dbc693f481600583ef762134f1cf0354fbe42  data/flask/flask-main.tar.gz
1077        483acb265f182907d1caf6cff9c16c96f31325ed23792832cc5d8b12d5f88c8a  data/dotfiles/LICENSE.repo.txt
43265       1247a17e3f00c8c6ca0d6bd293f231e37a0f9aa73c2980ba4f685bc2314951dc  data/dotfiles/dotfiles-main.tar.gz
```

**Licence question about learned weights.** The inventory quotes the source
licences (CC-BY 4.0 tldr, CC-BY-SA 4.0 kowiki/Stack Exchange/Wikimedia, PSF-2.0,
Apache-2.0, MIT, BSD-3-Clause). Whether trained weights derived from CC-BY-SA
data are acceptable for the intended distribution is a maintainer/legal question,
not answered here: `unverifiable-here` (no legal ruling and no redistribution of
derived weights in this study). ShareAlike sources were kept outside the
repository; no bulk corpus was committed.

### R2.2 B — Public training pairs, built with repository replay tools

`build_training_pairs.py` read only the public artefacts above and wrote
`training/pairs.npz`, `training/vocab.json` and `training/pairs.npz.meta.json`
outside the repository. **Nobody typed supplied text.** Latin tokens were mapped
to physical keys through the repository's `libhunmin/data/layouts/us-qwerty.json`
and fed to `hunmin-sim --batch --layout sin3-p2-basic` to obtain what they look
like while typed on the Hangul layout; Korean tokens were typed through the
repository jamo probe (`tools/jamo-keytable.py` via `tools/modes-metrics.py`) and
verified by `hunmin-sim --batch`. Each example is the NFD Hangul-layout rendering
of the keystroke prefix, labelled 0 (Hangul) or 1 (Latin) — the same
representation for both classes, so a wrong-mode Latin token is seen as the
Hangul-layout characters it produces.

| training-set quantity | value | grade |
|---|---:|---|
| decision points (one per keystroke prefix) | **79,926** | `engine-measured` |
| class split | **40,004** Hangul / **39,922** Latin (balanced by selection) | `engine-measured` |
| token forms used | **4,889** Korean / **6,219** Latin (selected deterministically by descending frequency, then token) | `engine-measured` |
| unique token forms before selection | 22,192 Korean / 93,465 Latin | `engine-measured` |
| vocabulary / max sequence length | 126 characters (+ pad 0, unk 1) / 27 NFD characters | `engine-measured` |
| excluded | 84 empty prefixes; unselected 17,303 Korean and 87,246 Latin unique forms; 0 key/render mismatches | `engine-measured` |

Unique-token source counts before selection (`engine-measured`): tldr-en 72,975
Latin, tldr-ko 14,081 Korean, man-pages 18,511 Latin, kowiki 9,429 Korean,
stackexchange-unix 4,330 Latin, stackexchange-so 4,207 Latin, python-docs 309
Latin, rust-std 83 Latin, requests 2,008 Latin, flask 2,414 Latin, dotfiles
3,708 Latin. Selection capped at 40,000 decision points per class.

What the training set does **not** represent (`does_not_represent` in its meta):
typed-message or the maintainer's own usage distribution; real-proportion Korean
or code-domain frequencies (classes are balanced by construction); a held-out
public validation split (the evaluation target is the maintainer's log test
split, evaluated on this machine only); leading-`/`, path, flag and punctuation
forms are outside the token regex and therefore absent from the training pairs;
English/Latin tokens are synthetic wrong-mode renderings, not observed
wrong-mode events. The Korean sources are encyclopedic intros and terse command
descriptions, not chat or typed messages.

### R2.3 C — Larger model: character transformer with KV cache

`model_lib.py` writes a self-contained causal character transformer with an
incremental `decode_step` that keeps per-layer K/V caches and appends the new
key's computation instead of recomputing the prefix; PyTorch 2.16.0+cpu is used
only as the tensor/autograd library. Three sizes were instantiated at the study's
proposed dimensions; `measure_latency_round2.py` measured per-keystroke decode
latency **on this PC** (AMD Ryzen 7 7840U, 8 threads, float32, batch 1,
`inference_mode`, pre-filled KV cache, `time.perf_counter_ns` around one
`decode_step`, 7 trials × 30 steps per context,
median of trial timings; tokenisation, feature extraction, model loading and UI
excluded). Method detail is beside the result in its `meta.json`.

| model size | parameters | parameter memory fp32 | KV cache at context 16 / 32 (B=1) | median decode latency, context 8 / 16 | grade |
|---|---:|---:|---:|---:|---|
| ~1M (`d=128`, 5 layers, 4 heads, ff=512) | **1,011,714** | 4.05 MB | 81,920 / 163,840 B | **1.087 / 1.064 ms** (context 1: 1.029 ms) | `engine-measured` |
| ~10M (`d=384`, 6 layers, 6 heads, ff=1536) | **10,709,762** | 42.84 MB | 294,912 / 589,824 B | **5.219 / 4.939 ms** (context 1: 5.100 ms) | `engine-measured` |
| ~100M (`d=768`, 14 layers, 12 heads, ff=3072) | **99,356,162** | 397.42 MB | 1,376,256 / 2,752,512 B | **26.537 / 26.561 ms** (context 1: 27.671 ms) | `engine-measured` |

Method: one trial = 30 repeated `decode_step` calls on the same cached context
(mean nanoseconds per step), 7 trials per context length, median of the 7 trials
reported; warm-up 3 calls per context; 1M weights were the trained public
checkpoint, 10M/100M were freshly initialised (latency independent of values).
On this PC only the ~1M model is within the maintainer's 1–2 ms per-decision
target; ~10M is ~2.5–5× over and ~100M ~13–27× over in this unoptimised
float32 PyTorch CPU prototype. The round-1 C prototypes remain far smaller/faster
(table 4.82 ns, linear 7.12 ns, CNN 818.67 ns per decision, `engine-measured`,
round 1 §4); the comparison is not apples-to-apples on framework overhead, but
the transformer figures show the size order directly.

**Public base training.** `train_public.py` trained on B only (CPU, 8 threads,
seed 424, AdamW + cosine, batch 128; transformer 1M 3 epochs, lr 1e-3, 383.7 s;
CNN 1,458 params 8 epochs, 10.3 s). In-sample public accuracy (same B, not a
held-out validation; `engine-measured`): transformer 1M 94.08 % (Hangul 96.71 %,
Latin 91.45 %), CNN 93.81 % (Hangul 95.90 %, Latin 91.71 %). **10M and 100M were
not trained or accuracy-evaluated**; they were instantiated only for the latency
and memory rows above (100M would be ~100× the 1M CPU cost; their accuracy is
`unverifiable-here` in this pass).

### R2.4 D — Public base model and one on-device adaptation step

**Capture and split.** The round-2 local analysis used a snapshot of the
maintainer's Windows personal-key log at SHA-256 `05ccec2e…` on this PC only
(`engine-measured`, 24,575 events, 7 sessions). Sessions 0–3 are the unchanged
training sessions (10,444 decision points: 10,337 Hangul, 107 Latin); sessions
4–6 are the test split (6,103 decision points: 5,883 Hangul, 220 Latin, 56
wrong-mode points where final kept script differs from logged mode). **The
capture grew since the round-1 analysis** (session 6 grew: round 1 had 23,895
events and 5,680 test points); the split definition is the same sessions 0–3 /
4–6, and the round-1 table/linear baselines were recomputed on this same snapshot
for comparability. Test OOV characters against the public vocabulary were 0.277 %
(`engine-measured`).

**First-run defect and correction.** The first `eval_local.py` run fed **28 of
the 6,103 test points** (Latin-mode points inside Hangul-labelled slots) as a
single pad token because round-1 `replay_hangul` only replayed slots whose final
label was Latin; the model therefore did not see the Hangul-layout prefix for
those wrong-mode points. An independent review found this; the script now
replays the canonical Hangul-layout prefix for **every** slot/point exactly as
the training pairs are built (test empty inputs after the fix: 0; 2 train points
empty; 2 points over the 27-char cap truncated; `engine-measured`). No training
data was changed; all figures below are the **corrected** run, superseding the
earlier first-run figures.

**Local adaptation.** Starting from the public checkpoints, `eval_local.py` ran
one local fine-tune epoch over the earlier sessions 0–3 on this PC only (10,444
points, chronological batches of 128, natural label distribution, AdamW,
transformer lr 1e-4 / 11.7 s, CNN lr 5e-4 / 0.2 s). No personal-log data,
derived inputs or adapted weights were uploaded or sent to the Linux environment;
the public base checkpoints contain no personal log data. The adaptation train
accuracy after the local pass was 97.40 % (transformer) / 95.57 % (CNN)
(`engine-measured` on this PC). The machine's majority-Hangul test baseline is
**96.40 %** top-1 accuracy (5,883/6,103).

**Wrong-mode recall and shown-candidate precision at show threshold 0.20**
(primary comparison; `p_other = P(final kept script != current logged mode)`,
show when `p_other >= 0.20`, offered candidate = other-script reading; all
figures `engine-measured` on this PC, corrected canonical inputs):

| model | training / arm | show rate | shown (right) | shown-candidate precision | wrong-mode recall | top-1 accuracy |
|---|---|---:|---:|---:|---:|---:|
| table, round-1 hand rule | fixed rule; no training | 38.41 % | 2,344 (14) | 0.60 % | 25.00 % | 83.98 % |
| linear, round-1 features | trained on log sessions 0–3 (personal/adapted baseline) | 3.47 % | 212 (29) | 13.68 % | 51.79 % | 96.84 % |
| CNN (1,458 params) | public B base only | 22.40 % | 1,367 (28) | 2.05 % | 50.00 % | 91.79 % |
| CNN (1,458 params) | + one local adaptation epoch | 11.83 % | 722 (28) | 3.88 % | 50.00 % | 96.21 % |
| transformer 1M (1,011,714 params) | public B base only | 20.91 % | 1,276 (30) | 2.35 % | 53.57 % | 92.69 % |
| transformer 1M (1,011,714 params) | + one local adaptation epoch | 3.29 % | 201 (25) | **12.44 %** | **44.64 %** | 97.64 % |

The wrong-mode points are 56/6,103 (0.92 %): 28 Hangul→Latin and 28
Latin→Hangul. The base public models show many false alarms (below the 96.40 %
majority accuracy; 2.35 % / 2.05 % shown precision); local adaptation reduces
the show rate and raises top-1 accuracy above the majority baseline (97.64 %
transformer; 96.21 % CNN) and raises shown precision to 12.44 % (transformer) /
3.88 % (CNN), but **no model reaches the maintainer's 90 % accept/shown bar on
the wrong-mode path**.

**Accept check at threshold 0.90** (`p_other >= 0.90`; all `engine-measured`,
corrected canonical inputs):

| model / arm | accepted | accept rate | accepted precision | wrong-mode recall |
|---|---:|---:|---:|---:|
| transformer 1M base | 150 | 2.46 % | 12.67 % | 33.93 % |
| transformer 1M adapted | 103 | 1.69 % | **22.33 %** | 41.07 % |
| CNN base | 153 | 2.51 % | 11.11 % | 30.36 % |
| CNN adapted | 94 | 1.54 % | 18.09 % | 30.36 % |
| linear round-1 | 161 | 2.64 % | 14.29 % | 41.07 % |
| table round-1 | 887 | 14.53 % | 1.13 % | 17.86 % |

The adapted 1M transformer's show sweep (threshold 0.05→0.70) gives shown
precision 4.67 → 18.60 % and wrong-mode recall 50.00 → 42.86 % (`engine-measured`);
the highest shown precision observed in the sweep is still far below 90 %. The
result is consistent with round 1: the 90 % figure is carried by the Hangul
prior, not by a working wrong-mode detector on this capture; `unverifiable-here`
whether more personal/history data or a different threshold would reach it —
this capture has only 56 wrong-mode test points.

### R2.5 What could not be obtained, and why

- **GPU/Linux compute check (`unverifiable-here` for GPU use; finding: no GPU
  used).** The paired Linux environment `lancolga-remote` (and the saved
  `Bonkeun-Desktop` entry, which resolved to the same host `Bonkeun-Desktop`)
  has an NVIDIA GeForce RTX 3070 device node and driver libraries, but
  `nvidia-smi` fails with `Failed to initialize NVML: Driver/library version
  mismatch` (NVML library version 620.73); the host reported AMD Ryzen 5 2600
  (6 cores) and Python 3.14 without torch. No GPU compute was therefore planned
  or used; public training ran on this PC's CPU. No personal log or log-derived
  data was sent to any Linux environment (`engine-measured` host check,
  2026-12-19).
- **Gated Korean sources.** 국립국어원 모두의 말뭉치 (membership only), AI Hub
  624/119 (login + prior approval + no redistribution), and the 국립국어원 public
  materials (per-item KOGL type check) were inventoried but not downloaded; no
  account was created and no terms accepted. KLDP (no reuse permission found)
  and the 2003 usage-frequency survey (not present on this machine; no direct file URL
  located) were not used.
- **Package indexes.** PyPI simple, npm registry metadata and crates.io index
  are reachable without an account, but each lacked an explicit bulk-dataset
  licence permitting training use in this pass; OpenJDK source is GPL-2.0 and
  was not needed; all were excluded from training.
- **No redistributable typed-message Korean corpus** was available
  account-free: the Korean training sources are Wikipedia intros and tldr
  Korean command descriptions, so the base model's Korean distribution is
  encyclopedic/command-help, not chat or typed messages.
- **Larger-model accuracy.** 10M and 100M were only timed/memory-measured, not
  trained to convergence or accuracy-evaluated; at 4.94 ms / 26.56 ms per
  decode step (before any optimisation) they already exceed the 1–2 ms target
  on this PC.
- **Coverage of command/path forms.** The Latin token regex excludes leading
  `/`, paths, flags and most punctuation, so `/update`-style and path/flag
  training forms are absent from B even though the model may generalise to
  fixed cases; this is a coverage gap for the next pass, not a measured accuracy
  claim here.
- **Live acceptance and glance cost** remain unmeasured: no candidate window,
  no offer events, no new logs, no prompt sheets; and no trainable 100M accuracy
  result exists in this pass.

### R2.6 Reproduce and round-2 artefacts

Round-2 artefacts and their `meta.json` files are outside the repository in the
`intent-ranking-round2-2026-12-19/` measurement directory. Fetched public
artefacts and hashes are listed in R2.1; generated artefacts with sizes and
SHA-256 (`engine-measured`):

```
size_bytes  sha256                                                            file
264679      666db62151ad29de767eab703b5c4eb9ef4b3645b2e0331042d914b10e26b95d  training/pairs.npz
882         a09e1b3025e4943ab3ad1c0c2415dc7c1538e24676d10cb7546888ecab0b10bc  training/vocab.json
6672        54730ab2b97dd86d022f9422c986e9a6d71b6128900ec07ad22be7dc5c8e5d66  training/keytable-sin3-p2-basic.json
4071501     bed2c93485531903441a9d74dc23de4ab1dc316e6eb039fc585cb6e7eea664a0  checkpoints/transformer_1m_public.pt
10554       a60e0f6ef07e8f2b40b794a4e96c004444bbcb6b17af8ec9accc0f1509953327  checkpoints/cnn_public.pt
2128        2817eca8f25e8f08e6bf33bdd950f78162c520fa0e594d0d0f25ce363bb810d9  checkpoints/public_training_results.json
3793        e3bb2cc4ea7f8b0c13927fcc45be5f957fd13266358b416b6a37aeb0eceb05f8  latency-round2-results.json
21104       4c9eac12635db7f796979bf950b42a754c6b7c9da70e8f286602a9fbeeb5a5ac  local-eval-results.json
```

Reproduce (all paths are arguments; no personal path is hardcoded, and the local
evaluation/adapter step stays on this machine):

```sh
# A+B: fetch public data and build pairs (public data only)
python3 <round2-dir>/fetch_public_data.py --out <round2-dir>
PYTHONPATH=<round2-dir>/pydeps python3 <round2-dir>/build_training_pairs.py \
    --out <round2-dir> --repo <worktree> --target-per-class 40000
# C: train public models and measure this PC's latency
PYTHONPATH=<round2-dir>/pydeps python3 <round2-dir>/train_public.py --dir <round2-dir>
PYTHONPATH=<round2-dir>/pydeps python3 <round2-dir>/measure_latency_round2.py --dir <round2-dir>
# D: local-only evaluation + one local adaptation epoch (never upload the log)
PYTHONPATH=<round2-dir>/pydeps python3 <round2-dir>/eval_local.py --dir <round2-dir> \
    --repo <worktree> --round1-dir <round1-dir> --log <windows.trace.snapshot>
```

The document check is `python3 tools/docs-lint.py --build-dir build` (run it in
a configured worktree; without a build dir omit the flag).

## Round 3 (2026-12-19) — learning target and ranker on the 200,556-pair base

Status: **third-round measurement for issue #432, not a ruling.** This section
adds no behaviour, offer surface, record store, on-device learning, REQ id, SPEC
entry, ABI change, layout-data change or golden change; it changes no ticket.
Raw personal text stays on this machine; this document, the pull request and
the reports carry counts, ratios, timings and provenance identifiers only. The
round-3 artefacts and a `meta.json` beside each artefact live outside the
repository in the `intent-ranking-round3-2026-12-19/` measurement directory.

### R3.1 The learning target for the first question

- **Question.** *Is this word typed in Hangul or in another mode?* One decision
  is made per keystroke prefix while a word is in flight: whether the word the
  person is typing is intended in Hangul or in the other (Latin) script. This is
  the first and only learning question defined so far; a show candidate is the
  other-script reading of the composing prefix, not a rewrite of the word.
- **Label.** The label is **the script of the word the person finally kept** —
  binary `0` Hangul / `1` Latin. A word slot is segmented at a boundary key and
  labelled from the final kept text, not from the intermediate mode; slots with
  mixed script or no script are excluded. Each example is one keystroke prefix
  (a decision point) after the prefix has any letter or Hangul, rendered as the
  canonical Hangul-layout prefix (NFC then NFD). The public base set keeps the
  source kind in `class_id` (Hangul, Latin command, Latin identifier, Latin
  word) but trains the single binary label `label`. The time split is by
  session: sessions 4–6 are the test split (the same 6,103 points as round 2),
  and the personal log is the test set only and never a base training input
  (sessions 0–3 were the round-2 local-adaptation train split; round 3 did not
  adapt on the personal log).
- **Features.** Round 3 models see only the **canonical NFD Hangul-layout
  rendering of the prefix typed so far** — the jamo and literal characters the
  engine would compose on `sin3-p2-basic` if the keys were typed in Hangul mode.
  The architecture decides how those characters become a feature vector: the
  table looks up base-set prefix counts (longest observed prefix fallback plus
  a fixed prior fallback); the linear scorer uses a fixed vector of structural
  features (character-class counts/ratios, complete syllable blocks, trailing
  character class, distinct characters), base hidden-prefix log-counts and
  character-presence indicators; the character CNN and 1M character transformer
  embed the character sequence directly. The current logged mode is not a model
  input; it is used only at decision time to turn `p_latin` into
  `p_other = P(final kept script != current logged mode)`. User-history/prefix
  lexicon, application or domain identity, editor input hints, key timing and
  shift state are **not** in this representation or in the capture; they are
  recorded as future/`unverifiable-here` features, not silently assumed.
- **How the answer is used.** **Show-only and nothing automatic.** The ranker
  only decides whether to *show* a non-modal other-script candidate beside the
  composing word: show when `p_other >= show_threshold`, with a low threshold
  so it errs toward showing while it is young and the person can notice and
  correct a wrong suggestion. The candidate is **accepted by the existing
  space/punctuation/next-word keys** (no Tab or dedicated selection key); it is
  never applied automatically — no mode switch, no commit, no replacement of
  the composing word. Continuing to type or pressing space dismisses a wrong
  show at zero selection keystrokes plus a glance. Acceptance uses a separate,
  stricter rule: the accepted candidate should be right 90 % or more of the
  time on the offer population, and that rule is validated separately from the
  show threshold.
- **What would falsify the approach.** On the same time-split test, with the
  same 6,103 decision points and 56 wrong-mode points and the same show/accept
  definitions, the approach would be falsified as a route to the maintainer's
  criteria if the larger 200,556-pair base set leaves the two numbers that
  matter (wrong-mode recall and shown-candidate precision) no better than round
  2 and no accept threshold approaches 90 % accepted precision on the
  wrong-mode path while false shows stay high. It would equally be falsified if
  high shown/accepted precision is obtained only by abstaining on nearly all
  wrong-mode points (wrong-mode recall near zero), or if the remaining misses
  are concentrated in the maintainer's own vocabulary/context that no available
  local feature supplies — because then a small prefix-only ranker cannot meet
  "show only when needed and an accepted candidate is right 90 % or more" on
  this capture. A negative result is a finding to report, not a ruling; whether
  to continue or change direction remains the maintainer's decision.

### R3.2 Training on the 200,556-pair base set

The base set is the one recorded in `docs/RANKER-DATA.md`: 200,556 decision
points (`60,004` Hangul and `140,552` Latin split across 52,786 command, 51,992
identifier and 35,774 word examples), 24,899 token forms, 133 NFD characters
(135 ids with pad/unk) and maximum NFD prefix length 33. The natural base split
is Latin-heavy (70.1 % Latin), unlike the maintainer's log test split (96.4 %
Hangul); no class reweighting or resampling was applied because the task is to
train on the 200,556 pairs as built. No personal log was read by the trainer.

The round-2 `train_public.py` was adapted to the `pairs.tsv` + `vocab.json`
format (`train_round3.py`): it reads each row's `class_id`, binary `label` and
`char_ids`, reconstructs the NFD character sequence, and trains on this PC's
CPU (8 threads, seed 424, batch 128, AdamW + cosine, cross-entropy). The
character CNN (`CharCNN`, embedding 8 → 16 filters k=3 → max-pool → dense) and
1M character transformer (`CharTransformer`, d=128, 5 layers, 4 heads, ffn=512,
KV cache) keep the round-2 `model_lib.py` architectures and epoch/lr schedule
(CNN 8 epochs at 2e-3; transformer 3 epochs at 1e-3). The table and linear
designs are trained on the same canonical NFD prefix representation: the table
learns prefix counts with a smoothed probability
`p_latin = (latin + prior)/(total + 1)` and a longest observed prefix fallback;
the linear design is a logistic regression over 158 fixed features (structural
character-class/composition features, character-presence indicators for the 133
base characters, and base hidden-prefix log-count/log-odds features). Both
consume the same single prefix sequence as the neural designs.

| design | parameters / size | training time on this PC | final training loss | same-data training accuracy |
|---|---:|---:|---:|---:|
| table (prefix lookup) | 88,686 prefix entries (2 counts each) | **0.16 s** | **0.1912** (in-sample smoothed CE) | 95.81 % |
| linear (158-feature logistic) | 159 weights (158 features + bias) | **40.89 s** | **0.0886** (last-epoch mean BCE) | 95.76 % |
| character CNN | 1,514 parameters | **24.30 s** | **0.0912** (last-epoch mean CE) | 95.40 % |
| 1M transformer | 1,013,378 parameters | **1,292.30 s** (21.5 min; 3 epochs) | **0.0927** (last-epoch mean CE) | 95.49 % |

Training time is wall-clock on this PC (AMD Ryzen 7 7840U, 8 threads); the
transformer's three epoch times were 453.7 s, 871.7 s elapsed at epoch 2 and
1,292.3 s at epoch 3. Final training loss is the last epoch's mean cross-entropy
on the training batches (the table's loss is the in-sample smoothed lookup
cross-entropy, since it has no gradient epochs). These are in-sample figures on
the public base set, not validation accuracy; no held-out public split exists.
Checkpoints, training logs and per-artefact `meta.json` are in the external
round-3 directory.

### R3.3 Evaluation on the round-2 test split, beside round 2

Evaluation reuses the round-2 corrected harness unchanged: the same snapshot
(`sha256 05ccec2e…`), the same slot extraction, the same canonical Hangul-layout
prefix replay for every slot/point, the same sessions 4–6 test split (**6,103
decision points; 56 wrong-mode points, 28 each direction**), the same
`p_other = P(final kept script != current logged mode)` definition and the same
show/accept metric code and thresholds. The live `windows.trace` on this PC has
grown since the round-2 snapshot (it now yields more test points and 69
wrong-mode points); it was intentionally not used here so the comparison keeps
the round-2 6,103 points / 56 wrong-mode split. No raw personal text is in the
results or this document; results carry counts and ratios only.

| design | arm / training data | wrong-mode recall @ show 0.20 | shown precision @ show 0.20 | shown precision @ show 0.50 | wrong-mode recall @ show 0.50 | accepted precision @ accept 0.90 |
|---|---|---:|---:|---:|---:|---:|
| table | round 2 hand rule (fixed, no training) | 25.00 % | 0.60 % | 1.06 % | 17.86 % | 1.13 % |
| table | **round 3 base-trained (200,556 pairs)** | **62.50 %** | **1.29 %** | **3.91 %** | **44.64 %** | **15.48 %** |
| linear | round 2 log sessions 0–3 features | 51.79 % | 13.68 % | 13.76 % | 46.43 % | 14.29 % |
| linear | **round 3 base-trained (200,556 pairs)** | **51.79 %** | **2.33 %** | **4.07 %** | **42.86 %** | **11.92 %** |
| CNN | round 2 public base (79,926 pairs) | 50.00 % | 2.05 % | 4.50 % | 39.29 % | 11.11 % |
| CNN | round 2 public base + local adaptation | 50.00 % | 3.88 % | 10.76 % | 42.86 % | 18.09 % |
| CNN | **round 3 base-trained (200,556 pairs)** | **46.43 %** | **1.98 %** | **3.72 %** | **39.29 %** | **10.96 %** |
| transformer 1M | round 2 public base (79,926 pairs) | 53.57 % | 2.35 % | 5.88 % | 46.43 % | 12.67 % |
| transformer 1M | round 2 public base + local adaptation | 44.64 % | 12.44 % | 17.65 % | 42.86 % | 22.33 % |
| transformer 1M | **round 3 base-trained (200,556 pairs)** | **51.79 %** | **2.23 %** | **4.89 %** | **42.86 %** | **12.75 %** |

Round-2 table/linear were not public-base-trained (the table was a fixed hand
rule and the linear scorer used log sessions 0–3 features); they are shown as
the round-2 reference rows, while round 3 trains all four designs on the
200,556 base pairs. All figures are `engine-measured` on this PC.

**The one-sentence answer.** The larger 200,556-pair base set did not move the
two numbers that matter: on the same 6,103-point test split the base-trained 1M
transformer's wrong-mode recall at show 0.20 went from 53.57 % to 51.79 % and
its shown-candidate precision from 2.35 % to 2.23 % (CNN 50.00 % → 46.43 % and
2.05 % → 1.98 %), and accepted precision at accept 0.90 stayed 11–13 % (round-2
base transformer 12.67 %, round-3 12.75 %), far from the 90 % bar.

### R3.4 Remaining failure cases, by kind (no text)

1. **False shows on normal-mode typing (dominant error).** At show 0.20 the
   round-3 1M transformer shows 1,303 points of which only 29 are wrong-mode
   hits; 1,236 of the 5,855 normal Hangul-mode points and 38 of the 192 normal
   Latin-mode points are false shows (table 2,626 / 51; linear 1,174 / 41; CNN
   1,254 / 32). The public base is Latin-heavy (70.1 %) and the models have no
   context/history, so `p_latin` rises on ordinary Hangul typing; shown
   precision at show 0.20 is 1.3–2.3 % across all four designs, and top-1
   accuracy is 89.4–91.8 %, below the 96.40 % majority-Hangul baseline.
2. **Both wrong-mode directions are missed.** The round-3 transformer misses
   16 of 28 Hangul-mode→Latin-intended points and 11 of 28 Latin-mode→Hangul-
   intended points (table 10 / 11; linear 16 / 11; CNN 16 / 14). The failure is
   not one-sided: Latin commands typed in Hangul mode and Korean words typed in
   Latin mode both remain.
3. **Short prefixes (1–2 NFD characters).** Of the 24 wrong-mode points with
   length 1–2 NFD characters, every design misses 8 (transformer 3
   Hangul→Latin and 5 Latin→Hangul; table/linear/CNN the same split): one or
   two keystrokes do not carry enough evidence before the word shape settles.
4. **Mid/long prefixes and shape classes.** The round-3 transformer's remaining
   misses are 14 Hangul→Latin exact base prefixes plus 2 longer prefixes, and
   11 Latin→Hangul exact base prefixes; by character shape they are mostly
   modern-jamo-only or jamo+compatibility-jamo sequences (`jamo+compat` 7 and
   `modern-jamo` 2 on the Latin→Hangul side; `modern-jamo` 11 and
   `jamo+compat` 5 on the Hangul→Latin side), with a few literal/punctuation
   forms. The base token regex also omits leading `/`, paths, flags and most
   punctuation (`docs/RANKER-DATA.md` gaps).
5. **Not mainly unseen prefixes — vocabulary and distribution mismatch.** 48 of
   the 56 wrong-mode canonical prefixes are exact prefixes present in the public
   base (23/28 Hangul→Latin, 25/28 Latin→Hangul), yet the models still miss
   them; the misses are the maintainer's own vocabulary and typing distribution,
   not merely out-of-vocabulary strings. The base's Korean sources are
   encyclopedic Wikipedia and terse command help, not typed chat, and the base
   is Latin-heavy while the log is Hangul-heavy.
6. **The 90 % accept bar is still out of reach.** At accept 0.90 the four
   round-3 designs accept only 84–151 of 6,103 points and their accepted
   precision is 10.96–15.48 % (wrong-mode recall 23.21–33.93 %); table 15.48 %
   (84 accepted, 13 right), linear 11.92 % (151, 18), transformer 12.75 % (149,
   19), CNN 10.96 % (146, 16). No model or threshold approaches 90 % accepted
   precision on the wrong-mode path.
7. **Measurement limits that remain.** Only 56 wrong-mode test points exist, no
   live candidate window or offer events exist, and editor/application hints,
   personal word history and domain context are absent from the capture
   (`unverifiable-here`); the base has no held-out public validation split and
   its Korean register is not colloquial typing.

### R3.5 Trained 1M model size and per-keystroke latency on this PC

Measured with the round-2 latency method (`measure_latency_round3.py`): AMD
Ryzen 7 7840U, 8 threads, float32, batch 1, `decode_step` with a pre-filled KV
cache, `inference_mode`, 7 trials × 30 steps per context, median of trial
timings; tokenisation, feature extraction, model loading and UI are excluded.
The 1M weights are the round-3 checkpoint trained on the 200,556 base pairs;
the script also instantiated the round-2 10M/100M size references with fresh
weights for comparison.

| model | parameters | checkpoint / memory | KV cache at context 16 (B=1) | median decode latency context 1 / 8 / 16 | grade |
|---|---:|---:|---:|---:|---|
| round-3 1M transformer | **1,013,378** | **4,080,141 B** checkpoint; 4,053,512 B fp32 parameters | 81,920 B | **0.890 / 0.894 / 0.993 ms** | `engine-measured` |
| round-2 1M reference | 1,011,714 | 4,071,501 B checkpoint; 4,046,856 B fp32 parameters | 81,920 B | 1.029 / 1.087 / 1.064 ms | `engine-measured` |

The trained 1M model is within the maintainer's 1–2 ms per-decision budget on
this PC (median ~0.9 ms at context 8 and ~1.0 ms at context 16). The script's
reference rows also gave 10M ~4.61 ms and 100M ~23.2–23.7 ms fresh-initialised.

### R3.6 Reproduce and round-3 artefacts

Round-3 artefacts and a `meta.json` beside each artefact live outside the
repository in `C:/Users/pc/hunmin-measurements/intent-ranking-round3-2026-12-19/`
on this PC only; no raw personal text or personal-log-derived weights are in the
repository. All commands take paths as arguments:

```sh
# train the four designs on the 200,556 base pairs (no personal log read)
PYTHONPATH=<round2-dir>/pydeps python3 <round3-dir>/train_round3.py \
    --base-dir <ranker-base-dir> --out-dir <round3-dir>
# evaluate on the round-2 snapshot (same 6,103 points / 56 wrong-mode; local only)
PYTHONPATH=<round2-dir>/pydeps python3 <round3-dir>/eval_round3.py --dir <round3-dir> \
    --repo <worktree> --round1-dir <round1-dir> \
    --log <round2-dir>/windows.trace.snapshot --base-dir <ranker-base-dir>
# size and latency on this PC
PYTHONPATH=<round2-dir>/pydeps python3 <round3-dir>/measure_latency_round3.py \
    --dir <round3-dir> --base-dir <ranker-base-dir>
```

Artefact files in that directory (sizes and SHA-256 in the final PR report
beside each `meta.json`): `checkpoints/table_round3.json`,
`checkpoints/linear_round3.json`, `checkpoints/cnn_round3.pt`,
`checkpoints/transformer_1m_round3.pt`,
`checkpoints/round3_training_results.json`, `local-eval-round3-results.json`,
`latency-round3-results.json`, the scripts (`train_round3.py`,
`eval_round3.py`, `measure_latency_round3.py`, `model_lib.py`) and training/eval
logs under `logs/`.

The document check is `python3 tools/docs-lint.py --build-dir build` (exit 0 in
the configured worktree).

## Round 4 (2026-12-19) — preceding-word context windows for the ranker

Status: **fourth-round measurement for issue #437, not a ruling.** This section
adds no behaviour, offer surface, record store, on-device learning, REQ id, SPEC
entry, ABI change, layout-data change or golden change; it changes no ticket.
Raw personal text stays on this machine; this document, the pull request and the
reports carry counts, ratios, timings and provenance identifiers only. The
round-4 artefacts, weights and a top-level `meta.json` (with per-artefact
`meta.json` files beside each artefact) live outside the repository in
`C:/Users/pc/hunmin-measurements/intent-ranking-round4-2026-12-19/`. The context
pairs live in `C:/Users/pc/hunmin-measurements/ranker-base-context-2026-12-19/`.

### R4.1 Builder option and the context pairs

`tools/build-ranker-base-data.py` gained an optional
`--context-windows w1,w3,segment`. With the option absent (the default) it
writes no context columns and `meta.json` has no `context_features` block. The
default rebuild was checked against the round-3 output: `pairs.tsv`
`7b537094…`, `tokens.tsv` `f87ff48e…` and `vocab.json` `3e0c9b89…` were
byte-identical (SHA-256 equal to round 3), and `meta.json` was equal ignoring
`generated_utc` (`engine-measured`, 2026-12-19). The selfcheck covers the
option, its determinism, the per-word feature values and the absence of raw
context text in `meta.json`, and still passes when the option is absent.

The option attaches features from the sentence order of the public sources for
three windows: **w1** is the immediately preceding word; **w3** is the last
three words with their distance (distance 1 nearest, missing positions carry
`none`); **segment** is every word since the last line break or sentence
punctuation. Per word the features are script (`hangul`, `latin`, `mixed`,
`symbol`, `none`), length bucket (`none`, `len1-2`, `len3-5`, `len6+`) and kind
(`command-like`, `identifier-like`, `prose`, `punctuation`, `none`). Line breaks
and sentence-ending punctuation (`. ! ? 。 ！ ？`) reset the segment for all
three windows. One context is attached per selected token form: the most
frequent immediate-previous-word feature signature in the same source (ties
lexicographic), else in fixed source order; tokens absent from order-bearing
sources get the `none` feature. All of this is recorded in the output
`meta.json`.

The context pairs keep the same sources, caps and 200,556 decision points as
round 3 (`60,004` Hangul, `52,786` Latin command, `51,992` Latin identifier,
`35,774` Latin word; `24,899` token forms used; `22,356` distinct selected token
forms). Context coverage (`engine-measured`, in `meta.json`): `148,864` pairs
(74.2 %) have a preceding word in w1; `115,157` pairs have two or more words in
w3 and `101,658` have three; `86,666` pairs have four or more words in the
segment. `17,699` of `22,356` selected token forms have any context and `4,657`
have none. The distribution of the attached w1 word is `40,511` Hangul, `69,472`
Latin and `38,881` symbol/punctuation pairs; by kind `1,146` command-like,
`7,832` identifier-like, `101,005` prose and `38,881` punctuation. `pairs.tsv`
holds the context columns as compact JSON; its SHA-256 is `30a566d1…`, while
`vocab.json` and `tokens.tsv` keep the round-3 bytes (`3e0c9b89…`,
`f87ff48e…`).

### R4.2 Training designs, class weighting, devices and evaluation harness

The four round-3 designs were trained for each window (`w1`, `w3`, `segment`)
and each arm (`unweighted`, `class-weighted`): the learned prefix table, the
158-feature logistic linear scorer, the character CNN and the 1M character
transformer. The context vector is appended to the linear scorer and to the
CNN/transformer classifier head (14 dimensions for w1, 42 for w3, 48 for
segment); the table keys prefix counts by `(context signature, prefix)` with a
longest-prefix fallback within the same context signature and a plain-prefix
fallback. The class-weighted arm uses per-example weights `n / (2 * n_class)` in
the BCE/cross-entropy loss and in the table counts, so the two classes
contribute equally; it does not resample or reweight the test set.

Training devices: the table, linear and CNN runs for all windows and both arms
ran on this PC's CPU (about 0.6 s, 44–46 s and 36 s per run respectively, six
parallel jobs at two threads each); the w1 1M transformer runs (unweighted and
class-weighted) ran on this PC's CPU (8 threads, two concurrent runs; 2,287 s
and 2,290 s training each, about 41 min wall for the pair). After the
maintainer's ruling to move GPU-faster work to the paired Linux environment,
the w3 and segment 1M transformer runs (both arms, four runs) trained on the
RTX 3070 GPU of `lancolga-remote` with PyTorch 2.11.0+cu128; only the public
context pairs, scripts and model code were copied there, never the personal
log. The w3 unweighted run took 78 s of training (88.5 s wall including load);
the other three ran concurrently in about 151–154 s of training each, all four
finishing in about 4.5 min wall. The local CPU fallback for w3 was stopped when
the GPU set completed, so no reported model was trained to completion on both
devices and no cross-device difference was measured. All evaluation ran on this
PC's CPU.

Evaluation used the same round-2 snapshot (`sha256 05ccec2e…`), the same slot
extraction and canonical Hangul-layout prefix replay for every slot/point, the
same sessions 4–6 split (**6,103 decision points; 56 wrong-mode points, 28 each
direction**), the same metric code and thresholds as round 3. The harness
reconstructs the three context windows from the words the person committed
before the slot in flight, using the same feature functions as the builder:
Enter/CR/LF and sentence-ending punctuation reset the segment, and other
punctuation committed with a word is kept as a punctuation word in the segment.
No personal text is written to the results. The split by preceding-word script
versus the person's final-word script (label) is **4,803 same-script points
with 17 wrong-mode points** and **1,300 other-script points with 39 wrong-mode
points**; preceding-word scripts across the 6,103 test points are `4,878`
Hangul, `166` Latin, `193` mixed, `570` none and `296` symbol. The 17-point
same-script wrong-mode split moves in large percentage steps, so the split
figures below are read with those counts.

### R4.3 Results beside round 3, split by preceding-word script

All figures below are `engine-measured` on this PC (evaluation), with
`rec@.20` / `rec@.50` = wrong-mode recall at show threshold 0.20 / 0.50,
`shown P@.20` / `P@.50` = shown-candidate precision at show 0.20 / 0.50,
`accept P@.90` = accepted precision at accept threshold 0.90; the `same` and
`other` columns use the same threshold order (`rec@.20`, `P@.20`, `P@.50`,
`accP@.90`) on the same-script and other-script subsets. Round-3 rows are the
same prefix-only models re-evaluated on the same split so the comparison is
like for like.

#### Window w1

| design / arm | rec@.20 | rec@.50 | shown P@.20 | shown P@.50 | accept P@.90 | same rec@.20 | same P@.20 | same P@.50 | same accP@.90 | other rec@.20 | other P@.20 | other P@.50 | other accP@.90 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| table (round 3, no context) | 62.5% | 44.6% | 1.3% | 3.9% | 15.5% | 47.1% | 0.4% | 1.8% | 8.6% | 69.2% | 4.8% | 8.6% | 30.8% |
| linear (round 3, no context) | 51.8% | 42.9% | 2.3% | 4.1% | 11.9% | 47.1% | 0.9% | 1.9% | 6.7% | 53.8% | 6.6% | 8.9% | 19.4% |
| CNN (round 3, no context) | 46.4% | 39.3% | 2.0% | 3.7% | 11.0% | 47.1% | 0.8% | 1.9% | 6.8% | 46.2% | 5.5% | 7.7% | 17.2% |
| transformer 1M (round 3, no context) | 51.8% | 42.9% | 2.2% | 4.9% | 12.8% | 47.1% | 0.8% | 2.4% | 7.1% | 53.8% | 6.2% | 10.3% | 20.0% |
| table (unweighted) | 60.7% | 57.1% | 1.6% | 7.9% | 13.7% | 100.0% | 1.1% | 23.3% | 46.4% | 43.6% | 2.4% | 4.5% | 6.4% |
| linear (unweighted) | 35.7% | 32.1% | 4.6% | 6.2% | 10.0% | 52.9% | 17.3% | 26.5% | 39.1% | 28.2% | 2.8% | 3.5% | 4.7% |
| CNN (unweighted) | 35.7% | 33.9% | 4.3% | 5.5% | 7.4% | 64.7% | 13.6% | 14.5% | 15.6% | 23.1% | 2.3% | 3.0% | 2.7% |
| transformer 1M (unweighted) | 46.4% | 44.6% | 5.8% | 7.2% | 10.5% | 58.8% | 11.0% | 11.8% | 10.4% | 41.0% | 4.5% | 5.7% | 10.5% |
| table (class-weighted) | 60.7% | 55.4% | 6.8% | 11.0% | 16.8% | 100.0% | 21.5% | 44.7% | 71.4% | 43.6% | 4.1% | 5.7% | 6.9% |
| linear (class-weighted) | 39.3% | 30.4% | 5.6% | 7.0% | 11.9% | 58.8% | 23.8% | 29.0% | 40.9% | 30.8% | 3.4% | 3.8% | 6.2% |
| CNN (class-weighted) | 41.1% | 30.4% | 5.3% | 5.9% | 7.9% | 64.7% | 13.9% | 14.5% | 15.9% | 30.8% | 3.4% | 2.8% | 2.9% |
| transformer 1M (class-weighted) | 46.4% | 39.3% | 6.1% | 8.6% | 10.1% | 64.7% | 11.8% | 11.9% | 11.1% | 38.5% | 4.5% | 7.0% | 9.1% |

#### Window w3

| design / arm | rec@.20 | rec@.50 | shown P@.20 | shown P@.50 | accept P@.90 | same rec@.20 | same P@.20 | same P@.50 | same accP@.90 | other rec@.20 | other P@.20 | other P@.50 | other accP@.90 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| table (round 3, no context) | 62.5% | 44.6% | 1.3% | 3.9% | 15.5% | 47.1% | 0.4% | 1.8% | 8.6% | 69.2% | 4.8% | 8.6% | 30.8% |
| linear (round 3, no context) | 51.8% | 42.9% | 2.3% | 4.1% | 11.9% | 47.1% | 0.9% | 1.9% | 6.7% | 53.8% | 6.6% | 8.9% | 19.4% |
| CNN (round 3, no context) | 46.4% | 39.3% | 2.0% | 3.7% | 11.0% | 47.1% | 0.8% | 1.9% | 6.8% | 46.2% | 5.5% | 7.7% | 17.2% |
| transformer 1M (round 3, no context) | 51.8% | 42.9% | 2.2% | 4.9% | 12.8% | 47.1% | 0.8% | 2.4% | 7.1% | 53.8% | 6.2% | 10.3% | 20.0% |
| table (unweighted) | 67.9% | 53.6% | 1.3% | 8.1% | 19.4% | 88.2% | 0.7% | 10.2% | 34.4% | 59.0% | 3.5% | 6.7% | 12.1% |
| linear (unweighted) | 39.3% | 32.1% | 6.2% | 8.3% | 12.3% | 70.6% | 32.4% | 36.0% | 90.0% | 25.6% | 3.2% | 4.7% | 4.8% |
| CNN (unweighted) | 33.9% | 32.1% | 4.8% | 7.0% | 9.6% | 64.7% | 12.8% | 16.7% | 23.7% | 20.5% | 2.6% | 3.7% | 4.1% |
| transformer 1M (unweighted) | 44.6% | 32.1% | 6.3% | 7.1% | 11.1% | 58.8% | 8.2% | 10.0% | 14.3% | 38.5% | 5.5% | 5.5% | 8.9% |
| table (class-weighted) | 57.1% | 53.6% | 6.2% | 12.4% | 19.5% | 88.2% | 7.8% | 21.4% | 45.0% | 43.6% | 5.2% | 8.8% | 11.9% |
| linear (class-weighted) | 46.4% | 32.1% | 8.3% | 9.5% | 13.7% | 88.2% | 41.7% | 58.8% | 88.9% | 28.2% | 4.0% | 4.7% | 6.5% |
| CNN (class-weighted) | 35.7% | 30.4% | 6.1% | 8.1% | 12.4% | 64.7% | 17.5% | 22.9% | 38.5% | 23.1% | 3.4% | 3.7% | 5.3% |
| transformer 1M (class-weighted) | 50.0% | 39.3% | 8.3% | 10.0% | 10.2% | 64.7% | 10.5% | 11.2% | 13.3% | 43.6% | 7.3% | 9.1% | 7.8% |

#### Window segment

| design / arm | rec@.20 | rec@.50 | shown P@.20 | shown P@.50 | accept P@.90 | same rec@.20 | same P@.20 | same P@.50 | same accP@.90 | other rec@.20 | other P@.20 | other P@.50 | other accP@.90 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| table (round 3, no context) | 62.5% | 44.6% | 1.3% | 3.9% | 15.5% | 47.1% | 0.4% | 1.8% | 8.6% | 69.2% | 4.8% | 8.6% | 30.8% |
| linear (round 3, no context) | 51.8% | 42.9% | 2.3% | 4.1% | 11.9% | 47.1% | 0.9% | 1.9% | 6.7% | 53.8% | 6.6% | 8.9% | 19.4% |
| CNN (round 3, no context) | 46.4% | 39.3% | 2.0% | 3.7% | 11.0% | 47.1% | 0.8% | 1.9% | 6.8% | 46.2% | 5.5% | 7.7% | 17.2% |
| transformer 1M (round 3, no context) | 51.8% | 42.9% | 2.2% | 4.9% | 12.8% | 47.1% | 0.8% | 2.4% | 7.1% | 53.8% | 6.2% | 10.3% | 20.0% |
| table (unweighted) | 78.6% | 57.1% | 1.5% | 6.7% | 16.9% | 88.2% | 0.7% | 6.8% | 14.8% | 74.4% | 4.2% | 6.5% | 18.2% |
| linear (unweighted) | 41.1% | 35.7% | 6.6% | 9.5% | 15.9% | 64.7% | 28.9% | 39.3% | 84.6% | 30.8% | 3.9% | 5.0% | 6.4% |
| CNN (unweighted) | 44.6% | 37.5% | 6.6% | 8.9% | 12.1% | 64.7% | 14.3% | 18.3% | 28.9% | 35.9% | 4.7% | 5.7% | 4.7% |
| transformer 1M (unweighted) | 48.2% | 42.9% | 7.1% | 10.1% | 18.6% | 58.8% | 12.3% | 16.1% | 28.6% | 43.6% | 5.7% | 8.0% | 14.6% |
| table (class-weighted) | 62.5% | 57.1% | 5.0% | 10.2% | 15.0% | 88.2% | 4.4% | 13.2% | 25.0% | 51.3% | 5.5% | 8.5% | 12.5% |
| linear (class-weighted) | 50.0% | 35.7% | 9.0% | 10.8% | 15.2% | 70.6% | 33.3% | 50.0% | 90.0% | 41.0% | 5.8% | 5.5% | 6.7% |
| CNN (class-weighted) | 44.6% | 41.1% | 7.6% | 10.7% | 13.1% | 64.7% | 16.7% | 22.4% | 32.4% | 35.9% | 5.4% | 7.2% | 5.7% |
| transformer 1M (class-weighted) | 51.8% | 42.9% | 9.1% | 11.6% | 19.2% | 64.7% | 12.8% | 13.5% | 32.3% | 46.2% | 7.8% | 10.5% | 14.6% |


**The one-sentence answer.** The context windows moved shown-candidate
precision and accepted precision much more than wrong-mode recall: the best
row, the class-weighted segment 1M transformer, raised overall shown precision
at show 0.20 from round 3's 2.2 % to 9.1 %, at show 0.50 from 4.9 % to 11.6 %,
and accepted precision at accept 0.90 from 12.8 % to 19.2 %, while wrong-mode
recall at show 0.20 stayed 51.8 %; on the other-script split that row reached
46.2 % recall, 7.8 % shown precision at 0.20 and 14.6 % accepted precision, so
the remaining gap is still the other-script wrong-mode path and the 90 % bar is
still far away.

**What class weighting moved.** The class-weighted arm raised shown precision
at both show thresholds across the designs and windows (for example segment
1M transformer 7.1 → 9.1 % at show 0.20 and 10.1 → 11.6 % at 0.50; w1 table
1.6 → 6.8 % and 7.9 → 11.0 %; w3 table 1.3 → 6.2 % and 8.1 → 12.4 %), moved
wrong-mode recall at show 0.20 only a little (lower for table, linear and CNN;
higher for the w3 and segment transformer), and left accepted precision at
accept 0.90 in the 7–20 % range with the 90 % bar unmet in both weighted and
unweighted runs; the other-script split stayed the common limit in both runs.
The most visible same-script accepted-precision cell (linear segment weighted
at 90.0 %) rests on 10 accepted points of the 17 same-script wrong-mode points,
not on the 56-point overall population.

**Which window the figures justify.** The **segment** window is the one the
figures justify carrying forward: its class-weighted 1M transformer gives the
best overall shown precision at both thresholds (9.1 % and 11.6 %) and the best
overall accepted precision (19.2 %) beside the other windows, its linear and
CNN rows also lead or tie at those thresholds, and its table has the highest
raw wrong-mode recall (78.6 % unweighted, but shown precision only 1.5 %). w1
is the cheapest window and class weighting lifts its table precision, but its
1M transformer and linear/CNN shown precision is below the segment rows; w3
sits between them. The offer-record cost of a longer window is bounded by the
#428 ruling and is not measured here; the deciding reason for the segment
reading is the highest shown/accepted precision with recall comparable to
round 3, not completeness.

**What further context the result does or does not justify.** The figures do
not justify moving to application identity or editor input hints as the next
step: those signals are absent from this capture (`unverifiable-here`), this
round measured only preceding public-source words, and on the other-script
split — where 39 of the 56 wrong-mode points sit — segment context raised shown
precision at show 0.20 only from 6.2 % to 7.8 % and left accepted precision at
14.6 %, so those unmeasured signals cannot be assumed to close the 90 % bar.
Sentence context beyond the segment is likewise not justified by these figures:
the segment already includes every word since the boundary, and extending past
the boundary mixes the previous sentence or command line without a measured
gain. Testing application or editor hints needs a capture that records those
fields and a separate measurement; that remains a candidate, not a result of
this round.

### R4.4 Reproduce and round-4 artefacts

All commands take paths as arguments; the personal log is read only by
`eval_round4.py` on this PC, and only the public context pairs and training
scripts cross to the GPU host. The full artefact inventory and hashes are in
`C:/Users/pc/hunmin-measurements/intent-ranking-round4-2026-12-19/meta.json`.

```sh
# context pairs (builder option on; default build is byte-identical to round 3)
python3 tools/build-ranker-base-data.py \
    --aihub-records <aihub-records-corpus> --kowiki-dump <kowiki-dump> \
    --kfreq-dir <nikl-2003-freq> --round2 <round2-dir> \
    --out C:/Users/pc/hunmin-measurements/ranker-base-context-2026-12-19 \
    --layout sin3-p2-basic --latin-layout us-qwerty \
    --sim <build>/hunmin-sim --data libhunmin/data \
    --context-windows w1,w3,segment
python3 tools/build-ranker-base-data.py --selfcheck \
    --sim <build>/hunmin-sim --data libhunmin/data
# training (table/linear/CNN and w1 transformer on this PC CPU; w3/segment
# transformers on the paired Linux GPU with the same script and --device cuda)
PYTHONPATH=<round2-dir>/pydeps python3 <round4-dir>/train_round4.py \
    --base-dir <ranker-base-context-dir> --out-dir <round4-dir> \
    --window <w1|w3|segment> --arm <unweighted|weighted>
python3 <round4-dir>/train_round4_gpu.py --base-dir <copied-context-dir> \
    --out-dir <copied-round4-dir> --window <w3|segment> \
    --arm <unweighted|weighted> --only tx --device cuda --threads 4
# evaluation on this PC only (round-2 snapshot; same 6,103 points / 56 wrong-mode)
PYTHONPATH=<round2-dir>/pydeps python3 <round4-dir>/eval_round4.py \
    --dir <round4-dir> --repo <worktree> --round1-dir <round1-dir> \
    --log <round2-dir>/windows.trace.snapshot \
    --base-dir <ranker-base-context-dir> \
    --round3-dir <round3-dir>
```

Artefacts in the round-4 directory: checkpoints for all
`table/linear/cnn/transformer_1m_round4_{w1,w3,segment}_{unweighted,weighted}`
combinations, `local-eval-round4-results.json` (with its `meta.json`), the
scripts (`train_round4.py`, `train_round4_gpu.py`, `eval_round4.py`,
`model_lib_round4.py`, `context_features.py`, `log_context.py`,
`summarize_round4.py`), training/eval logs under `logs/`, and the top-level
`meta.json`. The document check is
`python3 tools/docs-lint.py --build-dir build` (exit 0 in the configured
worktree).

### R4.5 What the autoswitch contributed to the test set

The round-2 snapshot's test sessions (4–6; 9,223 events and the same 56
wrong-mode points) carry no `judged` field on any event, and no `lang` key
events; the English-passthrough line shape in all three sessions (117, 203 and
142 single-character Latin lines with `consumed: false`) is the path taken when
autoswitch is off, so no automatic judgement acted in any test segment. Of the
56 wrong-mode points, **0** occurred in a mode the autoswitch had just switched
to within the same segment, **56** occurred with the autoswitch having made no
judgement in that segment, and **0** are ambiguous (three points sit after a
space-boundary mode change, but with no `judged` field and autoswitch off that
is a manual toggle; the preceding two-key word is also below the three-key
judgement guard). All counts are `engine-measured` from the trace on this PC;
no text is recorded.

## Round 5 (2026-12-19) — key-level two-channel ranker with segment context and GPU pretraining

Status: **fifth-round measurement for issue #444, not a ruling.** This section
adds no behaviour, offer surface, record store, on-device learning, REQ id, SPEC
entry, ABI change, layout-data change or golden change; it changes no ticket.
Raw personal text stays on this machine; this document, the pull request and the
reports carry counts, ratios, timings and provenance identifiers only. The
round-5 artefacts, weights and a top-level `meta.json` (with per-artefact
`meta.json` files beside each artefact) live outside the repository in
`C:/Users/pc/hunmin-measurements/intent-ranking-round5-2026-12-19/`. The
two-channel pairs live in
`C:/Users/pc/hunmin-measurements/ranker-base-keylevel-2026-12-19/`.

Per the maintainer's correction on #444, the existing log is used for
evaluation only and nothing in the evaluation set is trained on: the round-5
arms are trained on public keylevel pairs (and the public sentence corpus for
pretraining), and the sessions 4–6 figures below are the model results on that
held-out log split. The two log-trained arms proposed in an intermediate
premise correction were dropped.

### R5.1 Builder option and the two-channel pairs

`tools/build-ranker-base-data.py` gained an optional `--two-channel-keys`.
With the flag on, each example's physical key prefix is rendered through both
layouts: `char_ids` is the NFD Hangul-layout (`sin3-p2-basic`) preedit/commit
reading and the new `latin_ids` column is the NFD Latin-layout (`us-qwerty`)
reading of the same key sequence. Both columns index the union vocabulary in
`vocab.json` (the Hangul characters keep the round-4 ids and the Latin-channel
characters follow in sorted order). `--two-channel-keys` can be combined with
`--context-windows w1,w3,segment`; the context columns are unchanged and the
context metadata is kept. The selfcheck covers the option's presence,
determinism, row/channel alignment, header and vocabulary, and that the option
changes `pairs.tsv` while the default path does not.

The byte-identical default check was run on the full public inputs
(`engine-measured`, 2026-12-19). With `--two-channel-keys` absent and no
context windows, the rebuilt `pairs.tsv` (`7b537094…`), `tokens.tsv`
(`f87ff48e…`) and `vocab.json` (`3e0c9b89…`) equal round 3's hashes and
`meta.json` equals the round-3/4 default metadata ignoring `generated_utc`.
With `--context-windows w1,w3,segment` and no two-channel flag, the rebuilt
`pairs.tsv` (`30a566d1…`), `tokens.tsv` and `vocab.json` equal round 4's bytes
and `meta.json` equals round 4's metadata ignoring `generated_utc`.

The two-channel build keeps the round-4 selection and caps: **200,556 pairs**
(`60,004` Hangul, `52,786` Latin command, `51,992` Latin identifier, `35,774`
Latin word; `24,899` token forms). Both channels are non-empty on all
`200,556` pairs. Hangul channel: maximum `33` characters, `133` distinct
characters. Latin channel: maximum `35` characters, `67` distinct characters.
Union vocabulary: `186` characters (plus pad/unk). Context counts are
unchanged: `148,864` pairs have a preceding word (w1), `101,658` have three w3
positions and `86,666` have four or more segment words. `pairs.tsv` SHA-256 is
`d4a8cc9d…`, `tokens.tsv` `f87ff48e…`, `vocab.json` `d4b05b5d…`, `meta.json`
`b10fdccc…`. The build took about 82 s on this PC with the Windows Python and
mingw `hunmin-sim`.

### R5.2 Pretraining corpus on the Linux side

Public sentences were extracted on this PC from three source groups and
rendered through both layouts on the paired Linux GPU host
(`lancolga-remote`, user `scoby`), using the repository keytable probes and
`hunmin-sim --batch`; no personal log was read or copied. Rendered corpus
(`pretrain-corpus.jsonl`): **47,189 sentences**, `3,602,049` Hangul-channel
characters and `3,696,425` Latin-channel characters (`163` / `95` distinct
characters; `121,865` distinct word key sequences). Sentences by source:
`kowiki-sentences` 11,041 (from the first 200 dump pages, deterministic wiki
strip), `aihub-sentences` 10,908 (40 `TS1.zip` members), `man-pages` 12,000,
`tldr-en` 12,000, `stackexchange-unix` 686, `stackexchange-so` 554; 2,051
Korean sentences were skipped because a character had no key on the layout.
The corpus SHA-256 is
`f0a17ead490585334b266fcc232255a4c9edb0dc9cbd205914079170d06dfaa4` (16 MB
file on the Linux side and a copy in the round-5 measurement directory;
`pretrain-corpus.meta.json` records the counts, inputs, method and layout
hashes). The extracted source-sentence file (`pretrain-sentences.jsonl`) has
SHA-256 `161891f7…` and metadata in `pretrain-sentences.jsonl.meta.json`.

### R5.3 Training designs, devices and GPU wall times

The two-channel 1M transformer is a shared causal transformer backbone (5
layers, `d=128`, 4 heads, FFN 512, max length 35) with a learned two-channel
embedding; both the Hangul and Latin readings of a prefix are encoded by the
same backbone and the last hidden state of each channel is concatenated with
the 48-dimensional segment context vector into the classifier head. The
classifier has **1,024,866 parameters** (backbone 1,024,256; the pretraining LM
head brings the pretraining model to 1,052,160 parameters). The union vocabulary
is `218` symbols (`186` pair characters, `30` corpus-only characters including
space, plus pad/unk). The two-channel CNN comparison uses a shared character
embedding, a shared 16-filter kernel-3 convolution and a two-channel fusion head
(**2,322 parameters**). Class weighting is round 4's arm: per-example weight
`n / (2 * n_class)` in the cross-entropy loss, applied to the segment-context
pairs.

All public training ran on the paired Linux GPU host's RTX 3070 (PyTorch
2.11.0+cu128, batch 128, seed 424, 4 threads), sequentially per run so the wall
times are per-run:

| run | data | epochs | parameters | training s | wall s | device |
|---|---|---:|---:|---:|---:|---|
| next-character pretraining (`pretrain_two_channel_lm.pt`) | 270,990 sequences (134,016 Hangul / 136,974 Latin) from 47,189 sentences | 2 | 1,052,160 LM (1,024,256 backbone) | 67.83 | 70.76 | RTX 3070 GPU |
| 1M two-channel transformer, from scratch | 200,556 keylevel pairs + segment context | 3 | 1,024,866 | 99.33 | 114.62 | RTX 3070 GPU |
| 1M two-channel transformer, after pretraining | same pairs, backbone initialised from the pretraining checkpoint | 3 | 1,024,866 | 95.95 | 111.25 | RTX 3070 GPU |
| two-channel CNN, from scratch | same pairs + segment context | 8 | 2,322 | 43.31 | 49.56 | RTX 3070 GPU |

Pretraining's next-character mean loss fell from 2.2045 to 1.8181
(accuracy 35.74 % → 45.77 %). The `meta.json` beside each checkpoint records
the input hashes, counts, hyperparameters and device. All evaluation and
latency measurements below ran on this PC's CPU (AMD Ryzen 7 7840U), never on
the GPU; only public pairs, scripts and the public corpus crossed to the GPU
host.

### R5.4 Results beside round 4, split by preceding-word script

Evaluation uses the same round-4 harness and the same round-2 snapshot
(`sha256 05ccec2e…`) with the same sessions 4–6 split: **6,103 decision
points; 56 wrong-mode points** (28 each direction). The existing log is the
evaluation set only; nothing in it was trained on. The split by preceding-word
script versus the person's final-word script (label) is **4,803 same-script
points with 17 wrong-mode points** and **1,300 other-script points with 39
wrong-mode points**. The two-channel models read the Hangul canonical prefix
replay and the us-qwerty reading of the same physical key sequence (layout
data; backspace pops the stack); the round-4 baselines were re-evaluated on the
same tensors/split and match the round-4 results. `rec@.20` / `rec@.50` are
wrong-mode recall at show threshold 0.20 / 0.50, `shown P@.20` / `P@.50` are
shown-candidate precision, `accept P@.90` is accepted precision at accept
threshold 0.90; the `same` and `other` columns use the same threshold order
(`rec@.20`, `P@.20`, `P@.50`, `accP@.90`) on the same-script and other-script
subsets. All figures are `engine-measured` on this PC.

| design / arm | rec@.20 | rec@.50 | shown P@.20 | shown P@.50 | accept P@.90 | same rec@.20 | same P@.20 | same P@.50 | same accP@.90 | other rec@.20 | other P@.20 | other P@.50 | other accP@.90 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| round 4 table (class-weighted, segment) | 62.5% | 57.1% | 5.0% | 10.2% | 15.0% | 88.2% | 4.4% | 13.2% | 25.0% | 51.3% | 5.5% | 8.5% | 12.5% |
| round 4 linear (class-weighted, segment) | 50.0% | 35.7% | 9.0% | 10.8% | 15.2% | 70.6% | 33.3% | 50.0% | 90.0% | 41.0% | 5.8% | 5.5% | 6.7% |
| round 4 CNN (class-weighted, segment) | 44.6% | 41.1% | 7.6% | 10.7% | 13.1% | 64.7% | 16.7% | 22.4% | 32.4% | 35.9% | 5.4% | 7.2% | 5.7% |
| round 4 transformer 1M (class-weighted, segment) | 51.8% | 42.9% | 9.1% | 11.6% | 19.2% | 64.7% | 12.8% | 13.5% | 32.3% | 46.2% | 7.8% | 10.5% | 14.6% |
| round 5 transformer 1M two-channel (class-weighted, segment, scratch) | 42.9% | 41.1% | 11.6% | 18.9% | 24.3% | 58.8% | 33.3% | 41.7% | 56.2% | 35.9% | 7.9% | 13.3% | 15.5% |
| round 5 transformer 1M two-channel (class-weighted, segment, pretrained) | 41.1% | 39.3% | 11.8% | 17.6% | 22.2% | 52.9% | 33.3% | 36.0% | 53.3% | 35.9% | 8.3% | 13.0% | 14.0% |
| round 5 CNN two-channel (class-weighted, segment, scratch) | 41.1% | 33.9% | 11.4% | 14.4% | 16.0% | 64.7% | 42.3% | 52.6% | 71.4% | 30.8% | 6.8% | 8.0% | 3.3% |

**The one-sentence answer.** Moving to key-level two-channel input raised
shown and accepted precision over the round-4 segment baselines (scratch 1M:
shown precision at show 0.20 from 9.1 % to 11.6 %, at 0.50 from 11.6 % to
18.9 %, accepted precision at accept 0.90 from 19.2 % to 24.3 %), at the cost
of lower wrong-mode recall (51.8 % → 42.9 % at show 0.20) and a smaller offer
rate (5.2 % → 3.4 % shown at 0.20; 3.4 % → 2.0 % shown at 0.50); the
pretrained arm is slightly behind the scratch arm on the three precision
figures that separate them (scratch 18.9 % vs 17.6 % at shown P@.50 and 24.3 %
vs 22.2 % accepted P@.90; shown P@.20 is 11.6 % vs 11.8 %), and the
two-channel CNN trails both on accepted precision (16.0 %). The figures
therefore favour the scratch two-channel 1M transformer over the pretrained
one on this split, and neither pretraining nor the two-channel input close the
90 % bar; the other-script subset (39 of the 56 wrong-mode points) remains the
main gap.

**What pretraining did.** Pretraining gave the classifier a slightly better
in-sample training accuracy (`99.31 %` vs `99.18 %`) and a lower first-epoch
loss, but on the held-out sessions 4–6 split it did not improve the figures:
seen above, the pretrained arm traded a 0.2-point higher shown P@.20 for lower
shown P@.50, accepted precision and wrong-mode recall than the scratch arm, and
it also lowered the same-script accepted precision (53.3 % vs 56.2 %). With
two epochs over 47,189 public sentences this is a measurement of this
pretraining setup, not a claim that pretraining cannot help.

### R5.5 The 50 % accepted-precision question

At accept threshold 0.90, **no design reaches 50 % accepted precision overall**:
the scratch two-channel 1M transformer reaches 24.3 % (74 accepted of 6,103
points, offer rate 1.21 %, 18 wrong-mode covered, recall 32.1 %), the
pretrained arm 22.2 % (72 accepted, 1.18 % offer, recall 28.6 %), the
two-channel CNN 16.0 % (75 accepted, 1.23 % offer, recall 21.4 %); round 4's
best overall was 19.2 % (120 accepted, 1.97 % offer). On the **same-script
subset only** all three round-5 arms exceed 50 % at accept 0.90 (scratch
56.2 % on 16 accepted points, pretrained 53.3 % on 15, CNN 71.4 % on 14), but
those rest on 14–16 of the 17 same-script wrong-mode points and the
other-script split stays at 15.5 % / 14.0 % / 3.3 % accepted precision, so the
overall answer is no.

Sweeping the accept threshold / top-k accepted set answers "at what offer
rate": the scratch 1M transformer reaches 50 % accepted precision only for an
accepted set of **12 points** (offer rate **0.197 %** of 6,103, cutoff
`p_other >= 0.999784`, 6 wrong-mode points, recall 10.7 %); the pretrained arm
reaches it only at **10 points** (offer rate **0.164 %**, recall 8.9 %); the
CNN only at **4 points** (offer rate **0.066 %**, 2 wrong-mode points, recall
3.6 %). The re-evaluated round-4 transformer and CNN baselines do not reach
50 % overall accepted precision at any cutoff. So a 50 % accepted-precision
operating point exists only at a fraction of a percent offer rate and a tenth
of the wrong-mode recall; it is not a usable operating point at these figures.

### R5.6 Per-keystroke latency on this PC

Measured with the round-3 method adapted to both channels
(`measure_latency_round5.py`): AMD Ryzen 7 7840U, 8 threads, float32, batch 1,
`inference_mode`, incremental KV caches for both channels reused across
keystrokes, longest-common-prefix cache reuse plus suffix decode for the
changed Hangul tail and the appended Latin character, then the classifier head;
the segment context vector is precomputed outside the timed region;
tokenisation, feature extraction, UI and model loading are excluded. The public
key sequence is 25 keystrokes (rendered by the repository keytable and
`hunmin-sim`); 7 trials were repeated per configuration.

| model | parameters | checkpoint | KV cache at context 16 / 35 (B=1, both channels) | per-keystroke median / p90 / p95 / min | grade |
|---|---:|---:|---:|---:|---|
| round-5 two-channel 1M transformer (scratch) | **1,024,866** | 4,129,702 B | 163,840 B / 358,400 B | **2.002 / 2.441 / 2.621 / 1.413 ms** (trial medians 1.806–2.070 ms) | `engine-measured` |
| round-5 prefilled single step, context 1 / 8 / 16 | same | same | same | medians **2.441 / 3.075 / 2.122 ms** (mins 1.433 / 1.930 / 1.729 ms) | `engine-measured` |

The two-channel model roughly doubles the round-3 single-channel decode work
(round-3 median was 0.89–0.99 ms): its median per-keystroke time is **2.00 ms**,
sitting at the 2 ms ceiling of the 1–2 ms budget, with p90 2.44 ms above it and
a 1.41 ms minimum; the prefilled-step medians are noisier (context 8 3.08 ms
median in this run). It is therefore not below 2 ms across the distribution on
this PC under this measurement; the `meta.json` beside
`latency-round5-results.json` records the exact method and exclusions.

### R5.7 Reproduce and round-5 artefacts

All commands take paths as arguments; the personal log is read only by
`eval_round5.py` on this PC, and only the public keylevel pairs, the public
pretraining corpus and the training scripts crossed to the GPU host. The full
artefact inventory and hashes are in
`C:/Users/pc/hunmin-measurements/intent-ranking-round5-2026-12-19/meta.json`.

```sh
# two-channel pairs with segment context (builder option)
python3 tools/build-ranker-base-data.py \
    --aihub-records <aihub-records-corpus> --kowiki-dump <kowiki-dump> \
    --kfreq-dir <nikl-2003-freq> --round2 <round2-dir> \
    --out C:/Users/pc/hunmin-measurements/ranker-base-keylevel-2026-12-19 \
    --layout sin3-p2-basic --latin-layout us-qwerty \
    --sim build/hunmin-sim.exe --data libhunmin/data \
    --context-windows w1,w3,segment --two-channel-keys
# builder selfcheck (ctest ranker-base-data-selfcheck)
python3 tools/build-ranker-base-data.py --selfcheck \
    --sim build/hunmin-sim.exe --data libhunmin/data
# corpus on the Linux side: extract public sentences on this PC, render there
python3 <round5-dir>/extract_pretrain_sentences.py --repo <worktree> \
    --aihub-records <aihub-records-corpus> --kowiki-dump <kowiki-dump> \
    --round2 <round2-dir> --out <round5-dir>/pretrain-sentences.jsonl
python3 <round5-dir>/build_pretrain_corpus.py --sentences <copy>/pretrain-sentences.jsonl \
    --out pretrain-corpus.jsonl --meta pretrain-corpus.meta.json \
    --repo <linux-checkout> --sim <linux-checkout>/build/hunmin-sim \
    --data <linux-checkout>/libhunmin/data --vocab <copy>/vocab.json
# GPU pretraining and training (public data only; lancolga-remote RTX 3070)
python3 pretrain_round5_gpu.py --corpus pretrain-corpus.jsonl \
    --corpus-meta pretrain-corpus.meta.json --pairs-vocab vocab.json \
    --out-dir . --epochs 2 --batch 128 --lr 1e-3 --seed 424 --device cuda
python3 train_round5_gpu.py --base-dir . --out-dir . --vocab extended_vocab.json \
    --design tx --tag transformer_1m_two_channel_segment_weighted_scratch \
    --arm weighted --epochs 3 --batch 128 --lr 1e-3 --seed 424 --device cuda
python3 train_round5_gpu.py --base-dir . --out-dir . --vocab extended_vocab.json \
    --design tx --tag transformer_1m_two_channel_segment_weighted_pretrained \
    --arm weighted --epochs 3 --batch 128 --lr 1e-3 --seed 424 --device cuda \
    --pretrained checkpoints/pretrain_two_channel_lm.pt
python3 train_round5_gpu.py --base-dir . --out-dir . --vocab extended_vocab.json \
    --design cnn --tag cnn_two_channel_segment_weighted_scratch \
    --arm weighted --epochs 8 --batch 128 --lr 2e-3 --seed 424 --device cuda
# evaluation and latency on this PC only
PYTHONPATH=<round2-dir>/pydeps python3 eval_round5.py --dir <round5-dir> \
    --repo <worktree> --round1-dir <round1-dir> \
    --log <round2-dir>/windows.trace.snapshot \
    --base-dir C:/Users/pc/hunmin-measurements/ranker-base-keylevel-2026-12-19 \
    --round4-dir <round4-dir> --sim build/hunmin-sim.exe
PYTHONPATH=<round2-dir>/pydeps python3 measure_latency_round5.py --dir <round5-dir> \
    --repo <worktree> --sim build/hunmin-sim.exe --data libhunmin/data
```

Artefacts in the round-5 directory: `checkpoints/pretrain_two_channel_lm.pt`
(and `pretrain_training_results.json`), the three fine-tuned checkpoints with
their `.meta.json` and training-result JSONs (`transformer_1m_two_channel_segment_weighted_scratch.pt`,
`transformer_1m_two_channel_segment_weighted_pretrained.pt`,
`cnn_two_channel_segment_weighted_scratch.pt`), `extended_vocab.json`,
`pretrain-sentences.jsonl` (+ meta), `pretrain-corpus.jsonl` (+ meta),
`local-eval-round5-results.json` (+ meta), `latency-round5-results.json`
(+ meta), `tables.md`, `meta.json`, and the scripts (`extract_pretrain_sentences.py`,
`build_pretrain_corpus.py`, `model_lib_round5.py`, `pretrain_round5_gpu.py`,
`train_round5_gpu.py`, `eval_round5.py`, `summarize_round5.py`,
`measure_latency_round5.py`, `context_features.py`, `log_context.py`).
The document check is `python3 tools/docs-lint.py --build-dir build` (exit 0 in
the configured worktree).

## Round 6 (2026-12-20) — public split

Status: **sixth-round measurement for issue #424, not a ruling.** The public
train/evaluation split requested for the consolidated intent-ranking research
was originally filed as #451 and #430 and is now part of #424. This section adds
no behaviour, offer surface, record store, on-device learning, REQ id, SPEC
entry, ABI change, layout-data change or golden change. The maintainer's own
log and mail folder were not opened or read: all training, pretraining,
evaluation and figures below use public data only. The artefacts and a top-level
`meta.json` live outside the repository in
`C:/Users/pc/hunmin-measurements/intent-ranking-round6-2026-12-20/`; the split
dataset lives in
`C:/Users/pc/hunmin-measurements/ranker-base-split-2026-12-20/`.

**Premise correction.** At the start of this work, `origin/master` did not
carry the `--context-windows` or `--two-channel-keys` builder options named in
the task inputs: they were on the open #446 branch (`scobyseo/task/444-round5-keylevel-gpu`,
which includes the #437 context-window commit). This branch merges that branch
(commit `91daa89`) as a prerequisite; the final PR diff shrinks once #446 and
#443 merge.

### R6.1 Split protocol and builder option

`tools/build-ranker-base-data.py` gained `--holdout-seed` (default 451) and
`--holdout-proportion`, which takes a bare fraction or comma-separated
`source=fraction`/`default=fraction` entries. Document-bearing sources and their
units are fixed in the tool and recorded in `meta.json`:

| source | document unit |
|---|---|
| `kowiki-sentences` | ns0 page in `kowiki.xml` |
| `kowiki-intros` | JSONL intro record (one Wikipedia page) |
| `aihub-sentences` | `TS1.zip` JSON member (one AI Hub sentence document) |
| `tldr-en`, `tldr-ko` | `.md` page (outside / under `pages.ko`) |
| `man-pages` | manual page tar member |
| `python-docs` | module-index table row (documentation section) |
| `rust-std` | std index item entry (documentation section) |
| `requests`, `flask` | Python source file (`.py` member) |
| `dotfiles` | dotfile or configuration file tar member |
| `stackexchange-unix`, `stackexchange-so` | question item (English prose document) |

The six aggregate frequency-list sources (`aihub-ko`, `kowiki-clean`,
`kfreq-words`, `kfreq-propernouns`, `kfreq-particles`, `kfreq-endings`) have no
documents; they feed training only. A document is held out when
`int(sha256(f"{seed}:{source}:{document_id}")[:16], 16) / 2^64 < proportion[source]`;
the split is applied to documents before any token or pair is built. The actual
build used **seed 451 and proportion 0.2 for every document-bearing source**
(`--holdout-proportion default=0.2`). `--holdout-proportion` empty keeps the
previous single-set build byte-identical; the existing selfcheck also covers
the split option's lists, sha256, disjointness, determinism, task labels and
leak check.

The split lists are `train-documents.tsv` and `holdout-documents.tsv` with
`source`, `document_id`, `sha256` and `unit`; the held-out list is also embedded
in `meta.json`. **39,509 training documents** and **9,907 held-out documents**
were written (the held-out list SHA-256 is `ec23509b…`, the training list
`8f0c98f7…`). Per-source train / held-out document counts: `kowiki-sentences`
164 / 36; `aihub-sentences` 35 / 5; `kowiki-intros` 215 / 56; `tldr-en`
28,857 / 7,240; `tldr-ko` 5,543 / 1,432; `man-pages` 2,536 / 621;
`python-docs` 297 / 76; `rust-std` 1,582 / 366; `requests` 30 / 7; `flask`
62 / 21; `dotfiles` 28 / 7; `stackexchange-unix` 78 / 22; `stackexchange-so`
82 / 18.

The leak check compares every token form occurring in a held-out document with
every token form used to build a training pair (and with the selected evaluation
token forms). Training tokens are filtered against the held-out document
token-form set, including the training-only frequency lists; 29,873 candidate
token forms were excluded by that filter. **Leak check result: PASS — 12,940
training pair token forms against 85,123 held-out document token forms, overlap
0; selected evaluation token forms 15,801, overlap 0.** `leak-check.json` holds
the same record.

Pairs built from the training documents only: **123,228 pairs**, `56,872`
Hangul / `19,628` Latin command / `26,418` Latin identifier / `20,310` Latin
word, 13,015 token forms. Pairs built from the held-out documents only:
**134,715 pairs**, `60,004` Hangul / `36,808` Latin command / `23,264` Latin
identifier / `14,639` Latin word, 17,138 token forms. Both parts carry the
two-channel columns and `w1,w3,segment` context columns; the shared union
vocabulary has 185 characters. The held-out split is disjoint in documents and
in token forms from everything trained on, which also makes the held-out score
a harder vocabulary test than an ordinary random document split.

### R6.2 The three evaluation tasks

All metrics below are `engine-measured` on the held-out split; a design outputs
class probabilities and is offered at a confidence threshold/order. Precision
and recall are reported per class and macro-averaged at full coverage (argmax);
micro accuracy is overall argmax accuracy. The precision-coverage curve offers
the top-k points by maximum class probability at offer rates 5 %, 10 %, 25 %,
50 %, 75 % and 100 %; precision is correct/offered and macro recall is the mean
over classes of correct offered points divided by that class's held-out support.
Full curves are in `round6-eval-results.json`; the tables show 10/25/50/75 %
precision and 50/100 % macro recall.

1. **Task 1 — script of the word in flight at each prefix (Hangul or Latin).**
   Label: `hangul` or `latin` for each of the 134,715 held-out prefixes. Class
   balance: Hangul **60,004 (44.54 %)**, Latin **74,711 (55.46 %)**.
2. **Task 2 — kind of a Latin token (command / identifier / prose word).**
   Latin held-out rows only (74,711 points). Label from the builder's source
   class: command = `tldr-en` / `man-pages` / `dotfiles`; identifier =
   `python-docs` / `rust-std` / `requests` / `flask`; prose word =
   `stackexchange-unix` / `stackexchange-so`. Class balance: command
   **36,808 (49.27 %)**, identifier **23,264 (31.14 %)**, prose **14,639
   (19.59 %)**.
3. **Task 3 — kind of the segment (command line / code / prose), with the
   segment context.** Label from the held-out document's source group:
   command-line = `tldr-en` / `tldr-ko` / `man-pages` / `dotfiles`; code =
   `python-docs` / `rust-std` / `requests` / `flask`; prose =
   `kowiki-sentences` / `kowiki-intros` / `aihub-sentences` /
   `stackexchange-unix` / `stackexchange-so`. All 134,715 held-out prefixes
   have a segment kind; class balance: command-line **51,494 (38.22 %)**,
   code **23,264 (17.27 %)**, prose **59,957 (44.51 %)**. The 38,784
   frequency-list training rows carry `none` and are excluded from task-3
   training (84,444 document-sourced training points are used).

Per-task limits. Task 1's Latin points are synthetic wrong-mode renderings of
public tokens (not observed wrong-mode typing), and the classes are capped by
the builder rather than sampled by real typing volume. Task 2's labels are
source-kind labels, not per-token human annotations: the three source families
differ in both vocabulary and document length, so a high score can partly
reflect source form rather than token shape. Task 3's segment kind is a
document/source-group label; every segment from one document carries the same
label, so it measures whether the prefix and segment-context features identify
the public register, not a human segment annotation. No task uses the
maintainer's own typing distribution, and no task has a live candidate-window or
offer event.

### R6.3 Designs and training on the training part

The five round-5 designs were trained on the training split only: prefix lookup
table, fixed-feature linear scorer, two-channel character CNN, and two-channel
1M transformer without and with pretraining. All use the `segment` context
vector; the table and linear scorer use the Hangul channel plus segment context,
and the CNN and transformer read both channels plus segment context. The
neural designs are class-weighted and use the round-5 schedules (transformer 3
epochs at lr 1e-3, CNN 8 epochs at lr 2e-3, batch 128, seed 424); the table and
linear scorer are class-weighted on the same training rows. Pretraining used
only training-document public sentences: 47,047 rendered sentences (265,637
next-character sequences; 3,518,979 Hangul-channel and 3,611,201 Latin-channel
characters; corpus SHA-256 `15eeae73…`), two epochs, 66.7 s training / 69.5 s
wall on the paired Linux RTX 3070. Neural training and held-out scoring ran on
that GPU; the table/linear/scorer builds, sentence extraction and corpus
rendering ran on this PC. No model or corpus contains the maintainer's log or
mail.

The tables below are the held-out results per task. Full per-offer-rate curves,
confidence-threshold curves and counts are in `round6-eval-results.json` and
`tables.md`.

#### Task 1 — Hangul / Latin script (N = 134,715)

Class balance: hangul 60,004 (44.54 %), latin 74,711 (55.46 %).

| design | macro P | macro R | micro acc | P@10% | P@25% | P@50% | P@75% | Rmacro@50% | Rmacro@100% |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| table | 92.51% | 93.03% | 92.45% | 98.14% | 97.99% | 97.40% | 95.74% | 49.06% | 93.02% |
| linear | 98.03% | 98.27% | 98.15% | 100.00% | 99.99% | 99.99% | 99.99% | 50.20% | 98.26% |
| cnn | 98.93% | 99.07% | 99.01% | 100.00% | 100.00% | 100.00% | 100.00% | 48.72% | 99.07% |
| transformer_1m_scratch | 98.68% | 98.82% | 98.76% | 100.00% | 100.00% | 100.00% | 100.00% | 48.52% | 98.82% |
| transformer_1m_pretrained | 98.73% | 98.89% | 98.82% | 100.00% | 100.00% | 100.00% | 100.00% | 49.29% | 98.89% |

Per-class precision / recall at full coverage:

| design | hangul P / R | latin P / R |
|---|---:|---:|
| table | 86.61% / 98.25% | 98.42% / 87.80% |
| linear | 96.64% / 99.30% | 99.42% / 97.23% |
| cnn | 98.16% / 99.63% | 99.70% / 98.50% |
| transformer_1m_scratch | 97.81% / 99.43% | 99.54% / 98.22% |
| transformer_1m_pretrained | 97.82% / 99.57% | 99.65% / 98.22% |

#### Task 2 — Latin token kind (N = 74,711)

Class balance: command 36,808 (49.27 %), identifier 23,264 (31.14 %), prose 14,639 (19.59 %).

| design | macro P | macro R | micro acc | P@10% | P@25% | P@50% | P@75% | Rmacro@50% | Rmacro@100% |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| table | 50.80% | 52.73% | 50.75% | 76.32% | 66.51% | 54.49% | 53.62% | 28.47% | 52.73% |
| linear | 57.25% | 58.69% | 56.17% | 86.67% | 78.17% | 67.37% | 60.77% | 36.11% | 58.69% |
| cnn | 62.40% | 63.88% | 61.14% | 97.22% | 86.86% | 75.27% | 67.26% | 40.79% | 63.88% |
| transformer_1m_scratch | 61.74% | 62.61% | 58.60% | 97.62% | 82.62% | 70.64% | 63.86% | 39.29% | 62.61% |
| transformer_1m_pretrained | 60.85% | 62.44% | 59.64% | 97.07% | 81.51% | 71.38% | 65.15% | 38.50% | 62.44% |

Per-class precision / recall at full coverage:

| design | command P / R | identifier P / R | prose P / R |
|---|---:|---:|---:|
| table | 66.86% / 39.71% | 54.80% / 69.03% | 30.74% / 49.44% |
| linear | 71.68% / 46.10% | 67.25% / 69.25% | 32.82% / 60.71% |
| cnn | 76.24% / 51.33% | 74.62% / 72.35% | 36.35% / 67.97% |
| transformer_1m_scratch | 77.35% / 45.89% | 73.77% / 70.84% | 34.09% / 71.09% |
| transformer_1m_pretrained | 75.91% / 48.89% | 71.46% / 73.03% | 35.17% / 65.41% |

#### Task 3 — segment kind with segment context (N = 134,715)

Class balance: command-line 51,494 (38.22 %), code 23,264 (17.27 %), prose 59,957 (44.51 %).

| design | macro P | macro R | micro acc | P@10% | P@25% | P@50% | P@75% | Rmacro@50% | Rmacro@100% |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| table | 59.86% | 63.20% | 61.73% | 84.00% | 74.74% | 69.60% | 66.34% | 39.87% | 63.20% |
| linear | 67.55% | 68.58% | 68.60% | 97.30% | 93.11% | 85.53% | 75.75% | 43.25% | 68.58% |
| cnn | 73.49% | 74.74% | 74.51% | 99.78% | 99.14% | 91.14% | 82.99% | 46.19% | 74.74% |
| transformer_1m_scratch | 73.82% | 73.34% | 74.15% | 98.54% | 96.24% | 89.44% | 82.24% | 45.15% | 73.34% |
| transformer_1m_pretrained | 71.54% | 72.41% | 72.29% | 96.86% | 92.50% | 86.45% | 79.85% | 44.98% | 72.41% |

Per-class precision / recall at full coverage:

| design | command-line P / R | code P / R | prose P / R |
|---|---:|---:|---:|
| table | 60.01% / 47.40% | 50.61% / 72.22% | 68.95% / 69.97% |
| linear | 68.87% / 54.06% | 63.26% / 71.83% | 70.52% / 79.84% |
| cnn | 73.04% / 67.09% | 69.81% / 77.33% | 77.61% / 79.79% |
| transformer_1m_scratch | 74.53% / 64.40% | 72.41% / 72.44% | 74.51% / 83.18% |
| transformer_1m_pretrained | 72.45% / 61.22% | 68.55% / 75.45% | 73.63% / 80.56% |

### R6.4 What a public-data score says and does not say

A public-data score measures how well a ranker design separates the stated
labels on held-out public documents from the same six public source families:
it says that the design generalises to unseen public pages, command pages,
documentation entries, source files and English prose from this split, and that
the document-level and token-form-level holdout gives no training pair access to
a held-out token form. It does **not** measure the person: the maintainer's own
records are not a training set and not a scoring set in this round, and no
figure above is evidence about the maintainer's typing, offer acceptance or
personalization. Personalization is measured separately on later personal data,
which is never trained on. The public score also does not measure production
latency, live candidate-window or offer events, colloquial typed-chat register,
or real-proportion typing frequencies; the counts are selection-capped and the
labels are source-derived, and one split seed (451) was used.

### R6.5 Reproduce

```sh
# split build (public data only; seed 451, proportion 0.2 per document source)
python3 tools/build-ranker-base-data.py \
    --aihub-records <aihub-records-corpus> --kowiki-dump <kowiki-dump> \
    --kfreq-dir <nikl-2003-freq> --round2 <round2-dir> \
    --out C:/Users/pc/hunmin-measurements/ranker-base-split-2026-12-20 \
    --layout sin3-p2-basic --latin-layout us-qwerty \
    --sim build/hunmin-sim.exe --data libhunmin/data \
    --context-windows w1,w3,segment --two-channel-keys \
    --holdout-seed 451 --holdout-proportion default=0.2
python3 tools/build-ranker-base-data.py --selfcheck \
    --sim build/hunmin-sim.exe --data libhunmin/data
# training-document-only pretraining corpus (public sentences)
python3 <round6-dir>/extract_pretrain_sentences_split.py --repo <worktree> \
    --aihub-records <aihub-records-corpus> --kowiki-dump <kowiki-dump> \
    --round2 <round2-dir> --out <round6-dir>/pretrain-sentences-train.jsonl
python3 <round6-dir>/build_pretrain_corpus.py \
    --sentences <round6-dir>/pretrain-sentences-train.jsonl \
    --out <round6-dir>/pretrain-corpus-train.jsonl \
    --meta <round6-dir>/pretrain-corpus-train.meta.json \
    --repo <worktree> --sim build/hunmin-sim.exe --data libhunmin/data \
    --vocab <ranker-base-split-dir>/vocab.json
# GPU pretraining and per-task neural training (public training split only)
python3 pretrain_round5_gpu.py --corpus pretrain-corpus-train.jsonl \
    --corpus-meta pretrain-corpus-train.meta.json --pairs-vocab vocab.json \
    --out-dir . --epochs 2 --batch 128 --lr 1e-3 --seed 424 --device cuda
python3 train_round6_neural.py --base-dir <split-dir> --out-dir <round6-dir> \
    --vocab extended_vocab.json --task <task1|task2|task3> --design tx \
    --tag transformer_1m_<task>_scratch --epochs 3 --batch 128 --lr 1e-3 \
    --seed 424 --device cuda
python3 train_round6_neural.py --base-dir <split-dir> --out-dir <round6-dir> \
    --vocab extended_vocab.json --task <task1|task2|task3> --design tx \
    --tag transformer_1m_<task>_pretrained --pretrained checkpoints/pretrain_two_channel_lm.pt \
    --epochs 3 --batch 128 --lr 1e-3 --seed 424 --device cuda
python3 train_round6_neural.py --base-dir <split-dir> --out-dir <round6-dir> \
    --vocab extended_vocab.json --task <task1|task2|task3> --design cnn \
    --tag cnn_<task>_scratch --epochs 8 --batch 128 --lr 2e-3 --seed 424 --device cuda
# classical designs (this PC CPU)
PYTHONPATH=<round2-dir>/pydeps python3 train_round6_classical.py \
    --base-dir <split-dir> --out-dir <round6-dir> --tasks task1,task2,task3
# held-out evaluation and tables (GPU or CPU)
python3 eval_round6.py --dir <round6-dir> --base-dir <split-dir> \
    --out <round6-dir>/round6-eval-results.json --device cuda --threads 4
```

Artefacts in the round-6 directory: `pretrain-sentences-train.jsonl` (+ meta),
`pretrain-corpus-train.jsonl` (+ meta), `extended_vocab.json`,
`checkpoints/pretrain_two_channel_lm.pt` (+ `pretrain_training_results.json`),
the nine per-task neural checkpoints (`transformer_1m_<task>_scratch.pt`,
`transformer_1m_<task>_pretrained.pt`, `cnn_<task>_scratch.pt`, each with
`.meta.json` and training results), the six classical checkpoints
(`table_<task>.json`, `linear_<task>.json`, each with `.meta.json`),
`round6-eval-results.json`, `tables.md`, `meta.json`, logs, and the scripts
(`extract_pretrain_sentences_split.py`, `build_pretrain_corpus.py`,
`model_lib_round5.py`, `context_features.py`, `pretrain_round5_gpu.py`,
`train_round6_neural.py`, `train_round6_classical.py`, `eval_round6.py`).
The document check is `python3 tools/docs-lint.py --build-dir build` (exit 0 in
the configured worktree).

## Round 7 (2026-12-20) — personalization inside the input method

Status: **seventh-round measurement for issue #424, not a ruling.** This section
adds no behaviour, offer surface, record store, REQ id, SPEC entry, ABI change,
layout-data change or golden change, and it does not train or replace the base
model. The base is the shipped public-data model: the round-5 two-channel 1M
transformer (segment context, class-weighted, pretrained arm), checkpoint
`transformer_1m_two_channel_segment_weighted_pretrained.pt` (SHA-256
`7253d28b6fec2f951301a26a50348c03da0616a862ffeb23dea4f228904b7d48`), trained on
public key-level pairs only. Its weights stay fixed in every personalized arm;
there is no retraining, no GPU job and no separate environment. The round-6
public split was inspected as an input but was not used to construct or score
personal state, because it has no maintainer-log personalization target and
round-6 itself says it does not measure the person.

The personal-state simulation runs in time order on the maintainer's log on
this PC only: every committed word in sessions 0–3 updates the personal state
(1,465 committed words: 16 in session 0, 740 in session 1, 367 in session 2 and
342 in session 3), nothing is trained in a separate pass, and sessions 4–6 are
evaluation only (the same 6,103 decision points and 56 wrong-mode points as
rounds 2–5). Evaluation freezes the state before scoring sessions 4–6. No raw
personal text is written to any result or document; the C prototype uses
synthetic inputs only. All figures below are `engine-measured` on this PC.

### Round 7 designs

Four designs were compared, following the candidates in
`docs/INTENT-90-PERCENT.md` §6 and §7. All four change only how the base
probability is adjusted at a keystroke; the base forward pass is unchanged.

| design | state kept and bound | update at a word boundary | can run during typing? |
|---|---|---|---|
| **vocabulary + recency features** | exact-word table bounded at 2,048 entries (script, hashed word, count, last-seen commit) plus prefix table bounded at 8,192 entries (script, hashed prefix, count, last-seen commit); observed after sessions 0–3: 903 words and 1,681 prefixes | insert the committed word and its prefixes; add counts and refresh last-seen; fixed-weight feature score `0.5*log1p(count) + 1.0*exp(-age/256)*log1p(count)` per script plus exact-match term `0.5*exp(-age/256)*log1p(count)`; clipped logit shift in [-3, +3] | yes |
| **cache interpolation** | decayed prefix cache bounded at 4,096 entries (script, hashed prefix, decayed mass, last update; decay 0.99 per commit); observed after sessions 0–3: 1,681 entries | add 1 to each prefix mass of the committed word after lazy decay; at a keystroke interpolate p with the normalised cache script mass, `p' = (1-lambda)*p + lambda*p_cache`, `lambda = min(0.5, total/(total+1))` | yes |
| **small personal layer** | 304 weights + 1 bias in float32 (1,220 B): two 128-d frozen last hidden states plus 48-d segment context, L2-normalised per point | keep the base frozen; online SGD on the committed label using the final keystroke feature, learning rate 0.05, L2 1e-4, gradient-norm clip 1.0, weight-norm cap 4.0, bias in [-2, +2]; adjustment is `logit(p) + w·x + b` | yes |
| **script prior** | two decayed script masses (Hangul, Latin; decay 0.99 per commit) plus commit count (20 B); observed after sessions 0–3: mass 97.38 Hangul / 2.62 Latin | update the two masses and commit count in O(1); at a keystroke shift `logit(p)` by `0.5*(logit(r_latin) - logit(0.7008))`, where `r_latin` is the Laplace-smoothed recent Latin share and 0.7008 is the public-pair Latin prior | yes |

None of the four designs needs the one-to-two-minute idle window; each update is
a small bounded operation at a word boundary and each decision is a bounded
look-up or dot product during typing.

### Round 7 before/after on sessions 4–6

The control arm is the frozen public base with no personal state. `rec@.20` and
`rec@.50` are wrong-mode recall at show thresholds 0.20 and 0.50;
`shown P@.20` and `shown P@.50` are shown-candidate precision at those
thresholds; `accept P@.90` is accepted precision at accept threshold 0.90;
`accepted` is the number of accepted points at 0.90; `top-1` is overall script
accuracy. All figures are `engine-measured` on the same 6,103 points / 56
wrong-mode points (1,465 personal commits from sessions 0–3).

| design | rec@.20 | shown P@.20 | rec@.50 | shown P@.50 | accept P@.90 | accepted | top-1 |
|---|---:|---:|---:|---:|---:|---:|---:|
| control (no personalization) | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% | 72 | 97.76% |
| vocabulary + recency features | 41.07% | 12.37% | 39.29% | 17.05% | 21.62% | 74 | 97.69% |
| cache interpolation | 42.86% | 10.08% | 37.50% | 18.58% | 22.06% | 68 | 97.92% |
| small personal layer | 41.07% | 14.11% | 37.50% | 17.65% | 22.97% | 74 | 97.82% |
| script prior | 41.07% | 16.91% | 35.71% | 20.41% | 28.99% | 69 | 98.13% |

Shown counts are 195 at show 0.20 and 125 at show 0.50 for the control; for the
script-prior design they are 136 and 98. The table is a small-sample result:
the 56 wrong-mode points move one step at a time (a single point is 1.79 %
recall), and no arm approaches the 90 % accepted-precision bar. The four arms
use fixed design constants chosen before scoring sessions 4–6; they were not
tuned on the evaluation sessions.

### Round 7 cold-start curve

Each row scores sessions 4–6 after applying that many earlier sessions of
personal data in order (`0` is the control with no personal data; `1` is
session 0 only; `2` is sessions 0–1; `3` is sessions 0–2; `4` is sessions 0–3).
All figures are `engine-measured` on the same evaluation split.

| design | earlier sessions applied | top-1 | rec@.20 | shown P@.20 | rec@.50 | shown P@.50 | accept P@.90 |
|---|---:|---:|---:|---:|---:|---:|---:|
| vocabulary + recency features | 0 | 97.76% | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% |
| vocabulary + recency features | 1 | 97.76% | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% |
| vocabulary + recency features | 2 | 97.92% | 41.07% | 12.78% | 39.29% | 19.13% | 22.22% |
| vocabulary + recency features | 3 | 97.72% | 42.86% | 13.04% | 37.50% | 16.80% | 21.62% |
| vocabulary + recency features | 4 | 97.69% | 41.07% | 12.37% | 39.29% | 17.05% | 21.62% |
| cache interpolation | 0 | 97.76% | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% |
| cache interpolation | 1 | 97.76% | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% |
| cache interpolation | 2 | 97.94% | 41.07% | 12.04% | 39.29% | 19.30% | 22.54% |
| cache interpolation | 3 | 97.61% | 42.86% | 4.87% | 39.29% | 16.42% | 22.73% |
| cache interpolation | 4 | 97.92% | 42.86% | 10.08% | 37.50% | 18.58% | 22.06% |
| small personal layer | 0 | 97.76% | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% |
| small personal layer | 1 | 97.76% | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% |
| small personal layer | 2 | 97.82% | 41.07% | 12.85% | 39.29% | 18.18% | 22.54% |
| small personal layer | 3 | 97.84% | 41.07% | 13.77% | 39.29% | 18.33% | 22.54% |
| small personal layer | 4 | 97.82% | 41.07% | 14.11% | 37.50% | 17.65% | 22.97% |
| script prior | 0 | 97.76% | 41.07% | 11.79% | 39.29% | 17.60% | 22.22% |
| script prior | 1 | 98.10% | 41.07% | 16.91% | 35.71% | 20.00% | 27.14% |
| script prior | 2 | 98.10% | 41.07% | 17.42% | 39.29% | 21.15% | 28.17% |
| script prior | 3 | 98.16% | 41.07% | 16.91% | 35.71% | 20.83% | 28.57% |
| script prior | 4 | 98.13% | 41.07% | 16.91% | 35.71% | 20.41% | 28.99% |

### Round 7 cost inside an input method

Measured with a C prototype outside the repository (`personal_cost_prototype.c`,
compiled with llvm-mingw `gcc -O2`, synthetic inputs, QueryPerformanceCounter,
7 trials, 300,000 decisions and 50,000 updates per trial, state initialisation
outside the timed region). State sizes are the fixed bounds allocated; decision
and update times are median per call. Times exclude the frozen base forward
pass (2.00 ms median per keystroke for this model on this PC in round 5).

| design | state bound | decision time | update time | timing window |
|---|---:|---:|---:|---|
| vocabulary + recency features | 240.00 KiB (245,760 B) | 117.5 ns (0.118 µs) | 24.8 ns (0.025 µs) | during typing |
| cache interpolation | 96.00 KiB (98,304 B) | 19.2 ns (0.019 µs) | 75.4 ns (0.075 µs) | during typing |
| small personal layer | 1.19 KiB (1,220 B) | 210.0 ns (0.210 µs) | 636.0 ns (0.636 µs) | during typing |
| script prior | 20 B | 59.7 ns (0.060 µs) | 3.3 ns (0.003 µs) | during typing |

**Feasibility and favoured design.** Personalization inside the input method is
feasible at the stated cost: all four designs add sub-microsecond C kernels and
at most 240 KiB of bounded local state to the frozen public base with no GPU,
separate environment or retrain, and the figures favour the script-prior design
(shown precision 11.79 % → 16.91 % at show 0.20 and 17.60 % → 20.41 % at show
0.50; accepted precision 22.22 % → 28.99 % at accept 0.90, with wrong-mode
recall 41.07 % → 41.07 % at show 0.20 and 39.29 % → 35.71 % at show 0.50).

### Round 7 reproduce and artefacts

All artefacts, scripts and top-level `meta.json` (with hashes) are outside the
repository in
`C:/Users/pc/hunmin-measurements/intent-ranking-round7-2026-12-20/`:
`simulate_round7.py`, `round7-personalization-results.json` (+ meta),
`personal_cost_prototype.c`, `personal_cost_prototype.exe`,
`cost-round7-results.json` (+ meta), logs and `meta.json`. The raw maintainer
log is not copied there; only the round-2 snapshot hash and aggregate counts,
ratios and timings are recorded.

```sh
PYTHONPATH=<round2-dir>/pydeps python3 <round7-dir>/simulate_round7.py \
    --repo <worktree> --round5-dir <round5-dir> --round1-dir <round1-dir> \
    --round2-dir <round2-dir> --base-dir <ranker-base-keylevel-dir> \
    --log <round2-dir>/windows.trace.snapshot \
    --sim <worktree>/build/hunmin-sim.exe \
    --out <round7-dir>/round7-personalization-results.json
<llvm-mingw>/bin/gcc.exe -O2 -o <round7-dir>/personal_cost_prototype.exe \
    <round7-dir>/personal_cost_prototype.c -lm
<round7-dir>/personal_cost_prototype.exe > <round7-dir>/cost-round7-results.json
python3 tools/docs-lint.py --build-dir build
```

The document check is `python3 tools/docs-lint.py --build-dir build` (exit 0 in
the configured worktree).
