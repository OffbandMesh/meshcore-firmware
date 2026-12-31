# Public Status Dashboard — Feature Plan (Offband)

| | |
|---|---|
| **Date** | 2026-12-31 |
| **Author** | WhiteFalcon (claude-opus-5), session `cb12cdd2` |
| **Tracking** | Feature #2737 / Citadel `Crosswire-41x` |
| **Consumes** | Epic A of #2524 (`nightly-build.yml`, `nightly-results.json` schema 1) |
| **Informs** | #2524 — which boards Offband ships |
| **Type** | Feature plan of record (Epic plans are written separately, under this) |
| **Repos** | `OffbandMesh/meshcore-firmware` (generator) and `OffbandMesh/offband-site` (page) |

---

## 0. Locked decisions

**Owner, 2026-12-27:**

1. **Public, but not linked from the main site.** *"It can be on a public page that isn't
   linked into the main site, I'd rather do that to start with until we've worked out the
   kinks and are sure that it's working reliably and accurately."*
2. **Deliberately unannounced.** No release note, no Discord post, no Discussions entry until
   the owner says it is ready.

**Owner, 2026-12-31 — the publish target, which was the one question blocking this plan:**

3. **Generate in `meshcore-firmware`, publish to `offband-site`.** Owner: *"I feel like it
   needs to publish from this repo to offband-site."* The generator and its tests live beside
   the data they read; the page is served by the site's existing pipeline.
4. **What crosses the repo boundary is data, not rendered HTML.** Agreed in the same exchange.
   The site's Hugo templates render it. Rationale in §3.2.
5. **No new credential.** The owner pointed out a token for the docs path already exists.
   Verified: `PROJECT_PAT` is in this repo's secrets and already reaches `offband-site`. §3.3.
6. **The published dataset may carry its own history.** Owner: *"Okay on history."* Epic B
   appends a summary row per run rather than recomputing from expiring artifacts.
7. **The path is `/firmware-status/`.** Owner, 2026-12-31.
8. **`diag-builds` is listed separately**, never folded into release download totals. Owner,
   2026-12-31.

## 1. Verified facts

Established 2026-12-31 by direct read of live sources, not inference.

| Fact | Value | How |
|---|---|---|
| Nightly survey artifact | `nightly-results`, **schema 1** | `scripts/nightly_collect.py:39`, `build_document()` |
| Artifact retention | **90 days** | `nightly-build.yml`, `retention-days: 90` |
| Envs in the latest survey | **687** | run `52990972427`, `summary.total` |
| …passing | **603** | same |
| …failing | **84** (compile 54, link 29, unclassified 1) | `summary.by_error_class` |
| …release-eligible and passing | **562** | `summary.release_eligible_pass` |
| Survey timestamp | `2026-12-31T16:27:32+00:00` | `doc.timestamp` |
| **Every scheduled nightly concludes `failure`** | 4 of 4 runs since 2026-12-28 | `gh run list --workflow nightly-build.yml` |
| …yet every one produced its artifact | `nightly-results`, 11,634 B, not expired | artifacts API on run `52990972427` |
| Releases, download counts | public, per asset | `GET /repos/{o}/{r}/releases`, `assets[].download_count` |
| v1.7.1 downloads | **1,352** across **249** assets | same, read 2026-12-31 |
| `offband-site` | private repo, Hugo, default branch `main` | `gh repo view` |
| Its deploy | `deploy-cloudflare.yml`, on push to `main` → `wrangler pages deploy public` | the workflow file |
| Its Pages Functions | present, used for the flasher's GitHub token | `functions/`, `scripts/set-pages-github-token.sh` |
| **Secrets on this repo** | exactly one: `PROJECT_PAT`, updated 2026-12-31 | `actions/secrets` API |
| **It already reaches `offband-site`** | `docs-notify.yml` POSTs `repos/OffbandMesh/offband-site/dispatches` with it | the workflow file |

### 1.1 The fact that most shapes the design

**A scheduled nightly concludes `failure` and still produces a complete, valid survey.** The
run status reflects individual `build` chunk jobs, which fail when an env in them fails to
compile — and 84 envs currently do. All four scheduled runs to date read `failure`; all four
produced the artifact.

A generator that ingests only runs with `conclusion == "success"` therefore ingests **nothing,
ever**, and renders a blank or zero-valued page that looks like a working dashboard reporting
a healthy, empty fleet. That is exactly the "confidently wrong" failure #2737 names, and it is
the default thing to write. **Ingestion keys off artifact presence and schema validity, never
run conclusion.** This is a required negative test, not a code comment.

