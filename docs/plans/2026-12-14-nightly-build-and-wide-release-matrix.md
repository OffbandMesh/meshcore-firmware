# Nightly Build + Wide Release Matrix — Feature Plan (Offband `firmware-base`)

| | |
|---|---|
| **Date** | 2026-12-14 |
| **Author** | WhiteFalcon (claude-opus-5), session `cb12cdd2` |
| **Tracking** | Feature #2524 / Citadel `Crosswire-71r` |
| **Siblings** | #2523 (merge queue — PR turnaround), #2535 (deferred per-PR subset) |
| **Supersedes** | #2522 (CI/tooling-only change class, closed) |
| **Type** | Feature plan of record (Epic plans are written separately, under this) |

This plan covers **Epic A** (nightly build over the wide env set) and **Epic B** (evidence-driven
graduation into the release list). It deliberately does **not** cover PR turnaround.

---

## 0. Locked decisions (owner, 2026-12-13 / 2026-12-14)

1. **The goal is wider releases.** Owner: *"I wanted to, on release cut, build more boards. I
   think what we're building is pathetically low and forces others to figure out how to compile
   on their own instead of just downloading."*
2. **PR CI must not get slower.** Owner: *"What I couldn't do was make my CI slower by running
   600+ boards."* This plan touches no PR-gate workflow.
3. **Nightly CI is wanted.** It was previously raised by the owner and talked down by a session
   as "too hard and not useful." Both halves were wrong and the decision is reversed.
4. **`ci.yml`'s PR matrix and branch protection are out of scope** under this Feature.

## 1. Verified facts

All established 2026-12-13/14 by direct read, not inference.

