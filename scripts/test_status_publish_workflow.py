#!/usr/bin/env python3
"""Self-test for the status-publish workflow and its guard (#2985, Epic B of #2737).

Positive and negative, per the standing rule. The negative half carries the weight
here, because every invariant this workflow has is a rule about a failure that LOOKS
FINE: the run stays green, the page keeps rendering, and the data quietly stops being
true. A guard whose failure path has never been observed is not a guard.

THE CASE THAT MATTERS MOST
--------------------------
`a conclusion filter is caught wherever it hides`. Every scheduled nightly since
2026-12-28 concludes `failure` while producing a complete, valid survey artifact, so
an `if:` on `workflow_run.conclusion` publishes nothing, forever, and the dashboard
renders a blank document that reads as a healthy empty fleet. It is tested from a job
condition, a step condition, an `env:` value and the bracket-index spelling, because
all four blank the page identically and a guard that only knows the first is a guard
that will be walked around by accident.

WHY THE GUARD READS THE PARSED TREE AND NOT THE RAW FILE
--------------------------------------------------------
`a comment explaining the rule does not trip it` is a regression test for a real bug in
the first version of the guard. It scanned raw text, so the workflow's own header
comment -- which necessarily spells out the line it forbids -- failed the check. The
obvious fix would have been to delete the explanation, which is the worst possible
outcome for a rule whose only defence is that the next reader understands it.

THE WIRING TEST
---------------
`the generator's --previous is the file the push commits` is not a style check. If the
two paths ever drift apart, the generator reads no previous document, treats the run as
a first run, and emits a `history` of exactly one row. Nothing fails. The trend line
simply resets to a single point every night, and the page looks like it is working.

Run: python scripts/test_status_publish_workflow.py
"""
from __future__ import annotations

import copy
import json
import re
import sys
import tempfile
from pathlib import Path

import yaml

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_status_dataset as gen  # noqa: E402
import check_status_publish_workflow as guard  # noqa: E402
from test_build_status_dataset import GENERATED, releases, survey, write  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parent.parent
WORKFLOW = REPO_ROOT / ".github/workflows/status-publish.yml"

PASSES = 0
FAILURES: list[str] = []


def expect(name: str, condition: bool, detail: str = "") -> None:
    global PASSES
    if condition:
        PASSES += 1
    else:
        FAILURES.append(f"{name}{(': ' + detail) if detail else ''}")


# ─── Helpers ──────────────────────────────────────────────────────────────────

def doc() -> dict:
    return yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))


def mutate(change) -> list[str]:
    """Apply `change` to a copy of the real workflow and return the guard's findings."""
    d = copy.deepcopy(doc())
    change(d)
    return guard.findings(yaml.safe_dump(d))


def flagged(problems: list[str], *fragments: str) -> bool:
    """True when some finding mentions every fragment -- the right complaint, not just one."""
    return any(all(f in p for f in fragments) for p in problems)


def on_of(d: dict) -> dict:
    """The triggers mapping. `on:` parses as the boolean True under YAML 1.1."""
    return guard.triggers(d)


def publish_job(d: dict) -> dict:
    return d["jobs"]["publish"]


def steps_of(d: dict) -> list[dict]:
    return publish_job(d)["steps"]


# ─── The real file ────────────────────────────────────────────────────────────

def test_real_workflow_passes() -> None:
    problems = guard.findings(WORKFLOW.read_text(encoding="utf-8"))
    expect("the committed workflow satisfies every invariant", not problems,
           "; ".join(problems))
    expect("the guard exits 0 on the committed workflow",
           guard.main([str(WORKFLOW)]) == 0)


def test_comment_explaining_the_rule_does_not_trip_it() -> None:
    """Regression: the first guard scanned raw text and failed on its own explanation."""
    text = WORKFLOW.read_text(encoding="utf-8")
    expect("the workflow does explain the conclusion rule in a comment",
           "workflow_run.conclusion" in text,
           "the explanation is gone -- that comment is the rule's only defence")
    expect("and explaining it is not itself a finding",
           not guard.findings(text))