## 2. Explicitly out of scope

- **Flash counts from the web flasher.** Unknown whether a flash is an instrumented event on
  `offband-site`. Raised with the site's author; a follow-up, not a v1 dependency.
- **`radiolog` and `log-intake` signals.** May carry usable data. Out until v1 is accurate.
- **Any new telemetry in the firmware.** Nothing here asks a device to report anything.
- **Any change to `nightly-build.yml`'s build behaviour.** This plan is a consumer of its
  artifact. If the schema must change, that is a change to #2524's Epic A, made there.
- **`meshcore-client`.** The client repo has its own releases and its own download counts.
  Not in v1; the dataset's shape does not preclude adding it later.
- **Linking the page from the site.** Owner ruling 1. The page exists at a URL and nothing
  points at it until he says so.

## 3. Architecture

### 3.1 The shape

```
meshcore-firmware                                   offband-site
─────────────────                                   ────────────
nightly-build.yml ──┐
  nightly-results   │
  (artifact, 90d)   ├──► build_status_dataset.py ──► status.json ──push──► data/status/
                    │      + schema validation                              │
releases API ───────┘      + output secret scan                             ▼
  download_count                                                    layouts/ renders
                                                                            │
                                                                    push to main fires
                                                                    deploy-cloudflare.yml
                                                                            │
                                                                            ▼
                                                                    Cloudflare Pages
```

No server, no browser-side token, no second deploy pipeline, nothing new in Cloudflare.

### 3.2 Why data crosses the boundary, not HTML

Four reasons, in the order they matter:

1. **The no-leak criterion becomes checkable by a human.** #2737 requires verifying the
   *output*, not the generator. A few hundred lines of structured JSON can be read in a diff
   and seen to contain no token, LAN address or device identity. A generated HTML blob cannot
   be reviewed that way, and would be reviewed by nobody.
2. **The schema contract stays where the schema lives.** `nightly-results.json` schema 1 is
   defined in this repo and versioned here. The generator that consumes it, and the tests that
   break when it changes, belong next to it.
3. **Presentation belongs with the site.** The page inherits the site's styling, fonts and
   dark mode for free, and changes to how it looks do not touch firmware CI.
4. **The site repo's history stays readable.** A daily commit of a small JSON file is a
   legible log. A daily commit of regenerated HTML is noise that hides the one time something
   real changed.

### 3.3 The credential — already exists, nothing to mint

An earlier revision of this plan called for minting a classic PAT and treated it as the thing
blocking Epic B. **That was wrong, and the owner caught it.** `PROJECT_PAT` is already a secret
on this repository and already reaches `offband-site`:

```yaml
# .github/workflows/docs-notify.yml  (#2046)
env:
  GH_TOKEN: ${{ secrets.PROJECT_PAT }}
run: >-
  python scripts/docs_site_dispatch.py "$SOURCE_SHA" |
  gh api repos/OffbandMesh/offband-site/dispatches --method POST --input -
```

`POST /repos/{owner}/{repo}/dispatches` requires **write** access to the target repository, so
a token that can send that dispatch can also push a commit. Epic B needs no new credential and
no owner action. The first Epic B run is what proves it rather than infers it.

It is a runner secret used by a workflow, not any person's or agent's `gh` auth.

#### Why the docs pattern does not simply transfer

`docs-notify.yml` fires a dispatch and lets the site do the work: *"The site validates the
payload and builds the current firmware-base head itself; the SHA is a notification, not a
checkout."* That works because the content the site needs — `docs/user/**` — is **public repo
source**, fetchable with no credential at all.

The dashboard's input is a **CI artifact**, which is not publicly fetchable; reading it needs
`actions:read` even on a public repository. So a dispatch-and-pull shape would *add* a
credential on the site side rather than avoid one — unless the dataset were committed into
this repo first, which means a bot commit per night on `firmware-base`, exactly what #2524's
Epic A declined to introduce.

| Shape | What it costs now | Verdict |
|---|---|---|
| **(a) firmware pushes the dataset to the site** | nothing — `PROJECT_PAT` already has the access | **chosen** |
| (b) site pulls firmware's artifact on a schedule | a new `actions:read` token on the site, plus latency and silent staleness | no |
| (c) dispatch, then site pulls | (b)'s token *and* the dispatch, two failure points | no |

#### Handling

Storing a write token in a **public** repository's secrets is safe against the obvious attack:
GitHub does not expose secrets to workflows triggered by forked PRs. Two notes that are real
rather than theatre:

