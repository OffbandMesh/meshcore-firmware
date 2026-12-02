#!/usr/bin/env python3
"""Compose the version string Offband reports -- at BUILD time (#2383).

Pure and importable: no PlatformIO, no git, no I/O. `inject_offband_version.py`
binds it to the real build; `test_offband_version.py` tests it directly.

WHY THIS EXISTS, AND WHY IT IS NOT ON THE DEVICE
------------------------------------------------
`FIRMWARE_VERSION` is a build-time macro, so it should simply BE the answer:

    FIRMWARE_VERSION   "1.7.1-1.17.0"    <offband>-<meshcore>
    MESHCORE_VERSION   "v1.17.0"         the base alone, for the few surfaces
                                         that genuinely want it

Until #2383 it held `v1.17.0-<sha>` -- itself composed by `build.sh` from the
base and the commit hash -- and the device took that apart again at RUNTIME
(`offbandVersionStringFrom()`): strip the leading `v`, cut at the first `-`,
discard the hash, re-join with `OFFBAND_VERSION`, which was another macro
injected by the same build. Two values known at build time, split and
reassembled on a microcontroller into a 20-byte function-static buffer.

The cost was not the cycles. It was that the correct string existed only where
somebody remembered to call the function, and four live surfaces did not: the
observer's MQTT payload (the whole fleet reported `v1.17.0` to CoreScope,
#1311), the repeater's HA telemetry, the repeater's MQTT pool, and the
repeater's over-the-air owner-info reply. Composing here makes every consumer
correct by construction, including the ones nobody has looked at yet.

The static buffer was also why the observer could not simply be wrapped: it
caches version strings as borrowed pointers for process lifetime, and the next
serial `version` command would have overwritten them.

WHAT MUST NOT REGRESS
---------------------
* OB-FIRST. Owner's ruling, #1391: Offband version first, MeshCore second.
* A MISSING OFFBAND STAMP IS LOUD. On a tagless or shallow build the Offband
  half becomes the short SHA, never a bare MeshCore number -- a plausible
  stock version is worse than an obviously odd one (#1391 / #52 acceptance).
* THE #222 BUILD TAG SURVIVES, so flag-only variants self-identify.
* IT FITS. The companion device-info field is 20 bytes
  (`StrHelper::strzcpy(..., 20)`, `examples/companion_radio/MyMesh.cpp`). A
  string that would not fit FAILS THE BUILD here rather than truncating
  silently on hardware.
"""

import re

# The role header that is the single source of the MeshCore base version. All
# four role headers carry the same value; the companion one is canonical.
MESHCORE_VERSION_SOURCE = "examples/companion_radio/MyMesh.h"

# examples/companion_radio/MyMesh.cpp fills the companion device-info version
# field with StrHelper::strzcpy(dst, src, 20) -- 19 characters plus the NUL.
DEVICE_INFO_FIELD_BYTES = 20

_MESHCORE_RE = re.compile(
    r'^\s*#\s*define\s+MESHCORE_VERSION\s+"(v[^"]*)"', re.MULTILINE
)

_TAG_PREFIX = "offband-v"

# What inject_offband_version.py passes when git itself could not be run. It
# begins with "offband-", so it has to be recognized explicitly rather than
# caught by the malformed-tag check below.
UNTAGGED_SENTINEL = "offband-untagged"

# What `_git()` yields when git itself could not be run, and what
# `git describe --always` yields when it found neither tag nor commit.
UNKNOWN = "unknown"


class VersionError(ValueError):
    """The composed version is unusable, so the build must not continue."""


def meshcore_version(header_text):
    """The `MESHCORE_VERSION` literal from a role header, e.g. "v1.17.0".

    Raises rather than defaulting: a build that cannot find the base version
    must stop, not guess one. A wrong base is invisible for weeks (#752).
    """
    m = _MESHCORE_RE.search(header_text)
    if not m:
        raise VersionError(
            "no `#define MESHCORE_VERSION \"vX.Y.Z\"` in "
            + MESHCORE_VERSION_SOURCE
            + " -- it is the single source of the MeshCore base version"
        )
    return m.group(1)


