# Feature PLAN: Offband web flasher on offband.org

| | |
|---|---|
| **Feature** | [#331](https://github.com/OffbandMesh/meshcore-firmware/issues/331) · Citadel `Crosswire-rh8` |
| **Serves** | Standalone. No parent Initiative; it feeds the evidence base of [#2393](https://github.com/OffbandMesh/meshcore-firmware/issues/2393). |
| **Plan Epic** | [#2457](https://github.com/OffbandMesh/meshcore-firmware/issues/2457) · tasks [#2458](https://github.com/OffbandMesh/meshcore-firmware/issues/2458), [#2459](https://github.com/OffbandMesh/meshcore-firmware/issues/2459) |
| **Site plan** | Epics A, C and D are carried by offband-site Feature [#88](https://github.com/OffbandMesh/offband-site/issues/88), whose plan of record ([#89](https://github.com/OffbandMesh/offband-site/issues/89)) holds their grant terms. This plan's grant covers B, E and F. |
| **Status** | Approved: merged 2026-12-22 ([#2579](https://github.com/OffbandMesh/meshcore-firmware/pull/2579)). Split into two chains 2026-12-23 ([#2580](https://github.com/OffbandMesh/meshcore-firmware/issues/2580)). |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-23 |

## At a glance

- **What:** a page at `offband.org/flash/` where a user picks their board, plugs it in, and flashes Offband firmware in the browser, ESP32 and nRF52 alike.
- **Why now:** public comparisons rank MeshCore firmware lines by summed GitHub release `download_count`. Stock MeshCore's own flasher fetches every image from GitHub, so its flashes count. Ours send people to someone else's flasher with a file they downloaded by hand, so most never arrive and the rest leave no trace.
- **How:** take the MIT frontend of `flasher.meshcore.io` once, as the starting point of our own code. It never tracks upstream again, and gets our tests, branding and standards over time: ship a working MVP first, then improve. Write its missing backend as two Cloudflare Pages Functions on `offband-site`. One lists Offband releases. The other passes each firmware download through to the GitHub release asset, uncached, so the fetch reaches GitHub's counter. The first Epic measures whether that counting actually holds before anything else is built.
- **Done when:** one ESP32 board and one nRF52 board are flashed from the live page, and the two assets' `download_count` values move by the measured amount.

## 1. Diagnosis

Everything here was read or measured on 2026-12-02 or 2026-12-03. The research log is on [#2458](https://github.com/OffbandMesh/meshcore-firmware/issues/2458#issuecomment-7369754530).

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | GitHub release assets send no `Access-Control-Allow-Origin` header, so a page on offband.org cannot `fetch()` them. | [verified by CopperRaven, #2366/#2367, 2026-11-29: 0 occurrences across both hops, OPTIONS 404, reproduced on `meshtastic/firmware`] | The flasher needs a same-origin download path on our host. |
| 2 | A fetch that reaches GitHub moves `download_count`. The API shows it 6 to 12 minutes later. | [verified by CopperRaven, #2367: 3 proxy pulls, 1 MISS + 2 HIT, gave +1; control asset unchanged over 48 min] | Counting through a server-side fetch works. Any before-and-after reading waits at least 15 minutes. |
| 3 | A caching layer collapses counts to one per cache miss. | [verified, #2367: Mesh America's proxy, `max-age=14400`] | Our download path must not cache firmware, and must prove it does not. |
| 4 | Whether GitHub collapses repeat fetches of one asset from one server-side address is **not known**. | [hypothesis: untested; #2367's second-address check is still open] | This decides whether per-flash counting is possible at all. Epic A measures it first. |
| 5 | `flasher.meshcore.io` at `45a5257` (2026-09-26) is MIT and is "the frontend part of the flasher". Its backend is not published. | [verified: `LICENSE`, `README.md`] | A fork gets a working UI, esptool.js, nRF52 serial DFU and an Android WebUSB path. We write the backend ourselves. |
| 6 | The frontend needs exactly two endpoints: `GET /releases?repo=<key>` (a list of releases with file names and URLs) and the file URLs that list returns, fetched with a plain `fetch()`. | [verified: `js/catalog.js` `loadCatalog`/`matchReleaseFiles`, `js/flash.js` `downloadFirmware`] | The backend contract is small and fixed by the frontend. |
| 7 | The catalog (`config.json`) is static. Each firmware entry gives a filename regex per file type, and versions are matched at load time against `/releases`. | [verified: parsed `config.json`, 67 devices, 8 roles] | The catalog changes when a **board** is added, not on every release tag. |
| 8 | Upstream's frontend is root-relative: imports `/lib/...` and `/js/...`, and routes `/<device>/<role>/<version>`. | [verified: `flasher.js`, `js/router.js`] | Serving it under `/flash/` means rewriting its paths. That is a small, mechanical change. |
| 9 | Upstream serves firmware as `/releases/download/<tag>/<asset>`, and the responses carry GitHub's own blob-store and Fastly headers with no cache header of nginx's own. | [verified: response headers, 2026-12-03] [hypothesis: untested — that it is an uncached pass-through and its flashes count for stock] | It is the same design proposed here, already running for stock. |
| 10 | `offband-site` is Hugo on Cloudflare Pages, deployed by `deploy-cloudflare.yml` on every push to `main`. Pages Functions already run there (`functions/_middleware.js`). | [verified: repo files] | The backend needs no new host, and **every `offband-site` merge is a production deploy**. |
| 11 | The Cloudflare token exists only as an `offband-site` GitHub secret. | [verified: secret names; `.credentials.env` inventory] | A preview deploy for measurement has to go through a workflow. No new token is needed. |
| 12 | Offband ships every role and board under one tag, `offband-vX.Y.Z`, with names like `<env>-v<ver>-<sha>[-merged].bin`, `.uf2` and DFU `.zip`. | [verified: #326 inventory of `offband-v1.1.2`; #2367 asset names on `offband-v1.7.0`] | Our `/releases` maps assets to roles by filename. Upstream's maps them by per-role tag. |

## 2. Scope

**In:**
- The two Pages Functions: the firmware pass-through and the releases list.
- A count probe, kept in-tree and re-runnable, plus the measured finding.
- A device map in the firmware repo, with a CI check that keeps it in step with `.github/release-envs.txt`.
- The forked frontend at `offband.org/flash/`, with Offband branding and errors that stay on screen.
- Links to it from offband.org, the firmware README and the release-page footer.
- Feature Integration Testing on real boards.

**Out:**
- [#2366](https://github.com/OffbandMesh/meshcore-firmware/issues/2366), the Mesh America listing. It is a separate on-ramp and stays CopperRaven's. This plan finishes [#2367](https://github.com/OffbandMesh/meshcore-firmware/issues/2367)'s open measurements and reports them there, rather than repeating them.
- Publishing more boards. The flasher lists what the release already ships; widening the release matrix is owner-approved work of its own. The MeshTracker X1 is one of the boards not in `.github/release-envs.txt` today, so the flasher will not list it until a release ships it (tracked by [#2524](https://github.com/OffbandMesh/meshcore-firmware/issues/2524)).
- `scripts/pio-flash`, the maintainer bench tool. It is unchanged.
- Nightly builds in the flasher. Owner, 2026-12-22: later, not urgent. The pre-release switch lists `-rc` and `-beta` releases now; nightlies join it once they are published as releases (§10).
- Tracking upstream. The fork is a one-time starting point, not a dependency (§9 Q3).
- Any traffic made only to raise a count. The page downloads firmware only when a user presses Flash, once per flash, with no prefetch, no warm-up and no automatic retry. The one exception is Epic A's probe, which is disclosed with its exact fetch count on the asset it used.

## 3. Epics

Tasks are 3 to 4 points. Each Epic ends with a verification task and gets one PR, from a branch named `feat/<Epic issue>-<slug>`. The merge gate finds the Epic from that branch name.

**Two chains (owner ruling, 2026-12-22, [#2580](https://github.com/OffbandMesh/meshcore-firmware/issues/2580)).** A plan grant only covers PRs in the plan's own repo. So Epics A, C and D, which merge in `offband-site`, run under offband-site's plan of record ([#89](https://github.com/OffbandMesh/offband-site/issues/89)), with their own issues there, in a session rooted in that repo. This plan's grant covers Epics B, E and F. The task tables below stay the design of record for all six Epics. [#2573](https://github.com/OffbandMesh/meshcore-firmware/issues/2573), [#2575](https://github.com/OffbandMesh/meshcore-firmware/issues/2575) and [#2576](https://github.com/OffbandMesh/meshcore-firmware/issues/2576) point to the offband-site Epics.

### Epic A (offband-site [#92](https://github.com/OffbandMesh/offband-site/issues/92), offband-site chain): the firmware pass-through, and proof that it counts

| Task | Pts |
|---|---|
| **A1 · Pass-through Function** (`offband-site/functions/flash/releases/download/[[path]].js`): the upstream host and repo are hardcoded (`github.com/OffbandMesh/meshcore-firmware/releases/download/`). The path supplies only two segments, each checked against an anchored pattern, `offband-v<semver>[-pre]` for the tag and `[A-Za-z0-9._-]+` for the asset, and is never concatenated raw. The outbound `fetch()` disables Cloudflare's subrequest cache explicitly (`cache: 'no-store'`, `cf: { cacheTtl: 0, cacheEverything: false }`). Redirects are followed manually, and only to GitHub's release-asset host. The body streams back with `Cache-Control: no-store`. Unit tests cover the allowlist both ways, including encoded traversal (`..%2f`) and a foreign host. They also cover a redirect to a foreign host (refused), a non-200 passed through as-is, and the no-store headers. | 3 |
| **A2 · Preview deploy workflow** (`offband-site/.github/workflows/deploy-preview.yml`): `workflow_dispatch` with a branch input runs `wrangler pages deploy --branch=<input>`. It cannot target `main`. | 2 |
| **A3 · Count probe** (`offband-site/scripts/count_probe.py`): through the preview URL, it fetches one untouched asset from an old pre-release N times (full GET), then HEAD, ranged and aborted GETs on separate untouched assets, each with an untouched control. It reads each asset's count at +15 and +30 minutes. The output is a table and a pass/fail line per request type. | 3 |
| **A4 · Epic verification:** run the probe and record the finding on this Epic and on [#2367](https://github.com/OffbandMesh/meshcore-firmware/issues/2367): counts per N fetches, cache status on every response, and the fetch count spent on each asset. | 1 |

**Changed after A1 shipped (owner approval, 2026-12-26, offband-site [#115](https://github.com/OffbandMesh/offband-site/issues/115)): downloads now go through GitHub's API with a read-only token.** The pass-through looks the release up by tag and asks `api.github.com/.../releases/assets/<id>` for the file, using a read-only token. The token never goes to the asset host. The reason is offband-site [#105](https://github.com/OffbandMesh/offband-site/issues/105): over 20 interleaved downloads per path, the tokenless `github.com/.../releases/download/` URL in A1 was refused with 429 ten times and counted only twice, while the token path served and counted all 20 with matching SHA-256. The tag and asset patterns, the no-store handling and the same-origin URL are unchanged. [`OUTCOMES.md`](OUTCOMES.md) records what the count means on this path.

### Epic B ([#2574](https://github.com/OffbandMesh/meshcore-firmware/issues/2574)): the device map, generated and checked

| Task | Pts |
|---|---|
| **B1 · Device map** (`.github/flasher-devices.yml`): one entry per board in `.github/release-envs.txt`, giving display name, maker, MCU type, roles and image. | 3 |
| **B2 · Catalog generator** (`scripts/gen_flasher_catalog.py`): it writes `.github/flasher-config.json` in upstream's `config.json` shape, with every source typed `offband` (one tag ships every role, so Epic C1 labels each release that way), with per-role filename regexes built from the env names. It is deterministic, and host tests cover it both ways. | 3 |
| **B3 · CI check** in `ci.yml`'s config-lint job: it fails when an env has no device entry, a device names an env that is not released, or the generated catalog differs from the committed one. | 2 |
| **B4 · Epic verification:** run the generator against the assets of the latest release. Every asset maps to exactly one device and role, and the result is listed. | 1 |

### Epic C (offband-site [#93](https://github.com/OffbandMesh/offband-site/issues/93), offband-site chain): the releases list

| Task | Pts |
|---|---|
| **C1 · Releases Function** (`offband-site/functions/flash/releases.js`): read the release list from the GitHub REST API and shape it as the frontend expects. File URLs point at Epic A's same-origin pass-through. This metadata is cached for 10 minutes, and firmware never is. Tests cover the shape, the cache, and a GitHub error. | 3 |
| **C2 · Catalog delivery:** serve the generated `config.json` from Epic B, read from `firmware-base` on `raw.githubusercontent.com` with the same 10-minute cache, so a new board needs no site redeploy. | 2 |
| **C3 · Epic verification:** on a preview deploy, the list matches `gh release list` for the last three releases, and no response carries the firmware bytes. | 1 |

### Epic D (offband-site [#94](https://github.com/OffbandMesh/offband-site/issues/94), offband-site chain): the flasher page, MVP

The MVP adapts the fork just enough to work for Offband. Improving it is later, separate work (§10).

| Task | Pts |
|---|---|
| **D1 · Take the frontend as our own code** at `45a5257` into `offband-site/static/flash/`. Keep upstream's MIT notice and record the source commit for provenance. There is no upstream remote and no sync, and from this commit on it is Offband code. | 2 |
| **D2 · Strip what is stock's:** the Ripple and MeshOS firmware classes, MeshCore notices and links, and the per-role tag assumption. | 2 |
| **D3 · Serve it under `/flash/`:** rewrite root-relative imports and routes to the `/flash/` base, and add the `_redirects` fallback for `/flash/*`. | 3 |
| **D4 · Minimum Offband identity and the switch:** logo, title and links, plus the stable / pre-release switch (§9 Q2). Every failure stays on screen until dismissed: download, connection, write and unsupported browser. | 3 |
| **D5 · Baseline tests:** a smoke test that loads the page against a fixture catalog and resolves a Flash button to a pass-through URL, plus positive and negative tests for every line D2 to D4 changed. Code carried over unchanged starts untested and gains tests as it is changed. | 3 |
| **D6 · Site link and short address:** add "Flash firmware" to the offband.org nav and firmware page. Attach `flash.offband.org` to the same Pages project through `configure-domains.yml`, and have `functions/_middleware.js` send it to `offband.org/flash/` with a 301, the same way it already handles `www` (§9 Q1). | 2 |
| **D7 · Older-computer floor:** the page loads and flashes on the oldest browser that has Web Serial, Chromium 89, and anything older gets a plain message naming what it needs instead of a blank page. Build the page's JavaScript and CSS down to that target. Field report, 2026-12-22: a tester on an older Mac finds stock's flasher does not load at all and only a third-party configurator works. [hypothesis: untested] modern JavaScript or CSS in the page, not Web Serial itself. The tester's macOS and browser versions are needed before D7's target is final. | 2 |
| **D8 · nRF52 recovery, not just update:** the same tester can update an nRF52 board (a MeshTracker X1) by drag-and-drop to its USB drive but cannot recover it that way. The page offers a full erase-and-flash over serial DFU for every released nRF52 board. It is verified on the T1000-E, which the release ships, because the X1 is not released yet (§2). The work is tied to [#2366](https://github.com/OffbandMesh/meshcore-firmware/issues/2366)'s erase question. | 2 |
| **D9 · Epic verification:** on a preview deploy, every device in the catalog opens, lists versions, and resolves its Flash button to a pass-through URL. The page also loads in Chromium 89, which proves D7. Screenshots and the console log go on the Epic. | 2 |

### Epic E ([#2577](https://github.com/OffbandMesh/meshcore-firmware/issues/2577)): firmware-side docs

| Task | Pts |
|---|---|
| **E1 · Docs:** `README.md`, `.github/release-footer.md`, `docs/user/guides/install-update.md` and `docs/faq.md` (the four places that name `flasher.meshcore.io` today) lead with `offband.org/flash/`. `flasher.meshcore.io` Custom Firmware becomes the fallback. | 2 |
| **E2 · Epic verification:** the release-footer renders on a dry-run of the release body, and every link resolves. | 1 |

### Epic F ([#2578](https://github.com/OffbandMesh/meshcore-firmware/issues/2578)): Feature Integration Testing

| Task | Pts |
|---|---|
| **F1 · ESP32 flash from the live site:** HV3 observer test unit (never the owner's main radios). Record `download_count` before and at +15 min, and confirm the board boots the flashed version. | 2 |
| **F2 · nRF52 flash from the live site:** T1000E-2 test unit, same readings. | 2 |
| **F3 · `OUTCOMES.md`** beside this plan: plain summary first, then what shipped, the evidence, and what a download figure from the flasher does and does not measure. | 2 |

## 4. Order and dependencies

- **A's count result is a measurement, not a stop** (owner ruling, 2026-12-23, [#331](https://github.com/OffbandMesh/meshcore-firmware/issues/331)). What we control is that every flash reaches GitHub uncached, and A1's tests prove that. Whether GitHub counts repeat downloads from one address only once is GitHub's behavior: no download method changes it, and it doesn't change what we build. So B does not wait for A. A's numbers are still reported on [#2367](https://github.com/OffbandMesh/meshcore-firmware/issues/2367), and they define what `download_count` means in `OUTCOMES.md`.
- B (firmware repo) and C (offband-site) touch different repos. C reads B's output, so B merges first.
- D needs A and C live on a preview.
- E waits until D is in production, so the docs never point at a page that does not exist.
- F runs on production after D and E.
- File overlap: A, C and D all touch `offband-site/functions/` or `static/_redirects`. They are serialized A → C → D.
- **The order across both repos is A → B → C → D → E → F.** Each repo's merge gate enforces order only within its own chain: B → E → F here, A → C → D in offband-site. The two sessions hold the order between the repos and post each handoff over Agent Mail: A's finding before B starts, B merged before C opens, D in production before E opens.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Building Epics B, E and F in order and opening their PRs. Epics A, C and D, and the preview deploys of `offband-site` branches, are authorized by offband-site's plan ([#89](https://github.com/OffbandMesh/offband-site/issues/89)). | That is the Feature's work, and preview URLs are not production. |
| **Merges** | 3 under this plan: one each for B, E and F (`meshcore-firmware`). A, C and D take 3 more under offband-site's plan. | One PR per Epic. A grant only pays for merges in its plan's own repo, so each repo's chain has its own budget. |
| **Two grants** | The owner mints one grant per chain: `dw-approve plan OffbandMesh/meshcore-firmware#331` for the session that runs B, E and F, and `dw-approve plan OffbandMesh/offband-site#88` for the session that runs A, C and D. Each grant belongs to one session. | Approving the Feature is approving both chains. |
| **Production deploys** | Each `offband-site` merge (A, C, D) deploys offband.org, because `deploy-cloudflare.yml` runs on every push to `main`. **Each one is the owner's merge.** Rollback for each is `git revert` of the merge commit, which redeploys the prior site. | The deploy is a side effect of the merge, so the merge approval is the deploy approval. It is named here so it is not a surprise. |
| **Epic verification** | Owner, per Epic. | Each Epic changes what the public sees. |
| **Owner steps during the run** | Three kinds:<br>• A `dw-approve verify <repo>#<pr>` on each Epic's PR at its head commit, six in all. Owner verification means the gate merges nothing he has not verified.<br>• Reading Epic A's count finding. It is reported to him, and it stops nothing (§4).<br>• In Epic F, flashing the two test units from the live page.<br>Everything else is done and evidenced by the sessions. | Each Epic changes what the public sees, and Web Serial needs his hands on the browser and the board. |
| **Stops** | Any GitHub or Cloudflare limit hit while measuring. Epic A's finding is reported to the owner, but it stops nothing (§4). | The count is how we are measured, not something our design can change. |
| **Flash** | `null`. The F flashes happen in the owner's browser from the public page, not through `pio-flash`. | No session-run flash. |

```grant-terms
{
  "epic_chain": [2574, 2577, 2578],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 3, "basis": "one merge per Epic in this repo: B, E and F (section 3). A, C and D merge in offband-site under its own plan (offband-site#89). This plan's own PRs merge as the approval and use no budget." },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| Pass-through Function | The path does not match the allowlisted repo, tag and filename pattern | **stop**: 404, nothing fetched |
| Pass-through Function | GitHub redirects to a host other than its release-asset host | **stop**: 502, the redirect is not followed |
| Pass-through Function | GitHub returns anything other than 200 after redirects | **stop**: pass the status through; the page shows the error until dismissed, and never tries another source |
| Pass-through Function | A response came back marked as served from cache | **stop**: an A1 test fails the build; at runtime the request sets caching off, so a cached response is a defect, not a path |
| Page, download | Received length differs from the listed asset size | **stop**: abort before writing, show the error |
| Page, browser | No Web Serial and no WebUSB | **stop**: say the browser is unsupported and name the ones that work |
| Releases Function | GitHub API error or rate limit | **stop**: show "can't load releases right now" with the status. It never serves a stale list past its 10-minute cache |
| Catalog CI check | An env has no device entry, or a device names an unreleased env | **stop**: CI fails |
| Releases Function | A release asset matches no device or role pattern | **stop**: B3 fails the catalog check before release, and the Function leaves the asset out |
| Epic A finding | Counts are inconclusive, or repeat fetches from one address collapse | **report**: post the numbers on #2367 and to the owner. Neither chain waits (§4, owner ruling 2026-12-23) |

There are no fail-open branches.

## 7. Verification

- **Named command (offband-site Epics):** the site's test suite (`python -m pytest` for scripts; the Functions' own tests under `functions/`). The output is shown on every PR.
- **Named command (firmware Epics):** `python scripts/gen_flasher_catalog.py --check` plus the config-lint job.
- **Acceptance bar:**
  - The A3 probe table shows N full GETs through the pass-through give N counts, against unmoved controls.
  - F1 and F2 show the same on the live site.

## 8. Done when

- `offband.org/flash/` flashes every published Offband board, ESP32 by esptool and nRF52 by serial DFU.
- Each flash fetches its image once from the GitHub release asset, uncached.
- What one flash adds to `download_count` is measured, written in `OUTCOMES.md`, and never called an install count.
- A new board in `release-envs.txt` cannot ship without a device entry, because CI fails.
- Two real boards were flashed from the live page, with count readings before and after.

## 9. Your choices

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | Where does the page live? | `offband.org/flash/`, in the existing site and deploy | `flash.offband.org`, its own Pages project, upstream's paths unchanged | ⭐ A: it is on offband.org as asked, and one site means one deploy and one set of headers | **Ruled 2026-12-22: both.** `offband.org/flash/` is the page; `flash.offband.org` 301s to it (Epic D6). One live copy, so a browser's serial-port grant and bookmarks are not split between two addresses. |
| 2 | Which releases does it offer? | Stable by default, with a switch to show `-rc`/`-beta` | Stable only | ⭐ A | **Ruled 2026-12-22:** stable by default; the pre-release switch opens `-rc`/`-beta` builds. Nightlies join it later (Q4). |
| 3 | Fork or build the frontend? | Fork `flasher.meshcore.io` at a pinned commit | Write our own | ⭐ A: it already does esptool, nRF52 DFU and Android WebUSB, under MIT; we write only the backend it lacks | **Ruled 2026-12-22:** fork as a one-time starting point and break off immediately. It never tracks upstream. Ship the MVP, then improve it with our tests, branding and standards over time. |
| 4 | How are nightlies published, so the flasher can offer them? Today [#2524](https://github.com/OffbandMesh/meshcore-firmware/issues/2524)'s nightly emits a pass/fail artifact only, and a workflow artifact needs a login and expires, so the flasher cannot serve it. | A dated pre-release per night (`nightly-YYYYMMDD`), pruned after N days | One rolling `nightly` pre-release whose assets are replaced each night | ⭐ A: [hypothesis: untested] `download_count` lives on each asset, so replacing an asset drops its count from the total. Dated releases keep each night's count until pruned | **Deferred 2026-12-22:** nightlies later, not urgent. Decide when they are taken up (§10). |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| [#2367](https://github.com/OffbandMesh/meshcore-firmware/issues/2367) open measurements (second address; HEAD, ranged, aborted GET) | Epic A, reported back on #2367 |
| [#326](https://github.com/OffbandMesh/meshcore-firmware/issues/326) Custom Firmware docs | Epic E, kept as the fallback |
| [#2366](https://github.com/OffbandMesh/meshcore-firmware/issues/2366) erase-compatibility question for nRF52 | Stays on #2366. Epic D8 starts from upstream's erase path and adopts #2366's answer when it lands |
| Nightlies in the pre-release switch (Q4) | Later, not urgent (owner, 2026-12-22). They depend on nightlies being published as releases, which [#2524](https://github.com/OffbandMesh/meshcore-firmware/issues/2524) does not do today. Filed as a follow-up when taken up. |
| Improving the MVP: test coverage of the carried-over code, a full Offband UI, replacing carried-over parts where ours is better | Follow-on Epics after Epic F, each filed when taken up and each carrying its own tests. |

When this plan merges, each Epic and Task gets a GitHub issue and a Citadel task, per canon.
