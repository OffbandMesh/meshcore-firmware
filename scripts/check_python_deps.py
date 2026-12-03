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
    "paho": "paho-mqtt",
    "pytest": "pytest",
    "requests": "requests",
    "serial": "pyserial",
    "yaml": "PyYAML",
}

# Manifests whose entries must each be imported somewhere (rules 1 and 2).
IMPORTED_MANIFESTS = ("requirements-tooling.txt", "requirements-dev.txt")
# Manifests that take part in pin-consistency and exact-pin checks only.
PIN_ONLY_MANIFESTS = ("requirements-docs.txt",)

SCANNED_DIRS = ("scripts", ".github")

# `pip install` on a workflow line, capturing the rest of the line.
PIP_INSTALL = re.compile(r"\bpip3?\s+install\b(?P<rest>.*)", re.I)
# A requirement line: name, optional extras, then the specifier.
REQ = re.compile(r"^\s*(?P<name>[A-Za-z0-9][A-Za-z0-9._-]*)\s*(?P<extras>\[[^\]]*\])?\s*(?P<spec>.*)$")

# PlatformIO is pinned and guarded elsewhere; see the docstring.
PIP_INSTALL_EXEMPT = {"platformio"}


def canon(name):
    """PyPI names are case-insensitive and treat - _ . alike (PEP 503)."""
    return re.sub(r"[-_.]+", "-", name).lower()


def local_module_names(root):
    """Module names the repository itself provides, by file presence."""
    names = set()
    for base, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if d not in (".git", ".pio", "node_modules", "__pycache__")]
        for f in files:
            if f.endswith(".py"):
                names.add(f[:-3])
            if f == "__init__.py":
                names.add(os.path.basename(base))
    return names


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
    for path in workflow_files(root):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        with open(path, encoding="utf-8") as fh:
            for lineno, line in enumerate(fh, 1):
                m = PIP_INSTALL.search(line)
                if not m:
                    continue
                rest = m.group("rest")
                if "-r" in rest or "--requirement" in rest:
                    continue
                for token in rest.split():
                    if token.startswith("-"):
                        continue
                    pkg = canon(re.split(r"[=<>!~\[]", token, maxsplit=1)[0])
                    if not pkg or pkg in {canon(p) for p in PIP_INSTALL_EXEMPT}:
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
