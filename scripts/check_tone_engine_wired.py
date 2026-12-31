#!/usr/bin/env python
"""Offband #2613 (Epic #1765): every UI family that owns a buzzer plays through ToneEngine.

Why this exists
---------------
The shared tune engine (examples/companion_radio/ToneEngine.h, #1788) is the only path
by which the client's tune settings reach a board: the tune table, each event's tune, a
channel's own tune (#1523), the custom slots, auditions and pushed tunes. MyMesh offers
tunes to the client (OFFBAND_CAP2_TUNES) only when the UI's toneEngine() is non-null.

ui-gui was built with its own buzzer calls, three melodies hard-coded in notify(), and
never joined the engine. Nothing failed: it compiled, it beeped, and the client simply
hid every tune control for the V4 TFT and the R8. This check makes that a CI failure,
so a UI family added later cannot repeat it.

What it checks
--------------
From PlatformIO's resolved config (`pio project config --json-output`: extends followed,
`${...}` expanded, every extra_configs file merged), every env that defines PIN_BUZZER
(build_flags or build_src_flags, less build_unflags) and builds an
examples/companion_radio/ui-* family, diag envs included. A family that no buzzer env
builds is not checked. For each family found, with comments and literal contents removed:

  1. UITask.h holds an `offband::ToneEngine <member>;`.
  2. `toneEngine()` is declared `override` and returns `&<member>`.
  3. `notifyChannel(...)` is declared `override`, and its body calls `<member>.playChannel(`.
  4. `notify(...)`'s body calls `<member>.playEvent(`.

A body may be inline in UITask.h or a `UITask::` definition in UITask.cpp; a method
defined twice under #if / #else passes when any definition makes the call.

Then, per env: the #if / #ifdef / #ifndef lines around the member are evaluated against
the env's defines. An env for which the member is compiled out fails, naming the macro.
ui-orig, for one, holds its engine only under OFFBAND_UI_ORIG_TUNE_ENGINE (#1957). A
guard this script cannot evaluate (an #else branch, any expression other than defined()
joined by &&) is a finding, not a pass.

What it cannot check
--------------------
That the calls in a body run: a call could sit behind an #if that is never true. The
host tests and the bench cover behavior; this check covers the wiring. Sounds that are
not tune events (boot, shutdown, the GUI's node-found chirp) may still use the buzzer
directly and are not checked.

Fails closed: a family whose files cannot be read, or a config that cannot be resolved,
is a finding.

Run:  python scripts/check_tone_engine_wired.py
Exit: 0 clean, 1 on any finding.
"""

import os
import re
import sys

UI_ROOT = os.path.join("examples", "companion_radio")

# Known failures, each with the open issue that fixes it. The key is a family (its wiring)
# or "<family>:compiled-out" (its envs that build the engine out). A known gap is reported
# as a NOTE, not a failure. An entry that no longer applies is a failure, so the list can
# only shrink.
KNOWN_GAPS = {
    "ui-tiny": 2621,               # T-Echo Card; no unit on the owner's bench to verify
    "ui-orig:compiled-out": 2622,  # R1Neo, WisMesh Tag, ThinkNode M3
}

# Envs that must build the ToneEngine whatever KNOWN_GAPS says, each with the issue that
# put it here. A family-wide gap would otherwise turn one of these losing its engine into a
# NOTE. An env listed here that no longer builds a ui-* family with PIN_BUZZER fails too, so
# a rename cannot drop it from the check without anyone noticing.
REQUIRED_ENGINE_ENVS = {
    "MeshTracker_X1_companion_radio_ble": 2855,   # tune parity with the T1000-E
    "MeshTracker_X1_companion_radio_usb": 2855,
}