- **This widens what a `PROJECT_PAT` compromise does.** Today the token's uses here are a board
  sync and a docs *notification*; Epic B makes it write content to the site. The scope of the
  token does not change — it could already do this — but the number of jobs holding it does.
  The push job is therefore the only job that sees it, scoped by `environment:`, and it never
  runs on `pull_request`.
- `docs-notify.yml` deliberately has **no `workflow_dispatch`**, because that would run a
  branch's own copy of the file with the PAT. Epic B's workflow follows the same rule.

## 4. Epic A — the dataset

**Lands in `meshcore-firmware`. Independently valuable: the JSON alone answers the #2524
board-shipping question with no page in existence.**

### 4.1 Deliverable

`scripts/build_status_dataset.py` producing one versioned document:

```jsonc
{
  "schema": 1,
  "generated": "2026-12-31T16:40:00+00:00",
  "sources": {                       // every panel traces to one of these (criterion 5)
    "nightly": { "run_id": "52990972427", "run_url": "...", "commit": "...",
                 "timestamp": "2026-12-31T16:27:32+00:00", "survey_schema": 1 },
    "releases": { "fetched": "...", "api": "repos/OffbandMesh/meshcore-firmware/releases" }
  },
  "build_health": {                  // straight from the survey's summary + results
    "total": 687, "pass": 603, "fail": 84, "skipped": 0,
    "release_eligible_pass": 562,
    "by_error_class": { "compile": 54, "link": 29, "unclassified": 1 },
    "failing": [ { "env": "...", "error_class": "compile", "release_eligible": true } ]
  },
  "releases": [                      // the #2524 view
    { "tag": "offband-v1.7.1", "published": "2026-11-10", "prerelease": false,
      "downloads": 1352, "asset_count": 249,
      "assets": [ { "name": "...", "board": "...", "role": "...", "downloads": 28 } ] }
  ],
  "rolling": [                       // diag-builds et al: never folded into release totals
    { "tag": "diag-builds", "downloads": 22, "asset_count": 6,
      "note": "rolling pre-release; assets are replaced in place" }
  ],
  "history": [ { "date": "2026-12-31", "total": 687, "pass": 603, "fail": 84 } ]
}
```

`board` and `role` are derived from the asset name by the same parsing the flasher catalog
already does, so the page can sort by them without the page knowing anything about naming.

### 4.2 What it must do

- Ingest by **artifact presence and schema validity**, never run conclusion (§1.1).
- **Refuse to emit on bad input.** A missing artifact, a truncated file, a `schema` it does not
  know, or a `summary.total` of 0 is a hard failure with a non-zero exit — never a zero-valued
  document. This is the difference between a dashboard that is down and one that is lying.
- **Scan its own output** for credential patterns, RFC1918 addresses and device identities, and
  fail on a hit. Criterion 9 asks for the output to be verified, so the check runs on the
  generated file, not on the generator.
- **Keep rolling pre-releases out of release totals** (ruling 8). A release whose assets are
  replaced in place — `diag-builds` today — goes in `rolling`, never in `releases`, and never
  contributes to a per-board or per-role sum. Detected by the rolling tag set, not by the
  `prerelease` flag: tagged betas like `offband-v1.6.0-beta1` *are* real releases with stable
  assets and belong in the totals.
- Record `generated` so the page can state its own age.

### 4.3 Tests (positive and negative, in CI, per the standing rule)

| Case | Expected |
|---|---|
| Well-formed survey + releases fixture | document matches golden, exit 0 |
| Survey absent | exit non-zero, no file written |
| Survey truncated mid-JSON | exit non-zero, named as truncation |
| `schema: 2` (unknown future version) | exit non-zero, refuses rather than guessing |
| `summary.total: 0` | exit non-zero |
| Survey from a run whose conclusion is `failure` | **ingests normally** — the §1.1 regression |
| Output containing a planted fake token / `192.168.x.x` | exit non-zero |
| Releases API returns an empty list | exit non-zero (we have 8 releases; zero means a broken call) |
| Fixture containing `diag-builds` | lands in `rolling`, contributes 0 to every release total |
| Fixture containing `offband-v1.6.0-beta1` | lands in `releases` and **does** count — a `prerelease` flag is not what separates them |
| `history` given a prior dataset | appends one row, leaves existing rows byte-identical |

## 5. Epic B — the publish path

**Lands in `meshcore-firmware`.**

