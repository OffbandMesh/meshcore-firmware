#!/usr/bin/env python3
"""Self-test for build_status_dataset.py (#2973, Epic A of #2737).

Positive and negative, per the standing rule. The negative half is the point: this
generator's whole value is that it REFUSES to emit rather than publishing a document
that reads as a healthy empty fleet, and a refusal that cannot be observed is a
refusal nobody should rely on.

THE CASE THAT MATTERS MOST
--------------------------
`ingests a survey from a run whose conclusion is failure`. Every scheduled nightly
since 2026-12-28 concludes `failure` while still producing a valid artifact, so a
conclusion filter anywhere in the ingest path blanks the dashboard silently. That test
is there to break if anyone adds one.

A NOTE ON THE LEAK FIXTURES
---------------------------
The fake token and RFC1918 address below are ASSEMBLED FROM PIECES at runtime rather
than written as literals. Two reasons, both practical: the repo's pre-push secret grep
would flag a literal, and GitHub push protection rejects a push carrying a
provider-pattern secret at the remote -- a test fixture included. Nothing is hidden by
this; the values are synthetic and the assembly is right here in the open.

Run: python scripts/test_build_status_dataset.py
"""
from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_status_dataset as gen  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parent.parent

PASSES = 0
FAILURES: list[str] = []


def expect(name: str, condition: bool, detail: str = "") -> None:
    global PASSES
    if condition:
        PASSES += 1
    else:
        FAILURES.append(f"{name}{(': ' + detail) if detail else ''}")


# ─── Fixtures ─────────────────────────────────────────────────────────────────

GENERATED = "2026-12-31T18:00:00+00:00"


def survey(**over) -> dict:
    doc = {
        "schema": 1,
        "run_id": "52990972427",
        "commit": "a" * 40,
        "timestamp": "2026-12-31T16:27:32+00:00",
        "chunks": 12,
        "only_chunk": None,
        "summary": {
            "total": 3, "pass": 1, "fail": 1, "skipped": 1,
            "release_eligible_pass": 1,
            "by_error_class": {"compile": 1},
        },
        "notes": [],
        "results": [
            {"env": "RAK_4631_repeater", "status": "pass", "release_eligible": True,
             "duration_s": 42, "flash_bytes": 100, "ram_bytes": 10, "error_class": None},
            {"env": "heltec_rcc6_repeater_display", "status": "fail", "release_eligible": True,
             "duration_s": 9, "flash_bytes": None, "ram_bytes": None, "error_class": "compile"},
            {"env": "Xiao_C6_repeater_", "status": "skipped", "release_eligible": True,
             "duration_s": 0, "flash_bytes": None, "ram_bytes": None, "error_class": None},
        ],
    }
    doc.update(over)
    return doc


def releases(extra: list | None = None) -> list:
    base = [
        {"tag_name": "offband-v1.7.1", "published_at": "2026-11-10T00:00:00Z",
         "prerelease": False, "assets": [
             {"name": "RAK_4631_repeater-v1.7.1-abc1234.zip", "download_count": 7},
             {"name": "Heltec_v3_companion_radio_ble-v1.7.1-abc1234.bin", "download_count": 5},
         ]},
    ]
    return base + (extra or [])


def write(tmp: Path, name: str, payload) -> Path:
    p = tmp / name
    p.write_text(json.dumps(payload) if not isinstance(payload, str) else payload,
                 encoding="utf-8")
    return p


def run(tmp: Path, *, surv=None, rels=None, previous: Path | None = None,
        out_name: str = "out.json") -> tuple[int, Path]:
    """Run main() end to end on fixtures. Returns `(exit code, output path)`."""
    sp = surv if isinstance(surv, Path) else write(tmp, "survey.json", surv if surv is not None else survey())
    rp = rels if isinstance(rels, Path) else write(tmp, "releases.json", rels if rels is not None else releases())
    out = tmp / out_name
    argv = ["--survey", str(sp), "--releases", str(rp), "--out", str(out),
            "--generated", GENERATED]
    if previous:
        argv += ["--previous", str(previous)]
    return gen.main(argv), out


# ─── Tests ────────────────────────────────────────────────────────────────────


def test_golden(tmp: Path) -> None:
    code, out = run(tmp)
    expect("well-formed input exits 0", code == 0, f"exit {code}")
    if code != 0 or not out.is_file():
        expect("well-formed input writes a document", False)
        return
    doc = json.loads(out.read_text(encoding="utf-8"))

    expect("golden: schema", doc.get("schema") == gen.SCHEMA)
    expect("golden: generated is stamped", doc.get("generated") == GENERATED)
    expect("golden: nightly source traced to the run",
           doc["sources"]["nightly"]["run_id"] == "52990972427"
           and doc["sources"]["nightly"]["survey_schema"] == 1
           and "52990972427" in doc["sources"]["nightly"]["run_url"])
    expect("golden: releases source names the API",
           doc["sources"]["releases"]["api"].endswith("/releases"))

    h = doc["build_health"]
    expect("golden: totals come from the survey summary",
           (h["total"], h["pass"], h["fail"], h["skipped"], h["release_eligible_pass"])
           == (3, 1, 1, 1, 1), str(h))
    expect("golden: by_error_class carried through", h["by_error_class"] == {"compile": 1})
    expect("golden: exactly the failing env is listed",
           [r["env"] for r in h["failing"]] == ["heltec_rcc6_repeater_display"], str(h["failing"]))
    expect("golden: the failing row carries board and role",
           h["failing"][0]["board"] == "heltec_rcc6"
           and h["failing"][0]["role"] == "repeater_display",
           str(h["failing"][0]))

    expect("golden: one release", [r["tag"] for r in doc["releases"]] == ["offband-v1.7.1"])
    expect("golden: release downloads summed", doc["releases"][0]["downloads"] == 12)
    expect("golden: asset parsed to board and role",
           any(a["board"] == "RAK_4631" and a["role"] == "repeater"
               for a in doc["releases"][0]["assets"]),
           str(doc["releases"][0]["assets"]))
    expect("golden: history has one row for today",
           doc["history"] == [{"date": "2026-12-31", "total": 3, "pass": 1, "fail": 1,
                               "run_id": "52990972427",
                               "timestamp": "2026-12-31T16:27:32+00:00",
                               # #3020: what these figures count, so a later generator
                               # can tell whether the row is comparable with its own.
                               "basis": gen.COUNTING_BASIS}],
           str(doc["history"]))
    # #2999: one history row dated after the only tag is NOT a baseline. The fixture's
    # release was published 2026-11-10 and history starts 2026-12-31, so nothing here
    # says what the fleet looked like when it shipped. Reporting that row as the
    # baseline would label a day seven weeks later as the figures "as of" the release.
    base = doc["build_health"]["baseline"]
    expect("golden: a tag older than all history yields no baseline",
           base.get("available") is False and base.get("tag") == "offband-v1.7.1",
           str(base))
    expect("golden: and says why, naming the tag date and where history starts",
           "2026-11-10" in base.get("reason", "")
           and "2026-12-31" in base.get("reason", ""), base.get("reason", ""))


def test_survey_absent(tmp: Path) -> None:
    out = tmp / "absent.json"
    code = gen.main(["--survey", str(tmp / "nope.json"),
                     "--releases", str(write(tmp, "r1.json", releases())),
                     "--out", str(out), "--generated", GENERATED])
    expect("absent survey exits non-zero", code != 0, f"exit {code}")
    expect("absent survey writes nothing", not out.exists())