def test_real_workflow_shape() -> None:
    d = doc()
    on = on_of(d)
    expect("watches the nightly by name",
           on["workflow_run"]["workflows"] == ["Nightly wide build"])
    expect("on completed, not on a narrower type",
           on["workflow_run"]["types"] == ["completed"])
    expect("publishes on release too", on["release"]["types"] == ["published"])
    expect("exactly one job", list(d["jobs"]) == ["publish"])
    expect("the job is environment-scoped",
           publish_job(d).get("environment") == "status-dataset")
    expect("actions:read is granted (artifacts are not publicly fetchable)",
           d["permissions"].get("actions") == "read")
    expect("concurrency never cancels a run that may have committed",
           publish_job(d) and d["concurrency"]["cancel-in-progress"] is False)
    pushes = [s for s in steps_of(d) if "git push" in (s.get("run") or "")]
    expect("exactly one step pushes", len(pushes) == 1, f"{len(pushes)} steps push")
    expect("it pushes to the site's default branch",
           "HEAD:main" in (pushes[0].get("run") or ""))


def test_firmware_checkout_carries_no_credentials() -> None:
    d = doc()
    own = [s for s in steps_of(d)
           if str(s.get("uses", "")).startswith("actions/checkout")
           and "repository" not in (s.get("with") or {})]
    expect("the firmware checkout is present", len(own) == 1)
    expect("and does not persist credentials -- nothing is pushed there",
           own and own[0]["with"].get("persist-credentials") is False)


# ─── The conclusion filter, from every hiding place ───────────────────────────

def _conclusion_cases():
    def in_job_if(d):
        publish_job(d)["if"] = "${{ github.event.workflow_run.conclusion == 'success' }}"

    def in_step_if(d):
        steps_of(d)[0]["if"] = "${{ github.event.workflow_run.conclusion != 'failure' }}"

    def in_env(d):
        steps_of(d)[-1].setdefault("env", {})["C"] = "${{ github.event.workflow_run.conclusion }}"

    def in_run(d):
        steps_of(d)[-1]["run"] = "echo ${{ github.event.workflow_run.conclusion }}"

    def bracket_form(d):
        publish_job(d)["if"] = "${{ github.event.workflow_run['conclusion'] == 'success' }}"

    def spaced_form(d):
        publish_job(d)["if"] = "${{ github.event.workflow_run . conclusion == 'success' }}"

    return [
        ("a job condition", in_job_if),
        ("a step condition", in_step_if),
        ("an env value", in_env),
        ("a run line", in_run),
        ("the bracket-index spelling", bracket_form),
        ("a spaced-out spelling", spaced_form),
    ]


def test_conclusion_filter_caught_everywhere() -> None:
    for where, change in _conclusion_cases():
        problems = mutate(change)
        expect(f"a conclusion filter in {where} is caught",
               flagged(problems, "conclusion", "healthy empty fleet"),
               "; ".join(problems) or "no finding at all")


# ─── Trigger invariants ───────────────────────────────────────────────────────

def test_forbidden_triggers() -> None:
    def add_dispatch(d):
        on_of(d)["workflow_dispatch"] = None

    def add_pr(d):
        on_of(d)["pull_request"] = {"branches": ["firmware-base"]}

    expect("workflow_dispatch is rejected",
           flagged(mutate(add_dispatch), "workflow_dispatch", "branch's own copy"))
    expect("pull_request is rejected",
           flagged(mutate(add_pr), "pull_request", "cross-repo write token"))