| Fact | Value | How |
|---|---|---|
| PlatformIO-resolved envs | **680** | `pio project config --json-output` on `firmware-base` |
| …of which `_diag` | 39 | same |
| …non-diag | **641** | same |
| Shipped per release | **122** | `.github/release-envs.txt`, comments stripped |
| Stale entries in the release list | **0** | `release-envs.txt ∖ pio-resolved` is empty |
| **Non-diag envs shipped by nothing** | **536** | set difference |
| PR gate matrix size | 94 | `ci.yml` `build` job |
| Scheduled workflows in the repo | **1** (`stale-bot.yml`) | `grep -l 'schedule:' .github/workflows/*.yml` |
| Release blocks on a red leg | yes, deliberately | `release.yml:88-96` |
| Full matrix is PR-only | yes | `ci.yml:866`, `if: github.event_name != 'push'` (#1825, `c9af910f`) |
| Runner minutes | unmetered | public repository, standard runners |

**680 is a count of resolvable build targets, not of envs that compile.** No abstract base
sections survive `pio project config`, so every one of the 680 is a target PlatformIO will
accept — but whether it builds is unknown for the 536, because nothing has ever compiled them.
Establishing that is Epic A's first output, not an assumption this plan may make.

**The 536 mixes three populations** and only a nightly run separates them:

1. compiles today, could ship after a green history;
2. **rotted** — the #1928 class, where the ESP-NOW boards stopped compiling on 2026-02-13 and
   nothing noticed for eight months, with only *one* env missing from CI;
3. never finished, and not release material regardless.

So the honest public claim today is "536 build targets exist that no release carries and
nothing in CI compiles," **not** "536 boards users cannot download."

## 2. Explicitly out of scope

- **Any change to `ci.yml`'s PR matrix.** Locked decision 4.
- **Any change to branch protection**, including `required_status_checks.strict`.
- **Re-adding a post-merge matrix.** #1825 (`c9af910f`, owner-approved 2026-10-26) removed it
  deliberately to stop compiling the same boards twice per change, and
  [`ci.yml:860`](../../.github/workflows/ci.yml#L860) records `strict` as the chosen tighter
  companion. An earlier revision of #2524 proposed exactly this reversal; it was wrong and is
  recorded here so it is not re-proposed.
- **PR turnaround.** The N-serial-runs cost of `strict` is real and is #2523's problem. Nothing
  here fixes it and nothing here depends on it.

## 3. Epic A — nightly build

### 3.1 What it builds

**All 680 envs, `_diag` included.** Diag envs are what `diag-build.yml` dispatches to testers;
a rotted diag env means a tester cannot be given an image, which is a real user-facing failure.
Their marginal cost overnight is nil. They are **tagged** in the result artifact as non-release
material so Epic B never graduates one.

### 3.2 Schedule and wall clock

`on: schedule:` at **07:23 UTC** (02:23 US Eastern), so a result is waiting before the owner's
morning rather than mid-day.

**Deliberately not on the hour** (corrected 2026-12-14, #2543 — this section originally said
07:00). GitHub's events reference for the `schedule` event: *"High load times include the start of
every hour. If the load is sufficiently high enough, some queued jobs may be dropped,"* and *"To
decrease the chance of delay, schedule your workflow to run at a different time of the hour."* A
**dropped** run matters more here than a delayed one: the collector reconciles missing envs into
explicit `skipped` rows, but nothing reconciles a missing *run*. Detecting "no run landed
yesterday" needs the result history in §3.5 and is tracked separately.

Also recorded, because a future session will otherwise hunt for a bug that is not there: *"In a
public repository, scheduled workflows are automatically disabled when no repository activity has
occurred in 60 days."* This repository is public. Activity is currently constant, so it is not an
active risk — but no runs and no failures is what being auto-disabled looks like.

Wall-clock estimate: GitHub documents **20 concurrent jobs** on the Free plan (this needs
confirming at implementation — the billing API returned 404 for this session's token, so it is
taken from documentation, not read back). At 680 legs and ~3–5 min per leg that is roughly
34 waves, **≈2–3 hours**. Overnight is precisely why this is a schedule and not anything
synchronous, and it is the entire reason the owner's "don't make my CI slower" constraint is
satisfied: nobody is waiting on it.

### 3.3 Failure isolation

- `fail-fast: false` on the matrix.
- **No `continue-on-error`.** A leg that fails must make the run red. `continue-on-error` would
  render the nightly green while boards are broken, which is the #1928 failure wearing a
  different hat — and per the repo's standing rule, a visible error beats silent data loss.
- Per-leg result capture happens regardless of leg outcome (`if: always()`), so one failure
  never costs the other 679 their result rows.

### 3.4 The result artifact — this Epic's actual deliverable

A green checkmark is not a deliverable; Epic B reads data. Each run emits one JSON document:

```json
{
  "schema": 1,
  "run_id": "...", "commit": "...", "timestamp": "2026-12-14T07:23:00Z",
  "results": [
    { "env": "GAT562_Mesh_Tracker_Pro_repeater",
      "status": "pass",            // pass | fail | skipped
      "release_eligible": true,     // false for _diag
      "duration_s": 214,
      "flash_bytes": 1043120, "ram_bytes": 48216,
      "error_class": null }         // compile | link | config | toolchain | timeout
  ]
}
```

`flash_bytes` / `ram_bytes` are carried because they make the size-trend reporting that cannot
ever be a merge gate fall out for free, and because a board silently crossing its flash ceiling
is a real failure mode.

### 3.5 Result history — the one genuinely open design question

Graduation needs **history**, not the latest run. GitHub artifacts expire (90 days default),
so the artifact alone cannot be the record.

Options, to be settled in the Epic A plan:

| Option | Keeps history | Cost |
|---|---|---|
| Append to a file on an orphan branch (`ci-nightly-results`) | yes, in-repo, greppable | a bot commit per night; must never touch `firmware-base` |
| Rolling summary in a maintained issue body | yes, visible | lossy; issue bodies are not a data format |
| GitHub Pages / artifact index | yes | more machinery than the problem deserves |

**Recommendation: the orphan branch.** It is durable, diffable, costs one commit a night, and
cannot affect the build line. It must be excluded from stale-branch tooling, the way the
preserved `archive/*` tags are.

### 3.6 Triage surface

**One maintained issue**, rewritten each night with the current failing set grouped by
`error_class`, rather than a new issue per failure. Per-failure issues at this scale produce
hundreds of notifications on night one and get muted, which is how a diagnostic becomes
decorative.

## 4. Epic B — graduation into the release list

### 4.1 Promotion

An env enters `.github/release-envs.txt` only on **14 consecutive green nightlies**. Fourteen
is a proposal, not a derived number — it is two weeks, long enough to catch a weekly-cadence
external break. The owner should set it.

Batches are **by board family**, so a release note can say "adds the GAT562 family" and so a
family-wide breakage is one revert rather than forty.

### 4.2 Demotion — the reverse gear, and it is mandatory

A graduated env that goes red **blocks every release**, because `release.yml` fail-closes on a
red leg and that behavior is correct and is not being changed. So graduation without a
documented demotion path converts a nightly failure into a release outage.

The rule: a graduated env that fails N consecutive nightlies is **removed from
`release-envs.txt` by a PR against `firmware-base`**, with its failure recorded, and may
re-graduate by the normal criterion. Removal is a normal reviewed change, never an automatic
mutation of the release list — an automated process that can silently shrink what ships is the
exact thing `release.yml:88` was written to prevent.

### 4.3 What graduation must not do

It must not touch `release.yml`'s fail-closed logic, and it must not acquire the ability to
edit `release-envs.txt` unattended.

## 5. Open questions for the owner

1. **Shipping an image is an implicit support claim.** Some of the 536 are other people's board
   variants carried in the tree. Which families does Offband actually want to *stand behind* in
   a release — all that compile, or a named set? This is a product decision and it gates how
   wide Epic B goes, though not whether Epic A happens.
2. **Promotion threshold** (§4.1): 14 consecutive green nightlies, or another number.
3. **Demotion threshold** (§4.2): how many consecutive failures remove an env from the release
   list.
4. **Result history mechanism** (§3.5): the orphan branch is recommended; confirm or choose
   otherwise.

None of these block starting Epic A. All of them block finishing Epic B.

## 6. Risks

1. **Night one is likely to be very red**, and that is the point rather than a failure of the
   work. The 536 have never been compiled; a large rotted fraction is the expected result and
   must not be read as the nightly being broken.
2. **Triage becomes the long pole.** Building the nightly is small; fixing what it finds is not,
   and that work is per-board and open-ended. Epic A delivers the instrument. It does not
   deliver green.
3. **A wide release list enlarges the release blast radius.** More envs means more ways for a
   tag to block. §4.2's demotion path is the mitigation and is not optional.
4. **Concurrency assumption unverified** (§3.2). If the cap is materially lower than 20 the
   nightly runs longer, which is tolerable, but the number should be read back rather than
   trusted.

## 7. Sequencing

1. **Epic A** — nightly workflow, result schema, history mechanism, triage issue. Ships
   independently and is useful on its own: it is the first thing that has ever told this project
   which of its 680 build targets compile.
2. **First survey recorded** on #2524 — how many of the 536 build, failure classes among the
   rest. This converts the honest-but-vague "536 targets exist" into a real number.
3. **Owner answers §5**, in particular Q1 (which families to stand behind).
4. **Epic B** — graduation in family batches, with the demotion path landing in the same Epic
   rather than after it.

Epic A does not wait on §5. Epic B does not start before step 2.
