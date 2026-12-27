#!/usr/bin/env python3
"""Tests for gen_flasher_catalog.py (#331, Epic B #2574, tasks B2 and B3).

Run:  python scripts/test_gen_flasher_catalog.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.

The pure functions (validate, file_patterns, build_catalog, map_assets) are fed small
maps directly. The CLI cases run --check against a scratch copy of the repo's inputs,
so the three B3 failure conditions are each proven to fail the check.
"""

import io
import json
import os
import re
import shutil
import sys
import tempfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_flasher_catalog as gen  # noqa: E402

ROOT = Path(gen.ROOT)
FAILURES = []


def expect(condition, label):
    print(("  pass  " if condition else "  FAIL  ") + label)
    if not condition:
        FAILURES.append(label)


def has(errors, fragment):
    return any(fragment in e for e in errors)


def small_map(**over):
    m = {
        "roles": {"companionBle": {"title": "Companion", "icon": "smartphone"},
                  "repeater": {"title": "Repeater", "icon": "cell_tower"}},
        "makers": {"heltec": "Heltec", "seeed": "Seeed Studio"},
        "devices": [
            {"id": "v4", "name": "Heltec V4", "maker": "heltec", "type": "esp32",
             "envs": {"heltec_v4_r8_repeater": "repeater", "heltec_v4_r8_companion_radio_ble": "companionBle"}},
            {"id": "t1000e", "name": "SenseCAP T1000-E", "maker": "seeed", "type": "nrf52",
             "envs": {"t1000e_repeater": "repeater"}},
        ],
    }
    m.update(over)
    return m


RELEASED = ["heltec_v4_r8_repeater", "heltec_v4_r8_companion_radio_ble", "t1000e_repeater"]
PLATFORMS = {"heltec_v4_r8_repeater": "esp32", "heltec_v4_r8_companion_radio_ble": "esp32",
             "t1000e_repeater": "nrf52"}


def run_cli(args):
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        code = gen.main(args)
    return code, out.getvalue() + err.getvalue()


def scratch_repo():
    """A temp root holding copies of the real inputs, the catalog and the PlatformIO configs."""
    d = Path(tempfile.mkdtemp(prefix="flasher-cat-"))
    (d / ".github").mkdir()
    for f in ("flasher-devices.yml", "release-envs.txt", "flasher-config.json"):
        shutil.copy(ROOT / ".github" / f, d / ".github" / f)
    shutil.copy(ROOT / "platformio.ini", d / "platformio.ini")
    for ini in ROOT.glob("variants/*/platformio.ini"):
        (d / "variants" / ini.parent.name).mkdir(parents=True, exist_ok=True)
        shutil.copy(ini, d / "variants" / ini.parent.name / "platformio.ini")
    # The board JSONs are an input too since #2692: the erase entry is derived from each
    # board's build.softdevice.sd_version, so a scratch repo without them makes every
    # nrf52 device fail validation and every CLI test here fail with it.
    shutil.copytree(ROOT / "boards", d / "boards")
    return d


