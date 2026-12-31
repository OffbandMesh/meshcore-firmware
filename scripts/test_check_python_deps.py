#!/usr/bin/env python3
"""Self-test for check_python_deps.py (#2452).

A guard that cannot fail is worse than no guard: it reports PASS forever and
everyone believes it. Every rule here is exercised in BOTH directions -- a
planted violation must be caught, and clean input must not be flagged.

The planted cases are the real ones from 2026-12-03: six undeclared packages,
and `ci.yml` installing PyYAML and pillow from inline `pip install` lines inside
`run:` steps. Case group 6 is the one most likely to rot: `PIL` is not `Pillow`
and `yaml` is not `PyYAML`, so a guard that compared import names against
manifest names would report all six as undeclared while looking like it worked.
"""

from __future__ import annotations

import importlib.util
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("cpd", HERE / "check_python_deps.py")
cpd = importlib.util.module_from_spec(spec)
assert spec.loader is not None
spec.loader.exec_module(cpd)

failures: list[str] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    if cond:
        print(f"  ok   {name}")
    else:
        print(f"  FAIL {name} {detail}")
        failures.append(name)


def tree(scripts: dict[str, str], manifests: dict[str, str], workflows: dict[str, str] | None = None) -> Path:
    root = Path(tempfile.mkdtemp(prefix="cpd-"))
    (root / "scripts").mkdir()
    for name, body in scripts.items():
        (root / "scripts" / name).write_text(body, encoding="utf-8")
    for name, body in manifests.items():
        (root / name).write_text(body, encoding="utf-8")
    wf = root / ".github" / "workflows"
    wf.mkdir(parents=True)
    for name, body in (workflows or {}).items():
        (wf / name).write_text(body, encoding="utf-8")
    return root


def findings(scripts, manifests, workflows=None):
    f, _, _ = cpd.findings_for(str(tree(scripts, manifests, workflows)))
    return f


def has(fs, *needles):
    return any(all(n in f for n in needles) for f in fs)


# The baseline fixture declares exactly what the fixture scripts import -- PyYAML
# and nothing else -- so any finding in a "clean" case is a real one. The dev
# manifest carries only its include line; cases that need pytest add it.
ALL_MANIFESTS = {
    "requirements-tooling.txt": "PyYAML==6.0.3\n",
    "requirements-dev.txt": "-r requirements-tooling.txt\n",
    "requirements-docs.txt": "mkdocs==1.6.1\n",
}

# ------------------------------------------------------------ 1. clean input

check(
    "a declared import is not flagged",
    findings({"a.py": "import yaml\n"}, ALL_MANIFESTS) == [],
)

check(
    "a stdlib import is not flagged",
    findings({"a.py": "import os, json, sys\nimport yaml\nfrom pathlib import Path\n"},
             ALL_MANIFESTS) == [],
)

check(
    "a sibling script is not mistaken for a third-party package",
    findings({"a.py": "import helper\nimport yaml\n", "helper.py": "x = 1\n"}, ALL_MANIFESTS) == [],
)

check(
    "a pytest-only dependency is declared in the dev manifest",
    findings({"a.py": "import yaml\n", "test_a.py": "import pytest\n"},
             {**ALL_MANIFESTS,
              "requirements-dev.txt": "-r requirements-tooling.txt\npytest==9.0.2\n"}) == [],
)

# ------------------------------------------------------------ 2. undeclared imports

f = findings({"a.py": "import yaml\nimport requests\n"}, ALL_MANIFESTS)
check("an undeclared mapped import is caught", has(f, "`requests`", "declared in neither"), f"got {f}")
check("the finding names the importing file", has(f, "scripts/a.py"), f"got {f}")

f = findings({"a.py": "from requests.adapters import HTTPAdapter\nimport yaml\n"}, ALL_MANIFESTS)
check("`from x.y import z` counts as importing x", has(f, "`requests`"), f"got {f}")

# ------------------------------------------------------------ 3. unmapped imports fail closed

f = findings({"a.py": "import numpy\nimport yaml\n"}, ALL_MANIFESTS)
check("an import with no mapping is caught, not ignored", has(f, "import `numpy`", "IMPORT_TO_DIST"), f"got {f}")
check(
    "the finding says why it fails rather than passing",
    has(f, "stops", "covering new dependencies"),
    f"got {f}",
)

# ------------------------------------------------------------ 4. unused declarations

f = findings({"a.py": "import yaml\n"},
             {**ALL_MANIFESTS, "requirements-tooling.txt": "PyYAML==6.0.3\nrequests==2.33.1\n"})