def test_required_triggers() -> None:
    def drop_run(d):
        del on_of(d)["workflow_run"]

    def drop_release(d):
        del on_of(d)["release"]

    def narrow_types(d):
        on_of(d)["workflow_run"]["types"] = ["requested"]

    def wrong_workflow(d):
        on_of(d)["workflow_run"]["workflows"] = ["Some other workflow"]

    expect("a missing workflow_run trigger is caught",
           flagged(mutate(drop_run), "no `workflow_run` trigger"))
    expect("a missing release trigger is caught",
           flagged(mutate(drop_release), "release", "published"))
    expect("narrowing the types away from completed is caught",
           flagged(mutate(narrow_types), "completed"))
    expect("watching the wrong workflow is caught",
           flagged(mutate(wrong_workflow), "Nightly wide build"))


# ─── Credential scoping ───────────────────────────────────────────────────────

def test_pat_confined_to_one_environment_scoped_job() -> None:
    def second_holder(d):
        d["jobs"]["extra"] = {
            "runs-on": "ubuntu-latest",
            "environment": "status-dataset",
            "steps": [{"run": "echo ${{ secrets.PROJECT_PAT }}"}],
        }

    def drop_environment(d):
        del publish_job(d)["environment"]

    def no_pat_at_all(d):
        d["jobs"] = {"publish": {"runs-on": "ubuntu-latest", "steps": [{"run": "true"}]}}

    expect("a second job holding the PAT is caught",
           flagged(mutate(second_holder), "2 jobs", "blast radius"))
    expect("an unscoped PAT job is caught",
           flagged(mutate(drop_environment), "without an `environment:`"))
    expect("losing the PAT entirely is caught",
           flagged(mutate(no_pat_at_all), "nothing can push"))


def test_pat_and_job_token_stay_in_separate_steps() -> None:
    def mix(d):
        for step in steps_of(d):
            if "git push" in (step.get("run") or ""):
                step.setdefault("env", {})["GH_TOKEN"] = "${{ github.token }}"
                step["env"]["SITE"] = "${{ secrets.PROJECT_PAT }}"

    expect("a step reading both tokens is caught",
           flagged(mutate(mix), "both", "wrong one"))


def test_real_workflow_reads_artifact_with_job_token_not_pat() -> None:
    d = doc()
    generate = [s for s in steps_of(d) if "build_status_dataset.py" in (s.get("run") or "")]
    expect("the generate step exists", len(generate) == 1)
    env = yaml.safe_dump((generate[0].get("env") or {}))
    expect("it reads the artifact with the job token",
           "github.token" in env, env)
    expect("and never with the PAT",
           "PROJECT_PAT" not in env, env)


# ─── Failure handling ─────────────────────────────────────────────────────────

def test_failures_cannot_be_swallowed() -> None:
    def job_soft(d):
        publish_job(d)["continue-on-error"] = True

    def step_soft(d):
        for step in steps_of(d):
            if "git push" in (step.get("run") or ""):
                step["continue-on-error"] = True

    def swallow(d):
        for step in steps_of(d):
            if "git push" in (step.get("run") or ""):
                step["run"] = step["run"].replace(
                    "git push origin HEAD:main", "git push origin HEAD:main || true")

    expect("continue-on-error on the job is caught",
           flagged(mutate(job_soft), "continue-on-error"))
    expect("continue-on-error on the push step is caught",
           flagged(mutate(step_soft), "continue-on-error"))
    expect("`|| true` on the push is caught",
           flagged(mutate(swallow), "|| true"))


def test_push_step_fails_hard() -> None:
    d = doc()
    push = [s for s in steps_of(d) if "git push" in (s.get("run") or "")][0]
    # Checked against the ACTIVE lines. `"set -euo pipefail" in run` is satisfied
    # by a commented-out copy, which is exactly how this would get disabled.
    active = [ln.strip() for ln in push["run"].splitlines()
              if ln.strip() and not ln.strip().startswith("#")]
    # Not startswith("set -e"), which `set -echo "x"` satisfies.
    expect("the push script aborts on any failing command",
           any(re.match(r"set\s+-[a-z]*e[a-z]*(?:\s|$)", ln) for ln in active),
           str(active[:3]))
    expect("and nothing turns it back off",
           not any(re.match(r"set\s+\+", ln) for ln in active),
           str([ln for ln in active if ln.startswith("set +")]))
    expect("the job does not continue on error",
           not publish_job(d).get("continue-on-error"))


