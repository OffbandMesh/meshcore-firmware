#!/usr/bin/env python
"""
Inject Offband identity into the build as preprocessor defines.

Called from platformio.ini per-platform `extra_scripts`. Sets:

  OFFBAND_VERSION         - from `git describe --tags --match 'offband-v*'`
  OFFBAND_GIT_SHA         - from `git rev-parse --short HEAD`
  OFFBAND_BRANCH          - from `git rev-parse --abbrev-ref HEAD`
  OFFBAND_BUILD_DATE      - current UTC date (YYYY-MM-DD)
  OFFBAND_IDENTITY_BLOB   - combined marker-wrapped form for binary scanners
  MESHCORE_VERSION        - the MeshCore base alone, e.g. "v1.17.0"
  FIRMWARE_VERSION        - THE reported version, composed: "1.7.1-1.17.0"

FIRMWARE_VERSION IS COMPOSED HERE, NOT ON THE DEVICE (#2383)
------------------------------------------------------------
This script, and not build.sh, owns FIRMWARE_VERSION, because
`pio run -e <env>` is this project's build command and must produce the
same macro a release build does. Composing in build.sh would relocate
the old "correct only sometimes" problem rather than remove it.

The composition rules and the reasons they exist are in
scripts/offband_version.py, which is pure and tested by
scripts/test_offband_version.py. The short version: Offband first per
the owner's #1391 ruling; the short SHA stands in for a missing tag so
an unstamped build can never read as a stock MeshCore release; the #222
build tag survives; and a string too long for the 20-byte companion
device-info field fails the build instead of truncating on hardware.

The role headers keep `#ifndef` fallbacks for host test builds, which
run no extra_script. MESHCORE_VERSION there is the single source this
script reads the base version from.

See VERSIONING.md for the full scheme. Epic #176 / LoRa-edl; FF2 #179;
Epic #2383 for the build-time composition.

================================================================
OFFBAND_IDENTITY_BLOB FORMAT  --  ON-WIRE ABI WARNING (#200)
================================================================
The blob is embedded in the firmware binary's .rodata and parsed back
out by scripts/firmware_identity.py at flash time. The parser is
deployed separately from the firmware image, so the format is an
on-wire ABI between the build and the flash wrappers.

  OBND_BEGIN|OBND_VER=<ver>|OBND_SHA=<sha>|OBND_BD=<date>|OBND_BR=<branch>|OBND_END

Rules:
  * Field order is fixed (parsers may rely on it for boundary detection).
  * OBND_BR is intentionally LAST before OBND_END so a branch name
    containing the (theoretically-legal) | character cannot break the
    parser by being confused for a field boundary.
  * Do not change the begin / end markers, field prefixes, or delimiter
    without bumping a format version AND updating both the firmware
    consumer (helpers/CommonCLI.cpp marker line) AND the parser
    (scripts/firmware_identity.py).
================================================================
"""
import datetime
import hashlib
import os
import subprocess
import sys

Import("env")  # type: ignore[name-defined]  # noqa: F821

# Resolve the scripts directory from PlatformIO, NOT from __file__.
#
# SCons runs a pre-script through SConscript -> exec(compile(...)), and that
# exec gets no __file__ in its globals. `os.path.abspath(__file__)` here raises
# NameError and fails every build before a single source file is compiled.
# Caught by the #2383 build run; it is invisible to any host test, because a
# host test imports this module normally and __file__ exists.
_SCRIPTS_DIR = os.path.join(env.subst("$PROJECT_DIR"), "scripts")  # type: ignore[name-defined]  # noqa: F821
if _SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, _SCRIPTS_DIR)
import offband_version as obver  # noqa: E402  (after the sys.path fix-up)