check("a declared-but-unimported package is caught", has(f, "`requests`", "nothing under"), f"got {f}")

check(
    "a docs-only package is NOT reported unused",
    not has(findings({"a.py": "import yaml\n"}, ALL_MANIFESTS), "mkdocs"),
)

# ------------------------------------------------------------ 5. inline pip install

WF = """name: t
jobs:
  j:
    steps:
      - run: {cmd}
"""

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="python -m pip install --quiet PyYAML")})
check("an inline pip install of a declared package is caught", has(f, "w.yml", "installs `PyYAML` inline"), f"got {f}")

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="python -m pip install --quiet pyyaml")})
check("case and separator differences do not hide it", has(f, "installs `pyyaml` inline"), f"got {f}")

check(
    "installing FROM the manifest is not flagged",
    findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="python -m pip install -r requirements-tooling.txt")}) == [],
)

check(
    "pip install platformio is exempt -- check_pio_pinned.py owns that pin",
    findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install platformio==6.1.19")}) == [],
)

check(
    "an unrelated pip install is not flagged",
    findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install some-tool-nobody-imports")}) == [],
)

# ------------------------------------------------------------ 6. name canonicalization

check(
    "PEP 503 equivalence: pyyaml declared, yaml imported",
    findings({"a.py": "import yaml\n"},
             {**ALL_MANIFESTS, "requirements-tooling.txt": "pyyaml==6.0.3\n"}) == [],
)

check(
    "PEP 503 equivalence: paho_mqtt declared, paho imported",
    findings({"a.py": "import paho.mqtt.client\n"},
             {**ALL_MANIFESTS, "requirements-tooling.txt": "paho_mqtt==1.6.1\n"}) == [],
)

check(
    "PIL maps to Pillow, not to a package called PIL",
    findings({"a.py": "from PIL import Image\n"},
             {**ALL_MANIFESTS, "requirements-tooling.txt": "Pillow==12.2.0\n"}) == [],
)

f = findings({"a.py": "from PIL import Image\n"},
             {**ALL_MANIFESTS, "requirements-tooling.txt": "PIL==12.2.0\n"})
check("declaring the IMPORT name instead of the distribution is caught", has(f, "`Pillow`"), f"got {f}")

# ------------------------------------------------------------ 7. pins

f = findings({"a.py": "import yaml\n"},
             {**ALL_MANIFESTS, "requirements-tooling.txt": "PyYAML>=6.0\n"})
check("an unpinned entry is caught", has(f, "not pinned to one exact version"), f"got {f}")

f = findings({"a.py": "import yaml\n"},
             {**ALL_MANIFESTS, "requirements-tooling.txt": "PyYAML\n"})
check("an entry with no specifier at all is caught", has(f, "no specifier"), f"got {f}")

f = findings({"a.py": "import yaml\n"},
             {**ALL_MANIFESTS,
              "requirements-tooling.txt": "PyYAML==6.0.3\n",
              "requirements-docs.txt": "mkdocs==1.6.1\nPyYAML==5.4.1\n"})
check("the same package pinned twice at two versions is caught",
      has(f, "pinned differently"), f"got {f}")
check("that finding names both manifests",
      has(f, "requirements-tooling.txt", "requirements-docs.txt"), f"got {f}")

check(
    "the same package pinned twice at the SAME version is fine",
    findings({"a.py": "import yaml\n"},
             {**ALL_MANIFESTS,
              "requirements-docs.txt": "mkdocs==1.6.1\nPyYAML==6.0.3\n"}) == [],
)

# ------------------------------------------------------------ 8. missing manifests

f = findings({"a.py": "import yaml\n"}, {})
check("a missing manifest is caught", has(f, "requirements-tooling.txt is missing"), f"got {f}")
check("all three are reported", sum("is missing" in x for x in f) == 3, f"got {f}")

# ------------------------------------------------------------ 9. unparseable files

f = findings({"a.py": "import yaml\n", "broken.py": "def (:\n"}, ALL_MANIFESTS)
check("a file that cannot be parsed is reported, not skipped",
      has(f, "scripts/broken.py", "could not be parsed"), f"got {f}")

# ------------------------------------------------------------ 10. the real tree

repo = HERE.parent
real, third, declared = cpd.findings_for(str(repo))
check("the repository itself passes", real == [], f"got {real}")
# #2938 added bleak, meshcore and winrt (the companion drive scripts).
check("it found the nine known third-party imports", len(third) == 9, f"got {sorted(third)}")
check(
    "it found exactly the expected import names",
    sorted(third) == ["PIL", "bleak", "meshcore", "paho", "pytest", "requests", "serial", "winrt", "yaml"],
    f"got {sorted(third)}",
)
check("every one of them is mapped", all(i in cpd.IMPORT_TO_DIST for i in third), f"got {sorted(third)}")
check("nine packages are declared", len(declared) == 9, f"got {sorted(declared)}")

