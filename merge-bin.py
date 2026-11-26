#!/usr/bin/python3

# Adds PlatformIO post-processing to merge all the ESP flash images into a single image.

import os
import sys

Import("env", "projenv")

board_config = env.BoardConfig()
firmware_bin = "${BUILD_DIR}/${PROGNAME}.bin"
merged_bin = os.environ.get("MERGED_BIN_PATH", "${BUILD_DIR}/${PROGNAME}-merged.bin")


def merge_bin_action(source, target, env):
    flash_images = [
        *env.Flatten(env.get("FLASH_EXTRA_IMAGES", [])),
        "$ESP32_APP_OFFSET",
        source[0].get_abspath(),
    ]
    merge_cmd = " ".join(
        [
            '"$PYTHONEXE"',
            '"$OBJCOPY"',
            "--chip",
            board_config.get("build.mcu", "esp32"),
            "merge_bin",
            "-o",
            merged_bin,
            "--flash_mode",
            # #2303: the platform's own flash mode, the one its builder writes into
            # the bootloader and app. The board file's raw build.flash_mode says qio
            # on every S3, C3 and C6 board here; the platform maps that to dio. The
            # 55.x merge tool rewrites the bootloader header to whatever it is
            # given, so passing the raw value turned released bootloaders into QIO.
            # scripts/merged_image.py, run below, fails a merged image that isn't DIO.
            "${__get_board_flash_mode(__env__)}",
            "--flash_freq",
            "${__get_board_f_flash(__env__)}",
            "--flash_size",
            board_config.get("upload.flash_size", "4MB"),
            *flash_images,
        ]
    )
    if env.Execute(merge_cmd):
        print("merged-image: FAIL  the merge tool failed")
        env.Exit(1)

    # #2303: check what was written, every time. A merged image with its parts
    # misplaced, the wrong chip, or a QIO bootloader fails the build here, so it
    # can't reach a release.
    sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "scripts"))
    import merged_image

    out = env.subst(merged_bin)
    try:
        findings = merged_image.check_merged(merged_image.read(out), board_config.get("build.mcu", "esp32"),
                                             merged_image.read(source[0].get_abspath()))
    except merged_image.ImageError as exc:
        findings = [str(exc)]
    if findings:
        print("merged-image: FAIL  %s" % out)
        for f in findings:
            print("  " + f)
        env.Exit(1)
    print("merged-image: OK  %s" % out)


env.AddCustomTarget(
    name="mergebin",
    dependencies=firmware_bin,
    actions=merge_bin_action,
    title="Merge binary",
    description="Build combined image",
    always_build=True,
)