def _git(*args, default="unknown"):
    """Run a git command; return stdout stripped, or default on any failure."""
    try:
        result = subprocess.run(
            ["git", *args],
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode == 0:
            out = result.stdout.strip()
            return out if out else default
    except (subprocess.SubprocessError, FileNotFoundError):
        pass
    return default


def _build_date_utc():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d")


offband_version = _git(
    "describe", "--tags",
    "--match", "offband-v*",
    "--abbrev=7", "--dirty",
    # --always: when no offband-v* tag is reachable (e.g. the unified
    # firmware-base line before its first release tag), fall back to the
    # abbreviated commit SHA instead of a non-distinguishing "untagged"
    # string, so every build self-identifies on the OLED splash + CLI
    # (Strycher/LoRa#319). `default` only fires if git itself is unavailable.
    "--always",
    default=obver.UNTAGGED_SENTINEL,
)
offband_git_sha = _git("rev-parse", "--short=7", "HEAD")
offband_branch = _git("rev-parse", "--abbrev-ref", "HEAD")
offband_build_date = _build_date_utc()


def _build_tag():
    """OFFBAND_BUILD_TAG (#222) if this env defines one, else None.

    Read from the construction environment rather than from a -D on our own
    command line: the tag is set per-env in platformio.ini, and the header this
    script writes is force-included AHEAD of every -D, so it cannot see one.

    SCons stores CPPDEFINES entries in several shapes depending on how the flag
    was written, and `build_flags = -DOFFBAND_BUILD_TAG=diag` gives the STRING
    form, not a tuple. Checking only for a tuple is how this feature would be
    dropped without a word (Gemini review, 2026-12-01) -- and since no env
    defines the tag today, nobody would notice until one did. So handle every
    form, and let obver.build_tag_from_defines() own the parsing so it is
    testable without PlatformIO.
    """
    try:
        defines = env.get("CPPDEFINES") or []  # type: ignore[name-defined]  # noqa: F821
    except Exception:
        return None
    return obver.build_tag_from_defines(defines)


# The MeshCore base, single-sourced from the role header (#2383). Read through
# PROJECT_DIR rather than a relative path: PlatformIO's working directory is not
# guaranteed, and silently resolving to nothing here would hand every surface a
# wrong base version (#752 is what that costs).
_project_dir = env.subst("$PROJECT_DIR")  # type: ignore[name-defined]  # noqa: F821
_mc_header = os.path.join(_project_dir, *obver.MESHCORE_VERSION_SOURCE.split("/"))
with open(_mc_header, "r", encoding="utf-8") as _f:
    meshcore_version = obver.meshcore_version(_f.read())

offband_build_tag = _build_tag()

# Raises obver.VersionError on anything unusable, which fails the build. That is
# deliberate: a version that is wrong, or truncated to look right, is invisible.
firmware_version = obver.compose(
    meshcore_version, offband_version, offband_git_sha, offband_build_tag
)


# Combined marker-wrapped blob for binary scanners. See "ON-WIRE ABI WARNING"
# block in the module docstring above before changing format. Field order is
# fixed: branch is last because branch names can contain `|`.
offband_identity_blob = (
    "OBND_BEGIN"
    f"|OBND_VER={offband_version}"
    f"|OBND_SHA={offband_git_sha}"
    f"|OBND_BD={offband_build_date}"
    f"|OBND_BR={offband_branch}"
    "|OBND_END"
)

# Emit the version macros via a GENERATED HEADER that we force-include (-include),
# rather than command-line -D macros. OFFBAND_IDENTITY_BLOB contains '|'
# delimiters; as a -D value those are word-split by POSIX sh on Linux CI and
# break the compile (xtensa/arm g++ "no input files", Error 127). Inside a header
# the pipes are ordinary string-literal bytes -> portable on Windows + Linux.
# Macro names + values are unchanged, so consumers and the in-binary marker that
# firmware_identity.py scans are identical. (#334 -- CI portability fix)
def _cstr(s):  # minimal C string-literal escape
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'

_build_dir = env.subst("$BUILD_DIR")  # type: ignore[name-defined]  # noqa: F821
os.makedirs(_build_dir, exist_ok=True)
_hdr = os.path.join(_build_dir, "offband_version.h")
with open(_hdr, "w", encoding="utf-8") as _f:
    _f.write(
        "#pragma once\n"
        f"#define OFFBAND_VERSION {_cstr(offband_version)}\n"
        f"#define OFFBAND_GIT_SHA {_cstr(offband_git_sha)}\n"
        f"#define OFFBAND_BRANCH {_cstr(offband_branch)}\n"
        f"#define OFFBAND_BUILD_DATE {_cstr(offband_build_date)}\n"
        f"#define OFFBAND_IDENTITY_BLOB {_cstr(offband_identity_blob)}\n"
        # #2383: the reported version, already composed. Defined here rather
        # than left to the role headers' #ifndef, so every consumer -- the ones
        # that call a helper and the ones that use the macro raw -- reports the
        # same Offband-first string. MESHCORE_VERSION is for the handful of
        # surfaces that genuinely want the base alone: the splash's
        # "on MeshCore <v>" attribution and the GUI field named `meshcore`.
        f"#define MESHCORE_VERSION {_cstr(meshcore_version)}\n"
        f"#define FIRMWARE_VERSION {_cstr(firmware_version)}\n"
    )
env.Append(CCFLAGS=["-include", _hdr])  # type: ignore[name-defined]  # noqa: F821

# ---------------------------------------------------------------------------
# Make the REPORTED identity part of the compile signature (#2383, #46)
# ---------------------------------------------------------------------------
# SCons derives implicit dependencies by scanning `#include` lines in sources.
# A command-line `-include` is invisible to that scan, and the `-include <path>`
# text never changes, so the action signature never changes either. Result: when
# this header's CONTENTS change, nothing recompiles. SilverWaterfall hit exactly
# that on a bench image -- a rebuild right after a commit kept the OLD SHA, and
# only `pio run -t clean` moved it (reproduction in #46).
#
# That was a nuisance while the header carried only the SHA, branch and date.
# Since #2383 it carries FIRMWARE_VERSION itself, so an incremental rebuild
# could ship an image that reports the PREVIOUS release's version -- the exact
# "correct only sometimes" failure this Epic exists to remove. So it cannot be
# left to a habit of remembering to clean.
#
# The fix is a define whose VALUE is a digest of the identity, which does change,
# so SCons recompiles when the reported version does.
#
# Deliberately scoped to what is REPORTED -- the composed version, the MeshCore
# base and the #222 build tag -- and NOT to the SHA, branch or build date. Those
# three move on every commit, and including them would turn every
# commit-to-commit rebuild into a full one. Their staleness is the pre-existing
# #46 case and stays there; it no longer makes the version itself wrong, because
# the version no longer embeds the SHA.
_identity_sig = hashlib.sha1(
    "|".join([firmware_version, meshcore_version, offband_build_tag or ""]).encode("utf-8")
).hexdigest()[:12]
env.Append(CPPDEFINES=[("OFFBAND_VERSION_SIG", "0x" + _identity_sig)])  # type: ignore[name-defined]  # noqa: F821

print("[offband] embedded identity:")
print(f"[offband]   OFFBAND_VERSION    = {offband_version}")
print(f"[offband]   OFFBAND_GIT_SHA    = {offband_git_sha}")
print(f"[offband]   OFFBAND_BRANCH     = {offband_branch}")
print(f"[offband]   OFFBAND_BUILD_DATE = {offband_build_date}")
print(f"[offband]   OFFBAND_IDENTITY_BLOB embedded ({len(offband_identity_blob)} bytes)")
print(f"[offband]   MESHCORE_VERSION   = {meshcore_version}")
if offband_build_tag:
    print(f"[offband]   OFFBAND_BUILD_TAG  = {offband_build_tag}")
print(f"[offband]   FIRMWARE_VERSION   = {firmware_version}   <-- what the device reports")
