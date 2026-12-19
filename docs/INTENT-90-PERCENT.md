# INTENT-90-PERCENT — what would take an accepted candidate to 90 % right

Status: **research and measurement for issue #445, not a ruling.** This document
adds no behaviour, no offer surface, no REQ id, no SPEC entry and no ABI change.
Raw personal text is not in this document, the repository or the reports; only
counts, ratios, thresholds and bibliographic identifiers are carried here.

## 0. Contract

- **Request.** Answer, with a literature survey and one measurement, what would
  take an offered script candidate, once accepted, to be right 90 % of the time;
  compute the round-4 precision-coverage curve; measure the public/maintainer
  distribution difference; compare lower-inference designs by selection cost;
  and give a ranked list of methods.
- **Kind of work.** Measurement, literature review and decision-support (not
  design approval, not implementation).
- **Deliverables.** This document; the external artefacts under
  `C:/Users/pc/hunmin-measurements/intent-90-2026-12-19/` (scripts, result JSON
  and `meta.json`); a pull request whose body says `Refs #445`.
- **Not done.** No change to `libhunmin/`, `frontends/`, the ABI, layout data,
  goldens or any SPEC; no implementation of a ranker, offer surface or learning
  loop; no new logs collected; no training on the existing maintainer log; no
  ruling; no exchange of personal data outside this PC.
- **Question.** None asked here; the maintainer chooses from the ranked list and
  rules what to implement.

### Evidence grades

The four grades are `docs/MODES-MEASUREMENT.md` §5 rule 7: `engine-measured`,
`readable-prior-art`, `reported`, `unverifiable-here`. `engine-measured` marks
a figure computed on this machine from the named artefact or round-4 weights;
it is not a population claim and, for the maintainer's log, is measured on the
evaluation set (sessions 4–6) that is never trained on. `readable-prior-art`
marks a literature record with its read depth stated. `reported` marks a
person's experience or a vendor/product self-report. `unverifiable-here` marks
a fact this machine cannot measure (live acceptance, glance time, commercial
product internals).

## 1. The maintainer's words and the rules applied here