- A job that runs on nightly completion (`workflow_run`) and on release publish, generates the
  dataset, and pushes it to `offband-site` at `data/firmware_status.json` (Hugo reads
  `data/` automatically; the filename becomes the template's key).
- Authenticates with the existing **`PROJECT_PAT`** (§3.3). Nothing to mint.
- **No `workflow_dispatch`**, for the reason `docs-notify.yml` gives: it would run a branch's
  own copy of the workflow file with the PAT.
- Commits with a message naming the source run, so the site repo's history says where each
  figure came from.
- **Appends one row to `history`** (ruling 6) by reading the dataset already in the site repo
  and adding to it. It never recomputes history from artifacts, which expire at 90 days, and
  it never rewrites an existing row — so the trend survives retention and is append-only by
  construction. ~60 bytes a night; the site repo becomes the history store as a side effect,
  outside the firmware repo, which is what the 2026-12-27 deferral was about.
- **A failed push is a failed job**, loud, not `|| true`. The page's staleness banner is the
  second line of defence, not the first.

## 6. Epic C — the page

**Lands in `offband-site`. Can be built in parallel against a committed sample dataset.**

**Served at `/firmware-status/`** (ruling 7).

- Hugo templates reading `data/firmware_status.json`: build health, the failing set grouped by
  error class, per-release and per-asset downloads sortable by board and role, recent run
  outcomes, and rolling pre-releases in their own panel, labelled as not comparable.
- **Every panel names its source and the time it was generated.** Criterion 5.
- **A staleness banner.** If `generated` is older than 48 hours the page says so at the top,
  prominently, with the age. A dashboard that silently shows four-day-old numbers is the
  failure mode this is guarding against.
- **Excluded from navigation and sitemap**, with a test. Hugo includes every page in
  `sitemap.xml` by default, so this needs front matter (`sitemap: { disable: true }`,
  `_build: { list: never }`) plus a `robots.txt` rule — and it fails *silently* if any of it is
  wrong. Criterion 6 becomes a test that greps the built `public/sitemap.xml` for the path and
  fails if present, run in the site's existing `node --test` step.
- A note where downloads are shown: **GitHub counts asset fetches, not installs.**

## 7. Questions put to the owner — all answered 2026-12-31

| Question | Answer | Where it lands |
|---|---|---|
| Mint a classic PAT for `offband-site`? | **Not needed** — the owner pointed out one exists; `PROJECT_PAT` already reaches the site | §3.3, rewritten |
| May the dataset carry its own history? | **Yes** — *"Okay on history."* | §5, append-only |
| URL path? | **`/firmware-status/`** | §6 |
| Does `diag-builds` belong in the totals? | **Listed separately** | §4.2, `rolling` |

**Nothing is blocked on the owner.** The plan is executable end to end as written.

One decision deliberately left for later, not a blocker: whether the page is ever linked from
the site. Ruling 1 says not until the owner has confirmed its accuracy, and that is a separate
conversation after Epic C.

## 8. Risks

| Risk | Mitigation |
|---|---|
| **Ingesting nothing because the nightly reads `failure`** | §1.1; an explicit regression test |
| **A blank page that looks healthy** | refuse to emit on bad input; never write zero-valued panels |
| Push fails, page silently stales | failed push fails the job; 48-hour staleness banner |
| Page leaks into search results | sitemap/robots excluded, verified by a test on built output |
| Download counts read as install counts | stated on the page where they appear |
| Survey schema changes under us | generator pins `schema: 1` and refuses unknown versions |
| A credential reaches the published output | output scanned in CI, not the generator |
| `PROJECT_PAT` now writes content, not just a dispatch | one job holds it, scoped by `environment:`, never on `pull_request`, no `workflow_dispatch` (§3.3) |
| `history` silently rewritten or lost on a bad run | append-only by construction; a test asserts existing rows stay byte-identical |
| Numbers are wrong and a decision gets made on them | owner confirms accuracy against sources before anything links to it (criterion 10) |

## 9. Sequencing

1. **Epic A** — the dataset and its tests. No credential, no cross-repo anything. Merges and is
   useful on its own: it answers #2524 from the command line.
2. **Epic B** — the publish path. Needs A merged. **No owner action**: `PROJECT_PAT` is already
   in place and already reaches the site (§3.3).
3. **Epic C** — the page at `/firmware-status/`. Developable against a sample dataset in
   parallel with B; verifiable end to end once B is pushing.
4. **Owner confirms accuracy** against the underlying sources. Only then is linking it even a
   question, and that is a separate conversation per ruling 1.

Epics A and C touch different repositories and share only the dataset's schema, so they are
genuinely parallel once A's shape is agreed.