def _core(text):
    """A version core: leading `v` dropped, cut at the first `-`.

    "v1.17.0-rc1" -> "1.17.0", "offband-v1.5.0-beta7-6-g1ec09a1-dirty" having
    already had its prefix removed -> "1.5.0". A pre-release tag reports its
    base version, which is the behavior #1391 shipped.
    """
    s = (text or "").strip()
    if s[:1] in ("v", "V"):
        s = s[1:]
    return s.split("-", 1)[0]


BUILD_TAG_DEFINE = "OFFBAND_BUILD_TAG"


def build_tag_from_defines(defines, name=BUILD_TAG_DEFINE):
    """Pull a -D<name>=<value> out of a SCons CPPDEFINES list, in any shape.

    SCons does not normalize CPPDEFINES, so one flag reaches a pre-script as
    any of these depending on how it was written in platformio.ini:

        ("OFFBAND_BUILD_TAG", "diag")      a parsed -D with a value
        "OFFBAND_BUILD_TAG=diag"           the string form -- what
                                           `build_flags = -DOFFBAND_BUILD_TAG=diag`
                                           actually gives
        "OFFBAND_BUILD_TAG"                a bare define, no value
        ["OFFBAND_BUILD_TAG", "diag"]      a list rather than a tuple
        {"OFFBAND_BUILD_TAG": "diag"}      a dict, which SCons also accepts

    Returning None for a form we did not anticipate means #222 silently stops
    working, so handle all of them and treat anything else as absent. A bare
    define with no value is also None: a tag with no text is not a tag.
    """
    for d in defines or []:
        key = None
        val = None
        if isinstance(d, dict):
            if name in d:
                key, val = name, d[name]
        elif isinstance(d, (list, tuple)):
            if len(d) >= 1 and str(d[0]) == name:
                key = name
                val = d[1] if len(d) >= 2 else None
        else:
            s = str(d)
            if s == name:
                key, val = name, None
            elif s.startswith(name + "="):
                key, val = name, s[len(name) + 1:]
        if key is None:
            continue
        if val is None:
            return None
        tag = str(val).strip().strip('"').strip("'").strip()
        return tag or None
    return None


def offband_core(describe, sha):
    """The Offband half: the `offband-v*` tag core, else the short SHA.

    NEVER an empty string. A build with no Offband identity at all still has to
    say so out loud, because the alternative -- falling through to a bare
    MeshCore number -- is a version that lies about which firmware is running.
    """
    d = (describe or "").strip()
    if d.startswith(_TAG_PREFIX):
        core = _core(d[len(_TAG_PREFIX):])
        if core:
            return core
        raise VersionError(
            "tag %r has the offband-v prefix but no version after it" % d
        )

    # A near-miss tag -- `offband-1.7.1` instead of `offband-v1.7.1`. Falling
    # through to the SHA here would stamp the build as untagged and the release
    # would look fine, so this fails the build and names the tag instead
    # (Gemini review, 2026-12-01). The untagged sentinel is not a near miss.
    if d.startswith("offband-") and d != UNTAGGED_SENTINEL:
        raise VersionError(
            "malformed Offband tag %r: the scheme is `offband-vMAJOR.MINOR.PATCH` "
            "(VERSIONING.md). Re-tag rather than shipping a build stamped as "
            "untagged." % d
        )

    s = _core(sha or "")
    return s or UNKNOWN


def compose(meshcore_ver, offband_describe, offband_sha, build_tag=None,
            field_bytes=DEVICE_INFO_FIELD_BYTES):
    """The full reported version: `<offband>-<meshcore>[-<build tag>]`.

    `field_bytes` is the narrowest field this string has to fit, NUL included.
    """
    mc = _core(meshcore_ver)
    if not mc:
        raise VersionError(
            "the MeshCore base version is empty; got "
            + repr(meshcore_ver)
        )
    ob = offband_core(offband_describe, offband_sha)

    out = ob + "-" + mc
    tag = (build_tag or "").strip()
    if tag:
        out += "-" + tag

    if len(out) >= field_bytes:
        # Fail the build. The alternative is a device that reports a truncated
        # version, which reads as a real one and cannot be told apart from it.
        raise VersionError(
            "composed version %r is %d chars; the narrowest field holding it "
            "is %d bytes including the NUL. Shorten the build tag, or widen "
            "the companion device-info version field and this constant "
            "together." % (out, len(out), field_bytes)
        )
    return out
