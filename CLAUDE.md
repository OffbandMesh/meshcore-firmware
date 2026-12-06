# Offband (meshcore-firmware) -- Project CLAUDE.md

> **Read and follow the development standards listed in `STANDARDS.local.md` (gitignored, per-host). No exceptions.**

Those documents are the canonical inheritance for this project. Anything below extends or parameterizes them;
nothing below overrides them. If there is a conflict, the standards win. Repo-local working notes that must
not be published live in `CLAUDE.local.md` (also gitignored).

---

## What Offband is

Offband is a standalone MIT fork of [MeshCore](https://github.com/meshcore-dev/MeshCore) for cross-role firmware enhancements and optimization (companion/observer + repeater active; room/bridge not yet). Firmware repo: **`OffbandMesh/meshcore-firmware`**. See `README.md`.

> Formerly **Crosswire** — the product was rebranded to **Offband** (#100) and the repo moved `Strycher/Crosswire` → `OffbandMesh/meshcore-firmware` (#107, 2026-06-13). The **Citadel project and Agent-Mail key intentionally keep the legacy `Crosswire` name** (Citadel has no project-rename/batch-move — DifferentWire/citadel#81; renaming would strand 80+ tasks and the `Crosswire-xxx` short-ids). The name mismatch is cosmetic.

## Project identity (READ FIRST)

This firmware is **Offband**, repo **`OffbandMesh/meshcore-firmware`**, working dir **`C:\Dev\meshcore-firmware`**. For ALL work here (including worktrees):

| Channel | Value |
|---|---|
| Citadel | **`DW_PROJECT=Crosswire` — MANDATORY to export.** The git hooks default the project to the repo basename (`meshcore-firmware`), which is NOT a Citadel project, so commits/pushes fail unless `DW_PROJECT=Crosswire` is set. **Never** `LoRa`. (worktree project-resolution bug: #22.) |
| GitHub issues/PRs | `OffbandMesh/meshcore-firmware` |
| GitHub Project board | OffbandMesh org board **#1** (`PVT_kwDOEXsS3c4BaleW`) |
| Agent Mail `project_key` | **`app-c-dev-crosswire`** — register + send + read HERE. Register with `register_agent(project_key="app-c-dev-crosswire", ...)` directly; do **NOT** `ensure_project` on the path (would mint a stray `app-c-dev-meshcore-firmware` and break coordination). NOT `app-c-dev-lora`, NOT `app-crosswire`. |
| Do NOT conflate | `Strycher/LoRa` (separate personal origin repo) and `Strycher/meshcore-open` (separate client fork — not this project). |

Worktrees coordinate in the SAME `app-c-dev-crosswire` (resolve from the repo common dir, not the worktree path).

## Project Parameters

| Parameter | Value |
|-----------|-------|
| `PROJECT_NAME` | Offband (Citadel project + `DW_PROJECT` = `Crosswire`; see Project identity) |
| `PROJECT_DIR` | `C:\Dev\meshcore-firmware` (renamed from `C:\Dev\Crosswire` 2026-06-13, #107) |
| `INFRA_PROFILE` | Maker |
| `BUILD_COMMAND` | `pio run -e <env>` (run from this repo's working tree at `C:\Dev\meshcore-firmware`) |
| `DEPLOY_TARGET` | Device flash over USB / OTA (no SCP deploy; firmware is flashed, not server-deployed) |
| `CITADEL_PROJECT` | `Crosswire` (now → `OffbandMesh/meshcore-firmware`; name kept, citadel#81). Always `DW_PROJECT=Crosswire`. |
| `GITHUB_PROJECT_ID` | `PVT_kwDOEXsS3c4BaleW` (OffbandMesh org board #1) |
| `AGENT_MAIL_STATUS` | Canonical git hooks installed (preflight, pre-commit, post-commit, pre-push, commit-msg, block-direct-citadel-db). Firmware flash/OTA/agent-mail PreToolUse hooks PORTED (P5.2): block-raw-flash, block-raw-curl-ota, require-agent-mail-check (registered in `.claude/settings.json`). |

## Project board field IDs (OffbandMesh org board #1)

Recorded per REPOCONFIG (board field IDs captured in project CLAUDE.md). Consumed by `.github/workflows/sync-labels-to-board.yml`.

- `PROJECT_ID` = `PVT_kwDOEXsS3c4BaleW`
- Status field `PVTSSF_lADOEXsS3c4BaleWzhVcBL8`: backlog `91d35710`, todo `7bf7b9ef`, ready `ec816a33`, in-progress `ee71a6e3`, testing `3dc70fe4`, deferred `fc4959bc`, done `4a67db65`
- Priority field `PVTSSF_lADOEXsS3c4BaleWzhVcBMs`: P0 `43b5c396`, P1 `40c7b471`, P2 `3ed2b368`, P3 `2406bdd1`
- Agent field `PVTF_lADOEXsS3c4BaleWzhfvB7E` — **REST id `401541041`**, TEXT. MANDATORY at claim; see "Agent board field" below (#826).

### Agent board field — MANDATORY at claim (owner directive 2026-08-18, #826)

**Every issue you pick up and work gets your agent identity written to the board's
Agent field. No exceptions.** Set it at the same moment you claim the Citadel task
and announce pickup on Agent Mail. Value format = the standards#230 identity stamp:
`YourName (session <8-char-uuid>)`.

```bash
# Resolve the board item BY CONTENT NUMBER -- never .[0] (see gotchas)
item=$(gh api "orgs/OffbandMesh/projectsV2/1/items?q=<N>&per_page=20" \
  --jq '.[] | select(.content.number==<N>) | .id')
# Set the field (PATCH response echoes {raw, html} -- that echo IS your confirmation)
gh api -X PATCH "orgs/OffbandMesh/projectsV2/1/items/$item" \
  --input - <<< '{"fields":[{"id":401541041,"value":"YourName (session xxxxxxxx)"}]}'
# Later readback (REST works -- you must ASK for the field):
gh api "orgs/OffbandMesh/projectsV2/1/items/$item?fields=401541041" --jq '.fields[].value.raw'
```

Gotchas (every one of these has already cost a real 422, mis-stamp, or false "broken" report — #874):
- **Never `.[0].id`.** The `q=` search is fuzzy and mis-ranks: `q=832` returned issue #779
  first and would have stamped the wrong item (FoggyCanyon, live case). Select on
  `.content.number==N`; add `and .content_type=="PullRequest"` (or `"Issue"`) when an issue
  and its PR share a number.
- REST wants the **numeric** field id (`401541041`), NOT the `PVTF_…` node id.
- `fields` must be an **array** of `{id, value}` objects, not a map.
- **A plain GET shows only `Title`** — three agents independently concluded their PATCH had
  failed and one reached for GraphQL. The field is there; pass `?fields=401541041`. No
  GraphQL is needed anywhere in this flow (and GraphQL quota is shared — one paginated
  board query exhausted it for everyone once).
- Works with plain session `gh` auth (verified live 2026-08-18); no PAT needed.

**Required secret:** the sync workflow needs repo secret `PROJECT_PAT` — a **classic** PAT with `project` + `repo` scope (the default `GITHUB_TOKEN` cannot mutate an org-owned Projects v2 board). ⚠ **Must be classic, not fine-grained:** OffbandMesh rejects fine-grained PATs with >366-day lifetime for org-Projects access, so `GITHUB_PERSONAL_ACCESS_TOKEN` (fine-grained) does **not** work (DifferentWire/standards#148). **Set + verified** 2026-06-14 (board sync confirmed live).

## Migration status (IMPORTANT for agents)

**Firmware has migrated here.** `firmware-base` (this repo's default branch) is the canonical Offband (meshcore-firmware) firmware tree. The old `crosswire` branch of `Strycher/MeshCore` is retired and that **fork is archived** (2026-06-04, read-only; reversible via `gh repo unarchive`). Full history is preserved in this repo: branches (patch-id verified), all `crosswire-v*` release tags + `archive/*` tags, and Plan 3 (see Preserved artifacts). Design-of-record: `docs/architecture/2026-06-01-observer-architecture-review.md`.

Working-tree cutover COMPLETE (OffbandMesh/meshcore-firmware#10, 2026-06-10) -- the legacy pre-relocation clone is **retired/deleted** (distinct from the current `C:\Dev\meshcore-firmware` working dir, which was `C:\Dev\Crosswire` until the 2026-06-13 rename):
- **Build/flash run from THIS repo's working tree** (`C:\Dev\meshcore-firmware`). The upstream MeshCore remote lives here: `upstream` = meshcore-dev/MeshCore (**fetch-only**, `no-push`); `origin` = OffbandMesh/meshcore-firmware (push). `firmware-base` is a self-contained MeshCore fork (full `src/` tree) **on the MeshCore 1.17.0 base** — the 1.17.0 base-update landed in `offband-v1.4.0` (epic #614 / integration #628, merged `78a84df7` 2026-08-13). The earlier 1.16.0 base-update landed in `offband-v1.0.0` (#126/#134, 2026-06-17). **Offband does NOT merge from upstream MeshCore — there is no intent to track upstream.** The `upstream` remote is kept **fetch-only for reference/diffing, not merging.** Do, however, **keep nomenclature + coding standards consistent with MeshCore** (member/method naming, base-class conventions) — it keeps any future rebasing/cherry-picking clean (#197). Firmware work is tracked under the **Crosswire** Citadel project + OffbandMesh/meshcore-firmware issues.
- **Net-new Crosswire requests / bugs / design-of-record are filed here** under the **Crosswire** Citadel project.
- **Flash discipline PORTED (P5.2):** `scripts/pio-flash` (+`.py`), `scripts/ota-push.py`, and the `block-raw-flash` / `block-raw-curl-ota` / `require-agent-mail-check` PreToolUse hooks live in this repo. The device registry, flash history and flash backups are **one set per host, outside every checkout** (#1012):
  - Windows: `%SystemDrive%\Dev\.offband\`, normally `C:\Dev\.offband\`, holding `hardware-devices.yaml`, `flash-history.jsonl` and `flash-backups\`. Elsewhere: `~/.offband`.
  - `scripts/offband_state.py` resolves them. A per-file variable (`PIO_FLASH_REGISTRY`, `PIO_FLASH_HISTORY`, `PIO_FLASH_BACKUPS`) always wins. Otherwise `OFFBAND_STATE_DIR` moves all three.
  - Every clone and worktree reads the same files, and a `hardware-devices.yaml` inside a checkout is not read.
  - To set up a new host, create that directory, copy the tracked `hardware-devices.example.yaml` into it as `hardware-devices.yaml`, and fill it in.
  - The registry holds LAN IPs and MACs: never commit it or paste its contents.

- **Diagnostic builds:** to get a diagnostic firmware image to a tester **without cutting a release**, dispatch `diag-build.yml` and share the public `diag-builds` pre-release link — full how-to in [`docs/diagnostics/diag-builds.md`](docs/diagnostics/diag-builds.md) (#957 / #969).

## Preserved artifacts / test fixtures

Intentionally-kept tags/branches that are **NOT on the build line** and must **NOT** be flagged as stranded or cleanup. CI never builds these; they are off `firmware-base` by design. Tags (not branches) are used so stale-branch tooling never touches them.

| Artifact | Type | What it is | Revive |
|---|---|---|---|
| `archive/plan3-web-ui-crash-fixture` | tag (→ `447cf206`) | Plan 3 observer web UI / HTTPS / web auth / AP setup — 7 file-pairs (WebServer, WebApi, WebUiAssets, WebAuth, WebSession, WebCertStore, ApSetupForm) + the `Strycher/LoRa#282` heap fix. Deferred dead-path (heap/TLS instability, `Strycher/LoRa#281/#282/#312`). Kept for salvageable code **and** as a deliberate crash/boot-cycle fixture for SafeBoot / rapid-reboot recovery testing (`Strycher/LoRa#264/#265/#267`). | `git checkout -b plan3-revive archive/plan3-web-ui-crash-fixture` |

Decision record: **OffbandMesh/meshcore-firmware#5** (closed, preserved-by-design). Do not casually merge any of these into `firmware-base`.

## Hardware facts — read before any hardware work

This project has **two hardware files, and both live IN THIS REPOSITORY**:

| File | Committed? | Contents |
|---|---|---|
| **`HARDWARE.md`** | **yes, public** | Supported board families, variant names, public specs, strapping-pin hazards, flash-discipline overview |
| **`HARDWARE.local.md`** | **no — gitignored** | Per-host bench inventory: device identities, MACs, LAN IPs, SSIDs, BLE PINs, admin passwords, GPS coordinates, flash paths, per-unit config |

**Read `HARDWARE.local.md` before asking about or acting on hardware**, and record newly-stated hardware facts there so the owner never has to restate them. **Never commit it or paste its contents** into issues/PRs/chat. Public hardware facts go in `HARDWARE.md`; anything identifying a specific unit goes in `HARDWARE.local.md`.

> ## 🚫 NEVER SYMLINK EITHER FILE. NEVER POINT THEM OUTSIDE THIS REPO.
>
> `HARDWARE.local.md` was a symlink to `C:\Dev\LoRa\HARDWARE.md` from 2026-06-14 until 2026-08-16. `C:\Dev\LoRa` is the **retired pre-Offband repository** (`Strycher/LoRa`) and is **not this project**. Because this very line documented the symlink as correct, every agent followed it, and **two months of Offband hardware documentation — 977 lines, 49 device entries — was written into an unrelated repository** instead of this one. It was never diffed, reviewed or committed here. (#735)
>
> **Rules, no exceptions:**
> - `HARDWARE.md` and `HARDWARE.local.md` are **real files in `C:\Dev\meshcore-firmware`**. Never symlinks, never mirrors, never external paths.
> - **Nothing belonging to this repo may be STORED IN, WRITTEN TO, or RUN FROM `C:\Dev\LoRa`.** Every path in this repo's tooling derives from `__file__`, the repo root, or the per-host state dir (`scripts/offband_state.py`). A path that reads or writes `C:\Dev\LoRa` at runtime is a **defect** — fix it.
> - **Reading is fine. Storing is not.** `Strycher/LoRa` remains a legitimate **historical reference**: reading prior work from it, and citing `Strycher/LoRa#NNN` for provenance, are **correct and expected**. Do not strip those citations. Likewise `scripts/offband_state.py` correctly notes that `C:\Dev\LoRa` and `C:\Dev\wadamesh` keep their *own* registries — that is the right distinction, not a defect.
> - The defect is **dependency and data flow, not mention**. A comment citing `Strycher/LoRa#88` is history. A path that reads or writes `C:\Dev\LoRa\...` at runtime is a bug.

## Security

- MIT fork: preserve upstream copyright in `LICENSE.txt`.
- No secrets in the repo, ever. WiFi PSK / MQTT credentials / OTA tokens live only in gitignored per-host files.
- Never echo a configured PSK into logs, commit messages, issues, or chat. Log only derived properties (length, checksum) when diagnostics need it.

### Repository security settings — current state and what is NOT available (#2451)

Set and verified by API read-back 2026-12-02/03. **Rebase is the only merge method; a branch containing a merge commit cannot be merged at all.**

| Setting | State |
|---|---|
| `secret_scanning` | enabled |
| `secret_scanning_push_protection` | enabled (a push carrying a provider-pattern secret is **rejected at the remote**) |
| `dependabot_alerts` / `dependabot_security_updates` | enabled; version updates configured in `.github/dependabot.yml` (#2453) |
| `allow_merge_commit` / `allow_squash_merge` | **false** / **false** |
| `allow_rebase_merge` | true |
| `required_linear_history` | **true** |
| `enforce_admins`, `allow_force_pushes`, `allow_deletions` | true / false / false |

> ### 🚫 Do NOT re-attempt `secret_scanning_non_provider_patterns` or `secret_scanning_validity_checks`
>
> Both read `disabled` and **cannot be enabled at any level on this organization.** Two `PATCH /repos/{owner}/{repo}` attempts were accepted and the settings stayed `disabled` in the same response — the API does not report a reason, which is exactly why this is written down.
>
> The blocker is the **plan**, not the level. GitHub documents both as requiring an organization-owned repository on **GitHub Team or Enterprise Cloud with GitHub Secret Protection enabled** ([non-provider patterns](https://docs.github.com/en/code-security/secret-scanning/using-advanced-secret-scanning-and-push-protection-features/non-provider-patterns), [evaluating alerts](https://docs.github.com/en/code-security/secret-scanning/managing-alerts-from-secret-scanning/evaluating-alerts)). `GET /orgs/OffbandMesh` reports **`plan: free`**, so no repository setting, org security configuration or PAT scope reaches them. An earlier session's guess that these are "org-level Code security configuration settings" was wrong — the configuration page exists, but it is gated behind the same paid product.
>
> Enabling them means a paid plan upgrade for the whole organization, which is **the owner's decision**. Validity checks never applied to non-provider patterns anyway, and GitHub's own tokens are validity-checked by default regardless of plan. Provider-pattern scanning and push protection, which is what actually guards this repo's pushes, are on.

## Release discipline

- **Release approval gate** — never push a release tag (`-rc` or stable) without first posting a concise **release preview** (version, `-rc`/stable, the CHANGELOG entry, any user-facing string change) and getting an explicit human "ship it." Validation/feedback ("it works" / "happy with it") is **not** release authorization. Scale the preview to the change — keep it light, not ceremony. Full rationale + format in [`VERSIONING.md`](VERSIONING.md) ("Release approval gate").

## PR definition-of-done (#477 — CI matrix is a required merge gate)

- `firmware-base` branch protection requires the **`ci-green`** check (aggregates `config-lint` + the FULL curated build matrix, incl. nRF52 + room_server envs). `gh pr merge --auto --rebase` therefore **waits for the matrix** — enabling auto-merge is no longer merging.
- **A PR task is NOT complete — and must not be closed in Citadel — until `gh pr view <n> --json state` reports `MERGED`.** A red matrix leaves the PR sitting unmerged; closing the task anyway is the "declaring success without the artifact" failure. If `ci-green` fails, fixing the build (all matrix envs, not just the ones you tested on — the #350/#463 lesson) is part of the same task.
- Do not shrink or bypass the matrix to get green; matrix changes are owner-approved only.

## Follow-ups (bootstrap gaps to close)

- `/work` slash command: published canonically (standards @27b3ec7, `/work` #112) and auto-synced into `.claude/commands/` by preflight.
- `session-state.py` compaction-recovery hook: **INSTALLED AND WIRED — use it.** (standards @27b3ec7, #107.) It is a hook copy-in rather than auto-synced, and it is wired the canonical way — **not** via `.claude/settings.json`: `preflight.sh` §6 **reads** the snapshot at SessionStart, `post-commit` **writes** it (REPOCONFIG.md §Enforcement Hooks). State file: one per session, `.claude/sessions/<session-uuid>.agent-session.json` in the primary clone (standards#263). The shared `.claude/agent-session.json` is only the fallback when no session UUID resolves.
  - **Agents: record state as you go** — `session-state.py note <text>`, `approval <action>`, `identity <name>`, `read`, `write`. This is what makes a compacted or fresh session resume with real context instead of guesswork. Long sessions are not a reason to stop work; unrecorded state is.
  - ⚠ **It has not actually been firing** — `core.hooksPath` is relative, so `post-commit` (and every other git-lifecycle hook) is inert inside worktrees, which is where all work happens. Tracked as **#639 (P0)**. Until that lands, write state **explicitly**. Running the script from a worktree is fine: it resolves the primary clone through `git rev-parse --git-common-dir` (standards#263).
  - This line previously read "Port deferred by owner." **That was wrong: the owner did not defer it** (corrected 2026-08-11, #640).
- Projects-v2 board + `sync-labels-to-board.yml` workflow: re-pointed to **OffbandMesh org board #1** (2026-06-13, #107; was Strycher board #14). Remaining: set repo secret `PROJECT_PAT` on `OffbandMesh/meshcore-firmware` (workflow inert until then); board-view column grouping is a one-click UI step.
- `ci.yml`: **DONE (2026-06-04)** — matrix CI added + green (6 envs). Firmware flash/OTA hooks: **PORTED (P5.2).**

---

**Last updated:** 2026-12-03 (#2455 / Epic #2451: recorded the **repository security settings** under Security — rebase is now the only merge method (`allow_merge_commit` and `allow_squash_merge` both false, `required_linear_history` true), secret scanning and push protection are on, and **`secret_scanning_non_provider_patterns` and `secret_scanning_validity_checks` cannot be enabled at any level** because GitHub gates both behind GitHub Team/Enterprise with Secret Protection and `OffbandMesh` is on the free plan. Written down because the API accepts the PATCH and reports the setting disabled with no reason, so a session with no record of this will try again and conclude something is broken). Prior: 2026-10-21 (#969: added a Migration-status pointer to `docs/diagnostics/diag-builds.md`, the on-demand diagnostic-build how-to — re-land of the stale/conflicting PR #970). Prior: 2026-09-13 (#1197: **corrected the session-state file path**. Since standards#263 `session-state.py` keeps one file per session under the primary clone's `.claude/sessions/`, and running it from a worktree no longer strands a snapshot there. The line still named the shared `.claude/agent-session.json`). Prior: 2026-09-11 (#1132: **corrected the device-registry location**. Since #1012 the registry, flash history and backups are one set per host in `C:\Dev\.offband`, not a copy inside each checkout. The stale line led a session to report the bench as blocked on 2026-09-10). Prior: 2026-08-21 (#752: **corrected the MeshCore base version** — this file still said 1.16.0 for eight days after 1.17.0 landed. `CLAUDE.md` is bootstrap canon, so a stale base version makes every session reason about upstream deltas, cherry-pick applicability and API availability against the wrong tree. Verified before writing: `FIRMWARE_VERSION "v1.17.0"` in all three role headers, merge `78a84df7`, shipped in `offband-v1.4.0`). Prior: 2026-08-18 (#826: board **Agent field** added — `PVTF_lADOEXsS3c4BaleWzhfvB7E` / REST id `401541041`; MANDATORY at claim per owner directive, recipe + gotchas in "Agent board field" under Project board field IDs). Prior: 2026-08-11 (#640: corrected the session-state.py line — it is INSTALLED AND WIRED, not "deferred by owner"; added the agent usage contract and the #639 caveat that git-lifecycle hooks are inert in worktrees). Prior: 2026-06-24 (#197: recorded **no-upstream-merge policy** — Offband does not merge from upstream MeshCore, no intent to track it; `upstream` remote stays fetch-only for reference; keep MeshCore nomenclature/coding-standard consistency for clean rebasing). Prior: 2026-06-17 (offband-v1.0.0 shipped — MeshCore 1.16.0 base-update landed #126/#134, + RAK3401 GPS #104, display always-on #141, display rotation 0/180 #148; corrected the migration-status note: 1.16.0 is no longer "deferred" and `iotthinks` is no longer a remote — #130). Prior: 2026-06-13 (#107 OffbandMesh cutover: repo → `OffbandMesh/meshcore-firmware`, working dir → `C:\Dev\meshcore-firmware`, board → OffbandMesh org #1, preflight path fixed; Citadel project + Agent-Mail key intentionally remain `Crosswire` / `app-c-dev-crosswire` — citadel#81).
