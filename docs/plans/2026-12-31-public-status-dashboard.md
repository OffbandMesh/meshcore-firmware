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

### 3.3 The credential, stated plainly

**There is no version of cross-repo publishing that avoids a credential.** All three shapes
need one, and the choice is only about which repo stores it:

| Shape | Token needed | Verdict |
|---|---|---|
| **(a) firmware pushes to site** | write to `offband-site`, stored in firmware | **recommended** |
| (b) site pulls from firmware on a schedule | `actions:read` on firmware (artifacts need auth even on a public repo) | adds latency; the page can silently serve stale data when the pull fails |
| (c) firmware fires `repository_dispatch`, site pulls | dispatch write on `offband-site`, *and* (b)'s read | both tokens, two failure points |

(a) is recommended because the data moves with the event that produced it, and a failed push
is a failed job on the run that generated the data — attributable, and visible in the same
place as the nightly itself.

**Per the OffbandMesh org PAT policy this must be a classic PAT with `repo` scope.** The org
rejects fine-grained PATs with >366-day lifetime for this class of access, which is why
`PROJECT_PAT` is already a classic PAT. Minting it is an owner action.

Storing a write token in a **public** repository's secrets is safe against the obvious attack:
GitHub does not expose secrets to workflows triggered by forked PRs. It is still a real
credential with write access to the site, so: the push job is the only job that can see it,
scoped by `environment:`, and it never runs on `pull_request`.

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

## 5. Epic B — the publish path

**Lands in `meshcore-firmware`.**

- A job that runs on nightly completion (`workflow_run`) and on release publish, generates the
  dataset, and pushes it to `offband-site` at `data/status/status.json`.
- Commits with a message naming the source run, so the site repo's history says where each
  figure came from.
- **Appends one row to `history`** rather than recomputing it (see §7, open question 2).
- **A failed push is a failed job**, loud, not `|| true`. The page's staleness banner is the
  second line of defence, not the first.

## 6. Epic C — the page

**Lands in `offband-site`. Can be built in parallel against a committed sample dataset.**

- Hugo templates reading `data/status/status.json`: build health, the failing set grouped by
  error class, per-release and per-asset downloads sortable by board and role, recent run
  outcomes.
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

## 7. Open questions for the owner

1. **Mint the classic PAT with `repo` scope on `offband-site`?** (§3.3.) Nothing in Epic B can
   land without it. Epic A does not need it.
2. **May the published dataset carry its own history?** The nightly's artifacts are retained 90
   days and the owner **deferred a result-history mechanism on 2026-12-27**. That deferral was
   about a history store inside the firmware repo. A dashboard needs a trend line, and the
   cheapest honest source is to append one ~60-byte summary row per night to the published
   dataset, which makes the site repo the history store as a side effect — unbounded, free, and
   outside the firmware repo. The alternative is recomputing the trend by downloading up to 90
   artifacts on every run, which is slow, API-heavy and still truncates at 90 days. **Checking
   this is not a quiet re-opening of a deferred decision.**
3. **What URL path?** `/status/` is the obvious one. Anything unguessable is security theatre —
   the ruling is "not linked", not "not findable".
4. **Does `diag-builds` belong in the download figures?** It is a rolling pre-release whose
   assets are replaced in place, so its counts are not comparable to a tagged release. Suggest
   listing it separately rather than folding it into totals.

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
| Numbers are wrong and a decision gets made on them | owner confirms accuracy against sources before anything links to it (criterion 10) |

## 9. Sequencing

1. **Epic A** — the dataset and its tests. No credential, no cross-repo anything. Merges and is
   useful on its own: it answers #2524 from the command line.
2. **Owner mints the PAT** (open question 1). Blocks only Epic B.
3. **Epic B** — the publish path. Needs A merged and the PAT.
4. **Epic C** — the page. Developable against a sample dataset in parallel with B; verifiable
   end to end once B is pushing.
5. **Owner confirms accuracy** against the underlying sources. Only then is linking it even a
   question, and that is a separate conversation per ruling 1.

Epics A and C touch different repositories and share only the dataset's schema, so they are
genuinely parallel once A's shape is agreed.
