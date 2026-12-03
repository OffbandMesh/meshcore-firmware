# Epic PLAN: supply-chain and secret guards

| | |
|---|---|
| Epic | [Firmware #2451](https://github.com/OffbandMesh/meshcore-firmware/issues/2451), Citadel `Crosswire-fpp`. Standalone Epic. |
| Serves | Anyone who has to reproduce this repository's tooling, and everyone whose PR rides the release workflows. |
| Status | In progress. All four tasks delivered on `epic/2451-supply-chain-guards`. |
| Owner | Strycher |
| Last updated | 2026-12-03 |
| Plan of record | `docs/initiatives/standalone/2451-supply-chain-guards/PLAN.md` in meshcore-firmware. |

## At a glance

- **What:** declare the Python packages the tooling already imports, let Dependabot watch them and the GitHub Actions, and stop the same action being referenced at three versions at once.
- **Why now:** the owner asked why Dependabot and secret scanning were off. They are on as of 2026-12-02. Three of the four settings requested took effect at repository level; the configuration they *need* in order to do anything — a dependency manifest and a Dependabot config — did not exist.
- **How:** four tasks, three of them code in this repository, one an investigation whose outcome is the owner's to decide.
- **Done when:** a new host can install the tooling from a file in the repository; Dependabot lists both ecosystems with no config error; `config-lint` fails a PR that undeclares a dependency or drifts an action version; and the two scanning settings that would not enable are either on or recorded with the level that owns them.

## 1. Diagnosis

Everything in this table was read from the repository or from the GitHub API on 2026-12-02/03, not recalled.

| Finding | Evidence inspected | Effect |
|---|---|---|
| Six third-party Python packages are imported and declared nowhere. | Every `import` / `from` in `scripts/**/*.py` resolved against `sys.stdlib_module_names` minus the 161 module names the repository itself provides: `PIL`, `paho`, `pytest`, `requests`, `serial`, `yaml`. | A new host cannot reproduce the tooling, and nothing can watch them for advisories. Task #2452. |
| The import name differs from the distribution name for four of the six. | `PIL`→Pillow, `paho`→paho-mqtt, `serial`→pyserial, `yaml`→PyYAML. | A manifest written from import names would be wrong, and a guard that assumed they match would report false violations. The mapping is explicit in `scripts/check_python_deps.py`. |
| CI installs two of them from inline `pip install` lines. | `ci.yml:239` installs PyYAML, `ci.yml:365` installs pillow, each inside a `run:` step. | Two places to keep in step, neither visible as a dependency. Task #2452 replaces them with an install from the manifest. |
| A manifest convention already exists and was followed. | `requirements-docs.txt`: four exactly-pinned direct dependencies for the manual build. | The new files match it — `requirements-tooling.txt` and `requirements-dev.txt`, exact pins, a comment saying what each is for. No new convention was invented. |
| Dependabot was enabled but has no configuration. | `GET /repos/.../vulnerability-alerts` and `.../automated-security-fixes` both 204 after being set; no `.github/dependabot.yml` in the tree. | Alerts work; **version updates do not run at all** without the config file. Task #2453. |
| Eight GitHub Actions are referenced at thirteen distinct version strings. | `uses:` lines across `.github/workflows/*.yml` and `.github/actions/**/action.yml`. `actions/upload-artifact` at **v4, v6 and v7 simultaneously**; `actions/checkout` at v5 and v6; `actions/download-artifact` at v7 and v8. | Task #2454, the P1 of this Epic. |
| Two workflows paired mismatched artifact majors. | `release.yml:73` uploaded with v6 and `:101` downloaded with v7; `build-safeboot-firmwares.yml:121`/`:133` the same. | Read from the actions' own release notes afterwards: **this was not broken.** The hard incompatibility is the v4 backend boundary; from v4 on, the two actions version independently against the same `@actions/artifact`, so v6/v7 interoperated. Pinning them as a pair matters for *feature* generation — upload v7 added `archive: false` and download v8 shipped the same day to handle unzipped downloads. Recorded because a first draft of this plan and of `docs/changes/2454-...` called it a latent release failure, which was an inference from the version numbers, not something read. |
| `actions/upload-artifact` sat on the release path at a version three majors behind another workflow's. | `ci.yml:669`/`:693` at v4, `release.yml:73` at v6, `firmware-builder.yml:61` at v7. | **This** is why #2454 is P1 rather than a tidy-up: three behaviours in one build line, and no way to say which one produced a given artifact. |
| Two of the four requested secret-scanning settings would not enable. | Two `PATCH /repos/{owner}/{repo}` attempts, the second made after `secret_scanning` was confirmed enabled to rule out ordering. `secret_scanning_non_provider_patterns` and `secret_scanning_validity_checks` still read `disabled` in the same response that accepted the request. | Task #2455. **Why that is, is not established** — the symptom does not prove the cause. |
| There was no triage backlog to be afraid of. | `GET /repos/.../secret-scanning/alerts` → 0. `GET /repos/.../dependabot/alerts?state=open` → 0. | A session had raised "historical hits to triage" as a reason to move slowly, having never queried either endpoint. There was nothing there. Recorded so it is not raised again. |

## 2. Tasks

| Task | What | Order |
|---|---|---|
| [#2452](https://github.com/OffbandMesh/meshcore-firmware/issues/2452) | `requirements-tooling.txt` + `requirements-dev.txt`, workflows install from them, `scripts/check_python_deps.py` + self-test in `config-lint`. | First — #2453 depends on it. |
| [#2453](https://github.com/OffbandMesh/meshcore-firmware/issues/2453) | `.github/dependabot.yml` for `github-actions` and `pip`. | After #2452: a `pip` entry pointing at a manifest that does not exist is a GitHub-side config error. |
| [#2454](https://github.com/OffbandMesh/meshcore-firmware/issues/2454) | One version per action, every remote reference pinned, `scripts/check_action_versions.py` + self-test in `config-lint`. | Independent of both. **P1** — live drift on the release path. |
| [#2455](https://github.com/OffbandMesh/meshcore-firmware/issues/2455) | Establish which level owns the two scanning settings; state the blast radius. | Independent. Finding only — applying anything org-wide is the owner's call. |

## 3. Decisions, with the reasoning

**Action versions: the highest major already green in this repository, not the newest upstream.**
Each action was unified onto the highest version some workflow here was already running:
checkout v6, upload-artifact v7, download-artifact v8, setup-python v6, cache v5,
github-script v8, stale v10, action-gh-release v3. Newer majors exist upstream for five of
the eight (checkout v7, upload-artifact v7 is current, setup-python v7, cache v6,
github-script v9, stale v11). Moving to a version this repository has never executed is a
different change with a different risk, and #2453 exists precisely so each of those arrives
as its own PR with its own full-matrix run behind it. Drift cleanup and version bumps are
not bundled.

Every chosen version has therefore already run on `ubuntu-latest` in this repository, which
also settles the Node.js 24 runner floor: upload-artifact v6 and download-artifact v7 moved
to `node24` and require Actions Runner 2.327.1 or newer. All runners here are
GitHub-hosted, so the floor is met and there are no self-hosted runners to update.

**One default does change, and it is an improvement rather than a risk.**
`download-artifact` v8 changed `digest-mismatch` from `warn` to `error`, so a download whose
hash does not match the server's now fails the job. Two of the three download steps are on
release paths, so a corrupted artifact stops a release instead of silently shipping — the
project's own "a visible error over silent data loss" rule, applied by GitHub rather than by
us. It is recorded in `docs/changes/2454-one-version-per-action.yml` so the first release
that fails this way is not treated as a new mystery.

**The dev/runtime split is real, so it is honoured.** `pytest` is imported only by test
scripts; the other five are imported by tooling an operator runs (`pio-flash.py`,
`ota-push.py`, `check_user_docs.py`, the GPS and serial probes). `requirements-dev.txt`
includes `-r requirements-tooling.txt` so one install still gets everything.

**`paho-mqtt` is pinned at 1.6.x deliberately.** `scripts/ota-push.py` uses the pre-2.0
callback signatures; paho-mqtt 2.0 requires `CallbackAPIVersion` and breaks them. The pin is
not laziness about being current — it is the version the code is written against, and
Dependabot raising 2.x will correctly surface as a PR that has to change the script.

**PlatformIO is out of the manifest, not forgotten.** It is installed by CI as a build tool,
not imported, it is already pinned to one exact version everywhere, and
`scripts/check_pio_pinned.py` already asserts that CI and `README.md` agree on which. Adding
it to a `pip` manifest would put the pin in two places.

**Dependabot has no PlatformIO ecosystem.** The firmware `lib_deps` and the vendored
`file://arch/...` libraries are therefore permanently outside Dependabot's reach. This is
stated in `.github/dependabot.yml` itself so it is not re-proposed as a gap.

**CodeQL is deliberately not in this Epic.** It is a different kind of guard with a real
cost — a new required-ish check, C++ build instrumentation across a matrix this repository
already pays minutes for, and findings that need triage by someone who can judge firmware
C++. It is worth a decision of its own, not a line item inside a dependency-manifest Epic.

## 4. Acceptance

- [ ] `requirements-tooling.txt` and `requirements-dev.txt` list exactly the third-party packages in use — no more, no fewer.
- [ ] No workflow installs a Python package from an inline `pip install` line any more (PlatformIO excepted, which `check_pio_pinned.py` owns).
- [ ] `scripts/check_python_deps.py` and `scripts/check_action_versions.py` each have a self-test, each **shown failing on a seeded violation with the count recorded on the issue**, and both are wired into `config-lint`.
- [ ] `.github/dependabot.yml` validates — GitHub lists both ecosystems with no config error, evidenced by an API read-back or screenshot on #2453.
- [ ] `ci-green` passes the full curated matrix.
- [ ] The owning level for the two scanning settings is established from documentation or an API read, not inferred, and recorded in `CLAUDE.md` so the next session does not re-attempt the same two PATCHes.
- [ ] A docs-impact decision file exists for each task that changes tracked files.

## 5. Out of scope

- Enabling anything org-wide on `OffbandMesh`. #2455 brings the finding and the blast radius; the change is the owner's.
- CodeQL, SBOM generation, artifact attestation, and pinning actions to commit SHAs rather than tags. Each is defensible and none belongs in this Epic.
- Any firmware behaviour. Nothing in this Epic touches `src/`, `examples/` or `variants/`.
