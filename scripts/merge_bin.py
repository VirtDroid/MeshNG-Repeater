"""PlatformIO extra script: merge bootloader + partition table + app into one image.

Produces build/<env>/<progname>-merged.bin, the same artefact the vendor ships as
"MeshOS-Repeater-HeltecV4-v<ver>-merged.bin" (bootloader @0x0, partition table @0x8000,
empty 0xFF up to 0x10000, app @0x10000).
"""
import os
import subprocess

Import("env")  # noqa: F821

def merge_bin(source, target, env):
    build_dir = env.subst("$BUILD_DIR")
    prog = env.subst("$PROGNAME")
    merged = os.path.join(build_dir, f"{prog}-merged.bin")

    images = [img for img in env.Flatten(env.get("FLASH_EXTRA_IMAGES", []))]
    images.append(env.subst("$ESP32_APP_OFFSET"))
    # source[0] is the .elf here: the extra script runs on the firmware target, and
    # merge_bin on an ELF drags in every section it can reach (that is where the
    # 27 MB came from).  Take the already-built application image instead.
    app_bin = os.path.join(build_dir, f"{prog}.bin")
    images.append(app_bin if os.path.exists(app_bin) else source[0].get_abspath())

    cmd = [
        env.subst("$PYTHONEXE"), env.subst("$OBJCOPY"),
        "--chip", env.BoardConfig().get("build.mcu", "esp32"),
        "merge_bin", "-o", merged,
        "--flash_mode", env.BoardConfig().get("build.flash_mode", "dio"),
        "--flash_freq", env.subst("${__get_board_f_flash(__env__)}"),
        # Deliberately NOT passing --flash_size: esptool pads the image out to the
        # declared size, and on a 16 MB board that produced a 27 MB file.  Left out,
        # the image ends just past the last written region (a ~1.4 MB app plus the
        # two small tables), which is what the vendor ships as the ~2 MB merged bin.
        "--flash_size", "keep",
        *images,
    ]
    env.Execute(" ".join(f'"{c}"' if " " in str(c) else str(c) for c in cmd))
    print(f"[meshos] merged image: {merged}")

env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge_bin)
