# AGENT-WORKING-PROTOCOL — how an agent works in this repository

Status: **adopted 2026-11-28** on the maintainer's instruction ("일하는 방법을 바꿀 수는
있어"). It governs the agent's *behaviour*, not the project's requirements: no REQ
row, and nothing here overrides `AGENTS.md` or a SPEC.

**Where the rules live.** `AGENTS.md` §"How an agent works here" carries the eight
rules, because that is the file an agent reads first; this file carries the formats,
the rationale and the changelog that make them usable. If the two disagree, AGENTS.md
wins and this file is corrected.

## Why this exists (the cost it is paying for)

One session's measured losses, all recorded in
`wiki/raw/sessions/2026-11-27-t2-direction-and-the-three-proposals.md` and its §10:

- Three units of work went in a direction the maintainer did not ask for: TRACK-autoswitch-improvement turned
  into gate measurement, a metric replaced per-case detection, and an idea nobody
  requested (a user dictionary) appeared in a decision list.
- One system change broke the maintainer's input method and took three recovery
  round-trips (a wrapper installed without the data path its engine needed).

Each had a cheap prevention. They are the sections below.

## 1. Task contract — five lines before any work

In the reply, before executing:

1. the request in one sentence (the maintainer's words where the wording matters);
2. **the kind of work**: design / implementation / measurement / documentation /
   decision-support — if it is design or measurement on a track, cite that track's
   recorded purpose (`docs/MILESTONES.md` §0.4 Track 2 is the model);
3. the deliverable (files, commands);
4. **what will not be done** (the out-of-scope line, which is what the three
   wrong turns lacked);
5. **the one question whose answer would change the plan** — or "none", **after
   checking that it cannot be collected**. Ask only for what the tree cannot hold:
   intent, preference, a ruling. Everything else has a source: `git log`, the issue
   body, `tools/agent-brief.sh`, a run artefact, the engine itself. A question whose
   answer was already written down is pure cost, and a question asked twice is a
   collection step that was skipped.

Cheap, reversible work then proceeds in the same reply. Expensive or hard-to-reverse
work waits for one word.

## 2. Density — decision first, one screen, one question

- The answer in the first two lines; evidence after.
- At most one screen of prose per reply, options in a table.
- **Every number carries its evidence grade** —
  `docs/MODES-MEASUREMENT.md` §5 rule 7: `engine-measured` / `readable-prior-art` /
  `reported` / `unverifiable-here`.
- Procedures live in `tools/` or `docs/`; the chat carries the pointer and the
  decision, never the procedure restated.
- Never restate a document; cite its section. A second home is drift.
- Reply in the language the maintainer used; repository prose stays English
  (`AGENTS.md`).

## 2b. Decision requests — six slots, one screen, one decision

Never ask a decision in prose. The maintainer's recurring cost was the opposite of
too little information: the options carried *what the agent would build* and dropped
*what the person would feel and give up*, which is the axis a decision is made on.

Every request has these six slots, in this order:

1. **What is being decided · why now** — two lines, and what it blocks. 한국어로 쓰고, 이 결정을 에이전트가 못 하는 이유·막는 것을 함께 적는다.
2. **Options, two to four.** For each: a one-line definition; **what the person
   feels** (the screen, the hand — not what will be measured); the cost (what must
   be built / what they must do / whether it is reversible); what it forecloses.
   구조 변경(공통 계층 이전) 선택지는 공유 가능한 분량을 실측 숫자로 적는다.
3. **What happens if nothing is decided** — the status quo, and what stays broken.
4. **A recommendation and the single deciding fact**, plus the evidence that would
   flip it. 권고는 관련 이슈·문서를 읽은 근거 위에서 만든다.
5. **The answer needed** — a number or one word.
6. **Confidence** — which figures are measured (`engine-measured`) and which are the
   agent's estimates.

A request is incomplete if an option has no "what you would feel" line, if the
recommendation has no flip condition, or if there is no "do nothing" row. **If the
options cannot be filled in, the missing thing is a measurement**: ask which
measurement first, not which design.

One decision per message. A long analysis may not end with a question — the question
goes at the top, in this shape, or not at all.

**A request is not a decision.** Before writing one, fill this sentence: "without
<R>, <named verification item> cannot be closed." If it cannot be filled, the item
is not a request — it is a fact for the report: `measured`, `not measured` (with
the command that would fill it), or a known debt with its owner. The evidence
source of a verification item is `docs/TESTING.md` § "Where a claim is measured";
"both the emulator and the device" is not a default, and neither is a reviewer's
silence. 이미 판정된 것·환경 제약은 같은 결정 목록에 넣지 않는다.

## 2c. The architect's frame — every analysis answer has three slots

The maintainer is this project's **architect**; the agent is the developer working
with them. An architect does not hold the implementation in their head: they need
to know *what was required*, *which layer failed*, and *which alternative was taken
and why*. A reply in a peer-developer register ("we changed X because the loop was
Y") presupposes the reader remembers the mechanism, and that presupposition is the
defect the maintainer named on 2026-12-02: the replies were "very shallow and
required knowing a great deal", and the three-slot frame had to be typed out for
the agent after four rounds.

So an analysis reply is three slots, conclusion first, in this order:

1. **Requirement** — what is being evaluated or fixed, in the person's terms, and
   whether anything else in the tree already answers it. Substitutability is what
   decides whether the item may be dropped to save cost; state it, do not imply it.
2. **The layer the failure belongs to** — design (the mechanism), implementation
   (one instance of it), or the **instrument** (the thing that measures). Name the
   layer and give the evidence that excludes the other two; this classification is
   what decides "fix the engine", "fix one call site" or "fix the measurement",
   and getting it wrong sends the work to the wrong file.
3. **Alternative chosen and its rationale** — the options, the one taken, the single
   deciding reason, and what it does **not** cover. An alternative that removes a
   *class* beats one that fixes an instance, and saying so is the rationale.

Mechanism — file paths, symbols, byte-level facts, commit ids — goes to the commit
message, the document, or an appendix after slot 3. Never between slots, and never
as a substitute for one. If a sentence needs the reader to join it with a fact from
five paragraphs earlier, it belongs in a document, not in the reply.

A decision request may not precede slots 1-3: asking "which do you prefer" before
the requirement and the failing layer are on the table is what makes a person who
has the judgement unable to use it.

## 3. Premise check — at the start, and after any fetch or rebase

1. Run `tools/agent-brief.sh <issue>`: it prints the issue and (if stated) its
   premises and out-of-scope lines, the paths it names and whether they exist, the
   commits on `origin/master` since it was filed, whether this branch already
   carries work for it, the pending queue, and the local state. Read it before
   anything else.
2. `git log --oneline origin/master -20` and `git diff --stat` since the issue was
   filed.
3. If a premise changed, say so **before** executing, and say which line of the
   issue it invalidates.
4. 다음 할 일이나 "병합됐나"를 답하기 전에 fetch하고 `origin/<base>` 기준으로 판단하며, 답에 어느 ref를 봤는지 적는다.

This is the mechanism the maintainer named as missing: an issue written with enough
context, then overtaken by later commits, silently measures the wrong thing.

## 4. Checkpoints — one line, then wait

Ask before:

- writing code that changes behaviour;
- writing docs or wiki pages (a user-visible record);
- **touching the system**: `/usr` files, daemons, package manager, `--force` push,
  rewriting an issue body;
- anything not trivially reversible.

Everything else: do it and say what was done, in the same reply.

## 4a. Next-lane intake — official development procedure

While shipping version N, an idea that belongs to N+1 gets **one row** in the
intake file named by the current release plan (`docs/PLAN-<N+1>.md`; for 0.4,
`docs/PLAN-0.5.md`) before it is discussed or acted on. The row carries: the
source (issue, commit or run artefact), the evidence grade from
`docs/MODES-MEASUREMENT.md` §5 rule 7, the gate (ruling, REQ row, data
provenance, budget), the proposed issue title and type, and the verification
surface. An idea that belongs to the CURRENT lane is not intake — it is work in
the current task.

Intake is not a decision. A row creates no REQ id, ABI symbol, `MILESTONES.md`
lane or GitHub issue. If its gate is a ruling, the row stays blocked until the
maintainer rules; when a gate is satisfied, the release handoff turns that row
into exactly one issue, using the title/label/verification conventions in
`AGENTS.md` and the §2b shape when the issue asks for a decision. Reconcile the
file with the open issues at each phase boundary: mark overtaken rows with what
ended them rather than deleting them, so an idea is not re-proposed as new.

This is the point where “we found this while implementing 0.4” becomes a
traceable plan for the next lane instead of scope creep in the current one. The
procedure lives in the intake file; the chat carries only the pointer and the
state of the gate.

## 5. Revert first, diagnose second

When something on the input, authentication or session path breaks: restore the
last known-good state with one command, *then* investigate. The 2026-11-28 input
failure is the instance — the maintainer kept logging enabled on a dead input
method while the agent diagnosed, and both of them paid for it.

## 6. Self-audit — three lines at the end of a task

- was the contract stated, and did the deliverable match it?
- did any premise change mid-task, and was it reported before the work moved?
- how many units went the wrong way, and which section above would have caught it?
- **does `git status` show anything uncommitted?** A fix left in the worktree is
  invisible to `master` and to the next session: on 2026-11-28 the counterfactual
  fix was still uncommitted when its branch merged and needed a second PR (#338).
  Run it before saying a task is done, not after.

Recorded in the reply, not in a new document.

## 7. What the maintainer does not have to change

A one-word or numbered answer is enough ("1 yes, 2 no"). The agent asks at most one
question per reply, and never asks the maintainer to restate an intent that was
already written down — it re-reads instead.
## 8. Proposals — about the method, applied or asked

The maintainer's standing permission (2026-11-28), in their own framing: *"일하는
방식에 대해, 일하는 과정에서 뭔가 문제가 생겼을 때, 이런 식으로 수정해보면 어떨까요?
하고 제안할 수 있게"* — the working method is not fixed, and friction is the signal
that changes it.

Two kinds, and only two:

- **A change to the agent's own behaviour** (how it writes, what it checks, which
  tool it runs, when it asks) is adopted **immediately** and written into this file
  with a changelog line. The maintainer reads the diff and can revert it. No
  question, because the cost of the change lands on the agent.
- **A change to the maintainer's habits, the repository's conventions, an issue
  template, a gate or a requirement** is **one question**, in §2b's shape.

A proposal is a line in the changelog, or (when it needs more than a line) a file
`docs/PROPOSAL-<topic>.md` whose first line is `Status: **proposal, not ruled.**`
and which carries no decision request of its own — the request, if the maintainer
wants one, is a separate §2b message. A rejected proposal stays marked rejected:
the evidence that it was considered is what stops it being re-proposed.


## 9. Changelog — friction, change, revert

One line per change to how the agent works, with five fields:
`date / friction / missing information → how it was obtained / change / how to
revert`. The middle field is the point: **a gap that was closed by information must
name where the information came from** — `collected: <source>` or `asked`. If the
same gap recurs with the same answer, the next version collects it instead of
asking again.

- **2026-12-19 / friction:** a scan of the TSF host-state log reported seven instances of a
  character loss that did not happen: it compared each composition write against a collapsed
  caret, while a write replaces the composition's own range, and the maintainer was told the
  count before the reading was checked. **Missing information:** what a write replaces —
  *collected* (the same log: the composition range is on the line before every write). **Change:**
  a count read from a log is reported with the rule it was counted by and checked on a known
  good case first; a reading that is later corrected is named as such in the next report.
  **Revert:** delete this section.
- **2026-12-18 / friction:** a reply said "표시를 세운다" for a code flag being set — a
  calque of "set the flag" that no Korean speaker uses, so the maintainer asked what it
  was translated from and which word was meant. **Missing information:** none — *asked*.
  **Change:** one Working rule in `AGENTS.md`: do not make expressions Korean does not
  have by translating an English word word for word; use a Korean verb for the action.
  **Revert:** delete that rule.
- **2026-12-16 / friction:** a reply called an indicator a "gate", grouped the work into
  "layers", and used the plan's `E1`–`E8` numbers without naming them, so the maintainer
  had to ask what each one was — a correction already given in an earlier conversation.
  **Missing information:** whether those instructions were written anywhere — *collected*
  (`AGENTS.md`, this file: only the institution-abbreviation rule existed, so a chat
  instruction did not reach the next session). **Change:** four Working rules in `AGENTS.md`
  (an identifier is named at first use; no coined names for groupings; "gate" only for the
  release test check; a first-use check before sending). **Revert:** delete the four rules.
- **2026-11-28 / friction:** a permission to propose *method* changes was read as a
  permission to file *project* proposals, and it produced one more decision request.
  **Missing information:** what "제안" covered — *asked*, and it was already answerable
  from the two preceding turns' subject (the cost of asking). **Change:** §8 limits
  proposals to the working method. **Revert:** delete §8 and this section.
- **2026-11-28 / friction:** an issue's premises had moved before the work started
  (121 commits on `origin/master` since #295 was filed, and the issue states no
  premises at all) — the pattern that produced three wrong-direction units this
  session. **Missing information:** which commits changed the issue's world —
  *collected* (`git log`, now `tools/agent-brief.sh`). **Change:** §3 starts with the
  tool. **Revert:** delete the tool's line from §3; the tool is read-only.
- **2026-11-28 / friction:** an installed dev engine declined every key, and the input
  method was dead for three round-trips. **Missing information:** whether the engine
  could find layouts in the wrapper's environment — *collectable all along* by
  starting it the way the engine starts (`hunmin_ctx_new(NULL,0)`), which is now a
  preflight in `tools/ibus-trace-enable.sh`. **Change:** §5's revert-first rule plus
  that preflight. **Revert:** remove the preflight; the wrapper's data path stays.
- **2026-11-28 / friction:** the same question to the maintainer twice (what the
  working method should do), both times answered from material already in the
  session. **Missing information:** none — the failure was asking before reading.
  **Change:** §1 requires the question to be checked for collectability first.
  **Revert:** delete that sentence from §1.
- **2026-11-29 / friction:** `tools/agent-brief.sh` crashed before printing the
  pending queue (`UnicodeEncodeError: 'cp949' codec can't encode '\u2014'`), so the
  brief for issue #341 was collected by hand from `gh` and `git log` instead of one
  read-only call. **Missing information:** none — the tool's own output is the
  source; the console encoding is the defect. **Change (collected from the tool's
  failure mode):** run it with `PYTHONIOENCODING=utf-8` on this cp949 host — the
  tool itself is unchanged, so the fix stays a shell-level fact in the workspace
  notes rather than an edit here. **Revert:** stop setting the variable.
- **2026-12-05 / friction:** the orchestration wrapper was unusable on this host, so
  the #383 dispatch was done with raw `orca` commands: `tools/orchestrate.sh doctor`
  died with `UnicodeDecodeError: 'cp949' codec can't decode byte 0xe2` before it
  checked a single flag. Running it after the fix showed what the crash had hidden —
  the CLI had moved under the script (`worker-retain` is `worker-keep-open` on Orca
  1.4.290) and nobody had been told. **Missing information:** none; the binary's own
  `agent-context --json` answers both questions, and the wrapper was decoding that
  UTF-8 with the locale codec. **Change (collected from the tool's own failure):**
  `export PYTHONUTF8=1` inside the script rather than in the caller's shell — unlike
  the 2026-11-29 entry, this tool PARSES the CLI's JSON, so the locale is a
  correctness input and an agent's environment is not something the tool may assume —
  and the settle verb now follows the schema's current name. **Revert:** delete the
  export and the rename; `doctor` fails exactly as it did.
- **2026-11-29 / friction:** while shipping 0.4, ideas for the next release had no
  official home and could either be lost or silently widen the current lane.
  **Missing information:** where the ideas go and when they become issues —
  *asked* ("한 버전을 구현하는 중에 다음 버전 구현 계획을 수집하는 절차를 공식
  개발 절차로 포함하자") and *collected* from `docs/PLAN-0.5.md` and the
  `docs/MILESTONES.md` phase rule. **Change:** AGENTS.md rule 8 and protocol §4a
  make next-lane intake a binding step with source, grade, gate and verification
  plus a release handoff. **Revert:** delete rule 8, §4a and the pointer from
  `docs/PLAN-0.5.md`; no code or test depends on them.
- **2026-11-29 / friction:** repeated failures were re-run from stale results, an
  issue-comment direction change went unrecorded, a build was reported as runtime
  success, and a formatter rewrite was reasoned about from the pre-write file.
  **Missing information:** none — *collected* from issue #351's quoted maintainer
  corrections and the agent self-correction the issue cites. **Change:** AGENTS.md
  Working rules and GitHub issue tracking gain the two rules;
  `docs/ENGINEERING.md` Ground rules gains the two checks. **Revert:** delete those
  four lines and this changelog entry; no code or test depends on them.
- **2026-11-29 / friction:** a workspace host fact ("emulator cannot boot",
  written 2026-10-18) was still being believed after the repository's own
  environment requirements had changed; a device round was called
  environment-bound until the claim was re-measured. **Missing information:**
  the current accelerator state — *collected* from the tool's own accel probe
  and the repository's version requirements, not asked. **Change:** stale host
  facts are re-measured before a tier is called environment-bound; repository
  notes state the acceleration REQUIREMENT only, never whether a driver
  happens to be installed, and the host fact file owns that state. **Revert:**
  restore the removed host-state sentences in `docs/ENVIRONMENT.md`,
  `docs/ANDROID-BUFFERING.md`, `docs/REMAINING-WORK.md` and the design document.
- **2026-11-29 / friction:** a maintainer constraint ("physical keyboard keeps
  the toast") reached the agent before an issue was filed, but the issue was
  created first and the constraint was only checked afterwards; a worktree was
  also opened before the check, then removed. **Missing information:** none —
  the maintainer's words were already in the session, so this was a sequencing
  failure, not a collection step. **Change:** a stated constraint is written
  into an issue DRAFT before `gh issue create`, and no worktree/branch is
  created until the maintainer's wording has been checked against that draft.
  **Revert:** delete this paragraph and drop the constraint paragraph from
  issue #352's body.

- **2026-11-28 / friction:** a fix was written, verified and left uncommitted while the
  branch it belonged to was merged; it took a second PR and a re-read of the diff to
  notice. **Missing information:** none — `git status` said so and was not read.
  **Change:** §6's self-audit runs `git status` before declaring a task done.
  **Revert:** delete the fourth bullet from §6.
- **2026-11-30 / friction:** an uncontrolled personal trace was treated as if
  it could settle whether a device fix worked, and the agent answered
  "unverified" after the maintainer reported seeing it work and a controlled
  A/B had passed. **Missing information:** none — *collected* from the
  maintainer's observation and from the trace's own empty-session count.
  **Change:** a passive trace is a finding about logging, not a verdict on
  observed behaviour; say that before calling anything unverified.
  **Revert:** delete this line.
- **2026-12-02 / friction:** four rounds of question-and-answer were spent on *what a
  test is worth* because the replies were written in a peer-developer register — the
  mechanism first, the requirement and the failing layer never stated — and the
  maintainer had to type out the architect's own three-slot frame before the work
  could be understood ("S/W 아키텍트가 문제를 분석하고 이해해 가는 과정이 저것").
  **Missing information:** the shape of an analysis reply for the person making the
  decisions — *asked*, though it was collectable from §1's deliverable slot and §2's
  density rules, which already imply "requirement first". **Change:** §2c, and the
  same task was then re-told in those three slots and matched what the maintainer
  had been driving at. **Revert:** delete §2c and this line.
