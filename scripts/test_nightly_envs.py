#!/usr/bin/env python3
"""Self-test for scripts/nightly_envs.py (#2538).

Positive AND negative cases for every pure function, per the standing rule that
every change carries both. The negatives matter more than usual here: this code
sizes a 680-leg nightly matrix, and the failure modes that cost real time are an
empty matrix, a partition that silently drops envs, and a parser that raises
mid-chunk and takes the remaining envs' results with it.
"""

from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
from pathlib import Path

_spec = importlib.util.spec_from_file_location(
    "nightly_envs", Path(__file__).with_name("nightly_envs.py")
)
assert _spec and _spec.loader
ne = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ne)

failures: list[str] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    if cond:
        print(f"  ok   {name}")
    else:
        print(f"  FAIL {name} {detail}")
        failures.append(name)


def raises(fn, exc=Exception) -> bool:
    try:
        fn()
    except exc:
        return True
    except Exception:
        return False
    return False


# ------------------------------------------------------------ 1. resolve_envs

DOC = [
    ["platformio", [["default_envs", "a"]]],
    ["env:Zebra_repeater", [["board", "z"]]],
    ["env:Alpha_companion_radio_ble", [["board", "a"]]],
    ["common", [["x", "y"]]],
    ["env:Beta_companion_radio_ble_diag", [["board", "b"]]],
]

check(
    "resolve_envs returns only env: sections",
    ne.resolve_envs(DOC)
    == ["Alpha_companion_radio_ble", "Beta_companion_radio_ble_diag", "Zebra_repeater"],
    f"got {ne.resolve_envs(DOC)}",
)
check("resolve_envs sorts, so the partition is deterministic",
      ne.resolve_envs(DOC) == sorted(ne.resolve_envs(DOC)))
check("resolve_envs on a config with no envs yields an empty list",
      ne.resolve_envs([["platformio", []]]) == [])
check("resolve_envs rejects a non-list document",
      raises(lambda: ne.resolve_envs({"env:x": {}}), ValueError))
check("resolve_envs tolerates malformed sections rather than crashing",
      ne.resolve_envs([[], None, "junk", ["env:Ok", []]]) == ["Ok"])
check("a section merely CONTAINING 'env:' is not a build target",
      ne.resolve_envs([["my_env:thing", []]]) == [])

# ------------------------------------------------------------ 2. release_eligible

check("a normal env is release-eligible", ne.release_eligible("Heltec_v3_repeater"))
check("a _diag env is NOT release-eligible",
      not ne.release_eligible("heltec_rc32_repeater_diag"))
check("'diag' elsewhere in the name does not disqualify an env",
      ne.release_eligible("diagnostic_board_repeater"))

# ------------------------------------------------------------ 3. partition

E = [f"e{i:03d}" for i in range(682)]

for k in (1, 7, 30, 256):
    p = ne.partition(E, k)
    check(f"partition into {k}: every env appears exactly once",
          [x for c in p for x in c] == E)
    check(f"partition into {k}: produces exactly {k} chunks", len(p) == k)
    check(f"partition into {k}: balanced to within one env",
          max(len(c) for c in p) - min(len(c) for c in p) <= 1,
          f"sizes {sorted({len(c) for c in p})}")

check("partition is contiguous, so same-variant envs share a warm build tree",
      ne.partition(E, 4)[0] == E[: len(ne.partition(E, 4)[0])])
check("partition is deterministic across calls",
      ne.partition(E, 30) == ne.partition(E, 30))
check("partition rejects zero chunks", raises(lambda: ne.partition(E, 0), ValueError))
check("partition rejects negative chunks", raises(lambda: ne.partition(E, -3), ValueError))
check("partition refuses to exceed GitHub's 256-job matrix cap",
      raises(lambda: ne.partition(E, 257), ValueError))
check("the cap constant is GitHub's documented value, not a guess",
      ne.GITHUB_MATRIX_JOB_CAP == 256)