Question (#445, 2026-12-19, verbatim):

> "90%의 성공률을 만들려면 뭘 해야 할까? 자료를 찾아보고 방법을 제시해봐"

Premise correction (issue #445, 2026-12-19, verbatim):

> "지금 내가 입력한 그 문장들은 네가 학습한 내용과 굉장히 차이가 있을 수 있어. 그 사실을 인식한 상태에서 방법론을 찾아야 될 거야. 어차피 학습셋과 비교셋이 전혀 다르다면 이건 아무 의미가 없는 거잖아."

Correction on the existing log as evaluation data (issue #445, 2026-12-19,
verbatim):

> "일단 지금까지 내가 사용했던 그 입력들도 평가에는 사용해 그래서. 나한테 그 결과는 알려 줘."

What is applied in this document:

1. The existing maintainer log is the **evaluation set** for now (the sessions
   4–6 split used since round 2), and its figures are reported as the model's
   figures. It is never trained on; the three-arm comparison that would have
   trained on sessions 0–3 is not run.
2. The public/maintainer distribution difference is measured as a diagnostic
   (§3), not as a model score.
3. Nothing in the evaluation set is trained on, including by the diagnostic
   classifier in §3: its maintainer-token training side uses sessions 0–3 only
   and its evaluation side is sessions 4–6.

## 2. Precision-coverage curve from the round-4 outputs

### 2.1 What was computed

The round-4 result JSON records only summaries and thresholds; it does not
store per-point probabilities. Per-point probabilities were therefore
recomputed from the round-4 weights (table/linear JSON and CNN/transformer `.pt`
checkpoints) with the round-4 evaluation harness's own feature and model code,
on the same round-2 snapshot (`sha256 05ccec2e…`, 7 sessions, 6,103 test points,
56 wrong-mode points, sessions 4–6), on this PC only. For a point with
predicted Latin probability `p_latin` and logged mode `m`, the other-script
probability is `p_other = p_latin` when `m` is Hangul and `1 - p_latin` when `m`
is Latin. A point is wrong-mode when the person's final kept script differs
from `m`.

Definitions on the curve:

- **offered set at threshold t:** points with `p_other >= t`; **offer rate** is
  its size divided by 6,103.
- **shown precision:** share of offered points that are wrong-mode; the offered
  other-script reading would have been right exactly on those points.
- **accepted precision (the offer kept as typed):** in the offline proxy an
  offered candidate is kept as typed exactly when the final kept script differs
  from `m`, so at a single threshold this equals shown precision. The round-4
  design separates the show threshold from a stricter accept threshold; the
  single-threshold curve below sweeps both names together and also lists the
  round-4 accept-0.90 row for comparison.
- **wrong-mode recall:** wrong-mode points offered divided by 56.

All rows in this section are `engine-measured` on the round-2 snapshot with the
round-4 checkpoints (public training data only; no personal-log weights).

### 2.2 Headline model: class-weighted segment 1M transformer

| threshold | offered | offer rate | offered right | shown / accepted precision | wrong-mode recall |
|---:|---:|---:|---:|---:|---:|
| 0.050 | 458 | 7.50 % | 33 | 7.2 % | 58.9 % |
| 0.200 | 318 | 5.21 % | 29 | 9.1 % | 51.8 % |
| 0.500 | 207 | 3.39 % | 24 | 11.6 % | 42.9 % |
| 0.800 | 170 | 2.79 % | 23 | 13.5 % | 41.1 % |
| 0.900 | 120 | 1.97 % | 23 | 19.2 % | 41.1 % |
| 0.950 | 88 | 1.44 % | 18 | 20.4 % | 32.1 % |
| 0.990 | 62 | 1.02 % | 11 | 17.7 % | 19.6 % |
| 0.995 | 52 | 0.85 % | 11 | 21.1 % | 19.6 % |
| 0.999 | 31 | 0.51 % | 7 | 22.6 % | 12.5 % |

**The two threshold figures.**

- **Accepted precision first reaches 90 %:** **never** on this test split; the
  maximum threshold-set precision is **30.0 %** (3 wrong-mode of 10 offered, at
  threshold `0.99998986`, offer rate **0.164 %**, wrong-mode recall **5.4 %**,
  covering **3 of 56** wrong-mode points). The top-k diagnostic gives the same
  maximum (30.0 % at `k = 10`, 3 of 56).
- **Accepted precision first reaches 50 %:** **never** on this test split; the
  same 30.0 % maximum is below 50 %.
- At the round-4 accept threshold 0.90 the accepted precision is **19.2 %**
  (120 accepted, 1.97 % offer rate, 23 of 56 wrong-mode = 41.1 % recall), which
  reconciles with the published round-4 summary.
- At the round-4 show threshold 0.20 the shown precision is **9.1 %** (318
  shown, 5.21 % show rate, 29 of 56 = 51.8 % recall), also reconciling with the
  published round-4 table.

### 2.3 All 24 round-4 models

"Max precision" is the best threshold-set precision (ties in `p_other` kept
together) and its offer rate; the last two columns ask whether the precision
curve reaches 50 % or 90 % at any threshold and, if so, at which offered count
and offer rate. The class-weighted segment 1M transformer is the first row.

| model (window, arm, design) | max precision | offered at max | offer rate | wrong covered | reaches 50 % | reaches 90 % |
|---|---:|---:|---:|---:|---|---|
| segment, weighted, transformer 1M | 30.0 % | 10 | 0.16 % | 3/56 | not reached | not reached |
| segment, weighted, table | 55.6 % | 9 | 0.15 % | 5/56 | 56 % at 9 (0.15 %) | not reached |
| segment, weighted, linear | 42.9 % | 7 | 0.11 % | 3/56 | not reached | not reached |
| segment, weighted, CNN | 23.7 % | 38 | 0.62 % | 9/56 | not reached | not reached |
| segment, unweighted, transformer 1M | 30.0 % | 10 | 0.16 % | 3/56 | not reached | not reached |
| segment, unweighted, table | 50.0 % | 8 | 0.13 % | 4/56 | 50 % at 8 (0.13 %) | not reached |
| segment, unweighted, linear | 33.3 % | 9 | 0.15 % | 3/56 | not reached | not reached |
| segment, unweighted, CNN | 22.7 % | 22 | 0.36 % | 5/56 | not reached | not reached |
| w1, weighted, transformer 1M | 50.0 % | 4 | 0.07 % | 2/56 | 50 % at 4 (0.07 %) | not reached |
| w1, weighted, table | 36.7 % | 30 | 0.49 % | 11/56 | not reached | not reached |
| w1, weighted, linear | 26.3 % | 38 | 0.62 % | 10/56 | not reached | not reached |
| w1, weighted, CNN | 21.7 % | 23 | 0.38 % | 5/56 | not reached | not reached |
| w1, unweighted, transformer 1M | 50.0 % | 6 | 0.10 % | 3/56 | 50 % at 6 (0.10 %) | not reached |
| w1, unweighted, table | 100.0 % | 3 | 0.05 % | 3/56 | 60 % at 5 (0.08 %) | 100 % at 3 (0.05 %) |
| w1, unweighted, linear | 30.0 % | 30 | 0.49 % | 9/56 | not reached | not reached |
| w1, unweighted, CNN | 20.8 % | 24 | 0.39 % | 5/56 | not reached | not reached |
| w3, weighted, transformer 1M | 19.2 % | 52 | 0.85 % | 10/56 | not reached | not reached |
| w3, weighted, table | 50.0 % | 8 | 0.13 % | 4/56 | 50 % at 8 (0.13 %) | not reached |
| w3, weighted, linear | 19.2 % | 26 | 0.43 % | 5/56 | not reached | not reached |
| w3, weighted, CNN | 22.2 % | 45 | 0.74 % | 10/56 | not reached | not reached |
| w3, unweighted, transformer 1M | 21.3 % | 61 | 1.00 % | 13/56 | not reached | not reached |
| w3, unweighted, table | 50.0 % | 8 | 0.13 % | 4/56 | 50 % at 8 (0.13 %) | not reached |
| w3, unweighted, linear | 17.9 % | 28 | 0.46 % | 5/56 | not reached | not reached |
| w3, unweighted, CNN | 21.6 % | 37 | 0.61 % | 8/56 | not reached | not reached |

**Reading the curve (finding, not ruling).** On this evaluation split the
round-4 models do not merely miss a 90 % bar; most do not reach 50 % accepted
precision at any threshold. The two threshold-set points that reach 90 % and
50 % do so on a handful of offers: the only 90 % point is 3 offered points
(3/3, 0.05 % offer rate, 3/56 wrong-mode points); the largest 50 % point of the
class-weighted segment table has 9 offered points (5/56 wrong-mode points).
The curve is therefore dominated by the scarcity of wrong-mode points (56 of
6,103, 0.92 %) and by false shows on normal typing; abstaining further can only
shrink coverage to a few points. Whether a larger offer population from new
data or a different decision surface changes this is the question the ranked
list addresses, not a result of this capture.

## 3. Public/maintainer distribution difference (diagnostic)

A simple binary domain classifier was trained to separate public selected token
forms from the maintainer's token forms, with a time split on the log:

- Log: sessions 0–3 token forms used for training (1,465 slots); sessions 4–6
  token forms used only for evaluation (875 slots). Sessions 4–6 are never
  trained on by this diagnostic either.
- Public: 24,899 selected token forms in `tokens.tsv`; split by deterministic
  token hash (roughly 80/20 into 19,836 / 5,063) and balanced by a fixed-seed
  sample to the same count per class (1,465 train rows per class; 875 test rows
  per class).
- Features: hashed character 1–3 grams (4,096 buckets), script flag, length,
  digit/uppercase/punctuation flags; logistic regression (AdamW, 120 epochs).

| quantity | value |
|---|---:|
| held-out balanced accuracy | **84.9 %** |
| AUC | **92.3 %** |
| public-side test accuracy | 76.0 % |
| log-side test accuracy | 93.8 % |
| accuracy on Hangul-script test tokens (1,127) | 79.5 % |
| accuracy on Latin-script test tokens (623) | 94.7 % |
| hold-out split majority baseline | 50.0 % |
| log train forms also present in the public selected forms | 50.0 % |
| log test forms also present in the public selected forms | 53.3 % |

What it implies for transfer: the classifier can tell the two sources apart
well above chance (84.9 % balanced accuracy, 0.923 AUC), and separation remains
substantial within the Hangul-only and Latin-only token subsets. Token-form
overlap is only about half even though the form may exist in the public list;
the public register and frequency distribution still differ. Public-data scores
on the maintainer log therefore measure performance under a different
distribution, and a improvement that adds public data alone is not obviously
the mechanism that closes the gap. This diagnostic is `engine-measured` on this
PC and is a distribution-difference finding, not a model score and not a claim
about other people or other corpora.

## 4. Literature

Method: Crossref, OpenAlex and arXiv metadata/abstracts were queried on
2026-12-19; identifiers were checked against the resolver/API or the ACL
Anthology page. Full-text reads are marked as PDF reads for this study or as
reused in-tree full-text records; everything else is abstract-only or metadata
only. No code was copied and no corpus was downloaded into the repository.

**Size: 37 rows.** Read-depth split: **10 full text** (8 PDF read for this study,
2 reused in-tree full-text records `docs/INTENT-RANKING.md` L1/L9 and the
in-tree reading it cites), **26 abstract-only**, **1 metadata-only**.

### 4.1 Selective prediction, calibration, conformal prediction, learning to defer

| # | source (author, year, title, venue) | identifier | read depth | grade | what it gives this study |
|---|---|---|---|---|---|
| S1 | C. Chow, 1970, *On optimum recognition error and reject tradeoff*, IEEE Transactions on Information Theory | DOI `10.1109/TIT.1970.1054406` | abstract | `readable-prior-art` | optimum rejection rule; error/reject tradeoff is the foundation of confidence-threshold abstention |
| S2 | A. Niculescu-Mizil, R. Caruana, 2005, *Predicting good probabilities with supervised learning*, ICML 2005 | DOI `10.1145/1102351.1102430` | abstract | `readable-prior-art` | probability distortion of different learners; Platt scaling and isotonic calibration and their data needs |
| S3 | V. Vovk, A. Gammerman, G. Shafer, 2005, *Algorithmic Learning in a Random World*, Springer | DOI `10.1007/b106715` | metadata only | `readable-prior-art` | book-length basis of conformal prediction and exchangeability-based guarantees (title/venue only here) |
| S4 | C. Guo, G. Pleiss, Y. Sun, K. Q. Weinberger, 2017, *On Calibration of Modern Neural Networks*, ICML 2017 | arXiv `1706.04599` | abstract | `readable-prior-art` | modern neural networks are poorly calibrated; temperature scaling is a cheap post-hoc calibration |
| S5 | Y. Geifman, R. El-Yaniv, 2017, *Selective Classification for Deep Neural Networks*, NeurIPS 2017 | arXiv `1705.08500` | abstract | `readable-prior-art` | selective classifier for a desired risk level by rejecting instances; coverage-risk shape |
| S6 | D. Madras, T. Pitassi, R. Zemel, 2018, *Predict Responsibly: Improving Fairness and Accuracy by Learning to Defer*, NeurIPS 2018 | arXiv `1711.06664` | abstract | `readable-prior-art` | learning to defer to an external decision-maker, including biased/inconsistent experts |
| S7 | H. Mozannar, D. Sontag, 2020, *Consistent Estimators for Learning to Defer to an Expert*, ICML 2020 | arXiv `2006.01862` | abstract | `readable-prior-art` | classifier-plus-rejector formulation with a consistent surrogate for deferral |
| S8 | J. Xin, R. Tang, Y. Yu, J. Lin, 2021, *The Art of Abstention: Selective Prediction and Error Regularization for Natural Language Processing*, ACL-IJCNLP 2021 | DOI `10.18653/v1/2021.acl-long.84` | abstract | `readable-prior-art` | selective prediction in NLP; confidence estimators matter separately from raw accuracy; error regularization |
| S9 | A. N. Angelopoulos, S. Bates, 2021, *A Gentle Introduction to Conformal Prediction and Distribution-Free Uncertainty Quantification*, arXiv | arXiv `2107.07511` | abstract | `readable-prior-art` | distribution-free finite-sample prediction sets with user-specified coverage (e.g. 90 %) |
| S10 | E. Bondi, R. Koster, H. Sheahan, M. Chadwick, et al., 2021, *Role of Human-AI Interaction in Selective Prediction*, arXiv | arXiv `2112.06751` | abstract | `readable-prior-art` | human behaviour changes when informed about deferral/AI prediction; interface messaging affects accuracy |
| S11 | A. Fisch, T. Jaakkola, R. Barzilay, 2022, *Calibrated Selective Classification*, arXiv | arXiv `2208.12084` | abstract | `readable-prior-art` | selective calibration: accepted predictions should have calibrated uncertainty, not only average accuracy |
| S12 | W. Jitkrittum, N. Gupta, A. K. Menon, H. Narasimhan, et al., 2023, *When Does Confidence-Based Cascade Deferral Suffice?*, NeurIPS 2023 | arXiv `2307.02764` | abstract | `readable-prior-art` | conditions where confidence-based deferral fails and post-hoc deferral improves it |
| S13 | J. C. Cresswell, Y. Sui, B. Kumar, N. Vouitsis, 2024, *Conformal Prediction Sets Improve Human Decision Making*, ICML 2024 | arXiv `2401.13744` | abstract | `readable-prior-art` | pre-registered RCT: conformal prediction sets improved human decision accuracy over fixed-size sets with the same coverage |
| S14 | H. Liang, L. Peng, J. Sun, 2024, *Selective Classification Under Distribution Shifts*, arXiv | arXiv `2405.05160` | abstract | `readable-prior-art` | generalized selective classification with label/covariate shift; confidence scores may misrank under shift |
| S15 | E. Horvitz, 1999, *Principles of mixed-initiative user interfaces*, CHI 1999 | DOI `10.1145/302979.303030` | abstract | `readable-prior-art` | acting/showing should weigh the cost of a wrong action against the benefit of being right and the user's attention |

### 4.2 Input methods and conversion precedents (top candidate at 90 % and conditions)

| # | source (author, year, title, venue) | identifier | read depth | grade | what it gives this study |
|---|---|---|---|---|---|
| I1 | M. Takahashi, T. Shinchu, K. Yoshimura, K. Shudo, 1996, *Processing homonyms in the Kana-to-Kanji conversion*, COLING 1996 | DOI `10.3115/993268.993384` | abstract | `readable-prior-art` | co-occurrence method reached 79.6 % per-word kana-to-kanji accuracy, below 90 %; corpus co-occurrence selection |
| I2 | Y. Ichimura, Y. Saito, K. Kimura, H. Hirakawa, 2000, *Kana-kanji conversion system with input support based on prediction*, COLING 2000 | DOI `10.3115/990820.990870` | abstract | `readable-prior-art` | prediction from typed kana plus system/user dictionaries and thresholds cut key operations to 78 %; candidate showing with dictionaries |
| I3 | H. Tokunaga, D. Okanohara, S. Mori, 2011, *Discriminative Method for Japanese Kana-Kanji Input Method*, WTIM@IJCNLP 2011 | ACL Anthology `W11-3502` | full text (PDF) | `readable-prior-art` | structured-SVM kana-kanji on human-annotated BCCWJ (39,764 sentences, 5-fold CV): 92.2 % precision / 92.4 % recall / 92.3 F1 overall; in-domain corpora and word/class n-gram features |
| I4 | A. Fowler, K. Partridge, C. Chelba, X. Bi, T. Ouyang, S. Zhai, 2015, *Effects of Language Modeling and its Personalization on Touchscreen Typing Performance*, CHI 2015 | DOI `10.1145/2702123.2702503` | abstract | `readable-prior-art` | closed-loop simulated touch typing with a web-scale LM: word error rate 38.4 % → 5.7 % (≈94.3 % word accuracy); LM personalization 5.7 % → 4.6 % (≈95.4 %) on Enron email |
| I5 | Y. Gumizawa, K. Yamamoto, 2018, *Analysis of Japanese Word Sense Disambiguation through Kana-Kanji Conversion*, Journal of Natural Language Processing | DOI `10.5715/jnlp.25.255` | abstract | `readable-prior-art` | kana-kanji WSD: ~2 points gain over baseline; matching the domain of training data matters; the data needed for the same accuracy grows exponentially |
| I6 | Z. Zhang, Y. Huang, H. Zhao, 2019, *Open Vocabulary Learning for Neural Chinese Pinyin IME*, ACL 2019 | DOI `10.18653/v1/P19-1154` | full text (PDF) | `readable-prior-art` | online vocabulary updated from user selections: top-1 MIU 71.32 % (People's Daily), top-5 89.7 % (TouchPal chat); adapts to a corpus switch in 2 epochs at batch 1; practical update every 64 instances |
| I7 | M. Tan, Y. Dai, D. Tang, Z. Feng, et al., 2022, *Exploring and Adapting Chinese GPT to Pinyin Input Method*, ACL 2022 | DOI `10.18653/v1/2022.acl-long.133`; arXiv `2203.00249` | full text (PDF) | `readable-prior-art` | GPT-based pinyin: P@1 76.55 % perfect / 22.22 % abbreviated (public GPT), best PinyinGPT-Concat 84.78 % / 37.06 %; P@10 92.06 % / 44.20 %; context enrichment and pinyin-constrained training |
| I8 | G. Sivek, M. Riley, 2022, *Spatial Model Personalization in Gboard*, Proc. ACM HCI 6 (MobileHCI) | DOI `10.1145/3546737` | full text (in-tree record) | `readable-prior-art` | per-user Gaussian key-center/covariance adaptation in Gboard; data quantity, weights and key clustering studied; small significant speed and decoder-accuracy gains (no absolute 90 % top-1 figure reported) |
| I9 | A. Sarhangzadeh, T. Watanabe, 2024, *Alignment-Based Decoding Policy for Low-Latency and Anticipation-Free Neural Japanese Input Method Editors*, Findings of ACL 2024 | DOI `10.18653/v1/2024.findings-acl.479` | full text (PDF) | `readable-prior-art` | neural encoder-decoder kana-kanji on BCCWJ (4.8M train samples, 2,000 Core test): 94.58 % precision, 6.04 % CER, but 48.6 % exact-sentence accuracy; 10–24 ms CPU latency; on-device memory is an open issue |
| I10 | Y. Zhang, Y. Zhang, H. Sun, Y. Wang, et al., 2024, *Neural Search Space in Gboard Decoder*, EMNLP 2024 Industry Track | DOI `10.18653/v1/2024.emnlp-industry.93` | full text (PDF) | `readable-prior-art` | live Gboard neural-LM decoder over millions of users: Words Modified Ratio baseline 4.5–7 %, relative reduction 0.26–1.19 %, latency +17–28 %; product metric, not a top-1 accuracy report |
| I11 | A. Hard, K. Rao, R. Mathews, S. Ramaswamy, et al., 2018, *Federated Learning for Mobile Keyboard Prediction*, arXiv | arXiv `1811.03604` | full text (PDF) | `readable-prior-art` | on-device federated next-word RNN LM: 1.5M clients, 600M sentences, 3,000 rounds, 4–5 days; top-1 next-word recall 12.5 % → 15.8 % on client caches (far below 90 %); privacy-preserving local learning |

### 4.3 Personalization from the person's own input

| # | source (author, year, title, venue) | identifier | read depth | grade | what it gives this study |
|---|---|---|---|---|---|
| P1 | R. Rosenfeld, 1994, *A hybrid approach to adaptive statistical language modeling*, HLT workshop 1994 | DOI `10.3115/1075812.1075827` | abstract | `readable-prior-art` | selective unigram/bigram caches plus static trigram; cache-based adaptation to recent text is established prior art |
| P2 | J. T. Goodman, 2001, *A bit of progress in language modeling*, Computer Speech & Language 15(4) | DOI `10.1006/csla.2001.0174` | abstract | `readable-prior-art` | caching, higher-order n-grams, skipping, Kneser-Ney and clustering; memory/quality trade-off |
| P3 | K. Tanaka-Ishii, 2006, *Word-based predictive text entry using adaptive language models*, Natural Language Engineering | DOI `10.1017/s1351324905004080` | abstract | `readable-prior-art` | four adaptive language models compared for predictive text entry in English, Thai and Japanese |
| P4 | B. Krause, E. Kahembwe, I. Murray, S. Renals, 2017, *Dynamic Evaluation of Neural Sequence Models*, ICML 2017 | arXiv `1709.07432` | abstract | `readable-prior-art` | adapts a neural model to recent history by gradient descent; re-occurring patterns get higher probability without retraining the base |
| P5 | S. Yoon, H. Yun, Y. Kim, G. Park, K. Jung, 2017, *Efficient Transfer Learning Schemes for Personalized Language Modeling using Recurrent Neural Network*, arXiv | arXiv `1701.03578` | full text (PDF) | `readable-prior-art` | on-device transfer with small personal data: ~8.4k/9.2k dialogue lines per character; ~4 h on a low-end GPU; perplexity 68.38 (0 sentences) → 52.94 (2,000) → 47.07 (6,000); transfer epochs 0–40 |
| P6 | L. Shao, S. Mantravadi, T. Manzini, A. Buendia, et al., 2020, *Examination and Extension of Strategies for Improving Personalized Language Modeling via Interpolation*, NLI 2020 (ACL workshop) | DOI `10.18653/v1/2020.nli-1.3` | abstract (PDF) | `readable-prior-art` | interpolating a global LSTM with a per-user n-gram model on Reddit: >80 % of users get a perplexity lift, average 5.2 % in the PDF abstract (the metadata record says 5.4 %) |
| P7 | C. Welch, C. Gu, J. K. Kummerfeld, V. Pérez-Rosas, et al., 2022, *Leveraging Similar Users for Personalized Language Modeling with Limited Data*, ACL 2022 | DOI `10.18653/v1/2022.acl-long.122` | full text (PDF) | `readable-prior-art` | new-user cold start with 2k tokens of own text: fine-tuning reduces perplexity 67.6 → 64.3; learning a user embedding takes ~2 minutes; similar-user data at 2k/6k tokens per anchor studied |

### 4.4 Selection cost and earlier in-tree prior art reused here

| # | source (author, year, title, venue) | identifier | read depth | grade | what it gives this study |
|---|---|---|---|---|---|
| L1 | I. S. MacKenzie, 2002, *KSPC (Keystrokes per Character) as a Characteristic of Text Entry Techniques*, MobileHCI 2002 | DOI `10.1007/3-540-45756-9_16` | full text (in-tree record) | `readable-prior-art` | keystroke-saving model; candidate count above two on a keypad turned net loss in the in-tree record |
| L2 | P. Quinn, S. Zhai, 2016, *A Cost-Benefit Study of Text Entry Suggestion Interaction*, CHI 2016 | DOI `10.1145/2858036.2858305` | abstract | `readable-prior-art` | more aggressive suggestions reduced keyboard actions and were preferred, but attention/use costs impaired average time |
| L3 | Q. Roy, S. Berlioux, G. Casiez, D. Vogel, 2021, *Typing Efficiency and Suggestion Accuracy Influence the Benefits and Adoption of Word Suggestions*, CHI 2021 | DOI `10.1145/3411764.3445725` | abstract | `readable-prior-art` | very accurate suggestions did not improve entry speed on desktop but did on tablet/phone; device and efficiency interact |
| L4 | S. Lee, J. Lee, G. Lee, 2019, *Diagnosing and Coping with Mode Errors in Korean-English Dual-language Keyboard*, CHI 2019 | DOI `10.1145/3290605.3300255` | abstract (in-tree record) | `readable-prior-art` | in-tree `docs/USABILITY-0.4-PLAN.md` §8.2 records autoswitch as ineffective and result preview reducing mode errors 75.1 % → 41.3 % (abstract-only source) |

Note on L4: the venue/year/DOI and the 75.1 % → 41.3 % figures are reused from
`docs/USABILITY-0.4-PLAN.md` §8.2; the in-tree record names the authors
"Lee, Lee & Lee" and records the abstract as its read depth. The exact author
names and title above were checked against the OpenAlex record for the DOI; the
row is counted in the 26 abstract-only rows and was not re-read for this study.

### 4.5 What the precedents say about 90 %

- **Where top-1 is at or above 90 %:** the Japanese kana-kanji results are
  chunk/character precision, not exact-sentence accuracy: Tokunaga et al.
  (2011) report 92.2 % precision / 92.4 % recall on human-annotated BCCWJ with
  5-fold cross-validation and 39,764 sentences, using an in-domain corpus and
  word/class n-gram features; Sarhangzadeh & Watanabe (2024) report 94.58 %
  precision and 6.04 % CER on BCCWJ Core test with 4.8M training samples, but
  exact-sentence accuracy is 48.6 %. The Fowler et al. (2015) simulated
  touchscreen decoder is at 94.3 % word accuracy (5.7 % WER) with a web-scale
  language model, rising to 95.4 % with LM personalization. These conditions
  share large in-domain text/models and evaluation over complete words or
  sentences.
- **Where top-1 is below 90 %:** older homonym disambiguation (Takahashi et al.,
  79.6 % per word), Chinese Pinyin GPT top-1 (76.55 % perfect, 22.22 %
  abbreviated; best 84.78 % / 37.06 %, Tan et al. 2022), and online Pinyin top-1
  MIU (71.32 %, Zhang et al. 2019; its top-5 89.7 %). Gboard's fused next-word
  top-1 recall in the federated study is 12.5–15.8 % (Hard et al. 2018), a
  different task from conversion; Gboard's live decoder reports residual Words
  Modified Ratio of 4.5–7 % (Zhang et al. 2024), not a top-1 conversion rate.
- **What differs in this case:** the decision is per typed prefix of a short word
  (1–33 NFD characters in the base set), binary Hangul-vs-Latin, on a physical
  keyboard with no spatial/touch signal, under a severe base-rate skew (56
  wrong-mode points in 6,103 decision points, 0.92 %). The public training
  register is not the maintainer's register (§3), and the existing log is small
  and evaluation-only. The readable set contains no result on a per-keystroke
  binary script decision on a physical keyboard; the 90 % precedents rely on
  in-domain corpora, richer context/dictionaries or touchpoint signals that are
  absent here.

## 5. Lower-inference designs: show both readings, let the person choose

Two shapes put the person in the decision instead of making the offer
auto-accepted:

- **On-screen keyboard:** both readings are visible as two keys / two candidate
  chips; the person taps the intended one. Selection is a touch selection with
  hit-target and reading/glance cost; `docs/TOUCH-GEOMETRY.md` §2 records press
  centroids/spread/near-edge counts and says the geometry is not yet acted on;
  there is no measured candidate-strip selection time in the tree.
- **Physical keyboard:** the alternative reading is shown continuously beside
  the composing word (non-modal preview), and the person either keeps typing
  the current reading or presses a dedicated key/chord (or, for the existing
  hanja path, the candidate list key) to take the alternative. The alternative
  never rewrites the composing word without the person asking
  (`docs/MODES-PRIOR-ART.md` §1–§2; Mozc/Rime/ibus-hangul/fcitx5-hangul).

### 5.1 What the selection cost is made of

| component | what it is | what the existing records can say |
|---|---|---|
| notice / glance | attention to the alternative appearing while typing | not measured in the key log: no display/offer events and no candidate window existed (`unverifiable-here`); `docs/INTENT-RANKING.md` §5.1 declares a one-glance cost for a shown candidate |
| read / compare | reading two readings and deciding between them | not timed in any capture; Quinn & Zhai (L2) find attend/use costs can impair average time even when keys are saved; Roy et al. (L3) find accuracy benefits depend on device |
| select | tap on screen or a key/chord on physical keyboard | key counts exist for the hanja path: `docs/OPTIONS-MEASURED.md` HPX-3 prices F9/selection rounds and finds ~90 % of fallback rounds exceed the 10-label page; saved selection keys 2,542–3,288 (window re-opens) vs 866–1,561 (F9 each round) per 1,000 multi-syllable tokens; `docs/OPTIONS-MEASURED.md` §HPX records 1.35 µs longest-prefix and 0.30 µs step lookup; no on-screen candidate tap time is recorded here |
| recover from wrong choice | delete/retype or undo after accepting the wrong reading | the log has 2,587 BackSpace/Delete events in 23,895 events (10.8 %) and 1,408 deletions inside 335 labeled word slots, median 3 per affected slot (`engine-measured`, all existing corrections, not caused by a ranker; `docs/INTENT-RANKING.md` §5.1); no offer-attributable recovery cost exists |

Timing context: within-word key-to-key gap has median 109 ms and 90th
percentile 203 ms (`engine-measured`, `docs/INTENT-RANKING.md` §6.2); any
glance/compare cost is on that scale, while a key press or a tap adds its own
duration not measured here. On the screens side, `docs/TOUCH-GEOMETRY.md` §2
records per-key centroid/spread/near-edge share and says a session of a few
dozen words is enough for a centroid to be a tendency; per-key press error
geometry is measured in that record, not candidate-selection time.

**The maintainer's own acceptance of the current autoswitch is not in the
records.** No repository document records whether the maintainer accepts or
rejects the current autoswitch behaviour, and this document does not attribute
one. The in-tree `docs/USABILITY-0.4-PLAN.md` §8.2 records the Lee et al.
(2019) abstract that autoswitch was not beneficial and that result preview
reduced mode errors; that is a literature finding, not a report of the
maintainer's acceptance.

**What the two-reading design changes.** It removes the 90 % auto-accept
requirement from the model: both readings are offered and the person selects;
the open question becomes whether the selection cost (notice + read + select +
recovery) is smaller than the saved correction cost the person pays now
(correction path: deletion and retyping; in-tree records show deletions at
10.8 % of events with median 3 per affected slot). The existing records price
the keystroke part of selection for the hanja list but do not price glance or
comparison; a live prototype with offer events is needed to measure them.

## 6. Learning from the person and the data protocol

### 6.1 What the on-device record must contain

The schema and privacy rules are issue #428's shared offer record, whose
maintainer ruling (2026-12-19) sets: no raw text, a per-installation keyed hash
for any token identity, outcome of each offer, fixed numeric features, bounded
ring storage (not a growing log), ingestion at the next boundary or on a timer,
recency weighting/decay, reset and rollback, and no upload/export. For lifting
accepted precision, each record must carry at least:

- session id and monotonic time, model/rule version, surface and layout ids;
- mode (logged), the fixed features the offer was scored on (numeric), the
  offered candidate identity as a keyed hash (not text), whether it was shown;
- outcome at the next boundary: kept (as typed), dismissed, deleted/retyped,
  mode-switched, unknown/ambiguous;
- enough timing (relative timestamps of offer and next boundary key) to price
  selection/glance in later analysis if the frontend can supply it.

The features and input side are already fixed in `docs/INTENT-RANKING.md` §5.3
and #428; no new schema is proposed here. The record is the only way to obtain
the labels the current capture lacks: live accepted offers and dismissals.

### 6.2 How much recorded input is plausible, and how fast it must follow a change

From the cited personalization literature (read depth in §4.3):

- **Small amounts help, with diminishing returns:** Yoon et al. (P5) went from
  perplexity 68.38 with no personal sentences to 52.94 with 2,000 and 47.07
  with 6,000, on ~8.4k–9.2k lines per person and ~4 h on a low-end GPU; Welch
  et al. (P7) fine-tuned on 2k tokens of a new user's own text and reduced
  perplexity 67.6 → 64.3, with a user embedding learned in ~2 minutes; Shao
  et al. (P6) saw >80 % of users improve by interpolation with a per-user
  n-gram model, average ~5.2–5.4 % perplexity lift.
- **Online updates can be quick:** Zhang et al. (I6) updated a Pinyin IME from
  user choices and adapted to a corpus switch in 2 epochs at batch 1 (with a
  practical update every 64 instances); Krause et al. (P4) adapts to recent
  history by gradient descent; Rosenfeld (P1) used selective caches.
- **For this ranker the wrong-mode base rate is the binding sample limit:**
  56 wrong-mode points in 6,103 test decision points (0.92 %). A new held-out
  set with ~100 wrong-mode points would require on the order of 10⁴ decision
  points at that rate; the number of *accepted offers* needed to certify 90 %
  accepted precision is larger still and depends on the show/accept policy.
  The existing 56 wrong-mode points cannot by themselves validate a 90 % bar
  with useful confidence.

Recency/decay is required by #428's ruling because interests change: updates
weighted toward recent outcomes, older evidence decayed, reset/rollback
available, and improvement measured on later input with a time split. That is a
design requirement from the maintainer ruling, not a measured adaptation curve
on this ranker yet.

### 6.3 Data protocol for what comes next

1. **What is collected:** the #428 shared offer record (per offer: schema above,
   hashed candidate identity, outcome, fixed features, model version, shown
   flag, surface/layout/mode) and the personal key log that follows it. No
   upload/export; both stay in the application's private directory; the key
   log's opt-in/reset rules (`docs/USABILITY-0.4-PLAN.md` §4) apply.
2. **Held-out separation before training:** when new data is used for training,
   a later time slice is separated before training and never trained on. The
   train side is earlier time; the evaluation side is later time; the boundary
   is by time/session, not random within a session. The separated part is
   **re-drawn** as data accumulates (the old held-out slice may become training
   data only after a new, later held-out slice is set aside), and an evaluation
   slice is never reused for training. Nothing in an evaluation set is trained
   on.
3. **Today's evaluation set:** the maintainer's existing log sessions 4–6
   (round-2 snapshot `05ccec2e…`, 6,103 decision points, 56 wrong-mode) is the
   evaluation set for now and is reported as the model's figures. It is not
   training data. The earlier three-arm comparison that trained on sessions 0–3
   is dropped for that reason; the mismatch diagnostic in §3 uses sessions 0–3
   only for its diagnostic training side and never trains on the evaluation
   side.
4. **Versioning:** model/rule version travels with every offer record and every
   evaluation run; rollback uses the previous weights/table snapshot and OFF
   switch; ambiguity updates nothing. Evaluation reports accepted precision,
   offer rate, wrong-mode recall and dismissal/repair cost per version, on later
   input, against OFF and the previous version.

## 7. Ranked list of methods

Ordered by expected effect on **accepted precision** against cost. The
ordering is analysis, not a decision; expected effects are arguments from the
measurements and literature above, not promises, and each row names what would
falsify it and the next measurement. "Cost" includes engineering, privacy,
data-collection wait and latency.

| rank | method | expected effect on accepted precision | cost | what would falsify it | next measurement |
|---:|---|---|---|---|---|
| 1 | **Train on new offer/key data from the person, with a time-separated held-out evaluation, starting from the public base** | The mismatch diagnostic (§3) shows public and maintainer token distributions separate (84.9 % balanced accuracy, 0.923 AUC) and public-only round-4 precision peaks at 30 % at 10 offers; moving the training distribution to the person's own outcomes is the direct way to raise accepted precision. | Data collection wait (needs #428 record and new key log); local training/storage; privacy rules; rollback and OFF. | On a later held-out slice the accepted-precision curve still stays below 90 % (or reaches it only at negligible offer rate/recall) even with enough accepted offers to resolve it. | Collect #428 offer + key data; split earlier train / later held-out before training; run the same precision-coverage curve at show/accept thresholds, report per version with confidence intervals. |
| 2 | **Post-hoc calibration + conformal selective prediction on the score (a risk-controlled threshold, not a new model)** | Turns a score into a threshold with an explicit error/coverage guarantee; cheap to try; on the current data it can only abstain (the 90 % and 50 % crossings are never reached, max 30 % at 10 offers), so the immediate effect on this log is zero unless a better score exists; it bounds how many accepted offers are needed. | Low: post-hoc temperature/isotonic calibration and split-conformal calibration set on time-separated data; needs enough accepted offers per risk level. | The conformal guarantee holds on a held-out time slice but the offered set is empty or so small that wrong-mode recall is negligible; or accepted precision on new data stays below the guaranteed level. | On time-separated new data, split calibration/test by time; measure empirical coverage and accepted precision at the 90 % risk level, plus offered count and wrong-mode recall; measure calibration error (ECE/reliability) before and after. |
| 3 | **Show both readings and let the person choose (non-modal preview on physical keyboard; two chips on-screen)** | Removes the 90 % auto-accept requirement: correctness becomes the person's selection, and the 90 % question becomes whether selection cost cancels the saved correction; prior art shows candidate-selection and attention costs are real, so the net effect is conditional on layout and surface. | Frontend work on both surfaces, offer event + timing instrumentation, UX; physical-keyboard selection needs a key/chord (Tab has a host job, `docs/MODES-PRIOR-ART.md` §1) or a non-modal preview with an explicit accept key. | Selection/glance time plus recovery exceeds the current correction cost, or the person dismisses/ignores the alternative often enough that wrong-mode repairs do not fall; on-screen taps too expensive to beat typing. | Prototype the show/offer event with relative timestamps; measure time-to-accepted-word, selection/glance time, accepted share, dismissal and repair cost on both surfaces against OFF; use #428 record. |
| 4 | **Richer local features (personal vocabulary/prefix cache, recency, exact user history) with a small model** | The remaining misses are the maintainer's own vocabulary, short prefixes and information the model does not see (`docs/INTENT-RANKING.md` §6.4/R3.4); a local vocabulary/recency feature is cheap and directly targets those misses, but its size on 56 wrong-mode points is unmeasured. | Low inference; moderate feature extraction and local hash/lexicon management; privacy (keyed hash/features only per #428). | Held-out accepted precision stays below 90 % or wrong-mode recall near zero after adding local features while the domain classifier still separates data; or features overfit (precision drops on later sessions). | On new time-separated data compare the round-4 model with/without local vocabulary/prefix/recency features; report precision-coverage curve, recall and accepted-offer count; ablate each feature. |
| 5 | **Application identity / editor input hints / domain context features** | Could separate prose, terminals and URLs where the script prior differs; the tree records that editor hint and application are absent from the current capture and their value is `unverifiable-here`; expected effect is plausible but unmeasured. | Frontend/engine plumbing to supply hints, privacy review per field, cross-surface coverage; the capture has no such fields today. | On a capture carrying hints/app identity, the precision-coverage curve on later time slices does not improve over the model without them, or the gain disappears within apps/keyboards. | Add hints/app identity fields to the key log/offer record in a later capture; re-run the curve by app class and hint state, time-separated. |
| 6 | **Explicit selection key / candidate list for the alternative (learning to defer to the person)** | Similar to rank 3 but with a key/chord selection; today's hanja path already has candidate list with F9; could reach high accuracy at the cost of one key per selection; effect on wrong-mode repair depends on key cost. | Medium: one-key/chord assignment on every frontend plus candidate window; Tab conflicts with host jobs and our Linux Tab behaviour with a list open is unmeasured (`docs/MODES-PRIOR-ART.md` §1). | Selection-key cost or conflict with host/chord behaviour makes the person ignore it or slows them more than the repair it prevents; or the person's accepted-offer share is too small. | Measure key cost and task time for explicit select vs no-offer and vs show-both, on the physical keyboard; use #428 offer record and existing HPX selection-key model. |
| 7 | **Larger model / more public data alone** | Round 3's 200,556-pair base did not move the local wrong-mode recall/precision over the 79,926-pair base; 10M/100M exceed the 1–2 ms target (5.2 / 26.6 ms decode on this PC); the mismatch diagnostic says public register differs, so more of the same public data is unlikely to close the gap alone. | High training/compute and latency; still requires in-domain data and new evaluation data. | Adding in-domain public data does not reduce the domain-classifier gap or does not improve time-separated accepted precision; or a larger model still plateaus below 50 %. | Re-measure the mismatch classifier and precision-coverage curve after any public-data or model-size change; compare against the same time-separated new evaluation. |
| 8 | **Rule/dictionary/majority-script baseline (no new ranker)** | Already at 97.38 % top-1 script precision at 100 % offer rate on the earlier capture only because Hangul is 97.38 % of decision points; it is not a wrong-mode detector (recall/precision on the wrong-mode path is near zero) and therefore cannot meet the accepted-candidate question on the path where it is needed. | Very low inference; already in the engine/autoswitch. | If the goal is only overall top-1 script accuracy rather than wrong-mode offers, the majority prior already exceeds 90 %; if goal is wrong-mode offers, it fails by construction. | Keep as the OFF/majority baseline in every future evaluation; report wrong-mode recall and accepted precision on the wrong-mode path beside overall top-1. |

No row is selected here and no row is ruled out: each is an option with a
cost, an expected effect and a falsifier for the maintainer's decision.

## 8. Limits of this measurement

- **Small wrong-mode sample.** The evaluation split has 56 wrong-mode points
  (0.92 % of 6,103); the curve can change sharply from a few points, and a
  90 % bar cannot be certified from 10–50 offers without many more accepted
  offers.
- **Offline proxy, not live acceptance.** No candidate window or offer event
  exists in the capture; shown/accepted precision uses the final kept script as
  the proxy for "the offered candidate would have been right", and no glance,
  reading or selection time is measured (`unverifiable-here`).
- **Existing log is evaluation-only.** No model was trained on the maintainer's
  log; the earlier three-arm comparison was dropped. Public data only was used
  for the round-4 models.
- **Mismatch diagnostic is not a model score.** Its 84.9 % balanced accuracy
  measures separability of public and maintainer token forms under its features
  and split, not the ranker's transfer; script and length features are part of
  it and within-script accuracy is reported separately.
- **Literature read depth.** 10 of 37 rows are full-text reads (8 PDF reads for
  this study, 2 reused in-tree records); 26 are abstract-only and 1 is
  metadata-only. Abstract-only numbers are the authors' reports and were not
  reproduced here; the Zenodo 101-variant / 2026 results were not used. No
  commercial product internals are claimed.
- **No ruling.** The ranked list and the designs are inputs for the
  maintainer's decision; they do not choose a method or change any ticket.

## 9. Reproduce and artefacts

External artefacts, with `meta.json` beside each result and a top-level
`meta.json` carrying hashes, live in
`C:/Users/pc/hunmin-measurements/intent-90-2026-12-19/` on this PC only; the
maintainer log is read on this PC only and no raw personal text is written to
any artefact.

```sh
# precision-coverage curves: recomputes per-point probabilities from round-4 weights
PYTHONPATH=<round2-dir>/pydeps python3 <intent-90-dir>/curve_round4.py \
    --log <round2-snapshot> --out <intent-90-dir>/curve-round4-results.json

# public/maintainer mismatch diagnostic (time split: sessions 0-3 diagnostic
# train, sessions 4-6 diagnostic evaluation; no token text written)
PYTHONPATH=<round2-dir>/pydeps python3 <intent-90-dir>/mismatch_classifier.py \
    --log <round2-snapshot> --out <intent-90-dir>/mismatch-classifier-results.json
```

The document check is `python3 tools/docs-lint.py --build-dir build` (exit 0 in
the configured worktree).