# ------------------------------------------------------------ 11. import shapes
# This group and the next came out of an adversarial review. None of these shapes
# exists in the repository today, which is exactly why they are tested: the guard
# has to catch the script somebody writes next.

f = findings({"a.py": "try:\n    import requests\nexcept ImportError:\n    requests = None\nimport yaml\n"},
             ALL_MANIFESTS)
check("an import inside try/except ImportError still counts", has(f, "`requests`"), f"got {f}")

f = findings({"a.py": "import yaml\ndef go():\n    import requests\n    return requests\n"}, ALL_MANIFESTS)
check("an import inside a function body still counts", has(f, "`requests`"), f"got {f}")

f = findings({"a.py": "import yaml, importlib\nm = importlib.import_module('requests')\n"}, ALL_MANIFESTS)
check("importlib.import_module with a literal name counts", has(f, "`requests`"), f"got {f}")

f = findings({"a.py": "import yaml\nm = __import__('requests')\n"}, ALL_MANIFESTS)
check("__import__ with a literal name counts", has(f, "`requests`"), f"got {f}")

check(
    "a COMPUTED import name is not claimed -- nothing can resolve it statically",
    findings({"a.py": "import yaml, importlib\nm = importlib.import_module(name)\n"},
             ALL_MANIFESTS) == [],
)

f = findings({"a.py": "import yaml\n", "requests.py": "x = 1\n"}, ALL_MANIFESTS)
check("a repo file shadowing a known package is reported",
      has(f, "scripts/requests.py", "shadows the third-party package"), f"got {f}")

f = findings({"a.py": "import yaml\nimport requests\n", "requests.py": "x = 1\n"}, ALL_MANIFESTS)
check("and it does NOT silence the undeclared-import finding it would have masked",
      has(f, "`requests`", "declared in neither"), f"got {f}")

# ------------------------------------------------------------ 12. pip install shapes

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install -r requirements-tooling.txt PyYAML")})
check("-r does not hide a package named after it on the same line",
      has(f, "installs `PyYAML` inline"), f"got {f}")

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd='pip install "PyYAML>=6"')})
check("a quoted requirement with a specifier is caught", has(f, "inline"), f"got {f}")

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": "name: t\njobs:\n  j:\n    steps:\n      - run: |\n          python -m pip install \\\n            PyYAML\n"})
check("a backslash continuation is joined before matching", has(f, "inline"), f"got {f}")

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install git+https://github.com/yaml/pyyaml.git#egg=PyYAML")})
check("an #egg= fragment resolves to the distribution", has(f, "inline"), f"got {f}")

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install $PKGS")})
check("a run-time-substituted package list is reported, not ignored",
      has(f, "substituted at run time"), f"got {f}")

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="uv pip install PyYAML")})
check("uv pip install is caught too", has(f, "inline"), f"got {f}")

check(
    "pip install . is not read as a package name",
    findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install .")}) == [],
)

check(
    "a bare VCS URL with no #egg= names nothing this guard can resolve",
    findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install git+https://example.com/x.git")}) == [],
)

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install platformio==6.1.19 && pip install PyYAML")})
check("a second pip install after && is matched separately",
      has(f, "installs `PyYAML` inline"), f"got {f}")

f = findings({"a.py": "import yaml\n"}, ALL_MANIFESTS,
             {"w.yml": WF.format(cmd="pip install -i https://example.com/simple PyYAML")})
check("an index-url flag's value is skipped but the package is not",
      has(f, "installs `PyYAML` inline"), f"got {f}")

f = findings({"a.py": "import yaml\n", "test_a.py": "import pytest\n"},
             {**ALL_MANIFESTS,
              "requirements-tooling.txt": "PyYAML==6.0.3\npytest==9.0.2\n",
              "requirements-dev.txt": "-r requirements-tooling.txt\npytest==8.0.0\n"})
check("a pin mismatch between the TOOLING and DEV manifests is caught",
      has(f, "pinned differently", "requirements-dev.txt"), f"got {f}")

# ------------------------------------------------------------ result

print()
if failures:
    print(f"FAIL: {len(failures)} check(s) failed: {', '.join(failures)}")
    sys.exit(1)
print("OK: check_python_deps self-test passed.")