def test_committed_workflow_never_mixes_tokens() -> None:
    """The positive half. The mutation test alone would pass if the real file mixed them."""
    for step in steps_of(doc()):
        dumped = yaml.safe_dump(step)
        label = step.get("name") or step.get("uses") or "a step"
        expect(f"step `{label}` does not hold both tokens",
               not ("PROJECT_PAT" in dumped and "github.token" in dumped), dumped)
    holders = [s.get("name") or s.get("uses") for s in steps_of(doc())
               if "PROJECT_PAT" in yaml.safe_dump(s)]
    expect("and only the site checkout and the push see the PAT",
           len(holders) <= 2, str(holders))


def test_logic_cannot_move_out_of_the_checked_file() -> None:
    """The guard reads one file; a composite action or a script moves rules out of view."""
    def composite(dd):
        steps_of(dd).append({"uses": "./.github/actions/push-status"})

    def via_script(dd):
        for step in steps_of(dd):
            if "git push" in (step.get("run") or ""):
                step["run"] = "set -euo pipefail\nbash scripts/push_site.sh"

    def matrix(dd):
        publish_job(dd)["strategy"] = {"matrix": {"n": [1, 2]}}

    def nothing_pushes(dd):
        publish_job(dd)["steps"] = [
            s for s in steps_of(dd) if "git push" not in (s.get("run") or "")
        ]
        publish_job(dd)["steps"].append({"run": "echo ${{ secrets.PROJECT_PAT }} > /dev/null"})

    expect("a local composite action is caught",
           flagged(mutate(composite), "moves out of view"))
    expect("a workflow where nothing actually pushes is caught",
           flagged(mutate(nothing_pushes), "no inline `git push`"))
    expect("pushing via a shell script is caught",
           flagged(mutate(via_script), "inline"))
    expect("a matrix on the pushing job is caught",
           flagged(mutate(matrix), "racing each other"))


def test_shell_cannot_be_swapped_out() -> None:
    """GitHub's default is `bash -eo pipefail`; an override silently removes `-e`."""
    def workflow_default(dd):
        dd["defaults"] = {"run": {"shell": "bash {0}"}}

    def job_default(dd):
        publish_job(dd)["defaults"] = {"run": {"shell": "bash {0}"}}

    def step_shell(dd):
        for step in steps_of(dd):
            if "git push" in (step.get("run") or ""):
                step["shell"] = "sh"

    expect("a workflow-level shell override is caught",
           flagged(mutate(workflow_default), "defaults.run.shell"))
    expect("a job-level shell override is caught",
           flagged(mutate(job_default), "overrides `defaults.run.shell`"))
    expect("a step-level shell override is caught",
           flagged(mutate(step_shell), "overrides `shell:`"))


def test_guarded_push_that_always_succeeds_is_caught() -> None:
    """`if git push … || true; then` looks guarded and always takes the success branch."""
    def sneaky(dd):
        for step in steps_of(dd):
            run = step.get("run") or ""
            if "git push" in run:
                step["run"] = run.replace(
                    "if git push origin HEAD:main; then",
                    "if git push origin HEAD:main || true; then", 1)

    def negated(dd):
        for step in steps_of(dd):
            run = step.get("run") or ""
            if "git push" in run:
                step["run"] = run.replace(
                    "if git push origin HEAD:main; then",
                    'if ! git push origin HEAD:main; then\n  echo "push failed"\nfi\nif true; then', 1)

    def brace_group(dd):
        for step in steps_of(dd):
            run = step.get("run") or ""
            if "git push" in run:
                step["run"] = run.replace(
                    "if git push origin HEAD:main; then",
                    'git push origin HEAD:main || { echo "failed"; }\nif true; then', 1)

    expect("`|| true` inside the if-condition is caught",
           flagged(mutate(sneaky), "`||` on the push itself"))
    expect("`if ! git push` with a swallowing body is caught",
           flagged(mutate(negated), "whose body exits 0"))
    expect("`|| { … }` is caught",
           flagged(mutate(brace_group), "`||` on the push itself"))


