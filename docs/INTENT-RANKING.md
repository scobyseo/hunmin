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