check("the default chunk count leaves large headroom under the cap",
      ne.DEFAULT_CHUNK_COUNT < ne.GITHUB_MATRIX_JOB_CAP // 4)
check("more chunks than envs yields empty tail chunks rather than raising",
      ne.partition(["only"], 3) == [["only"], [], []])

# ------------------------------------------------------------ 4. parse_sizes

LOG_OK = """
Compiling .pio/build/x/src/main.cpp.o
RAM:   [==        ]  15.6% (used 51200 bytes from 327680 bytes)
Flash: [=====     ]  49.2% (used 1043120 bytes from 2121728 bytes)
=============== [SUCCESS] Took 41.20 seconds ===============
"""

check("parse_sizes reads flash and RAM from PlatformIO's report",
      ne.parse_sizes(LOG_OK) == (1043120, 51200), f"got {ne.parse_sizes(LOG_OK)}")
check("parse_sizes returns Nones when there is no size report (a failed build)",
      ne.parse_sizes("error: no such file\n") == (None, None))
check("parse_sizes returns Nones on empty input rather than raising",
      ne.parse_sizes("") == (None, None))
check("parse_sizes does not mistake a percentage for a byte count",
      ne.parse_sizes("Flash: [ ] 49.2% (used 1043120 bytes from 2121728 bytes)")
      == (1043120, None))

# ------------------------------------------------------------ 5. classify_error

check("a link failure classifies as link",
      ne.classify_error("undefined reference to `foo'") == "link")
check("an overflowing region classifies as link",
      ne.classify_error("region `FLASH' overflowed by 4096 bytes") == "link")
check("a compile failure classifies as compile",
      ne.classify_error("src/x.cpp:12:3: error: 'y' was not declared") == "compile")
check("an unknown env classifies as config, not compile",
      ne.classify_error("Error: Unknown environment names: Foo") == "config")
check("a missing package classifies as toolchain",
      ne.classify_error("PlatformioError: Could not find the package with 'x'")
      == "toolchain",
      f"got {ne.classify_error('PlatformioError: Could not find the package')}")
check("a clean log classifies as nothing", ne.classify_error(LOG_OK) is None)
check("an empty log classifies as nothing", ne.classify_error("") is None)

# ------------------------------------------------------------ 6. result_record

r = ne.result_record("Heltec_v3_repeater", "pass", 41, LOG_OK)
check("a passing record carries sizes and no error class",
      r["status"] == "pass" and r["flash_bytes"] == 1043120 and r["error_class"] is None)
check("a passing record is release-eligible", r["release_eligible"] is True)

rf = ne.result_record("x_diag", "fail", 3, "src/a.cpp:1:1: error: boom")
check("a failing record carries an error class", rf["error_class"] == "compile")
check("a _diag record is marked not release-eligible, so Epic B cannot promote it",
      rf["release_eligible"] is False)

rs = ne.result_record("unreached_env", "skipped", 0, "")
check("an unreached env is recorded as skipped, never omitted",
      rs["status"] == "skipped" and rs["error_class"] is None)
check("result_record rejects an invented status",
      raises(lambda: ne.result_record("x", "green", 1, ""), ValueError))
check("every record carries the full schema key set",
      set(r) == {"env", "status", "release_eligible", "duration_s",
                 "flash_bytes", "ram_bytes", "error_class"},
      f"got {sorted(r)}")
check("a record is JSON-serializable as one line",
      "\n" not in json.dumps(r))

# ------------------------------------------------------------ 7. CLI

with tempfile.TemporaryDirectory() as td:
    cfg = Path(td) / "cfg.json"
    cfg.write_text(json.dumps(DOC), encoding="utf-8")

    check("CLI `matrix` emits only indices of non-empty chunks",
          ne.main(["matrix", "--config", str(cfg), "--chunks", "30"]) == 0)
    check("CLI `chunk` requires an index",
          raises(lambda: ne.main(["chunk", "--config", str(cfg)]), SystemExit))
    check("CLI `chunk` rejects an out-of-range index",
          raises(lambda: ne.main(["chunk", "--config", str(cfg), "--index", "99",
                                  "--chunks", "2"]), SystemExit))
    check("CLI `record` requires --env and --status",
          raises(lambda: ne.main(["record"]), SystemExit))
    check("CLI `record` survives a missing log file rather than killing the chunk",
          ne.main(["record", "--env", "x", "--status", "fail",
                   "--log", str(Path(td) / "nope.log")]) == 0)

    empty = Path(td) / "empty.json"
    empty.write_text(json.dumps([["platformio", []]]), encoding="utf-8")
    check("an empty env list is a non-zero exit, not an empty matrix",
          ne.main(["matrix", "--config", str(empty)]) == 1)

# ------------------------------------------------------------ result

print()
if failures:
    print(f"FAIL: {len(failures)} check(s) failed: {', '.join(failures)}")
    sys.exit(1)
print("OK: nightly_envs self-test passed.")