def test_set_o_errexit_relaxation_is_caught() -> None:
    def relax(dd):
        for step in steps_of(dd):
            run = step.get("run") or ""
            if "git push" in run:
                step["run"] = run.replace(
                    "set -euo pipefail", "set -euo pipefail\nset +o errexit", 1)

    expect("`set +o errexit` is caught",
           flagged(mutate(relax), "turning `set -e` back off"))


def test_commented_out_set_e_is_caught() -> None:
    """The regression behind the fix above: a commented `set -euo pipefail`."""
    def comment_it(dd):
        for step in steps_of(dd):
            run = step.get("run") or ""
            if "git push" in run:
                step["run"] = run.replace("set -euo pipefail", "# set -euo pipefail")

    expect("commenting out set -e is caught by the guard",
           flagged(mutate(comment_it), "without an active `set -e`"))


def test_other_ways_to_swallow_a_push_failure() -> None:
    """`|| true` at end-of-line was the first guard and was not enough."""
    def masked(replacement):
        def change(dd):
            for step in steps_of(dd):
                run = step.get("run") or ""
                if "git push origin HEAD:main; then" in run or "git push origin HEAD:main" in run:
                    step["run"] = run.replace(
                        "git push origin HEAD:main", replacement, 1)
        return change

    for idiom, replacement in (
        ("|| true", "git push origin HEAD:main || true"),
        ("|| true with a trailing comment", "git push origin HEAD:main || true  # best effort"),
        ("|| :", "git push origin HEAD:main || :"),
        ("|| exit 0", "git push origin HEAD:main || exit 0"),
        ("|| /bin/true", "git push origin HEAD:main || /bin/true"),
    ):
        problems = mutate(masked(replacement))
        expect(f"`{idiom}` is caught", flagged(problems, "swallows a failure"),
               "; ".join(problems) or "no finding at all")

    def relax(dd):
        for step in steps_of(dd):
            run = step.get("run") or ""
            if "git push" in run:
                step["run"] = run.replace("set -euo pipefail", "set -euo pipefail\nset +e")

    expect("`set +e` is caught", flagged(mutate(relax), "swallows a failure"))


def test_indirect_conclusion_reads_are_caught() -> None:
    """A pattern tied to `workflow_run.conclusion` misses every indirect spelling."""
    def via_jq(dd):
        step = steps_of(dd)[-1]
        step.setdefault("env", {})["D"] = "${{ toJson(github.event.workflow_run) }}"
        step["run"] = 'echo "$D" | jq -e \'.conclusion == "success"\'\n' + (step.get("run") or "")

    def via_gh_run_view(dd):
        steps_of(dd)[0]["run"] = (
            'gh run view "${{ github.event.workflow_run.id }}" --json conclusion')

    def via_api(dd):
        steps_of(dd)[0]["run"] = 'test "$(gh api runs/1 --jq .conclusion)" = success'

    for where, change in (
        ("toJson + jq", via_jq),
        ("gh run view --json", via_gh_run_view),
        ("gh api --jq", via_api),
    ):
        problems = mutate(change)
        expect(f"reading the conclusion via {where} is caught",
               flagged(problems, "conclusion", "healthy empty fleet"),
               "; ".join(problems) or "no finding at all")


