#!/usr/bin/env python
"""Offband #2452: every third-party Python package the tooling imports is declared.

Why this exists
---------------
`scripts/` is 147 Python files and, when this was written, six of the packages
they import were declared nowhere in the repository: Pillow, paho-mqtt, pytest,
requests, pyserial and PyYAML. Three consequences, all of which had already
happened:

* A new host could not reproduce the tooling. `pio-flash.py` imports `yaml` and
  `ota-push.py` imports `paho` and `requests`; nothing told anyone that.
* CI installed two of them from inline `pip install` lines buried in `run:`
  steps -- `PyYAML` on one line, `pillow` on another -- so the list of what the
  tooling needs lived in two places and neither was visible as a dependency.
* Nothing could watch them for advisories. Dependabot's `pip` ecosystem has
  nothing to read without a manifest, so enabling Dependabot alone changed
  nothing for Python.

What it checks
--------------
1. Every third-party top-level import under `scripts/` and `.github/` resolves
   to a package declared in `requirements-tooling.txt` or `requirements-dev.txt`.
2. Every entry in those two manifests is actually imported -- a manifest that
   accumulates dead entries stops being evidence of anything.
3. No workflow or composite action installs a declared package from an inline
   `pip install` line. The manifest is the one list.
4. A package declared in more than one manifest is pinned to the same version.
   `requirements-docs.txt` participates here: it and `requirements-tooling.txt`
   both pin PyYAML.
5. Every manifest entry names one exact version with `==`.
6. No repository file is named after one of these packages. `scripts/requests.py`
   would make `requests` look like a local module and silence every
   undeclared-`requests` finding -- a guard switched off by a filename.

How it reads them
-----------------
Imports come from the AST, so an import inside a function body or a
`try/except ImportError` counts the same as a top-level one, and
`importlib.import_module("x")` / `__import__("x")` with a literal name are
picked up too. A file that will not parse is reported, never skipped.

`pip install` lines are read with shell backslash continuations joined, quotes
stripped, `#egg=` fragments resolved, and only a flag's own value skipped -- so
`pip install -r reqs.txt requests` still reports `requests`. An argument whose
value is substituted at run time (`pip install $PKGS`) is REPORTED rather than
ignored: an install line this guard cannot read is exactly how a declared
package comes back.

Import name is NOT distribution name
------------------------------------
Four of the six differ: `PIL`->Pillow, `paho`->paho-mqtt, `serial`->pyserial,
`yaml`->PyYAML. A guard that assumed they match would report every one of them
as undeclared. The mapping below is explicit, and an import this file has no
mapping for is a FAILURE rather than a silent pass -- it fails closed, because
the alternative is a guard that quietly stops covering new dependencies.

What is deliberately out of scope
---------------------------------
PlatformIO: installed as a build tool, not imported, already pinned in every
workflow and in `README.md`, and `scripts/check_pio_pinned.py` asserts those
agree. The docs-build packages in `requirements-docs.txt` (mkdocs,
mkdocs-material, pymdown-extensions) are invoked as commands rather than
imported, so rule 2 does not apply to that file.

Also deliberately NOT a rule: "every workflow job that runs a script importing
one of these packages must install a manifest." It sounds right and it would be
wrong. `scripts/gen-offband-logo.py` imports Pillow defensively and its
arithmetic paths run without it, so a job that runs it with no Pillow is
correct, not broken. A guard that is sometimes wrong gets neutered, so this one
stays out. It was verified by hand on 2026-12-03 instead: of all ten workflows,
only `ci.yml::config-lint` and `docs-check.yml::docs-check` run a script that
imports any of the six, and both install a manifest.

Exit: 0 clean, 1 on any finding.
"""

import ast
import glob
import os
import re
import sys
from collections import defaultdict

# import name -> PyPI distribution name.
# An import absent from here is reported, never ignored.
IMPORT_TO_DIST = {
    "PIL": "Pillow",
    "bleak": "bleak",
    "meshcore": "meshcore",
    "paho": "paho-mqtt",
    "pytest": "pytest",
    "requests": "requests",
    "serial": "pyserial",
    # The `winrt` namespace is shared by many winrt-* distributions; winrt-runtime
    # owns its root. The Windows.Devices.* parts the pairing script imports are
    # bleak's own Windows dependencies (#2938).
    "winrt": "winrt-runtime",
    "yaml": "PyYAML",
}