def test_survey_truncated(tmp: Path) -> None:
    full = json.dumps(survey())
    sp = write(tmp, "trunc.json", full[: len(full) // 2])
    code, out = run(tmp, surv=sp, out_name="trunc-out.json")
    expect("truncated survey exits non-zero", code != 0, f"exit {code}")
    expect("truncated survey writes nothing", not out.exists())
    # The message must distinguish "the file was cut short" from "the generator emits
    # bad JSON" -- they send the reader to different places.
    try:
        gen.load_survey(sp)
        expect("truncation is named as truncation", False, "load_survey did not raise")
    except gen.BadInput as exc:
        expect("truncation is named as truncation", "truncat" in str(exc).lower(), str(exc))


def test_unknown_schema(tmp: Path) -> None:
    sp = write(tmp, "schema2.json", survey(schema=2))
    code, out = run(tmp, surv=sp, out_name="schema2-out.json")
    expect("unknown survey schema exits non-zero", code != 0, f"exit {code}")
    expect("unknown survey schema writes nothing", not out.exists())
    try:
        gen.load_survey(sp)
        expect("unknown schema refuses rather than guessing", False, "did not raise")
    except gen.BadInput as exc:
        expect("unknown schema refuses rather than guessing", "schema" in str(exc).lower())


def test_zero_total(tmp: Path) -> None:
    s = survey()
    s["summary"]["total"] = 0
    sp = write(tmp, "zero.json", s)
    code, out = run(tmp, surv=sp, out_name="zero-out.json")
    expect("total=0 exits non-zero", code != 0, f"exit {code}")
    expect("total=0 writes nothing -- never a zero-valued document", not out.exists())


def test_failure_conclusion_still_ingests(tmp: Path) -> None:
    """§1.1. Break this and the dashboard goes blank while looking healthy."""
    runs = [
        {"id": 4, "status": "completed", "conclusion": "failure", "has_survey": True},
        {"id": 3, "status": "completed", "conclusion": "failure", "has_survey": True},
        {"id": 2, "status": "completed", "conclusion": "failure", "has_survey": True},
        {"id": 1, "status": "completed", "conclusion": "success", "has_survey": True},
    ]
    picked = gen.pick_survey_run(runs)
    expect("a failure-conclusion run with an artifact is ingested",
           picked is not None and picked["id"] == 4,
           f"picked {picked}")

    # Non-vacuous: conclusion must make NO difference to the choice. The same runs with
    # every conclusion flipped must select the same run. A filter on conclusion -- in
    # either direction -- breaks exactly this.
    flipped = [dict(r, conclusion="success" if r["conclusion"] == "failure" else "failure")
               for r in runs]
    expect("conclusion changes nothing about which run is chosen",
           gen.pick_survey_run(flipped)["id"] == picked["id"],
           f"{gen.pick_survey_run(flipped)} vs {picked}")
    expect("a conclusion of None is also ingested",
           gen.pick_survey_run([{"id": 5, "status": "completed", "conclusion": None,
                                 "has_survey": True}])["id"] == 5)

    # And the document path itself does not care either: a survey produced by that run
    # builds normally.
    code, out = run(tmp, out_name="failrun-out.json")
    expect("a survey from a failing run produces a document", code == 0 and out.is_file(),
           f"exit {code}")


def test_run_selection_skips_artifactless(tmp: Path) -> None:
    runs = [
        {"id": 9, "status": "completed", "conclusion": "success", "has_survey": False},
        {"id": 8, "status": "in_progress", "conclusion": None, "has_survey": True},
        {"id": 7, "status": "completed", "conclusion": "failure", "has_survey": True},
    ]
    picked = gen.pick_survey_run(runs)
    expect("a run with no artifact is skipped even when it succeeded",
           picked is not None and picked["id"] == 7, f"picked {picked}")
    expect("no completed run with an artifact yields None",
           gen.pick_survey_run([{"id": 1, "status": "completed", "conclusion": "success",
                                 "has_survey": False}]) is None)


def test_leak_scan(tmp: Path) -> None:
    # Assembled, not written literally -- see the module docstring.
    fake_token = "gh" + "p_" + "AbCdEfGhIjKlMnOpQrSt"
    fake_lan = ".".join(("192", "168", "4", "17"))

    for label, planted in (("token", fake_token), ("RFC1918 address", fake_lan)):
        rels = releases([
            {"tag_name": "offband-v1.7.0", "published_at": "2026-11-01T00:00:00Z",
             "prerelease": False,
             "assets": [{"name": f"notes-{planted}.bin", "download_count": 1}]},
        ])
        out = tmp / f"leak-{label[:5]}.json"
        code = gen.main(["--survey", str(write(tmp, f"s-{label[:5]}.json", survey())),
                         "--releases", str(write(tmp, f"r-{label[:5]}.json", rels)),
                         "--out", str(out), "--generated", GENERATED])
        expect(f"a planted {label} in the output exits non-zero", code != 0, f"exit {code}")
        expect(f"a planted {label} writes nothing", not out.exists())

    expect("the scanner is not simply matching everything",
           gen.scan_output(json.dumps({"tag": "offband-v1.7.1", "downloads": 12})) == [])
    # A board legitimately named with an unfortunate word must not trip the field-name
    # rule, which is anchored to JSON keys.
    expect("a value containing 'secret' is not a credential field",
           gen.scan_output(json.dumps({"name": "secret_board-v1.0.0-abc1234.bin"})) == [])


def test_releases_empty(tmp: Path) -> None:
    code, out = run(tmp, rels=[], out_name="norel-out.json")
    expect("an empty releases list exits non-zero", code != 0, f"exit {code}")
    expect("an empty releases list writes nothing", not out.exists())


def test_rolling_separated(tmp: Path) -> None:
    rels = releases([
        {"tag_name": "diag-builds", "published_at": "2026-12-20T00:00:00Z",
         "prerelease": True,
         "assets": [{"name": "RAK_4631_repeater-v1.7.1-abc1234.zip", "download_count": 22}]},
    ])
    code, out = run(tmp, rels=rels, out_name="rolling-out.json")
    expect("rolling fixture exits 0", code == 0, f"exit {code}")
    doc = json.loads(out.read_text(encoding="utf-8"))
    expect("diag-builds lands in rolling",
           [r["tag"] for r in doc["rolling"]] == ["diag-builds"], str(doc["rolling"]))
    expect("diag-builds is absent from releases",
           "diag-builds" not in [r["tag"] for r in doc["releases"]])
    expect("diag-builds contributes 0 to every release total",
           sum(r["downloads"] for r in doc["releases"]) == 12,
           str([(r["tag"], r["downloads"]) for r in doc["releases"]]))
    expect("rolling carries the not-comparable note",
           "not comparable" in doc["rolling"][0]["note"])


def test_tagged_beta_counts(tmp: Path) -> None:
    """A `prerelease` flag is NOT what separates a rolling tag from a real release."""
    rels = releases([
        {"tag_name": "offband-v1.6.0-beta1", "published_at": "2026-10-01T00:00:00Z",
         "prerelease": True,
         "assets": [{"name": "RAK_4631_repeater-v1.6.0-abc1234.zip", "download_count": 30}]},
    ])
    code, out = run(tmp, rels=rels, out_name="beta-out.json")
    expect("tagged beta fixture exits 0", code == 0, f"exit {code}")
    doc = json.loads(out.read_text(encoding="utf-8"))
    expect("a tagged beta lands in releases",
           "offband-v1.6.0-beta1" in [r["tag"] for r in doc["releases"]],
           str([r["tag"] for r in doc["releases"]]))
    expect("a tagged beta is not treated as rolling", doc["rolling"] == [])
    expect("a tagged beta DOES count toward release totals",
           sum(r["downloads"] for r in doc["releases"]) == 42,
           str([(r["tag"], r["downloads"]) for r in doc["releases"]]))
    expect("the prerelease flag is still recorded",
           next(r for r in doc["releases"]
                if r["tag"] == "offband-v1.6.0-beta1")["prerelease"] is True)


def test_drafts_excluded(tmp: Path) -> None:
    """A draft is not published, and the API hands drafts to a caller with push access."""
    rels = releases([
        {"tag_name": "offband-v2.0.0-rc1", "published_at": None, "draft": True,
         "prerelease": True,
         "assets": [{"name": "RAK_4631_repeater-v2.0.0-abc1234.zip", "download_count": 3}]},
    ])
    code, out = run(tmp, rels=rels, out_name="draft-out.json")
    expect("draft fixture exits 0", code == 0, f"exit {code}")
    doc = json.loads(out.read_text(encoding="utf-8"))
    expect("a draft release is absent from the dataset",
           "offband-v2.0.0-rc1" not in [r["tag"] for r in doc["releases"]],
           str([r["tag"] for r in doc["releases"]]))
    expect("a draft contributes nothing to release totals",
           sum(r["downloads"] for r in doc["releases"]) == 12)

    # ...and a payload of nothing BUT drafts must refuse, not emit an empty list.
    only_drafts = [{"tag_name": "x", "draft": True, "prerelease": False, "assets": []}]
    code2, out2 = run(tmp, rels=only_drafts, out_name="alldraft-out.json")
    expect("a payload of nothing but drafts exits non-zero", code2 != 0, f"exit {code2}")
    expect("a payload of nothing but drafts writes nothing", not out2.exists())


def test_erase_assets_labeled(tmp: Path) -> None:
    """The erase images are not built from an env; the flasher catalog calls them `erase`."""
    catalog = gen._sibling("gen_flasher_catalog")
    rels = releases([
        {"tag_name": "offband-v1.7.0", "published_at": "2026-11-01T00:00:00Z",
         "prerelease": False, "assets": [
             {"name": f"{catalog.ERASE_ASSET_STEM}v7.zip", "download_count": 4},
             {"name": catalog.ERASE_LICENSE_ASSET, "download_count": 1},
             {"name": "rc32-tester-diag-kit.zip", "download_count": 2},
         ]},
    ])
    code, out = run(tmp, rels=rels, out_name="erase-out.json")
    expect("erase fixture exits 0", code == 0, f"exit {code}")
    doc = json.loads(out.read_text(encoding="utf-8"))
    by_name = {a["name"]: a for r in doc["releases"] for a in r["assets"]}
    expect("an erase image is labeled role=erase",
           by_name[f"{catalog.ERASE_ASSET_STEM}v7.zip"]["role"] == "erase",
           str(by_name.get(f"{catalog.ERASE_ASSET_STEM}v7.zip")))
    expect("the erase license notice is labeled role=erase",
           by_name[catalog.ERASE_LICENSE_ASSET]["role"] == "erase")
    expect("an erase image has no board -- it is per-softdevice",
           by_name[f"{catalog.ERASE_ASSET_STEM}v7.zip"]["board"] is None)
    # A genuine one-off bundle stays unlabeled rather than being forced into a role.
    expect("a one-off bundle is left unlabeled, not guessed at",
           by_name["rc32-tester-diag-kit.zip"]["role"] is None)


def test_summary_and_rows_must_agree(tmp: Path) -> None:
    """A summary the rows do not support is the "plausible but wrong" failure class.

    Every case here produced a publishable document before the adversarial review.
    """
    def refuses(label: str, mutate) -> None:
        s = survey()
        mutate(s)
        sp = write(tmp, f"incons-{label[:12].replace(' ', '-')}.json", s)
        code, out = run(tmp, surv=sp, out_name=f"incons-{label[:12].replace(' ', '-')}-out.json")
        expect(f"refuses: {label}", code != 0 and not out.exists(), f"exit {code}")

    def drop_failing_rows(s):
        # Everything else stays self-consistent -- the counts still add to total and
        # the row count still matches -- so ONLY the fail-count check can catch this.
        # That is the half-written artifact: "84 failing" above an empty list.
        for row in s["results"]:
            if row["status"] == "fail":
                row["status"] = "skipped"
                row["error_class"] = None
        s["summary"]["skipped"] = 2
        s["summary"]["fail"] = 1   # summary still claims the failure
        s["summary"]["pass"] = 0
        s["summary"]["release_eligible_pass"] = 0
    refuses("a failure count the rows do not support", drop_failing_rows)

    refuses("pass+fail+skipped disagreeing with total",
            lambda s: s["summary"].update({"pass": 99}))
    refuses("a null count", lambda s: s["summary"].update({"fail": None}))
    refuses("a negative count", lambda s: s["summary"].update({"fail": -1}))
    refuses("more rows than total", lambda s: s["results"].append(dict(s["results"][0])))
    refuses("release-eligible passes exceeding passes",
            lambda s: s["summary"].update({"release_eligible_pass": 99}))

    def duplicate_env(s):
        s["results"][2] = dict(s["results"][0])   # same env twice, total unchanged
    refuses("the same env reported twice", duplicate_env)

    def non_object_row(s):
        s["results"][2] = "RAK_4631_sensor"
    refuses("a non-object result row", non_object_row)

    # ...and the well-formed fixture still passes, so the checks are not simply
    # refusing everything.
    code, out = run(tmp, out_name="still-good.json")
    expect("consistent survey still produces a document", code == 0 and out.is_file())


def test_download_counts_validated(tmp: Path) -> None:
    for label, value in (("a string count", "7"), ("a null count", None),
                         ("a float count", 7.5), ("a negative count", -1),
                         ("a boolean count", True)):
        rels = [{"tag_name": "offband-v1.7.1", "published_at": "2026-11-10T00:00:00Z",
                 "prerelease": False,
                 "assets": [{"name": "RAK_4631_repeater-v1.7.1-abc1234.zip",
                             "download_count": value}]}]
        out = tmp / f"dl-{label[:8].replace(' ', '')}.json"
        code = gen.main(["--survey", str(write(tmp, "s-dl.json", survey())),
                         "--releases", str(write(tmp, f"r-dl-{label[:8].replace(' ', '')}.json", rels)),
                         "--out", str(out), "--generated", GENERATED])
        expect(f"refuses {label} on an asset", code != 0, f"exit {code}")
        expect(f"writes nothing for {label}", not out.exists())


def test_releases_args_paginate() -> None:
    """Without --paginate the API caps at one page and old releases vanish silently."""
    args = gen.releases_args("OffbandMesh/meshcore-firmware")
    expect("the releases call paginates", "--paginate" in args, str(args))
    expect("the releases call asks for whole pages", "per_page=100" in args, str(args))
    # --paginate without per-element jq emits one array PER PAGE, which json.loads
    # cannot read. The jq is what makes the paginated result parseable at all.
    expect("the releases call emits per-element JSON for JSONL parsing",
           ".[]" in args, str(args))


def test_gh_layer_failures() -> None:
    """The gh layer's failure paths, which a real `gh` could not cover."""
    class Proc:
        def __init__(self, rc=0, out="", err=""):
            self.returncode, self.stdout, self.stderr = rc, out, err

    expect("a non-zero gh exit raises BadInput",
           _raises(lambda: gen._gh_json(["api", "x"], runner=lambda *a, **k: Proc(1, "", "boom"))))
    expect("a zero exit with no output raises BadInput -- the cp1252 failure shape",
           _raises(lambda: gen._gh_json(["api", "x"], runner=lambda *a, **k: Proc(0, None))))
    expect("unparseable output raises BadInput",
           _raises(lambda: gen._gh_json(["api", "x"], runner=lambda *a, **k: Proc(0, "{not json"))))

    def timeout_runner(*a, **k):
        raise __import__("subprocess").TimeoutExpired(cmd="gh", timeout=1)
    expect("a hung gh raises BadInput rather than blocking forever",
           _raises(lambda: gen._gh_json(["api", "x"], runner=timeout_runner), "timed out"))

    def missing_runner(*a, **k):
        raise FileNotFoundError("gh")
    expect("a missing gh CLI is named plainly",
           _raises(lambda: gen._gh_json(["api", "x"], runner=missing_runner), "PATH"))

    # JSONL parsing, which is how the paginated releases payload arrives.
    jsonl = '{"tag_name":"a"}\n\n{"tag_name":"b"}\n'
    got = gen._gh_json_lines(["api", "x"], runner=lambda *a, **k: Proc(0, jsonl))
    expect("JSONL output parses, blank lines ignored",
           [r["tag_name"] for r in got] == ["a", "b"], str(got))
    expect("a bad JSONL line raises with its line number",
           _raises(lambda: gen._gh_json_lines(
               ["api", "x"], runner=lambda *a, **k: Proc(0, '{"a":1}\n{oops\n')), "line 2"))

    # Empty JSONL is a legitimate "no items", not a failed call. If this layer refused
    # it, a repo with no releases would report "gh succeeded but returned no output"
    # and hide the domain message that says what an empty release list means here.
    expect("empty JSONL output is an empty list, not an error",
           gen._gh_json_lines(["api", "x"], runner=lambda *a, **k: Proc(0, "")) == [])
    expect("...and the domain layer is what reports it",
           _raises(lambda: gen.releases_view([], None, None), "empty list"))

    # The run-enumeration and download paths take the runner too, so their failures
    # are reachable from a test rather than only from a real network.
    expect("run enumeration surfaces a gh failure",
           _raises(lambda: gen._candidate_runs("o/r", "firmware-base", 5,
                                               runner=lambda *a, **k: Proc(1, "", "nope"))))
    expect("the artifact download maps a missing gh to BadInput",
           _raises(lambda: gen._download_survey("o/r", 1, Path("x"),
                                                runner=missing_runner), "PATH"))
    expect("the artifact download maps a timeout to BadInput",
           _raises(lambda: gen._download_survey("o/r", 1, Path("x"),
                                                runner=timeout_runner), "timed out"))


def _raises(fn, contains: str = "") -> bool:
    """True when `fn` raises BadInput whose message contains `contains`.

    Anything other than BadInput PROPAGATES rather than being swallowed into a False.
    A swallowed TypeError reads as "the behavior under test is missing" when it really
    means the test itself is broken, and those need different fixes.
    """
    try:
        fn()
    except gen.BadInput as exc:
        return contains.lower() in str(exc).lower()
    return False


def test_history_date_from_survey(tmp: Path) -> None:
    """A run that crosses midnight must not stamp tomorrow's date on tonight's survey."""
    s = survey(timestamp="2026-12-31T23:55:00+00:00")
    # The run itself finishes after midnight.
    date = gen.history_date(s, "2027-01-01T00:00:02+00:00")
    expect("the history date comes from the survey, not the clock",
           date == "2026-12-31", date)

    sp = write(tmp, "midnight.json", s)
    out = tmp / "midnight-out.json"
    code = gen.main(["--survey", str(sp),
                     "--releases", str(write(tmp, "r-mid.json", releases())),
                     "--out", str(out), "--generated", "2027-01-01T00:00:02+00:00"])
    expect("the midnight run exits 0", code == 0, f"exit {code}")
    doc = json.loads(out.read_text(encoding="utf-8"))
    expect("the row is filed under the night that was measured",
           doc["history"][-1]["date"] == "2026-12-31", str(doc["history"]))
    expect("`generated` still records when the run happened",
           doc["generated"] == "2027-01-01T00:00:02+00:00")

    # A survey with no usable timestamp degrades to the run's own date rather than
    # failing -- history is a convenience panel, not a reason to refuse the document.
    expect("a survey with no timestamp falls back to the run date",
           gen.history_date(survey(timestamp=None), GENERATED) == "2026-12-31")
    expect("a survey with a junk timestamp falls back to the run date",
           gen.history_date(survey(timestamp="yesterday"), GENERATED) == "2026-12-31")
    # A hyphen-position check would accept this as a date and file a row under
    # "abcd-ef-gh". The date is parsed, not pattern-matched.
    expect("a hyphen-shaped non-date is rejected, not filed as a date",
           gen.history_date(survey(timestamp="abcd-ef-ghi"), GENERATED) == "2026-12-31")
    expect("an impossible date is rejected",
           gen.history_date(survey(timestamp="2026-13-45T00:00:00Z"), GENERATED)
           == "2026-12-31")


def test_history_append_only(tmp: Path) -> None:
    prior = {
        "schema": 1,
        "history": [
            {"date": "2026-12-29", "total": 685, "pass": 600, "fail": 85},
            {"date": "2026-12-30", "total": 687, "pass": 602, "fail": 85},
        ],
    }
    pp = write(tmp, "previous.json", prior)
    code, out = run(tmp, previous=pp, out_name="hist-out.json")
    expect("history fixture exits 0", code == 0, f"exit {code}")
    doc = json.loads(out.read_text(encoding="utf-8"))
    expect("history appends exactly one row", len(doc["history"]) == 3, str(doc["history"]))
    expect("existing history rows are byte-identical",
           doc["history"][:2] == prior["history"], str(doc["history"][:2]))
    expect("the appended row is today's", doc["history"][-1]["date"] == "2026-12-31")

    # Idempotent: a second run on the same day replaces today's row rather than
    # adding a duplicate, and still leaves every earlier row alone.
    again = gen.append_history(doc, "2026-12-31", {"total": 3, "pass": 1, "fail": 1})
    expect("a same-day rerun does not duplicate today's row", len(again) == 3, str(again))
    expect("a same-day rerun leaves earlier rows alone", again[:2] == prior["history"])

    # An unreadable previous dataset must be loud, not silently a fresh history.
    bad = write(tmp, "bad-previous.json", "{not json")
    try:
        gen._read_optional(str(bad))
        expect("an unreadable previous dataset raises", False, "did not raise")
    except gen.BadInput as exc:
        expect("an unreadable previous dataset raises", "history" in str(exc).lower(), str(exc))
    expect("an absent previous dataset is the first-run path",
           gen._read_optional(str(tmp / "never-existed.json")) is None)

    # Unsorted or oddly-shaped prior rows must come back ordered, with nothing lost.
    messy = {"history": [
        {"date": "2026-12-30", "total": 687, "pass": 602, "fail": 85},
        {"date": "2026-12-28", "total": 680, "pass": 598, "fail": 82},
        "not a row",
        {"date": "2026-12-29", "total": 685, "pass": 600, "fail": 85},
    ]}
    rows = gen.append_history(messy, "2026-12-31", {"total": 3, "pass": 1, "fail": 1})
    expect("prior rows are returned in date order",
           [r["date"] for r in rows]
           == ["2026-12-28", "2026-12-29", "2026-12-30", "2026-12-31"],
           str([r.get("date") for r in rows]))
    expect("a non-object prior row is dropped rather than published",
           all(isinstance(r, dict) for r in rows))


def test_env_parsing() -> None:
    cases = {
        "RAK_4631_repeater": ("RAK_4631", "repeater", []),
        "heltec_rcc6_repeater_display": ("heltec_rcc6", "repeater_display", []),
        "Heltec_v3_companion_radio_ble": ("Heltec_v3", "companion_radio_ble", []),
        "Heltec_E290_companion_ble": ("Heltec_E290", "companion_ble", []),
        "Xiao_C6_repeater_": ("Xiao_C6", "repeater", []),
        "heltec_rcc6_companion_observer_wifi_diag":
            ("heltec_rcc6", "companion_observer_wifi", ["diag"]),
        "Heltec_v4_companion_radio_ble_gui_diag":
            ("Heltec_v4", "companion_radio_ble", ["diag", "gui"]),
        "RAK_4631_sensor": ("RAK_4631", "sensor", []),
        # Retired, but the 1.5.0 betas still carry its assets. See ENV_MODIFIERS.
        "heltec_rc32_companion_radio_ble_testdiag":
            ("heltec_rc32", "companion_radio_ble", ["testdiag"]),
        "heltec_rc32_repeater_testdiag": ("heltec_rc32", "repeater", ["testdiag"]),

        # ── #2997: the forms that published with no board at all ──────────────
        # Capitalized role. Only the match is case-blind; the role comes back
        # canonical, so the dashboard never shows `Repeater` and `repeater` as two.
        "Ebyte_EoRa-S3_Repeater": ("Ebyte_EoRa-S3", "repeater", []),
        "ThinkNode_M5_Repeater": ("ThinkNode_M5", "repeater", []),
        # Roles that were simply absent from the list.
        "ThinkNode_M5_companion_radio_serial":
            ("ThinkNode_M5", "companion_radio_serial", []),
        "ThinkNode_M7_companion_radio_ethernet":
            ("ThinkNode_M7", "companion_radio_ethernet", []),
        # Alias spellings resolve to the canonical role, NOT to a role of their own.
        "Generic_ESPNOW_repeatr": ("Generic_ESPNOW", "repeater", []),
        "Generic_ESPNOW_room_svr": ("Generic_ESPNOW", "room_server", []),
        # A bridge is a modifier on a repeater, not a role. This is the case most
        # likely to regress: read as a role it would scatter 13 repeaters across
        # three pivot rows, which is exactly what #2995's pivot exists to avoid.
        "Heltec_ct62_repeater_bridge_espnow":
            ("Heltec_ct62", "repeater", ["bridge_espnow"]),
        "RAK_11310_repeater_bridge_rs232":
            ("RAK_11310", "repeater", ["bridge_rs232"]),
        "LilyGo_T3S3_sx1262_repeater_bridge_espnow":
            ("LilyGo_T3S3_sx1262", "repeater", ["bridge_espnow"]),
        # Capitalized role AND a bridge, with a trailing underscore elsewhere in the
        # family. Both transformations have to compose.
        "ThinkNode_M5_Repeater_bridge_espnow":
            ("ThinkNode_M5", "repeater", ["bridge_espnow"]),
        "nibble_zero_connect_repeater_bridge_espnow_":
            ("nibble_zero_connect", "repeater", ["bridge_espnow"]),
    }
    for env, want in cases.items():
        got = gen.split_env(env)
        expect(f"split_env({env})", got == want, f"got {got}, want {want}")

    # Longest match, tested BEHAVIORALLY. Asserting ROLE_SUFFIXES equals itself sorted
    # is a tautology -- it is built with that sort -- and would pass however badly
    # split_env matched. This instead asserts no shorter role shadows a longer one: for
    # every role, a board plus that role resolves to exactly that role.
    for role in gen.ROLE_SUFFIXES:
        got_board, got_role, _ = gen.split_env(f"someboard_{role}")
        expect(f"role {role} is not shadowed by a shorter one",
               (got_board, got_role) == ("someboard", role),
               f"got board={got_board!r} role={got_role!r}")

    expect("an unrecognized env yields no role rather than a wrong one",
           gen.split_env("some_future_board_teleporter") == (None, None, []))


def _declared_envs() -> dict[str, bool]:
    """`{env_name: is_platform_native}` read from the real platformio.ini tree.

    Regex rather than configparser: platformio.ini uses `${section.key}` and
    `${sysenv.VAR}` interpolation that configparser refuses, and two of its
    `extra_configs` entries are host-local paths that do not exist in CI. Board envs
    live in `variants/*/platformio.ini`.

    `extends` is followed. Four native envs -- `native_gui_bench_opt`,
    `native_gui_lock_lit`, `native_gui_shell_lit`, `native_heltec_v4_r8_gui` --
    declare no `platform` of their own and inherit it from the env they extend. A
    first version of this helper read only each section's own lines and reported them
    as firmware, which is precisely the mistake the test below exists to catch.
    """
    own: dict[str, bool] = {}
    parent: dict[str, str] = {}
    files = [REPO_ROOT / "platformio.ini"]
    files += sorted(REPO_ROOT.glob("variants/*/platformio.ini"))
    for path in files:
        if not path.is_file():
            continue
        current: str | None = None
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            stripped = line.strip()
            if stripped.startswith("[") and stripped.endswith("]"):
                section = stripped[1:-1]
                current = section[4:] if section.startswith("env:") else None
                if current:
                    own.setdefault(current, False)
                continue
            if not current:
                continue
            flat = stripped.replace(" ", "")
            if flat == "platform=native":
                own[current] = True
            elif flat.startswith("extends=env:"):
                # PlatformIO allows `extends = env:a, env:b`. The tree does not use it
                # today (checked), but reading it as one parent named "a,env:b"
                # resolves to nothing and would silently call a native env firmware --
                # the same class of silent miss this parser exists to catch.
                parent[current] = [p[len("env:"):] if p.startswith("env:") else p
                                   for p in flat[len("extends="):].split(",") if p]

    def resolve(env: str, seen: frozenset[str] = frozenset()) -> bool:
        if own.get(env):
            return True
        # Native via ANY parent: one native base is enough to make the env a host test.
        return any(up not in seen and resolve(up, seen | {env})
                   for up in parent.get(env) or [])

    return {env: resolve(env) for env in own}


def test_host_test_envs() -> None:
    """#2997: host unit-test envs are not boards, and the convention is enforced.

    `is_host_test_env` is name-based so the generator still works against an archived
    survey whose env set no longer matches this checkout. That is only safe if the
    name convention actually holds, so this asserts it against the real config rather
    than trusting it -- in both directions. The dangerous direction is a BOARD whose
    name begins `native`: it would be silently dropped from the fleet figures.
    """
    declared = _declared_envs()
    expect("platformio.ini declares envs at all", len(declared) > 100,
           f"found {len(declared)}")

    native = {e for e, is_native in declared.items() if is_native}
    expect("platform = native envs exist to be excluded", len(native) >= 15,
           f"found {len(native)}")

    missed = sorted(e for e in native if not gen.is_host_test_env(e))
    expect("every platform = native env is recognized as a host test env",
           not missed, f"not recognized: {missed}")

    wrong = sorted(e for e, is_native in declared.items()
                   if not is_native and gen.is_host_test_env(e))
    expect("no firmware env is mistaken for a host test env",
           not wrong, f"would be silently dropped from the fleet figures: {wrong}")

    # Before #2997 this resolved to a board literally called `native`.
    expect("native_kiss_modem is not a board called native",
           gen.split_env("native_kiss_modem") == (None, None, []),
           f"got {gen.split_env('native_kiss_modem')}")
    expect("the bare native env is not a board",
           gen.split_env("native") == (None, None, []))
    # A board whose name merely STARTS with the letters is not a host test env.
    expect("a board named nativeboard_repeater is still a board",
           gen.split_env("nativeboard_repeater") == ("nativeboard", "repeater", []),
           f"got {gen.split_env('nativeboard_repeater')}")


def test_health_excludes_host_tests() -> None:
    """#2997: the headline figures are firmware-only, and the rest is visible."""
    rows = [
        {"env": "RAK_4631_repeater", "status": "pass", "release_eligible": True},
        {"env": "Heltec_v3_repeater", "status": "fail", "release_eligible": True,
         "error_class": "compile"},
        # Host tests: one passing, one "failing" only because the nightly builds it
        # with `pio run` (#3007).
        {"env": "native", "status": "pass", "release_eligible": True},
        {"env": "native_lvgl", "status": "fail", "release_eligible": True,
         "error_class": "link"},
    ]
    doc = survey(results=rows, summary={
        "total": 4, "pass": 2, "fail": 2, "skipped": 0,
        "release_eligible_pass": 2,
        "by_error_class": {"compile": 1, "link": 1},
    })
    health = gen.build_health(doc)

    expect("total counts firmware only", health["total"] == 2, f"{health['total']}")
    expect("pass counts firmware only", health["pass"] == 1, f"{health['pass']}")
    expect("fail counts firmware only", health["fail"] == 1, f"{health['fail']}")
    # The survey called both passing envs release-eligible, because that flag is
    # `not env.endswith("_diag")` and a host test env passes it.
    expect("release-eligible pass is recomputed firmware-only",
           health["release_eligible_pass"] == 1,
           f"{health['release_eligible_pass']}")
    expect("the link class was entirely host tests",
           health["by_error_class"] == {"compile": 1},
           f"{health['by_error_class']}")
    expect("no host test env appears among the failures",
           all(not gen.is_host_test_env(r["env"]) for r in health["failing"]))
    expect("every failing firmware env has a board",
           all(r["board"] for r in health["failing"]),
           f"{[r for r in health['failing'] if not r['board']]}")

    host = health["host_tests"]
    expect("host tests are set aside, not dropped",
           (host["total"], host["pass"], host["fail"]) == (2, 1, 1),
           f"{host}")
    expect("host test failures keep their error class",
           host["by_error_class"] == {"link": 1}, f"{host['by_error_class']}")
    expect("the exclusion says why", "#3007" in host["excluded_because"])

    expect("the survey's own figures are carried verbatim",
           health["survey"]["fail"] == 2 and health["survey"]["total"] == 4,
           f"{health['survey']}")

    # A summary that disagrees with its own rows must stop the run, not publish one of
    # two numbers that contradict each other.
    bad = survey(results=rows, summary={
        "total": 4, "pass": 2, "fail": 3, "skipped": 0,
        "release_eligible_pass": 2, "by_error_class": {"compile": 1, "link": 1},
    })
    try:
        gen.build_health(bad)
    except gen.BadInput as exc:
        expect("a summary contradicting its rows is refused", "fail=3" in str(exc),
               str(exc))
    else:
        expect("a summary contradicting its rows is refused", False, "no raise")


def test_backfill_ignores_conclusion() -> None:
    """#2999 / §1.1: a run's conclusion must never decide whether it is ingested.

    Every scheduled nightly since 2026-12-28 concludes `failure` and every one carries
    a valid artifact. If the backfill ever filters on conclusion, it gathers nothing
    and the page shows no trend at all -- so this asserts the same days are recovered
    with every conclusion set to `failure` as with every one set to `success`.
    """
    runs = [{"id": 3, "date": "2026-12-30", "conclusion": "failure"},
            {"id": 2, "date": "2026-12-29", "conclusion": "failure"},
            {"id": 1, "date": "2026-12-28", "conclusion": "failure"}]

    def fetcher(tmpdir: Path):
        def fetch(run):
            p = tmpdir / f"s{run['id']}.json"
            p.write_text(json.dumps(survey(results=[
                {"env": "RAK_4631_repeater", "status": "pass", "release_eligible": True},
                {"env": "Heltec_v3_repeater", "status": "fail", "release_eligible": True,
                 "error_class": "compile"},
            ], summary={"total": 2, "pass": 1, "fail": 1, "skipped": 0,
                        "release_eligible_pass": 1,
                        "by_error_class": {"compile": 1}})), encoding="utf-8")
            return p
        return fetch

    with tempfile.TemporaryDirectory() as td:
        tmpdir = Path(td)
        rows, skipped = gen.backfill_history(set(), runs, fetcher(tmpdir))
        expect("all-failure runs are still ingested",
               [r["date"] for r in rows] == ["2026-12-30", "2026-12-29", "2026-12-28"],
               f"rows={rows} skipped={skipped}")
        expect("backfilled rows carry firmware figures",
               all((r["total"], r["pass"], r["fail"]) == (2, 1, 1) for r in rows),
               str(rows))
        expect("backfilled rows name their run", [r["run_id"] for r in rows] == [3, 2, 1])

        # Same runs, every conclusion flipped to success: identical result.
        flipped = [dict(r, conclusion="success") for r in runs]
        rows2, _ = gen.backfill_history(set(), flipped, fetcher(tmpdir))
        expect("conclusion does not change what is ingested",
               [r["date"] for r in rows] == [r["date"] for r in rows2])

        # A date already in history is never recomputed, so a row outlives its
        # artifact expiring.
        rows3, _ = gen.backfill_history({"2026-12-29"}, runs, fetcher(tmpdir))
        expect("a date already in history is not refetched",
               [r["date"] for r in rows3] == ["2026-12-30", "2026-12-28"], str(rows3))


def test_backfill_records_what_it_skipped() -> None:
    """A day that cannot be recovered is recorded, never substituted."""
    runs = [{"id": 9, "date": "2026-12-20", "conclusion": "failure"}]

    def fetch(run):
        raise gen.BadInput(f"run {run['id']} has no unexpired nightly-results artifact")

    rows, skipped = gen.backfill_history(set(), runs, fetch)
    expect("an unrecoverable day yields no row", rows == [], str(rows))
    expect("the skipped day is recorded with its reason",
           len(skipped) == 1 and skipped[0]["date"] == "2026-12-20"
           and "unexpired" in skipped[0]["reason"], str(skipped))

    # And it is never filled in from a neighbouring day.
    merged, _ = gen.merge_backfilled([{"date": "2026-12-19", "total": 5, "pass": 5,
                                       "fail": 0, "run_id": 8,
                                       "basis": gen.COUNTING_BASIS}], rows)
    expect("a skipped day is not borrowed from its neighbour",
           [r["date"] for r in merged] == ["2026-12-19"], str(merged))


def test_merge_backfilled_is_append_only() -> None:
    """An existing row is never rewritten -- that is what makes rows outlive artifacts.

    This is the REGRESSION GUARD for #3020's exception. #3020 lets a row on an OLDER
    basis be superseded; if that ever widens to rows on the current basis, a run whose
    artifact had expired would blank a day that used to have figures and the trend would
    rewrite itself silently. The row below is on the current basis, so it must win even
    though the backfill offers wildly different figures for the same date.
    """
    existing = [{"date": "2026-12-30", "total": 687, "pass": 603, "fail": 84,
                 "run_id": "A", "basis": gen.COUNTING_BASIS}]
    extra = [{"date": "2026-12-30", "total": 1, "pass": 1, "fail": 0, "run_id": "B",
              "basis": gen.COUNTING_BASIS},
             {"date": "2026-12-29", "total": 670, "pass": 600, "fail": 70, "run_id": "C",
              "basis": gen.COUNTING_BASIS}]
    merged, corrected = gen.merge_backfilled(existing, extra)
    expect("the published row wins over a backfilled one for the same date",
           merged[-1] == existing[0], str(merged))
    expect("a genuinely new date is added", len(merged) == 2 and
           merged[0]["date"] == "2026-12-29", str(merged))
    expect("nothing is reported as corrected", corrected == [], str(corrected))


def test_a_row_on_an_older_basis_is_recomputed() -> None:
    """#3020: a published row that counts something else is replaced, and said so.

    The live case, with the real figures. `2026-12-31` was published as 687/603/84
    before #2997 stopped counting the `native*` host-test envs; the same artifact
    recomputes to 670/603/67. Carried forward, the series reads 84 -> 84 -> 67 and
    credits the next day with a 17-failure improvement that happened the day before.
    """
    published = [
        {"date": "2026-12-30", "total": 670, "pass": 586, "fail": 84, "run_id": "30",
         "basis": gen.COUNTING_BASIS},
        {"date": "2026-12-31", "total": 687, "pass": 603, "fail": 84},  # no basis
    ]
    recomputed = [{"date": "2026-12-31", "total": 670, "pass": 603, "fail": 67,
                   "run_id": "31", "timestamp": "2026-12-31T16:27:32+00:00",
                   "basis": gen.COUNTING_BASIS}]
    merged, corrected = gen.merge_backfilled(published, recomputed)

    expect("the row on the older basis is superseded",
           len(merged) == 2 and merged[1]["fail"] == 67 and merged[1]["total"] == 670,
           str(merged))
    expect("the recomputed row is on the current basis, so it is final hereafter",
           gen._row_is_comparable(merged[1]), str(merged[1]))
    expect("its comparable neighbour is untouched", merged[0] == published[0],
           str(merged[0]))

    # The correction is REPORTED. Rewriting a published figure with no record of
    # having done so is the thing the review objected to, and it was right: a reader
    # cannot otherwise tell a correction from a regression.
    expect("exactly the corrected day is reported",
           len(corrected) == 1 and corrected[0]["date"] == "2026-12-31",
           str(corrected))
    expect("the report carries the old figures and the new",
           corrected[0]["was"] == {"total": 687, "pass": 603, "fail": 84}
           and corrected[0]["now"] == {"total": 670, "pass": 603, "fail": 67},
           str(corrected))
    expect("and names both bases, the old one being absent",
           corrected[0]["basis_was"] is None
           and corrected[0]["basis_now"] == gen.COUNTING_BASIS, str(corrected))

    # Idempotent: having been corrected once, the day is never recomputed again --
    # which is what bounds this to a one-time correction per basis change rather than
    # a standing licence to rewrite published figures.
    again, again_corrected = gen.merge_backfilled(
        merged, [dict(recomputed[0], fail=999)])
    expect("a second pass does not touch the now-comparable row",
           again[1]["fail"] == 67, str(again))
    expect("and reports no correction", again_corrected == [], str(again_corrected))


def test_a_stale_row_survives_an_unavailable_artifact() -> None:
    """#3020, the negative case: no replacement in hand means KEEP, never drop.

    A day whose artifact has expired cannot be recomputed. Blanking it would lose a
    real surveyed day from the trend to fix a smaller problem, so the stale row stays.
    The figures then remain as published -- the honest outcome, since nothing better
    exists -- and no correction is claimed.
    """
    published = [{"date": "2026-10-01", "total": 600, "pass": 520, "fail": 80}]
    merged, corrected = gen.merge_backfilled(published, [])
    expect("an unreplaceable row on an old basis is kept, not dropped",
           merged == published, str(merged))
    expect("and no correction is reported for it", corrected == [], str(corrected))

    # And a replacement for some OTHER day must not be mistaken for this one's.
    merged, corrected = gen.merge_backfilled(
        published, [{"date": "2026-10-02", "total": 601, "pass": 521, "fail": 80,
                     "run_id": "X", "basis": gen.COUNTING_BASIS}])
    expect("the stale row is kept and the other day is appended",
           len(merged) == 2 and merged[0] == published[0]
           and merged[1]["date"] == "2026-10-02", str(merged))
    expect("appending a new day is not a correction", corrected == [], str(corrected))


def test_a_duplicated_date_is_replaced_once() -> None:
    """A duplicate inherited from a corrupted publish must not become two.

    `append_history` dedupes only TODAY's date, so a duplicate in the published file
    reaches here. Replacing every occurrence would put one object in the series twice
    and turn one bad row into two. Raised by the #3020 review.
    """
    published = [{"date": "2026-12-31", "total": 687, "pass": 603, "fail": 84},
                 {"date": "2026-12-31", "total": 687, "pass": 603, "fail": 84}]
    recomputed = [{"date": "2026-12-31", "total": 670, "pass": 603, "fail": 67,
                   "run_id": "31", "basis": gen.COUNTING_BASIS}]
    merged, corrected = gen.merge_backfilled(published, recomputed)
    expect("the row count does not grow", len(merged) == 2, str(merged))
    expect("the recomputed row appears exactly once",
           sum(1 for r in merged if r.get("run_id") == "31") == 1, str(merged))
    expect("one correction is reported, not two", len(corrected) == 1, str(corrected))


def test_comparable_is_the_stamped_basis_not_the_run_id() -> None:
    """A row is comparable iff its stamped basis equals `COUNTING_BASIS`.

    Asserted directly because the first version of this fix keyed on `run_id`
    presence. That identifies the one stranded row today and answers the wrong
    question: it asks whether a row is old, not whether it counts the same things, so
    the NEXT change to the counted set would strand its own rows undetected. A row
    with a run_id and the wrong basis must NOT be comparable -- that case is the whole
    difference between the two designs.
    """
    expect("the current basis makes it comparable",
           gen._row_is_comparable({"date": "d", "basis": gen.COUNTING_BASIS}))
    expect("an older basis does not",
           not gen._row_is_comparable({"date": "d", "basis": gen.COUNTING_BASIS - 1}))
    expect("a newer basis does not either -- it is equally incomparable",
           not gen._row_is_comparable({"date": "d", "basis": gen.COUNTING_BASIS + 1}))
    expect("no basis does not",
           not gen._row_is_comparable({"date": "d"}))
    expect("a run_id does NOT substitute for a basis",
           not gen._row_is_comparable({"date": "d", "run_id": "52990972427"}))
    expect("nor does a run_id plus a stale basis",
           not gen._row_is_comparable({"date": "d", "run_id": "1", "basis": 1}))
    expect("a timestamp alone does not",
           not gen._row_is_comparable({"date": "d",
                                       "timestamp": "2026-12-31T16:27:32+00:00"}))
    expect("a string basis does not match the int",
           not gen._row_is_comparable({"date": "d", "basis": str(gen.COUNTING_BASIS)}))
    expect("a non-dict does not", not gen._row_is_comparable("2026-12-31"))


def test_stale_days_are_offered_to_the_backfill() -> None:
    """The gate that decides WHICH days get recomputed, asserted directly.

    `merge_backfilled` can only replace a row if the backfill fetched that day, and the
    backfill only fetches days absent from this set. Get this wrong -- filter on the
    wrong predicate, or on nothing -- and the correction never runs, while every
    assertion about `merge_backfilled` still passes. That gap is what the #3020 review
    found, and it existed because the expression was inline in `main`.
    """
    previous = {"history": [
        {"date": "2026-12-29", "total": 670, "pass": 586, "fail": 84, "run_id": "29",
         "basis": gen.COUNTING_BASIS},
        {"date": "2026-12-31", "total": 687, "pass": 603, "fail": 84},   # stale
        {"date": "2026-11-02", "total": 600, "pass": 520, "fail": 80,
         "run_id": "x", "basis": gen.COUNTING_BASIS - 1},                # stale too
    ]}
    known = gen.dates_not_needing_recompute(previous, "2027-01-01")

    expect("today is never fetched", "2027-01-01" in known, str(known))
    expect("a comparable day is not fetched", "2026-12-29" in known, str(known))
    expect("a day with no basis IS offered to the backfill",
           "2026-12-31" not in known, str(known))
    expect("so is a day stamped with an older basis",
           "2026-11-02" not in known, str(known))

    expect("no previous dataset leaves only today known",
           gen.dates_not_needing_recompute(None, "2027-01-01") == {"2027-01-01"})
    expect("a previous dataset with no history behaves the same",
           gen.dates_not_needing_recompute({}, "2027-01-01") == {"2027-01-01"})
    expect("a malformed history does not crash the publish",
           gen.dates_not_needing_recompute({"history": "not a list"},
                                           "2027-01-01") == {"2027-01-01"})


def test_every_row_this_generator_writes_carries_the_basis() -> None:
    """Both writers stamp it. If either stops, the correction fires forever.

    `append_history` writes today's row and `backfill_history` writes recovered ones.
    A row from either that lacked a basis would be judged incomparable on the next
    publish and recomputed again -- every single day, burning an artifact fetch per
    day and republishing a "correction" that changes nothing.
    """
    health = {"total": 3, "pass": 2, "fail": 1}
    today = gen.append_history(None, "2027-01-02", health, run_id="7",
                               timestamp="2027-01-02T07:30:00+00:00")
    expect("append_history stamps the basis",
           today[-1].get("basis") == gen.COUNTING_BASIS, str(today))
    expect("and its row is therefore comparable on the next run",
           gen._row_is_comparable(today[-1]), str(today[-1]))

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)

        def fetch(run):
            p = tmp / f"s{run['id']}.json"
            p.write_text(json.dumps(survey(results=[
                {"env": "RAK_4631_repeater", "status": "pass", "release_eligible": True},
            ], summary={"total": 1, "pass": 1, "fail": 0, "skipped": 0,
                        "release_eligible_pass": 1, "by_error_class": {}})),
                encoding="utf-8")
            return p

        rows, skipped = gen.backfill_history(
            set(), [{"id": 9, "date": "2027-01-01", "conclusion": "failure"}], fetch)
    expect("backfill_history stamps the basis too",
           len(rows) == 1 and rows[0].get("basis") == gen.COUNTING_BASIS, str(rows))
    expect("nothing was skipped", skipped == [], str(skipped))


def test_baseline_is_last_tag_of_any_channel() -> None:
    """#2999, owner ruling: "Last tag of any channel is right." NOT last stable.

    This is the assertion most likely to regress to "last stable" unnoticed, because
    that reading is the more conventional one and the tests would otherwise still pass.
    """
    releases = [
        {"tag": "offband-v1.7.1", "published": "2026-11-10T08:09:29Z", "prerelease": False},
        {"tag": "offband-v2.0.0-beta1", "published": "2026-12-20T10:00:00Z",
         "prerelease": True},
        {"tag": "offband-v1.6.0-beta1", "published": "2026-09-01T10:00:00Z",
         "prerelease": True},
    ]
    tag = gen.latest_tag(releases)
    expect("a beta newer than the last stable IS the baseline tag",
           tag and tag["tag"] == "offband-v2.0.0-beta1", str(tag))

    # Order in the payload must not decide it.
    expect("the tag is chosen by date, not by payload order",
           gen.latest_tag(list(reversed(releases)))["tag"] == "offband-v2.0.0-beta1")

    history = [
        {"date": "2026-12-19", "total": 690, "pass": 600, "fail": 90, "run_id": 1},
        {"date": "2026-12-21", "total": 687, "pass": 610, "fail": 77, "run_id": 2},
        {"date": "2026-12-31", "total": 670, "pass": 603, "fail": 67, "run_id": 3},
    ]
    base = gen.baseline_from_history(history, tag)
    expect("the baseline is the first surveyed day ON OR AFTER the tag",
           base.get("available") is True and base.get("date") == "2026-12-21"
           and base.get("fail") == 77, str(base))
    expect("the baseline names the tag it is anchored to",
           base.get("tag") == "offband-v2.0.0-beta1"
           and base.get("source_run") == 2, str(base))


def test_baseline_respects_time_of_day() -> None:
    """A survey that ran BEFORE the tag was cut is never the baseline for it.

    Found by adversarial review, not by a fixture: every fixture happened to put the
    tag on an earlier day than the history rows, so a date-only comparison looked
    right. A release cut late on a day the nightly ran early is an ordinary case.
    """
    tag = {"tag": "offband-v2.0.0", "published": "2026-12-31T23:30:00Z"}
    # Same date as the tag, but measured 22.5 hours before it.
    before = {"date": "2026-12-31", "timestamp": "2026-12-31T01:00:00Z",
              "total": 670, "pass": 600, "fail": 70, "run_id": 1}
    after = {"date": "2027-01-01", "timestamp": "2027-01-01T01:00:00Z",
             "total": 670, "pass": 610, "fail": 60, "run_id": 2}
    reach = {"date": "2026-12-01", "timestamp": "2026-12-01T01:00:00Z",
             "total": 650, "pass": 580, "fail": 70, "run_id": 0}

    base = gen.baseline_from_history([reach, before, after], tag)
    expect("the same-day survey taken before the tag is skipped",
           base.get("available") is True and base.get("source_run") == 2, str(base))

    # The mirror case: same date, measured after the tag, IS the baseline.
    late = dict(before, timestamp="2026-12-31T23:45:00Z", run_id=3)
    base2 = gen.baseline_from_history([reach, late], tag)
    expect("a same-day survey taken after the tag is the baseline",
           base2.get("available") is True and base2.get("source_run") == 3, str(base2))

    # A row with no timestamp (published before the field existed) falls back to
    # STRICTLY LATER BY DATE -- it may lose a day, never pick one before the tag.
    bare = {"date": "2026-12-31", "total": 670, "pass": 600, "fail": 70, "run_id": 4}
    base3 = gen.baseline_from_history([reach, bare], tag)
    expect("a timestampless same-day row is not used",
           base3.get("available") is False, str(base3))

    # Offset spelling must not decide it: these are the same instant.
    expect("Z and +00:00 compare as the same instant",
           gen.baseline_from_history(
               [reach, late], dict(tag, published="2026-12-31T23:30:00+00:00")
           ).get("source_run") == 3)


def test_baseline_absent_says_so() -> None:
    """No baseline must LOOK like no baseline, never like "no change".

    Emitting figures equal to the current ones would render as a flat trend, which is
    a false statement about the fleet rather than a missing one.
    """
    tag = {"tag": "offband-v1.0.0", "published": "2026-01-01T00:00:00Z"}
    history = [{"date": "2026-12-31", "total": 670, "pass": 603, "fail": 67}]
    base = gen.baseline_from_history(history, tag)
    expect("a tag older than all history yields no baseline",
           base.get("available") is False, str(base))
    expect("the reason names the tag, its date and where history starts",
           "offband-v1.0.0" in base["reason"] and "2026-01-01" in base["reason"]
           and "2026-12-31" in base["reason"], base.get("reason", ""))

    # The other direction: history reaches back past the tag, but the tag is newer
    # than the last surveyed day -- the hours between a release and the next nightly.
    fresh = gen.baseline_from_history(
        [{"date": "2026-12-30", "total": 670, "pass": 603, "fail": 67}],
        {"tag": "offband-v2.0.0", "published": "2026-12-31T12:00:00Z"})
    expect("a tag newer than the last survey yields no baseline yet",
           fresh.get("available") is False, str(fresh))
    expect("and says the next nightly will establish it",
           "next nightly" in fresh.get("reason", ""), fresh.get("reason", ""))
    for field in ("total", "pass", "fail"):
        expect(f"an unavailable baseline carries no {field} figure",
               field not in base, str(base))

    expect("no releases at all yields no baseline",
           gen.baseline_from_history(history, None).get("available") is False)
    expect("empty history yields no baseline",
           gen.baseline_from_history([], tag).get("available") is False)


def test_manufacturer_map() -> None:
    """#2998: every board has a maker, and an unknown one is never guessed at."""
    cases = {
        # Vendor-prefixed families, including the casing split that made Heltec look
        # like two manufacturers.
        "Heltec_v3": "Heltec",
        "heltec_v4_r8_tft": "Heltec",
        "Heltec_Wireless_Paper": "Heltec",
        "RAK_4631": "RAKwireless",
        "RAK_WisMesh_Tag": "RAKwireless",
        "LilyGo_T-Echo": "LilyGo",
        "ThinkNode_M7": "Elecrow",
        "nibble_zero_connect": "Retia",
        # Boards whose names do not carry their maker at all.
        "Xiao_nrf52": "Seeed Studio",
        "SenseCap_Solar": "Seeed Studio",
        "WioTrackerL1": "Seeed Studio",
        "t1000e": "Seeed Studio",
        "wio-e5-mini": "Seeed Studio",
        "Tbeam_SX1262": "LilyGo",
        "PicoW": "Raspberry Pi",
        "R1Neo": "MuziWorks",
        "GAT562_Mesh_Watch13": "MTools Tec",
        "KeepteenLT1": "Keepteen",
        # Our own variant settles it: `board = heltec_mesh_pocket`. A RAK WisMesh
        # Pocket also exists, so the name alone does not decide this.
        "Mesh_pocket": "Heltec",
        # A carrier board around somebody else's module is generic, not Ebyte's.
        "Generic_E22_sx1262": gen.MANUFACTURER_UNBRANDED,
        "Generic_ESPNOW": gen.MANUFACTURER_UNBRANDED,
        # Customizing a build is not manufacturing a board (owner ruling 2027-01-01).
        # All three are off-the-shelf ProMicro modules.
        "QCC_Badge": gen.MANUFACTURER_UNBRANDED,
        "OKIMesh_Solar": gen.MANUFACTURER_UNBRANDED,
        "ProMicro": gen.MANUFACTURER_UNBRANDED,
    }
    for board, want in cases.items():
        got = gen.manufacturer_for(board)
        expect(f"manufacturer_for({board})", got == want, f"got {got!r}, want {want!r}")

    expect("no board at all is not the same as an unknown maker",
           gen.manufacturer_for(None) is None and gen.manufacturer_for("") is None)
    # Three distinct states, and the page shows them differently: no board, a board
    # known to be an unbranded module, and a board whose maker nobody has established.
    # Collapsing the last two would say we know something we do not.
    expect("generic and unclassified are not the same value",
           gen.MANUFACTURER_UNBRANDED != gen.MANUFACTURER_UNCLASSIFIED)
    expect("an unknown board is unclassified, not guessed from its leading token",
           gen.manufacturer_for("Acme_Whizzo_9000") == gen.MANUFACTURER_UNCLASSIFIED,
           f"got {gen.manufacturer_for('Acme_Whizzo_9000')!r}")

    # Longest prefix wins, asserted behaviorally rather than by re-sorting the table.
    for prefix, want in gen.BOARD_MANUFACTURER_PREFIXES.items():
        got = gen.manufacturer_for(f"{prefix}_somethingnew")
        expect(f"prefix {prefix} is not shadowed", got == want,
               f"got {got!r}, want {want!r}")


def test_every_dataset_board_is_mapped() -> None:
    """A new board must break a test, not silently shrink a manufacturer's count.

    Read from `.github/release-envs.txt`, the same source
    `test_every_release_env_resolves` uses, so the two gates cannot drift apart: an env
    that resolves to a board is an env whose board must have a maker.
    """
    path = REPO_ROOT / ".github" / "release-envs.txt"
    if not path.is_file():
        expect("release-envs.txt exists", False, str(path))
        return
    unmapped = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        env = line.strip()
        if not env or env.startswith("#"):
            continue
        board, _role, _mods = gen.split_env(env)
        if not board:
            continue
        if board in gen.BOARD_MANUFACTURER_UNKNOWN:
            continue
        if gen.manufacturer_for(board) == gen.MANUFACTURER_UNCLASSIFIED:
            unmapped.add(board)
    expect("every board in the release env set has a manufacturer",
           not unmapped,
           "add these to BOARD_MANUFACTURER_EXACT or _PREFIXES, or to "
           "BOARD_MANUFACTURER_UNKNOWN if the maker genuinely cannot be "
           "established: " + ", ".join(sorted(unmapped)))

    # The unknown list is an admission, not a dumping ground: an entry that the
    # tables now resolve is stale and should be removed, or it hides a real mapping.
    stale = sorted(b for b in gen.BOARD_MANUFACTURER_UNKNOWN
                   if gen.manufacturer_for(b) != gen.MANUFACTURER_UNCLASSIFIED)
    expect("no board is listed as unknown and also mapped",
           not stale, f"remove from BOARD_MANUFACTURER_UNKNOWN: {stale}")


def test_every_release_env_resolves() -> None:
    """A naming change must break a test, not silently mislabel a board on the page."""
    path = REPO_ROOT / ".github" / "release-envs.txt"
    if not path.is_file():
        expect("release-envs.txt is present", False, str(path))
        return
    envs = [ln.strip() for ln in path.read_text(encoding="utf-8").splitlines()
            if ln.strip() and not ln.strip().startswith("#")]
    expect("release-envs.txt yielded envs", len(envs) > 100, f"{len(envs)} envs")
    unresolved = [e for e in envs if gen.split_env(e)[1] is None]
    expect("every release env resolves to a role",
           not unresolved,
           f"{len(unresolved)} unresolved, e.g. {unresolved[:5]}")
    boardless = [e for e in envs if not gen.split_env(e)[0]]
    expect("every release env resolves to a board",
           not boardless, f"{len(boardless)} boardless, e.g. {boardless[:5]}")


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        test_golden(tmp)
        test_survey_absent(tmp)
        test_survey_truncated(tmp)
        test_unknown_schema(tmp)
        test_zero_total(tmp)
        test_failure_conclusion_still_ingests(tmp)
        test_run_selection_skips_artifactless(tmp)
        test_leak_scan(tmp)
        test_releases_empty(tmp)
        test_rolling_separated(tmp)
        test_tagged_beta_counts(tmp)
        test_drafts_excluded(tmp)
        test_erase_assets_labeled(tmp)
        test_summary_and_rows_must_agree(tmp)
        test_download_counts_validated(tmp)
        test_history_date_from_survey(tmp)
        test_history_append_only(tmp)
    test_releases_args_paginate()
    test_gh_layer_failures()
    test_env_parsing()
    test_host_test_envs()
    test_health_excludes_host_tests()
    test_backfill_ignores_conclusion()
    test_backfill_records_what_it_skipped()
    test_merge_backfilled_is_append_only()
    test_a_row_on_an_older_basis_is_recomputed()
    test_a_stale_row_survives_an_unavailable_artifact()
    test_a_duplicated_date_is_replaced_once()
    test_comparable_is_the_stamped_basis_not_the_run_id()
    test_stale_days_are_offered_to_the_backfill()
    test_every_row_this_generator_writes_carries_the_basis()
    test_baseline_is_last_tag_of_any_channel()
    test_baseline_respects_time_of_day()
    test_baseline_absent_says_so()
    test_manufacturer_map()
    test_every_dataset_board_is_mapped()
    test_every_release_env_resolves()

    print(f"{PASSES} passed, {len(FAILURES)} failed")
    for f in FAILURES:
        print(f"  FAIL {f}", file=sys.stderr)
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