def test_head_branch_guard_is_present() -> None:
    """Without it, a feature branch's nightly becomes the fleet's published status.

    Not hypothetical: a nightly run on `task/2736-triage-assignee` concluded
    `success` while every run on `firmware-base` concluded `failure`. That run's
    survey covers whatever that branch happened to contain.
    """
    cond = str(publish_job(doc()).get("if") or "")
    expect("the job is gated on the triggering run's branch",
           "head_branch" in cond, cond)
    expect("and the branch it accepts is the default branch",
           "firmware-base" in cond, cond)
    expect("while leaving the release trigger ungated by branch",
           "github.event_name != 'workflow_run'" in cond, cond)


# ─── The wiring between generate, place and push ──────────────────────────────

def _run_lines(d: dict) -> list[str]:
    out: list[str] = []
    for step in steps_of(d):
        for line in (step.get("run") or "").splitlines():
            stripped = line.strip()
            if stripped and not stripped.startswith("#"):
                out.append(stripped)
    return out


def test_previous_is_the_file_the_push_commits() -> None:
    """If these drift apart, history silently resets to one row every night."""
    lines = _run_lines(doc())
    site_path = "site/data/firmware_status.json"

    expect("--previous reads the published copy",
           any(f"--previous {site_path}" in ln for ln in lines), str(lines))
    expect("the same path is what gets staged",
           any(ln == "git add data/firmware_status.json" for ln in lines), str(lines))

    # The copy is matched as a whole command, not by splitting the joined script
    # on the first "cp " -- an earlier `cp` anywhere would have made the old
    # version of this assertion test some other pair of paths entirely.
    copies = [ln for ln in lines if ln.split(None, 1)[0] == "cp"]
    expect("exactly one copy puts the dataset in place", len(copies) == 1, str(copies))
    expect("and its destination is the file --previous reads",
           copies and copies[0].split()[-1] == site_path, str(copies))


def test_generator_writes_outside_the_site_checkout() -> None:
    """--from-github downloads the survey next to --out; that must not be in site/."""
    d = doc()
    runs = "\n".join(s.get("run") or "" for s in steps_of(d))
    out = [ln.strip() for ln in runs.splitlines() if ln.strip().startswith("--out ")]
    expect("the --out path is explicit", len(out) == 1, str(out))
    expect("and is not inside the site checkout",
           out and not out[0].split(None, 1)[1].startswith("site/"), str(out))


# ─── History is appended, never rewritten ─────────────────────────────────────

def _generate(tmp: Path, previous: Path | None, generated: str) -> dict:
    out = tmp / "out.json"
    argv = ["--survey", str(write(tmp, "s.json", survey())),
            "--releases", str(write(tmp, "r.json", releases())),
            "--out", str(out), "--generated", generated]
    if previous:
        argv += ["--previous", str(previous)]
    code = gen.main(argv)
    expect("the generator emitted", code == 0, f"exit {code}")
    return json.loads(out.read_text(encoding="utf-8"))


def test_existing_history_rows_stay_byte_identical(tmp: Path) -> None:
    published = {
        "schema": 1,
        "history": [
            {"date": "2026-12-28", "total": 687, "pass": 601, "fail": 86},
            {"date": "2026-12-29", "total": 687, "pass": 603, "fail": 84},
            {"date": "2026-12-30", "total": 687, "pass": 602, "fail": 85},
        ],
    }
    prev = write(tmp, "published.json", published)
    before = [json.dumps(r, sort_keys=True) for r in published["history"]]

    result = _generate(tmp, prev, GENERATED)
    after = [json.dumps(r, sort_keys=True) for r in result["history"]]

    expect("every prior row survives byte-identical",
           after[: len(before)] == before,
           f"before={before} after={after[: len(before)]}")
    expect("exactly one row is added",
           len(after) == len(before) + 1, f"{len(after)} rows")
    expect("the appended row is the survey's own date",
           result["history"][-1]["date"] == "2026-12-31",
           str(result["history"][-1]))