_LITERAL_OR_COMMENT = re.compile(
    r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', re.S)
_FAMILY = re.compile(r"examples/companion_radio/(ui-[A-Za-z0-9_]+)\b")
_DEFINE = re.compile(r"(?<![A-Za-z0-9_])-D\s*([A-Za-z_]\w*)")
_UNDEF = re.compile(r"(?<![A-Za-z0-9_])-U\s*([A-Za-z_]\w*)")
_MEMBER = re.compile(r"\b(?:offband\s*::\s*)?ToneEngine\s+([A-Za-z_]\w*)\s*;")
# A parameter list, allowing one level of nested parentheses: `(UIEventType t = f())`.
_PARAMS = r"\((?:[^()]|\([^()]*\))*\)"


def strip_comments(text):
    """Blank out comments and the contents of literals, keeping newlines.

    A literal's contents go too, so a log string that reads `_tones.playEvent(` is not
    mistaken for the call.
    """
    def blank(m):
        s = m.group(0)
        if s[0] in "\"'":
            return s[0] * 2
        return "\n" * s.count("\n") or " "
    return _LITERAL_OR_COMMENT.sub(blank, text)


def _joined(value):
    if value is None:
        return ""
    return " ".join(value) if isinstance(value, list) else str(value)


def env_defines(options):
    """The macros an env defines: build_flags and build_src_flags, less build_unflags.

    A -U in the flags undefines; a -D or -U in build_unflags removes the flag.
    """
    o = dict(options)
    flags = _joined(o.get("build_flags")) + " " + _joined(o.get("build_src_flags"))
    unflags = _joined(o.get("build_unflags"))
    return (set(_DEFINE.findall(flags)) - set(_UNDEF.findall(flags))
            - set(_DEFINE.findall(unflags)) - set(_UNDEF.findall(unflags)))


def buzzer_families(config):
    """{family: {env: defines}} for every env that defines PIN_BUZZER and builds a ui-* family."""
    found = {}
    for section, options in config:
        if not section.startswith("env:"):
            continue
        defined = env_defines(options)
        if "PIN_BUZZER" not in defined:
            continue
        o = dict(options)
        where = " ".join(_joined(o.get(k)) for k in ("build_src_filter", "build_flags",
                                                       "build_src_flags"))
        for family in sorted(set(_FAMILY.findall(where.replace("\\", "/")))):
            found.setdefault(family, {})[section[len("env:"):]] = defined
    return found


def _body_after(code, start):
    """The text between the brace that opens at or after `start` and its match, or None."""
    i = code.find("{", start)
    semi = code.find(";", start)
    if i < 0 or (0 <= semi < i):
        return None
    depth, j = 1, i + 1
    while j < len(code) and depth:
        if code[j] == "{":
            depth += 1
        elif code[j] == "}":
            depth -= 1
        j += 1
    return code[i + 1:j - 1] if depth == 0 else None


def method_bodies(header, source, name):
    """Every body of UITask::<name>: inline in the class, or defined in the .cpp.

    A file may define a method twice under #if / #else (ui-orig's notify() does), so all
    are returned. In the header only a declaration counts, a return type before the name,
    so a call such as `if (notify(x)) {` is never read as a definition.
    """
    bodies = []
    decl = r"(?:^|[\s;{}])(?:virtual\s+)?[A-Za-z_][\w:<>]*[\s*&]+%s\s*" + _PARAMS + r"[^;{]*"
    for m in re.finditer(decl % re.escape(name), header):
        body = _body_after(header, m.end())
        if body is not None:
            bodies.append(body)
    for m in re.finditer(r"\bUITask\s*::\s*%s\s*%s[^;{]*" % (re.escape(name), _PARAMS), source):
        body = _body_after(source, m.end())
        if body is not None:
            bodies.append(body)
    return bodies


def _any_calls(bodies, pattern):
    return any(re.search(pattern, b) for b in bodies)


def member_guards(header):
    """The preprocessor conditions around the first ToneEngine member.

    Returns (required, forbidden, problem): macros that must be defined, macros that must
    not be, and why the guards could not be read (None when they could). Only #ifdef,
    #ifndef and `#if defined(A) && defined(B)` are understood; anything else is a problem.
    """
    stack = []   # each entry: (required, forbidden, problem)
    for line in strip_comments(header).splitlines():
        s = line.strip()
        m = re.match(r"#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)", s)
        if m:
            kind, rest = m.group(1), m.group(2).strip()
            if kind == "ifdef":
                stack.append(({rest.split()[0]}, set(), None))
            elif kind == "ifndef":
                stack.append((set(), {rest.split()[0]}, None))
            elif kind == "if":
                terms = [t.strip() for t in rest.split("&&")]
                names = [re.fullmatch(r"defined\s*\(?\s*([A-Za-z_]\w*)\s*\)?", t) for t in terms]
                if all(names):
                    stack.append(({n.group(1) for n in names}, set(), None))
                else:
                    stack.append((set(), set(), "#if %s" % rest))
            elif kind in ("elif", "else"):
                if stack:
                    stack[-1] = (set(), set(), "#%s branch" % kind)
            elif kind == "endif":
                if not stack:
                    return set(), set(), "an #endif with no #if"
                stack.pop()
            continue
        if _MEMBER.search(line):
            required, forbidden = set(), set()
            for req, forb, problem in stack:
                if problem:
                    return set(), set(), problem
                required |= req
                forbidden |= forb
            return required, forbidden, None
    return set(), set(), None


def check_family(family, header_text, source_text):
    """Findings for one family's UITask.h and UITask.cpp text; empty means wired."""
    h, s = strip_comments(header_text), strip_comments(source_text)
    where = "%s/UITask" % family
    members = _MEMBER.findall(h)
    if not members:
        return ["%s.h holds no offband::ToneEngine member, so the client is never offered "
                "tunes for this board and every tune setting is dropped" % where]
    alt = "|".join(re.escape(m) for m in members)
    shown = members[0] if len(members) == 1 else "a ToneEngine member"
    findings = []

    if not re.search(r"\btoneEngine\s*\(\s*\)\s*override\b", h):
        findings.append("%s.h does not override toneEngine(), so it returns null and the client "
                        "hides tunes" % where)
    elif not _any_calls(method_bodies(h, s, "toneEngine"), r"\breturn\s*&\s*(?:%s)\s*;" % alt):
        findings.append("%s: toneEngine() does not return &%s" % (where, shown))

    if not re.search(r"\bnotifyChannel\s*%s\s*override\b" % _PARAMS, h):
        findings.append("%s.h does not override notifyChannel(), so a channel's own tune is "
                        "dropped" % where)
    elif not _any_calls(method_bodies(h, s, "notifyChannel"),
                        r"\b(?:%s)\s*\.\s*playChannel\s*\(" % alt):
        findings.append("%s: notifyChannel() does not call %s.playChannel()" % (where, shown))

    bodies = method_bodies(h, s, "notify")
    if not bodies:
        findings.append("%s: notify() was not found" % where)
    elif not _any_calls(bodies, r"\b(?:%s)\s*\.\s*playEvent\s*\(" % alt):
        findings.append("%s: notify() does not call %s.playEvent(), so event sounds bypass the "
                        "client's tune choices" % (where, shown))
    return findings


def compiled_out_findings(family, header_text, envs):
    """Findings for envs of a wired family whose defines compile the member out."""
    required, forbidden, problem = member_guards(header_text)
    if problem:
        return ["%s/UITask.h: the guard around the ToneEngine member (%s) cannot be evaluated, "
                "so no env could be confirmed to build it" % (family, problem)]
    findings = []
    for env, defined in sorted(envs.items()):
        missing = sorted(required - defined)
        present = sorted(forbidden & defined)
        if missing or present:
            why = ", ".join(["without %s" % m for m in missing] + ["with %s" % p for p in present])
            findings.append("[env:%s] builds %s with PIN_BUZZER but %s, so its ToneEngine is "
                            "compiled out" % (env, family, why))
    return findings


def _check_families(root, config):
    """(families, {gap key: [finding, ...]}), or None when no buzzer env builds a family."""
    families = buzzer_families(config)
    if not families:
        return None
    per_key = {}
    for family, envs in sorted(families.items()):
        items = per_key.setdefault(family, [])
        texts = []
        for name in ("UITask.h", "UITask.cpp"):
            path = os.path.join(root, UI_ROOT, family, name)
            if not os.path.isfile(path):
                texts = None
                items.append("%s/%s not found, though %s builds it with PIN_BUZZER"
                             % (family, name, sorted(envs)[0]))
                break
            with open(path, encoding="utf-8") as f:
                texts.append(f.read())
        if texts is None:
            continue
        wiring = check_family(family, *texts)
        for finding in wiring:
            items.append("%s (built with PIN_BUZZER by %d env(s), e.g. %s)"
                         % (finding, len(envs), sorted(envs)[0]))
        if not wiring:
            per_key[family + ":compiled-out"] = compiled_out_findings(family, texts[0], envs)
    return families, per_key


def check_tree(root, config, known_gaps=None, notes=None, required_envs=None):
    """Findings for the repo at root against a resolved config.

    Findings under a known_gaps key go to `notes` (a list, if given) instead, except those
    for an env in required_envs, which always fail. main() passes REQUIRED_ENGINE_ENVS;
    the default is none, so a synthetic config is not judged against real env names.
    """
    known_gaps = KNOWN_GAPS if known_gaps is None else known_gaps
    required_envs = {} if required_envs is None else required_envs
    raw = _check_families(root, config)
    if raw is None:
        return ["no env defines PIN_BUZZER and builds a ui-* family, so nothing was confirmed"]
    families, per_key = raw
    findings = []
    built = {e for envs in families.values() for e in envs}
    for env_name, issue in sorted(required_envs.items()):
        if env_name not in built:
            findings.append("[env:%s] must build the ToneEngine (#%d), but it no longer builds a "
                            "ui-* family with PIN_BUZZER" % (env_name, issue))
            continue
        tag = "[env:%s]" % env_name
        for key, items in per_key.items():
            if not key.endswith(":compiled-out"):
                continue
            mine = [i for i in items if i.startswith(tag + " ")]
            if mine:
                findings.extend("%s; it must build the engine (#%d)" % (i, issue) for i in mine)
                per_key[key] = [i for i in items if i not in mine]
    for key, items in sorted(per_key.items()):
        if key in known_gaps and items:
            if notes is not None:
                notes.extend("%s [known gap, #%d]" % (i, known_gaps[key]) for i in items)
        else:
            findings.extend(items)
    for key, issue in sorted(known_gaps.items()):
        if key.split(":")[0] not in families:
            findings.append("KNOWN_GAPS lists %s (#%d), but no env builds it with PIN_BUZZER "
                            "any more: remove the entry" % (key, issue))
        elif key.endswith(":compiled-out") and key.split(":")[0] not in known_gaps \
                and per_key.get(key.split(":")[0]):
            continue   # the family's wiring fails, so its envs could not be judged yet
        elif not per_key.get(key):
            findings.append("KNOWN_GAPS lists %s (#%d), but it no longer fails: remove the entry"
                            % (key, issue))
    return findings


def resolved_config(root):
    """PlatformIO's resolved config for the project at root, or raise with why not.

    Nothing from the output is ever echoed: it is the interpolated config, secrets
    included (#638).
    """
    import json
    import shutil
    import subprocess
    pio = shutil.which("pio") or shutil.which("platformio")
    if not pio:
        raise RuntimeError("PlatformIO (pio) not found; the buzzer envs could not be resolved")
    out = subprocess.run([pio, "project", "config", "--json-output"], cwd=root,
                         capture_output=True, text=True)
    if out.returncode != 0:
        raise RuntimeError("pio project config failed (exit %d); output withheld, it holds "
                           "interpolated secrets" % out.returncode)
    try:
        return json.loads(out.stdout)
    except ValueError:
        raise RuntimeError("pio project config did not return JSON; output withheld, it holds "
                           "interpolated secrets")


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    try:
        config = resolved_config(root)
    except RuntimeError as e:   # fail closed
        print("FAIL: %s" % e)
        return 1
    notes = []
    findings = check_tree(root, config, notes=notes, required_envs=REQUIRED_ENGINE_ENVS)
    for n in notes:
        print("NOTE: " + n)
    for f in findings:
        print("FAIL: " + f)
    if findings:
        return 1
    fams = sorted(buzzer_families(config))
    wired = [f for f in fams if f not in KNOWN_GAPS]
    gaps = ", ".join("%s (#%d)" % (k, v) for k, v in sorted(KNOWN_GAPS.items()))
    print("OK: %s play through ToneEngine; known gaps, noted above: %s"
          % (", ".join(wired), gaps or "none"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