def main():
    print("validate: a good map passes")
    expect(gen.validate(small_map(), RELEASED, PLATFORMS) == [], "small map validates with platforms")

    print("validate: the three B3 conditions, one at a time")
    e = gen.validate(small_map(), RELEASED + ["Heltec_v3_repeater"], PLATFORMS)
    expect(has(e, "released env 'Heltec_v3_repeater' has no device entry"), "released env with no device fails")
    e = gen.validate(small_map(), [x for x in RELEASED if x != "t1000e_repeater"], PLATFORMS)
    expect(has(e, "'t1000e_repeater' in device 't1000e' is not in .github/release-envs.txt"),
           "device naming an unreleased env fails")

    print("validate: map-shape errors")
    m = small_map()
    m["devices"][1]["envs"]["heltec_v4_r8_repeater"] = "repeater"
    expect(has(gen.validate(m, RELEASED, PLATFORMS), "listed under both 'v4' and 't1000e'"), "env under two devices fails")
    m = small_map()
    m["devices"][0]["envs"]["heltec_v4_r8_repeater"] = "nope"
    expect(has(gen.validate(m, RELEASED, PLATFORMS), "role 'nope', which is not under `roles`"), "unknown role fails")
    m = small_map()
    m["devices"][0]["maker"] = "acme"
    expect(has(gen.validate(m, RELEASED, PLATFORMS), "maker 'acme'"), "unknown maker fails")
    m = small_map()
    m["devices"][0]["type"] = "rp2040"
    expect(has(gen.validate(m, RELEASED, PLATFORMS), "has type 'rp2040'"), "unsupported MCU type fails")
    m = small_map()
    m["devices"][0]["envs"]["heltec_v4_r8_companion_radio_ble"] = "repeater"
    expect(has(gen.validate(m, RELEASED, PLATFORMS), "maps both"), "two envs on one role in a device fails")
    m = small_map()
    m["devices"].append(dict(m["devices"][1], envs={}))
    expect(has(gen.validate(m, RELEASED, PLATFORMS), "defined twice"), "duplicate device id fails")
    expect(has(gen.validate(small_map(), RELEASED + ["t1000e_repeater"], PLATFORMS), "more than once"),
           "a duplicated release-envs line fails")
    m = small_map()
    m["devices"][1]["type"] = "esp32"
    expect(has(gen.validate(m, RELEASED, PLATFORMS), "builds for 'nrf52'"), "device type differing from PlatformIO fails")
    expect(has(gen.validate(small_map(), RELEASED, {}), "has no PlatformIO section"), "env with no PlatformIO section fails")
    expect(gen.validate([], RELEASED) != [], "a non-mapping map fails")

    print("file_patterns: exact env, version forms, file types")
    p = gen.file_patterns("heltec_v4_r8_repeater", "esp32")
    wipe, upd = re.compile(p["flash-wipe"]), re.compile(p["flash-update"])
    expect(set(p) == {"flash-wipe", "flash-update"}, "esp32 offers flash-wipe and flash-update")
    expect(bool(wipe.search("heltec_v4_r8_repeater-v1.7.1-ca8bbf4-merged.bin")), "merged bin is flash-wipe")
    expect(not upd.search("heltec_v4_r8_repeater-v1.7.1-ca8bbf4-merged.bin"), "merged bin is not flash-update")
    expect(bool(upd.search("heltec_v4_r8_repeater-v1.7.1-ca8bbf4.bin")), "app bin is flash-update")
    expect(not wipe.search("heltec_v4_r8_repeater-v1.7.1-ca8bbf4.bin"), "app bin is not flash-wipe")
    expect(bool(upd.search("heltec_v4_r8_repeater-v1.5.0-beta6-0123abc.bin")), "beta pre-release matches")
    expect(bool(upd.search("heltec_v4_r8_repeater-v0.17.0-rc1-0ec4fd1.bin")), "rc pre-release matches")
    expect(bool(upd.search("heltec_v4_r8_repeater-v1.7.1-" + "a" * 40 + ".bin")), "full-length sha matches")
    expect(not upd.search("heltec_v4_r8_repeater_diag-v1.7.1-ca8bbf4.bin"), "env prefix does not match its _diag sibling")
    expect(not upd.search("xheltec_v4_r8_repeater-v1.7.1-ca8bbf4.bin"), "pattern is anchored at the start")
    expect(not upd.search("heltec_v4_r8_repeater-v1.7.1-ca8bbf4.bin.sig"), "pattern is anchored at the end")
    expect(not upd.search("heltec_v4_r8_repeater-v1.7-ca8bbf4.bin"), "a two-part version does not match")
    q = gen.file_patterns("t1000e_repeater", "nrf52")
    expect(set(q) == {"flash", "download"}, "nrf52 offers flash and download")
    expect(bool(re.search(q["flash"], "t1000e_repeater-v1.7.1-ca8bbf4.zip")), "nrf52 zip is flash")
    expect(bool(re.search(q["download"], "t1000e_repeater-v1.7.1-ca8bbf4.uf2")), "nrf52 uf2 is download")
    expect(not re.search(q["flash"], "t1000e_repeater-v1.7.1-ca8bbf4.hex"), "an unpublished file type matches nothing")
    t = gen.file_patterns("LilyGo_T-Echo_repeater", "nrf52")
    expect(bool(re.search(t["flash"], "LilyGo_T-Echo_repeater-v1.7.1-ca8bbf4.zip")), "env with a hyphen matches")
    expect(not re.search(t["flash"], "LilyGo_T-Echo_repeater_diag-v1.7.1-ca8bbf4.zip"), "hyphenated env stays exact")
    expect("\\-" not in t["flash"], "a hyphen in an env is left bare, not escaped")

    print("patterns use only syntax Python re and JavaScript RegExp (with or without u) read alike")
    js_safe = re.compile(r"(?:\^|\$|\\\.|[A-Za-z0-9_-]|\[(?:[0-9A-Za-z.]|[0-9a-z]-[0-9a-z]|[A-Z]-[A-Z])+\]"
                         r"|[+?]|\{[0-9]+,[0-9]+\}|\(\?:|\))+")
    expect(not js_safe.fullmatch("^a\\-b$"), "the syntax check rejects an escaped hyphen")
    expect(not js_safe.fullmatch("^a(?<n>b)$"), "the syntax check rejects a named group")
    committed_cat = json.loads((ROOT / ".github" / "flasher-config.json").read_text(encoding="utf-8"))
    pats = [rx for dev in committed_cat["device"] for fw in dev["firmware"] for rx in fw["github"]["files"].values()]
    # The token check says which constructs appear, not that they form a pattern;
    # compiling catches unbalanced groups and misplaced quantifiers.
    def compiles(rx):
        try:
            re.compile(rx)
            return True
        except re.error:
            return False
    expect(not compiles("^a(?:b$"), "an unbalanced group fails to compile")
    bad = [rx for rx in pats if not js_safe.fullmatch(rx) or not compiles(rx)]
    expect(len(pats) > 0 and not bad, f"every committed pattern ({len(pats)}) is in the shared subset"
           + ("" if not bad else ": " + bad[0]))

    print("build_catalog: shape the frontend reads, deterministic")
    cat = gen.build_catalog(small_map())
    expect(set(cat) >= {"staticPath", "role", "notice", "maker", "device"}, "top-level keys present")
    fw = cat["device"][0]["firmware"]
    expect([f["role"] for f in fw] == ["companionBle", "repeater"], "firmware follows the roles table order")
    expect(all(f["github"]["type"] == gen.SOURCE_TYPE for f in fw), "every source is type offband")
    expect(cat["maker"]["heltec"] == {"name": "Heltec"}, "makers carry a name")
    expect(gen.render(gen.build_catalog(small_map())) == gen.render(cat), "two renders are byte-identical")

    print("map_assets: one match each, nothing for strangers")
    hits = dict(gen.map_assets(cat, ["heltec_v4_r8_repeater-v1.7.1-ca8bbf4-merged.bin",
                                     "heltec_v4_r8_tft_companion_radio_ble_gui-v1.7.1-ca8bbf4.bin"]))
    expect(hits["heltec_v4_r8_repeater-v1.7.1-ca8bbf4-merged.bin"] == [("v4", "repeater", "flash-wipe")],
           "an asset maps to exactly one device, role and file type")
    expect(hits["heltec_v4_r8_tft_companion_radio_ble_gui-v1.7.1-ca8bbf4.bin"] == [],
           "an asset of an env not in the map maps to nothing")
    expect(gen.asset_env("Xiao_C6_repeater_-v1.7.1-ca8bbf4.bin") == "Xiao_C6_repeater_", "asset_env reads the env")
    expect(gen.asset_env("README.md") is None, "asset_env rejects a non-asset name")

    print("the committed device map, against the real release set and PlatformIO")
    real = gen.load_yaml(ROOT / ".github" / "flasher-devices.yml")
    envs = gen.parse_release_envs((ROOT / ".github" / "release-envs.txt").read_text(encoding="utf-8"))
    sds = gen.env_softdevices(ROOT, envs)
    errs = gen.validate(real, envs, gen.env_platforms(ROOT), sds)
    expect(errs == [], "committed map validates" + ("" if not errs else ": " + "; ".join(errs[:3])))
    committed = (ROOT / ".github" / "flasher-config.json").read_text(encoding="utf-8")
    ext_real = gen.env_external_flash(ROOT, envs)
    expect(gen.render(gen.build_catalog(real, sds, ext_real)) == committed,
           "committed catalog equals a fresh generation")

    # #2692: every released nRF52 board reaches the flasher with an erase image, and no
    # ESP32 board claims one (it is recovered by its -merged.bin with a full erase).
    fresh = gen.build_catalog(real, sds, ext_real)
    nrf = [d for d in fresh["device"] if d["type"] == "nrf52"]
    expect(bool(nrf) and all("erase" in d for d in nrf),
           "every nrf52 device has an erase entry")
    expect(all("erase" not in d for d in fresh["device"] if d["type"] == "esp32"),
           "no esp32 device has an erase entry")
    expect(all(d["erase"].endswith((".zip",)) and
               any(f"_{sd}." in d["erase"] for sd in ("v6", "v7")) for d in nrf),
           "every erase entry names a SoftDevice the release builds")
    # LITERAL names, not built from gen.ERASE_ASSET_STEM: release.yml hardcodes
    # FLASH_ERASE_nrf52_softdevice_${sd}, so a typo in the constant must fail here rather
    # than be reproduced on both sides of a comparison that then agrees with itself.
    expect(set(d["erase"] for d in nrf) == {"FLASH_ERASE_nrf52_softdevice_v6.zip",
                                            "FLASH_ERASE_nrf52_softdevice_v7.zip"},
           "erase names are the exact filenames release.yml publishes")
    # The page's contract: a bare filename, no path, tag or URL, and no .uf2 (it derives
    # that itself). A nested object or a URL here silently breaks the erase button.
    expect(all(isinstance(d["erase"], str) and re.fullmatch(r"[\w.+-]+\.zip", d["erase"])
               for d in nrf),
           "every erase value is a bare .zip filename the page can parse")
    # And the workflow really does publish those names -- read it rather than trust it.
    workflow = (ROOT / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
    expect("FLASH_ERASE_nrf52_softdevice_${sd}" in workflow,
           "release.yml builds the asset names the catalog points at")
    expect(gen.ERASE_LICENSE_ASSET in workflow,
           "release.yml publishes the licence notice the mapper knows about")

    # --map must recognise the erase assets. Without this the tool reports a real
    # release's own assets as UNMAPPED and exits 1.
    erase_names = ["FLASH_ERASE_nrf52_softdevice_v6.zip", "FLASH_ERASE_nrf52_softdevice_v7.uf2",
                   gen.ERASE_LICENSE_ASSET]
    mapped = dict(gen.map_assets(fresh, erase_names))
    expect(all(mapped[n] for n in erase_names), "every erase asset maps to something")
    expect(any(t == "flash" for _, r, t in mapped["FLASH_ERASE_nrf52_softdevice_v6.zip"]),
           "the v6 DFU package maps as an erase flash file")
    expect(not dict(gen.map_assets(fresh, ["FLASH_ERASE_nrf52_softdevice_v9.zip"]))[
               "FLASH_ERASE_nrf52_softdevice_v9.zip"],
           "an erase asset for a SoftDevice we do not build maps to nothing")

    # partialRoles: derived, per role, and only for the external-flash builds.
    ext = gen.env_external_flash(ROOT, envs)
    expect(any(ext.values()) and not all(ext.values()),
           "some but not all released envs keep data on external flash")
    partial = {d["id"]: d["erasePartialRoles"] for d in nrf if "erasePartialRoles" in d}
    expect(bool(partial), "at least one device reports partially-erased roles")
    expect(all("repeater" not in roles for roles in partial.values()),
           "a repeater build is erased completely, so it is never listed as partial")
    expect(all("eraseNote" in d for d in nrf if "erasePartialRoles" in d),
           "a device with partial roles always carries the sentence explaining it")
    expect(all(d["erasePartialRoles"] == sorted(d["erasePartialRoles"])
               for d in nrf if "erasePartialRoles" in d),
           "erasePartialRoles is sorted, so the catalog is byte-stable")
    expect(all(set(d["erasePartialRoles"]) <= {fw["role"] for fw in d["firmware"]}
               for d in nrf if "erasePartialRoles" in d),
           "erasePartialRoles names only roles the device actually offers")
    # A partially-erased board still gets its image: omitting it would deny the board
    # recovery entirely, which is worse than an incomplete erase it is told about.
    expect(all(d.get("erase") for d in nrf if "erasePartialRoles" in d),
           "a partially-erased board still carries an erase image")
    # Negative: a device whose board declares no SoftDevice must FAIL, not quietly ship
    # without a recovery path. Drop every board file by pointing at an empty tree.
    empty = Path(tempfile.mkdtemp(prefix="flasher-noboards-"))
    try:
        shutil.copy(ROOT / "platformio.ini", empty / "platformio.ini")
        for ini in ROOT.glob("variants/*/platformio.ini"):
            (empty / "variants" / ini.parent.name).mkdir(parents=True, exist_ok=True)
            shutil.copy(ini, empty / "variants" / ini.parent.name / "platformio.ini")
        blind = gen.env_softdevices(empty, envs)
        expect(set(blind.values()) == {None}, "no board files means no SoftDevice resolves")
        errs = gen.validate(real, envs, gen.env_platforms(ROOT), blind)
        expect(has(errs, "no env resolves to a SoftDevice version"),
               "an nrf52 device with no resolvable SoftDevice fails validation")
        # And build_catalog called without softdevices omits erase rather than guessing.
        expect(all("erase" not in d for d in gen.build_catalog(real)["device"]),
               "build_catalog without softdevices emits no erase entry")
    finally:
        shutil.rmtree(empty, ignore_errors=True)

    print("--check: passes on the committed tree, fails on each B3 condition")
    d = scratch_repo()
    try:
        code, out = run_cli(["--check", "--root", str(d)])
        expect(code == 0, "check passes on a copy of the committed tree")

        rel = d / ".github" / "release-envs.txt"
        rel.write_text(rel.read_text(encoding="utf-8") + "\nHeltec_v3_repeater_extra\n", encoding="utf-8")
        code, out = run_cli(["--check", "--root", str(d)])
        expect(code == 1 and "has no device entry" in out, "check fails on a released env with no device")
        shutil.copy(ROOT / ".github" / "release-envs.txt", rel)

        lines = [l for l in rel.read_text(encoding="utf-8").splitlines() if l.strip() != "t1000e_repeater"]
        rel.write_text("\n".join(lines) + "\n", encoding="utf-8")
        code, out = run_cli(["--check", "--root", str(d)])
        expect(code == 1 and "is not in .github/release-envs.txt" in out, "check fails on a device naming an unreleased env")
        shutil.copy(ROOT / ".github" / "release-envs.txt", rel)

        catf = d / ".github" / "flasher-config.json"
        catf.write_text(catf.read_text(encoding="utf-8").replace("Heltec", "Heltek", 1), encoding="utf-8")
        code, out = run_cli(["--check", "--root", str(d)])
        expect(code == 1 and "stale or missing" in out, "check fails on a stale committed catalog")
        catf.unlink()
        code, out = run_cli(["--check", "--root", str(d)])
        expect(code == 1 and "stale or missing" in out, "check fails when the catalog is missing")

        catf.mkdir()  # exists, but can't be read as a file
        code, out = run_cli(["--check", "--root", str(d)])
        expect(code == 2 and "can't read the committed catalog" in out, "check exits 2 on an unreadable catalog")
        catf.rmdir()

        code, out = run_cli(["--map", str(d / "no-such-asset-list.txt"), "--root", str(d)])
        expect(code == 2 and "can't read the asset list" in out, "map exits 2 on a missing asset list")

        (d / ".github" / "flasher-devices.yml").unlink()
        code, out = run_cli(["--check", "--root", str(d)])
        expect(code == 2 and "can't read the inputs" in out, "check exits 2 on a missing device map")
    finally:
        shutil.rmtree(d, ignore_errors=True)

    print()
    if FAILURES:
        print(f"{len(FAILURES)} FAILED")
        for f in FAILURES:
            print("  - " + f)
        return 1
    print("all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