# Manifests whose entries must each be imported somewhere (rules 1 and 2).
IMPORTED_MANIFESTS = ("requirements-tooling.txt", "requirements-dev.txt")
# Manifests that take part in pin-consistency and exact-pin checks only.
PIN_ONLY_MANIFESTS = ("requirements-docs.txt",)

SCANNED_DIRS = ("scripts", ".github")

# `pip install` on a workflow line, capturing its arguments and STOPPING at a
# shell command separator. A greedy `.*` would swallow a second `pip install`
# later on the same line, so `pip install platformio && pip install PyYAML`
# would be read as one install and the second package never checked.
PIP_INSTALL = re.compile(r"\bpip3?\s+install\b(?P<rest>(?:(?!&&|\|\||;).)*)", re.I)
# A requirement line: name, optional extras, then the specifier.
REQ = re.compile(r"^\s*(?P<name>[A-Za-z0-9][A-Za-z0-9._-]*)\s*(?P<extras>\[[^\]]*\])?\s*(?P<spec>.*)$")

# PlatformIO is pinned and guarded elsewhere; see the docstring.
PIP_INSTALL_EXEMPT = {"platformio"}


def canon(name):
    """PyPI names are case-insensitive and treat - _ . alike (PEP 503)."""
    return re.sub(r"[-_.]+", "-", name).lower()


def local_module_names(root):
    """Module names the repository itself provides, by file presence.

    A repository file whose name collides with a package in IMPORT_TO_DIST is
    deliberately NOT treated as local. `scripts/requests.py` would otherwise put
    `requests` in this set and silence every undeclared-`requests` finding in the
    repository -- a guard disabled by a filename. The collision is reported
    separately by `shadowing_scripts()`.
    """
    names = set()
    for base, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if d not in (".git", ".pio", "node_modules", "__pycache__")]
        for f in files:
            if f.endswith(".py"):
                names.add(f[:-3])
            if f == "__init__.py":
                names.add(os.path.basename(base))
    return names - set(IMPORT_TO_DIST)


def shadowing_scripts(root):
    """[(relative path, import name)] for repo files that shadow a known package."""
    hits = []
    for base, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if d not in (".git", ".pio", "node_modules", "__pycache__")]
        for f in sorted(files):
            if f.endswith(".py") and f[:-3] in IMPORT_TO_DIST:
                hits.append((os.path.relpath(os.path.join(base, f), root).replace(os.sep, "/"), f[:-3]))
    return hits


def _dynamic_import_name(node):
    """The module name in `importlib.import_module("x")` or `__import__("x")`.

    A literal string argument only. A computed name cannot be resolved
    statically by anything, so there is nothing to check and nothing to claim.
    Covering the literal form matters because it is the obvious way to import a
    dependency without an `import` statement for a guard to find.
    """
    if not isinstance(node, ast.Call) or not node.args:
        return None
    func = node.func
    name = None
    if isinstance(func, ast.Name):
        name = func.id
    elif isinstance(func, ast.Attribute):
        name = func.attr
    if name not in ("import_module", "__import__"):
        return None
    arg = node.args[0]
    if isinstance(arg, ast.Constant) and isinstance(arg.value, str):
        return arg.value
    return None


def scan_imports(root):
    """{top_level_import: sorted[relative file]} for third-party imports only."""
    stdlib = set(sys.stdlib_module_names)
    local = local_module_names(root)
    found = defaultdict(set)
    unparseable = []

    for sub in SCANNED_DIRS:
        for base, dirs, files in os.walk(os.path.join(root, sub)):
            dirs[:] = [d for d in dirs if d != "__pycache__"]
            for f in sorted(files):
                if not f.endswith(".py"):
                    continue
                path = os.path.join(base, f)
                rel = os.path.relpath(path, root).replace(os.sep, "/")
                try:
                    with open(path, encoding="utf-8") as fh:
                        tree = ast.parse(fh.read(), filename=path)
                except (SyntaxError, UnicodeDecodeError) as exc:
                    unparseable.append((rel, str(exc)))
                    continue
                for node in ast.walk(tree):
                    if isinstance(node, ast.Import):
                        for alias in node.names:
                            found[alias.name.split(".")[0]].add(rel)
                    elif isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
                        found[node.module.split(".")[0]].add(rel)
                    else:
                        dyn = _dynamic_import_name(node)
                        if dyn:
                            found[dyn.split(".")[0]].add(rel)

    third = {
        name: sorted(files)
        for name, files in found.items()
        if name not in stdlib and name not in local
    }
    return third, unparseable


