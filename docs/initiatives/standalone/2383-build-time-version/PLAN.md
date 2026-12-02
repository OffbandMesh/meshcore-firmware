# Plan of record — Epic #2383: compose the reported version at build time

**Issue:** [OffbandMesh/meshcore-firmware#2383](https://github.com/OffbandMesh/meshcore-firmware/issues/2383)
**Branch:** `epic/2383-build-time-version`
**Supersedes:** [#1311](https://github.com/OffbandMesh/meshcore-firmware/issues/1311)
**Owner directive:** 2026-12-01 — `FIRMWARE_VERSION` is a macro and should hold
`1.7.1-1.17.0` as-is, rather than being fed through a chain of functions that
returns a correct version only sometimes.

---

## The defect, stated once

Three things held a version, and only one of them was right:

1. **`FIRMWARE_VERSION`** — a build-time macro. `build.sh:159` composed it as
   `<MeshCore base>-<commit hash>`, e.g. `v1.17.0-ca8bbf4`. MeshCore-first.
2. **`OFFBAND_VERSION` / `OFFBAND_GIT_SHA`** — separate build-time macros, from
   `git describe --tags --match 'offband-v*'`.
3. **`offbandVersionString()`** — a **runtime** function that pulled (1) apart —
   strip the `v`, cut at the first `-`, discard the hash — and re-joined it with
   (2) to produce the Offband-first `1.7.1-1.17.0` the owner ruled for in #1391.

So `build.sh` glued two values together from halves it held at build time, and
the device took them apart again on a microcontroller, into a 20-byte
function-static buffer documented as not re-entrant.

**The cost was never the cycles.** The correct string existed only where
somebody remembered to call the function, and four live surfaces did not:

| Surface | Reported |
|---|---|
| Observer MQTT → CoreScope, `examples/companion_radio/main.cpp:717-718` | `v1.17.0-ca8bbf4` |
| Repeater HA telemetry, `examples/simple_repeater/main.cpp:254` | `v1.17.0-ca8bbf4` |
| Repeater MQTT pool → CoreScope, `examples/simple_repeater/main.cpp:268` | `v1.17.0-ca8bbf4` |
| Repeater `REQ_TYPE_GET_OWNER_INFO`, over the air, `examples/simple_repeater/MyMesh.cpp:376` | `v1.17.0-ca8bbf4` |

The static buffer is why the observer could not simply be wrapped: it caches
version strings as **borrowed pointers for process lifetime**, so the next
serial `version` command would overwrite them. #1311 recorded the CoreScope half
on 2026-09-30 with production-DB evidence (205 observers, `Offband-RCC6` and
`Offband-HV4-LAB-1` both reporting `v1.17.0`) and sat at P2 in backlog.

## The design

Compose once, at build time, in the one place that already holds both halves.
Give the few consumers that genuinely want MeshCore's number alone a macro that
says so.

```
MESHCORE_VERSION  "v1.17.0"        the base alone
FIRMWARE_VERSION  "1.7.1-1.17.0"   <ob core>-<mc core>[-<build tag>]
```

### Where, and why there

`scripts/inject_offband_version.py`, **not** `build.sh`.

`pio run -e <env>` is this project's documented build command. It runs the
injection script (a `pre:` extra_script on every platform section) and does not
run `build.sh`. Composing in `build.sh` would mean a release image and a
developer's local image reported differently — the same "correct only sometimes"
problem, relocated. Two definitions of one macro would also collide, so
`build.sh` stops defining it.

The script already writes a force-included generated header
(`$BUILD_DIR/offband_version.h`, the #334 fix for `|` in a `-D` value), so the
two new macros go there with the rest of the identity. Being force-included, they
land ahead of the role headers' `#ifndef` guards.

### Pure core, bound separately

- `scripts/offband_version.py` — pure, importable, no git, no PlatformIO.
  `meshcore_version()`, `offband_core()`, `compose()`.
- `scripts/inject_offband_version.py` — reads the role header through
  `$PROJECT_DIR`, reads `OFFBAND_BUILD_TAG` out of `CPPDEFINES`, calls
  `compose()`, emits the macros.
- `scripts/test_offband_version.py` — tests the core, then guards the tree.

`compose()` raises on anything unusable, which **fails the build**. A version
that is wrong, or truncated into something that reads right, is invisible.

### The hole this opened, and closing it

Making the macro load-bearing created a defect that did not matter before.

The generated header is force-included with `-include`. **SCons cannot see that.**
It derives implicit dependencies by scanning `#include` lines in source files, and
the flag's own text — `-include <path>` — never changes, so the compile action's
signature never changes either. A change to the header's *contents* therefore
recompiled nothing.

While the header held only the SHA, branch and date, that was a nuisance: a
rebuild right after a commit kept the old SHA until `pio run -t clean`. It is
tracked as [#46](https://github.com/OffbandMesh/meshcore-firmware/issues/46), and
SilverWaterfall (session 35e6cb28) reproduced it on a bench image on 2026-12-02
while this Epic was in flight. Once the header holds `FIRMWARE_VERSION`, the same
mechanism ships an image **reporting the previous release's version** — the exact
"correct only sometimes" failure this Epic exists to delete.

So the reported identity goes into the compile signature: a define whose value is
a digest of the composed version, the MeshCore base and the #222 build tag.
Those change only when the tag or the base does, so a routine commit-to-commit
rebuild stays incremental. The SHA, branch and build date are **deliberately
excluded** — they move on every commit, and including them would make every
rebuild a full one. Their staleness is the original #46 case and stays there; it
no longer makes the *version* wrong, because the version no longer embeds the SHA.

**Proven the way it was found,** not by reading SCons:

| Step | Result |
|---|---|
| Baseline build | image contains `1.7.1-1.17.0` |
| Move the reported version with a **local-only tag** (no source change, no flag change), rebuild **without** a clean | image contains `9.9.9-1.17.0` |
| Same move, signature define **removed** | build log printed `9.9.9-1.17.0`; **image still contained `1.7.1-1.17.0`** |

That last row is the finding worth keeping: without the digest, the build output
lies about what it produced. The local tag was never pushed.

### The other way a device could ship the fallback

An env that does not run the injection script compiles, links and ships an image
reporting `host-v1.17.0`. Nothing fails. With ~679 envs across ~114 variant
files, and a new board added by copying a neighbouring section, that is a
one-line omission with no symptom.

Checked rather than assumed: **667 of 667 device envs run it.** The only 12 that
do not are the `native*` host-test envs, where the fallback is the intended
behavior. `scripts/check_version_injection.py` now asserts that in `config-lint`,
resolving the config through PlatformIO itself (the `extra_scripts` line is
almost always inherited from a shared base section, so reading the variant files
directly would report nearly every env as missing). It is the same argument as
the #199 NimBLE rule: assert the invariant across every env rather than hope the
curated build matrix happens to cover the one that broke.

### Invariants carried forward

| Invariant | Where it came from |
|---|---|
| Offband first | owner's ruling, #1391 |
| Tagless → SHA-first, never a bare MeshCore number | #1391 / #52 acceptance |
| `OFFBAND_BUILD_TAG` reaches the reported version | #222 |
| Fits the 20-byte companion device-info field | `StrHelper::strzcpy(…, 20)`, #154 |
| A pre-release tag reports its base version | #1391 behavior, kept |

## Consumer map

This is the part worth keeping. Each surface is listed by **what it means**, not
by what it happened to have.

### Reports the firmware → `FIRMWARE_VERSION`

| Site | Note |
|---|---|
| `src/helpers/CommonCLI.cpp` `version` and `ver` | wrapper removed; `getFirmwareVer()` already returns the macro |
| `examples/*/MyMesh.h` `getFirmwareVer()` | unchanged source, new value |
| `examples/companion_radio/MyMesh.cpp` device-info field | `offbandClientVersion()` deleted |
| `examples/companion_radio/main.cpp` observer MQTT | **fixed** — raw macro, now correct |
| `examples/simple_repeater/main.cpp` HA telemetry, MQTT pool | **fixed** |
| `examples/simple_repeater/MyMesh.cpp` owner-info reply | **fixed** |

### Means MeshCore's number → `MESHCORE_VERSION`

| Site | Why |
|---|---|
| `ui-new`, `ui-orig`, `ui-tiny` `SplashInfo.meshcore_ver` | renders as `on MeshCore <v>` — the MIT attribution |
| `ui-gui` `bootVersionLine(…)` first argument | the parameter is named `meshcore` |
| `ui-gui` `d->meshcore` | the field is named `meshcore`, shown beside `d->offband` |
| `simple_repeater` / `simple_room_server` / `simple_sensor` `ui_task.begin(…)` | feeds `_mc_version` → the same attribution line |

The three role `UITask::begin()` parameters were named `firmware_version` while
feeding `_mc_version`. Renamed to `meshcore_version`: a wrongly named parameter
is how this class of bug propagates.

### Retired

- `src/helpers/OffbandVersion.h` — `offbandVersionString()`,
  `offbandVersionStringFrom()`, and the shared static buffer.
- `test/test_offband_version/` — its coverage moves to
  `scripts/test_offband_version.py`, which tests the same rules where they now
  execute.

### Deliberately unchanged

`offbandShortVersion()` and `shortVersionInto()` (`src/helpers/ui/OffbandSplash`)
derive the **compact** Offband form (`v1.5.0-rc1+3*`) from `OFFBAND_VERSION` for
the splash and the GUI's `offband` field. That is a different string for a
different purpose — a display form with commits-since and a dirty marker — and
it is already correct.

## Verification

| Check | Result |
|---|---|
| `scripts/test_offband_version.py` | **18/18**. Live tree composes `1.7.1-1.17.0` |
| Guard bites | run against pre-fix `firmware-base`: **7 failures**, including the #1311 surface and the bare-MeshCore role-header fallback |
| Native suite | see the PR |
| `config-lint` | see the PR |
| Builds, one per UI family | see the PR |

**On hardware, what to look for.** A flashed companion should report
`1.7.1-1.17.0` to `ver`, to `version`, in the client's Firmware row, and — the
one that was wrong — in CoreScope's `firmware_version` for that observer. The
splash should still read `on MeshCore 1.17.0`. Bench verification and its test
design remain the owner's call.

## Risks

- **A build whose extra_script does not run** gets the role header's
  `host-v1.17.0` fallback. That is loud by construction and the guard asserts no
  role header can define a bare MeshCore version again.
- **`CPPDEFINES` at pre-script time.** The build-tag lookup is wrapped and
  returns `None` on anything unexpected, so a PlatformIO change degrades to "no
  build tag" rather than a failed build. `OFFBAND_BUILD_TAG` is currently defined
  by no env, so this path is dormant (#222 / #958).
- **Width.** Composed is 12 characters today, 14 on a tagless build. The build
  fails at 20. A long build tag is the only way to hit it, and it fails loudly.

## Out of scope

The provider-name marker ([#2369](https://github.com/OffbandMesh/meshcore-firmware/issues/2369)),
the long human-readable label ([#1606](https://github.com/OffbandMesh/meshcore-firmware/issues/1606))
and diagnostic-build self-identification ([#958](https://github.com/OffbandMesh/meshcore-firmware/issues/958))
each become a change in one place once this lands. That is the point of the Epic,
and none of them is this Epic.
