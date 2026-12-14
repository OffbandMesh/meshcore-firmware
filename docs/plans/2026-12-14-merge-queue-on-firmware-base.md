# Merge queue on `firmware-base` — plan of record

| | |
|---|---|
| **Date** | 2026-12-14 |
| **Author** | WhiteFalcon (claude-opus-5), session cb12cdd2 |
| **Tracking** | Feature [#2523](https://github.com/OffbandMesh/meshcore-firmware/issues/2523) |
| **Sibling** | Feature [#2524](https://github.com/OffbandMesh/meshcore-firmware/issues/2524) — nightly build and wide releases ([plan](2026-12-14-nightly-build-and-wide-release-matrix.md)) |
| **Type** | Feature plan |

---

## 0. The problem, in the owner's words

> *"All these PR collisions are a PITA. It's my fault all of this got neglected, but it takes
> forever to get them all merged with our CI process."*

> *"I'm thinking it's just killing time and minutes and waste with all the re-builds/re-tests
> every single time we PR, and it takes forever, when what matters is a full build test before
> cutting a release, and in-branch testing + rebase on merge."*

This plan addresses the first half of that — the per-merge cost. The second half, full coverage
before a release, is #2524.

## 1. Why the cost exists

`firmware-base` protection sets `required_status_checks.strict = true` — "require branches up to
date before merging". Every merge therefore returns **every other open PR** to `BEHIND`, and each
one must rebase and re-run the full 94-leg matrix before it can land. Clearing N PRs costs N
serial full-matrix runs, and the Nth PR has been rebuilt N times to land one unchanged diff.

`strict` is not a mistake. It is the deliberate companion to #1825 (`c9af910f`, owner-approved
2026-10-26), which removed the post-merge matrix so the same 94 boards were not compiled twice
per change. `ci.yml:841-866` says so in its own comment:

> "If that ever proves too loose, the tighter fix is branch protection's 'require branches up to
> date', which makes a PR test the exact commit that lands and renders the second build redundant
> by construction."

So the pair is coherent: build once, on a PR, against the exact base it will land on. The cost is
that "the exact base it will land on" changes every time anything lands.

## 2. Why a merge queue is the right instrument

GitHub's merge queue solves precisely this, and GitHub says so directly
([managing a merge queue](https://docs.github.com/en/repositories/configuring-branches-and-merges-in-your-repository/configuring-pull-request-merges/managing-a-merge-queue)):

> "The merge queue provides the same benefits as the **Require branches to be up to date before
> merging** branch protection, but does not require a pull request author to update their pull
> request branch and wait for status checks to finish before trying to merge."

The queue builds a temporary branch containing the base plus the queued PRs, runs the required
checks against **that**, and merges only if they pass. The guarantee `strict` was approximating
is kept, and kept better — the queue tests the actual combination, which a rebased PR only
approximates until the next merge lands.

**So the queue does not sit alongside `strict`. It replaces it.** Turning the queue on and leaving
`strict` on keeps the rebase treadmill and adds queue latency on top. The two are alternatives.

### What it buys, concretely

- A PR author never rebases for freshness again. `gh pr update-branch --rebase` becomes a
  conflict-resolution tool, not a per-merge chore.
- **N PRs land on one matrix run, not N.** The batch cleared on 2026-12-13/14 was six PRs; under a
  queue with a maximum group of five, that is one or two matrix runs instead of six.
- A semantically-colliding pair (renamed symbol + new caller, or two PRs claiming the same shared
  enum value) is caught **before** it reaches `firmware-base`, not after. That is strictly better
  than both `strict` and `strict: false`, and it is the risk that made flipping `strict` off
  unattractive on its own.

## 3. Verified facts

Every row checked this session against the live API or GitHub's own documentation. Nothing here
is recalled.

| Fact | Value | How checked |
|---|---|---|
| Repo is public and org-owned | `private: false`, `visibility: public`, owner `OffbandMesh` | `gh api repos/OffbandMesh/meshcore-firmware` |
| Merge queue availability | public repositories owned by an organization; GitHub Free is sufficient | GitHub Docs |
| Protection pattern | exact branch name `firmware-base`, no wildcard | `gh api .../branches/firmware-base/protection` |
| Wildcard patterns cannot enable a queue | documented restriction; does not apply to us | GitHub Docs |
| Queue merge methods | **merge, rebase, or squash** — rebase is available | GitHub Docs |
| Repo merge methods | `allow_rebase_merge: true`; merge and squash both `false` | `gh api repos/...` |
| `required_linear_history` | `true` | `gh api .../protection` |
| Required contexts | exactly one: `ci-green` | `gh api .../protection` |
| `merge_group` trigger is mandatory | "You **must** use the `merge_group` event to trigger your GitHub Actions workflow" | GitHub Docs |
| Consequence of omitting it | "The merge will fail as the required status check will not be reported" | GitHub Docs |
| Any Offband workflow handling `merge_group` | **none** | `grep -rln merge_group .github/workflows/` |
| Queue is not available in org-level rulesets | must be set on the branch-protection rule itself | GitHub Docs |

### The one thing not verified

GitHub's `about-merge-queues` page returned HTTP 404, so **the documented interaction between a
merge queue and `required_linear_history` was not read.** Reasoning, flagged as reasoning: with
the queue's merge method set to **rebase**, each entry lands as a rebased commit and produces no
merge commit, so linear history holds by construction. This is the expected outcome, not a
verified one, and it is the first thing to confirm on the pilot (§6).

## 4. The hard prerequisite — CI must report on `merge_group` FIRST

**Enabling the queue before the CI change bricks merging entirely.** `ci-green` is the only
required context; it does not currently trigger on `merge_group`; a queue entry would therefore
wait for a check that never reports and time out. This ordering is not a preference, it is the
difference between a working repo and a frozen one.

The CI change is **inert until a queue exists** — `merge_group` events simply never fire — so it
can land, sit, and be verified at leisure. That is the whole reason it goes first.

### 4.1 What changes

1. **`ci.yml`: add `merge_group:` to `on:`.** One line.

2. **`classify-changes`: teach it the `merge_group` diff.** Today the event falls through to the
   `else` branch, which writes an empty list; `classify_changes.py` classifies empty as *not*
   docs-only, so **the behavior is already safe** — it builds everything. But it means a
   docs-only batch pays all 94 legs. The event supplies `github.event.merge_group.base_sha` and
   `head_sha`, so a real diff is available. Fail-closed stays fail-closed: anything unresolvable
   still builds.

   The two-computation shape from #1707 is preserved — `ci-green` keeps recomputing the
   classification independently rather than trusting the `classify` job. That exists because of
   `OffbandMesh/meshcore-client#904`, where a forced classifier output let seven heavy checks
   report green having built nothing for ~19 hours. A merge queue makes that failure mode worse,
   not better: a falsely-docs-only merge group would land unbuilt code on `firmware-base` with no
   PR left open to catch it.

### 4.2 What deliberately does not change

Both were checked and are already correct for a queue. Recording them so a later session does not
"fix" them:

- **`concurrency.cancel-in-progress: ${{ github.event_name == 'pull_request' }}`** evaluates to
  `false` for `merge_group`, so a queue run is never cancelled. Correct, by construction. The
  group key includes `github.ref`, which for a queue run is the unique `gh-readonly-queue/…` ref,
  so queue runs cannot collide with each other either.
- **The `build` job's `if: github.event_name != 'push' && …`** lets the matrix run on
  `merge_group`. Correct — under a queue the merge group *is* the authoritative build, and it is
  the one build that replaces the N rebuilds.

## 5. Proposed queue settings

Marked honestly: **ruled** = follows from a verified constraint; **proposed** = a starting point
chosen by reasoning, to be tuned once real queue data exists.

| Setting | Value | Basis |
|---|---|---|
| Merge method | **rebase** | **Ruled.** The only method the repo allows, and the only one that satisfies `required_linear_history`. |
| Only merge non-failing pull requests | **enabled** | **Ruled.** Disabled lets a failing PR ride in on a passing neighbour, which would put unbuilt-and-broken code on `firmware-base` behind an owner-approved merge. Not acceptable here. |
| Minimum PRs to merge | **1** | **Proposed.** A lone PR must never wait for company. Batching should come from real queue depth, not from forced latency — when PRs are genuinely queued they batch naturally. |
| Maximum PRs to merge | **5** | **Proposed.** The trade-off: a bigger group means fewer matrix runs, but one bad PR forces the rest to be rebuilt without it. At ~94 legs a rebuild is expensive, so the group should not be unbounded. Five clears a backlog the size of the one just cleared in one or two runs. |
| Build concurrency | **1** | **Proposed**, and deliberately conservative on minutes. Higher values let GitHub speculatively build several queue prefixes at once — faster to drain, but multiplied CI minutes, which is the cost the owner objected to. Raise it only if queue depth, not matrix duration, proves to be the bottleneck. |
| Status check timeout | **needs measurement** | Must exceed the real 94-leg matrix wall-clock with headroom. That number has not been measured yet; measuring it is a task, not a guess. A timeout set too low silently evicts healthy PRs. |

## 6. Rollout, and the owner's part

The settings flip is **the owner's**, not an agent's: it changes merge mechanics on the default
branch, and `enforce_admins` is `true`, so a mistake blocks everyone including him.

1. **Land the CI change** (§4). Inert; no behavior change; verifiable by `ci-green` still passing
   on an ordinary PR.
2. **Owner enables the queue** on the `firmware-base` protection rule, with §5's settings.
3. **Pilot on one PR.** Confirm three things: `ci-green` reports on the `merge_group` event; the
   merge lands as a rebase with no merge commit; `required_linear_history` is satisfied (§3's
   unverified point).
4. **Owner turns `strict` off** — only after step 3 passes. Doing it before leaves a window with
   neither guarantee. Doing it never leaves the treadmill in place and wastes the queue.
5. **Measure and tune** the timeout and maximum group size against real runs.

### Rollback

Disabling the queue is a settings change with no code impact; `strict` goes back on in the same
edit. The `merge_group` trigger can stay — it is inert without a queue. There is no migration and
nothing to undo in the tree, which is what makes this a cheap experiment rather than a commitment.

## 7. Out of scope

- **Shrinking the matrix.** Owner-approved only (`CLAUDE.md` #477), and not needed: the queue
  reduces how *often* the matrix runs, not what it covers.
- **Re-adding a post-merge matrix.** #1825 removed it deliberately. Under a queue the merge-group
  build already is the pre-merge proof of the exact landing commit, so a post-merge rebuild would
  be the duplicate #1825 deleted.
- **The wide nightly and release matrix.** That is #2524, and it is independent — one reduces
  per-merge cost, the other increases coverage.

## 8. Open questions for the owner

1. **Maximum group size** — 5 proposed. Larger drains a backlog faster and risks more rebuilds.
2. **Build concurrency** — 1 proposed to protect minutes. Raise it if draining proves too slow.
3. **Whether to pilot at all**, versus enabling and watching the first real batch. A pilot costs
   one extra cycle and removes the linear-history unknown in §3.