def read_manifest(path):
    """[(name, specifier, lineno)] -- include lines and comments skipped."""
    entries = []
    with open(path, encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            line = raw.split("#", 1)[0].strip()
            if not line or line.startswith("-"):
                continue
            m = REQ.match(line)
            if m:
                entries.append((m.group("name"), m.group("spec").strip(), lineno))
    return entries


def _joined_lines(fh):
    """Yield (lineno, text) with shell backslash continuations joined.

    `pip install \\` on one line and the packages on the next is one command,
    and a line-at-a-time scan sees neither half. The line number reported is
    the one the `pip install` started on.
    """
    buf = ""
    start = 0
    for lineno, raw in enumerate(fh, 1):
        line = raw.rstrip("\n")
        if not buf:
            start = lineno
        if line.rstrip().endswith("\\"):
            buf += line.rstrip()[:-1] + " "
            continue
        yield start, buf + line
        buf = ""
    if buf:
        yield start, buf


# Flags that take a value, so the NEXT token is that value and not a package.
VALUE_FLAGS = {
    "-r", "--requirement", "-c", "--constraint", "-i", "--index-url",
    "--extra-index-url", "-f", "--find-links", "-t", "--target",
    "--prefix", "--root", "-e", "--editable", "--python-version",
    "--platform", "--abi", "--implementation", "--report", "--cache-dir",
}


def _install_targets(rest):
    """The package arguments of a `pip install` line.

    `-r reqs.txt requests` installs reqs.txt AND requests: skipping the whole
    line on seeing `-r` would miss the second. Only the flag's own value is
    skipped. Tokens after `&&`, `;` or `|` belong to a different command and
    stop the scan -- a following `pip install` is matched separately.
    """
    targets = []
    tokens = rest.split()
    skip_next = False
    for token in tokens:
        if skip_next:
            skip_next = False
            continue
        if token in ("&&", "||", ";", "|"):
            break
        if token.startswith("-"):
            flag = token.split("=", 1)[0]
            if flag in VALUE_FLAGS and "=" not in token:
                skip_next = True
            continue
        stripped = token.strip("'\"")
        if not stripped or stripped == ".":
            continue
        targets.append(stripped)
    return targets


def _distribution_of(token):
    """The distribution name a `pip install` argument refers to.

    Handles `requests`, `"requests>=2"`, `requests[socks]` and a VCS URL with
    an `#egg=` fragment. A bare URL or path with no `#egg=` names no
    distribution this guard can resolve, and returns empty.
    """
    token = token.strip("'\"")
    egg = re.search(r"[#&]egg=([A-Za-z0-9][A-Za-z0-9._-]*)", token)
    if egg:
        return egg.group(1)
    if "://" in token or token.startswith("git+") or token.endswith((".whl", ".tar.gz")):
        return ""
    return re.split(r"[=<>!~\[;@]", token, maxsplit=1)[0]


def workflow_files(root):
    files = glob.glob(os.path.join(root, ".github", "workflows", "*.yml"))
    files += glob.glob(os.path.join(root, ".github", "workflows", "*.yaml"))
    files += glob.glob(os.path.join(root, ".github", "actions", "**", "action.yml"), recursive=True)
    files += glob.glob(os.path.join(root, ".github", "actions", "**", "action.yaml"), recursive=True)
    return sorted(set(files))


def findings_for(root):
    """Return (findings, third_party_imports, declared)."""
    findings = []
    third, unparseable = scan_imports(root)

    for rel, exc in unparseable:
        findings.append(
            f"{rel}: could not be parsed, so its imports are unknown: {exc}. "
            f"A file this guard cannot read is a hole in it."
        )

    for rel, name in shadowing_scripts(root):
        findings.append(
            f"{rel}: a repository file named `{name}.py` shadows the third-party "
            f"package `{name}` ({IMPORT_TO_DIST[name]}). Rename it. Left in place "
            f"it also shadows the real package on sys.path for anything run from "
            f"that directory."
        )

    # ---- manifests ------------------------------------------------------
    pins = defaultdict(dict)  # canon(name) -> {manifest: specifier}
    declared = {}             # canon(name) -> display name
    missing_manifests = []

    for fname in IMPORTED_MANIFESTS + PIN_ONLY_MANIFESTS:
        path = os.path.join(root, fname)
        if not os.path.isfile(path):
            missing_manifests.append(fname)
            continue
        for name, spec, lineno in read_manifest(path):
            key = canon(name)
            pins[key][fname] = spec
            if fname in IMPORTED_MANIFESTS:
                declared[key] = name
            if not spec.startswith("=="):
                findings.append(
                    f"{fname}:{lineno}: `{name}` is not pinned to one exact version "
                    f"(found {spec or 'no specifier'}). An unpinned dependency means a "
                    f"release elsewhere can change this repository's tooling with no "
                    f"commit here."
                )

    for fname in missing_manifests:
        findings.append(
            f"{fname} is missing. The manifest is what makes the dependencies "
            f"reproducible and what Dependabot's pip ecosystem reads."
        )

    # ---- rule 1: every third-party import is declared --------------------
    for imp in sorted(third):
        dist = IMPORT_TO_DIST.get(imp)
        if dist is None:
            findings.append(
                f"import `{imp}` ({', '.join(third[imp][:3])}"
                f"{' ...' if len(third[imp]) > 3 else ''}) has no entry in "
                f"IMPORT_TO_DIST in this script. Add the import-name -> "
                f"distribution-name mapping, then declare the distribution in "
                f"{IMPORTED_MANIFESTS[0]}. This fails rather than passing silently "
                f"because a guard that ignores what it does not recognise stops "
                f"covering new dependencies."
            )
            continue
        if canon(dist) not in declared:
            findings.append(
                f"`{dist}` is imported as `{imp}` by {len(third[imp])} file(s) "
                f"({', '.join(third[imp][:3])}{' ...' if len(third[imp]) > 3 else ''}) "
                f"but is declared in neither {' nor '.join(IMPORTED_MANIFESTS)}."
            )

    # ---- rule 2: every declared package is imported ----------------------
    imported_dists = {
        canon(IMPORT_TO_DIST[i]) for i in third if i in IMPORT_TO_DIST
    }
    for key, name in sorted(declared.items()):
        if key not in imported_dists:
            findings.append(
                f"`{name}` is declared but nothing under "
                f"{'/'.join(SCANNED_DIRS)} imports it. Remove it, or move it to a "
                f"manifest for packages invoked as commands."
            )

    # ---- rule 3: no inline pip install of a declared package -------------
    exempt = {canon(p) for p in PIP_INSTALL_EXEMPT}
    for path in workflow_files(root):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        with open(path, encoding="utf-8") as fh:
            for lineno, line in _joined_lines(fh):
                for m in PIP_INSTALL.finditer(line):
                    for token in _install_targets(m.group("rest")):
                        if "$" in token or "%" in token:
                            # The package set is computed at run time, so this
                            # guard cannot say what gets installed. Report it
                            # rather than pass: an unreadable install line is
                            # exactly how a declared package sneaks back in.
                            findings.append(
                                f"{rel}:{lineno}: installs `{token}`, whose value is "
                                f"substituted at run time, so what it installs cannot "
                                f"be checked here. Install from a manifest instead."
                            )
                            continue
                        pkg = canon(_distribution_of(token))
                        if not pkg or pkg in exempt:
                            continue
                        if pkg in declared or pkg in pins:
                            findings.append(
                                f"{rel}:{lineno}: installs `{token}` inline. It is declared "
                                f"in a manifest; install from the manifest so there is one "
                                f"list and CI uses it."
                            )

    # ---- rule 4: consistent pins across manifests ------------------------
    for key, by_file in sorted(pins.items()):
        specs = set(by_file.values())
        if len(specs) > 1:
            where = "; ".join(f"{f} {s}" for f, s in sorted(by_file.items()))
            findings.append(
                f"`{key}` is pinned differently in different manifests: {where}. "
                f"One install order would then decide which version CI runs."
            )

    return findings, third, declared


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    findings, third, declared = findings_for(root)

    print(
        f"check_python_deps: {len(third)} third-party import(s) over "
        f"{sum(len(v) for v in third.values())} file reference(s), "
        f"{len(declared)} declared package(s)."
    )
    for imp in sorted(third):
        dist = IMPORT_TO_DIST.get(imp, "<unmapped>")
        print(f"  {imp:10s} -> {dist:12s} ({len(third[imp])} file(s))")

    if findings:
        print(f"\nFAIL: {len(findings)} finding(s).")
        for f in findings:
            print(f"  - {f}")
        return 1

    print("\nOK: every third-party import is declared and every declaration is used.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