def test_history_is_not_recomputed_from_the_survey(tmp: Path) -> None:
    """A recompute would produce one row; retention would then cap the trend at 90 days."""
    published = {"schema": 1, "history": [
        {"date": f"2026-10-{d:02d}", "total": 680, "pass": 600, "fail": 80}
        for d in range(1, 29)
    ]}
    prev = write(tmp, "old.json", published)
    result = _generate(tmp, prev, GENERATED)
    expect("28 rows older than any live artifact are carried forward",
           len(result["history"]) == 29, f"{len(result['history'])} rows")
    expect("the oldest row is untouched",
           result["history"][0] == published["history"][0],
           str(result["history"][0]))


def test_rerun_on_the_same_date_does_not_duplicate(tmp: Path) -> None:
    first = _generate(tmp, None, GENERATED)
    prev = write(tmp, "first.json", first)
    second = _generate(tmp, prev, "2026-12-31T23:59:00+00:00")
    expect("a same-date rerun leaves one row, not two",
           len(second["history"]) == 1, str(second["history"]))


# ─── Guard robustness ─────────────────────────────────────────────────────────

def test_guard_handles_garbage() -> None:
    expect("unparseable YAML is reported, not raised",
           flagged(guard.findings("a: [unclosed"), "not parseable YAML"))
    expect("a non-mapping document is reported",
           flagged(guard.findings("- just\n- a list\n"), "not a YAML mapping"))
    expect("a document with no jobs is reported",
           flagged(guard.findings("on:\n  release:\n    types: [published]\n"),
                   "no jobs"))
    expect("a missing file exits 1, not a traceback",
           guard.main([str(REPO_ROOT / "does-not-exist.yml")]) == 1)


def test_guard_reads_the_boolean_on_key() -> None:
    """`on:` is YAML 1.1 True; reading doc["on"] reports every trigger missing."""
    parsed = doc()
    expect("the real file's triggers parse under the boolean key",
           on_of(parsed) and "workflow_run" in on_of(parsed),
           f"keys={list(parsed)}")


# ─── Runner ───────────────────────────────────────────────────────────────────

def main() -> int:
    needs_tmp = (
        test_existing_history_rows_stay_byte_identical,
        test_history_is_not_recomputed_from_the_survey,
        test_rerun_on_the_same_date_does_not_duplicate,
    )
    plain = (
        test_real_workflow_passes,
        test_comment_explaining_the_rule_does_not_trip_it,
        test_real_workflow_shape,
        test_firmware_checkout_carries_no_credentials,
        test_conclusion_filter_caught_everywhere,
        test_forbidden_triggers,
        test_required_triggers,
        test_pat_confined_to_one_environment_scoped_job,
        test_pat_and_job_token_stay_in_separate_steps,
        test_real_workflow_reads_artifact_with_job_token_not_pat,
        test_failures_cannot_be_swallowed,
        test_push_step_fails_hard,
        test_committed_workflow_never_mixes_tokens,
        test_logic_cannot_move_out_of_the_checked_file,
        test_shell_cannot_be_swapped_out,
        test_guarded_push_that_always_succeeds_is_caught,
        test_set_o_errexit_relaxation_is_caught,
        test_commented_out_set_e_is_caught,
        test_other_ways_to_swallow_a_push_failure,
        test_indirect_conclusion_reads_are_caught,
        test_head_branch_guard_is_present,
        test_previous_is_the_file_the_push_commits,
        test_generator_writes_outside_the_site_checkout,
        test_guard_handles_garbage,
        test_guard_reads_the_boolean_on_key,
    )
    for fn in plain:
        fn()
    with tempfile.TemporaryDirectory() as td:
        for fn in needs_tmp:
            sub = Path(td) / fn.__name__
            sub.mkdir()
            fn(sub)

    print(f"test_status_publish_workflow: {PASSES} passed, {len(FAILURES)} failed.")
    for f in FAILURES:
        print(f"  FAIL {f}")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
