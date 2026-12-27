#!/usr/bin/env python3
"""Write THIRD-PARTY-NOTICES.txt for a release from toolchain/versions.json: every bundled component, its version, license and the
pinned source URL with sha256, and the LGPL written offer for FFmpeg.

  third_party_notices.py --versions toolchain/versions.json -o THIRD-PARTY-NOTICES.txt [--source-cache DIR]

The file also lists the third-party code compiled into the game from this repository (runtime/third_party, fonts, the CA bundle,
VCKing101's button prompt code...) and ends with the full licence text of each of those. With --source-cache (the folder holding
the pinned source tarballs of versions.json, as the Android build has them) the licence texts of the bundled libraries are copied
out of their tarballs and appended too, so the one file is complete where no licenses/ folder ships (the Android app's assets).

Why FFmpeg needs this: libavcodec.a / libavutil.a (LGPL 2.1 or later, built by toolchain/build_bundle.py without any GPL or
non-free option) ship in the toolchain bundle and are linked statically into the game on the player's own machine. The exact
sources are the pinned tarball below; the build flags are in toolchain/build_bundle.py (the notice repeats them). Because the
player compiles and links the game from the shipped static libraries, replacing libavcodec.a with a modified build is possible
(the SDK link project takes it from toolchain/deps/lib).
"""
import argparse
import json
import os
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)

LICENSES = {
    "zlib": "zlib license", "freetype": "FreeType License (FTL) or GPL-2.0", "sdl2": "zlib license",
    "mbedtls": "Apache-2.0 or GPL-2.0-or-later", "openssl": "Apache-2.0", "pspdecrypt": "GPL-3.0", "ffmpeg": "LGPL-2.1-or-later",
    "libadrenotools": "BSD-2-Clause", "liblinkernsbypass": "BSD-2-Clause",
    "glslang": "BSD-3-Clause and others (see its LICENSE.txt)", "vulkan_headers": "Apache-2.0 or MIT",
}
USES = {
    "zlib": "linked into the game; used by the toolchain's pspdecrypt",
    "freetype": "linked into the game (menu text)",
    "sdl2": "linked into the game and the setup wizard (window, input, audio)",
    "mbedtls": "TLS for the optional cloud-sync feature, statically linked into the game (the Mozilla CA root bundle it trusts, MPL-2.0, is embedded too: runtime/assets/ca)",
    "openssl": "libcrypto statically linked into pspdecrypt only (SHA-256, DES-CBC)",
    "pspdecrypt": "separate executable the installer runs to decrypt the game's EBOOT.BIN (not linked into anything)",
    "ffmpeg": "libavcodec/libavutil, ATRAC3, ATRAC3+ and H.264 decoders only, linked statically into the game",
    "libadrenotools": "Android only: loads a community Vulkan driver chosen in Settings (custom GPU drivers) instead of the phone's own; linked into the game, plus four small hook libraries in the APK",
    "liblinkernsbypass": "Android only: linker-namespace helper of libadrenotools, linked into the game",
    "glslang": "compiles the game's shaders to SPIR-V for the Vulkan renderer, linked into the game",
    "vulkan_headers": "headers of the Vulkan renderer (nothing linked)",
}
# Licence files inside each pinned source tarball (paths below the tarball's top folder).
TARBALL_LICENSES = {
    "zlib": ["LICENSE"], "freetype": ["docs/FTL.TXT"], "sdl2": ["LICENSE.txt"], "mbedtls": ["LICENSE"], "openssl": ["LICENSE.txt"],
    "pspdecrypt": ["LICENSE.TXT"], "ffmpeg": ["LICENSE.md", "COPYING.LGPLv2.1"], "libadrenotools": ["LICENSE"],
    "liblinkernsbypass": ["LICENSE"], "glslang": ["LICENSE.txt"], "vulkan_headers": ["LICENSE.md"],
}
# Third-party code and data compiled into the game from this repository: (name, licence, use, licence file in the repo or None).
IN_REPO = [
    ("Dissidia012-pc button prompt drawing (VCKing101, github.com/VCKing101/Dissidia012-pc)", "MIT",
     "games/dissidia/runtime/button_prompts.cpp draws the controller button symbols; the online pad link, controls extras, analogue "
     "walking, cheats and Japanese movie splicing follow their design and notes", "games/dissidia/docs/research/vcking101/LICENSE"),
    ("PPSSPP (github.com/hrydgard/ppsspp)", "GPL-2.0-or-later",
     "VFPU maths (runtime/src/vfpu_ppsspp) and parts of the runtime's PSP behaviour; under this program's own GPL licence", None),
    ("Arm astc-encoder (github.com/ARM-software/astc-encoder)", "Apache-2.0",
     "ASTC texture decoding (runtime/third_party/astcenc)", "runtime/third_party/astcenc/LICENSE.txt"),
    ("AMD FidelityFX Super Resolution 1 (github.com/GPUOpen-Effects/FidelityFX-FSR)", "MIT",
     "the EASU / RCAS upscale filter (runtime/third_party/fsr1)", "runtime/third_party/fsr1/LICENSE.txt"),
    ("QR Code generator library (Project Nayuki)", "MIT", "QR codes on screen (runtime/third_party/qrcodegen)",
     "runtime/third_party/qrcodegen/LICENSE"),
    ("rcheevos (github.com/RetroAchievements/rcheevos)", "MIT", "RetroAchievements client (runtime/third_party/rcheevos)",
     "runtime/third_party/rcheevos/LICENSE"),
    ("XZ Embedded (Lasse Collin and others)", "0BSD", "xz decompression of mod deltas (runtime/third_party/xz-embedded)",
     "runtime/third_party/xz-embedded/COPYING"),
    ("OpenXR headers (github.com/KhronosGroup/OpenXR-SDK)", "Apache-2.0 OR MIT", "headers of the VR headset output (runtime/third_party/openxr), nothing linked",
     "runtime/third_party/openxr/LICENSE"),
    ("OpenXR loader for Android (Khronos)", "Apache-2.0", "android/vr/libopenxr_loader.so, in the headset's app only", "runtime/third_party/openxr/LICENSE"),
    ("Mesa Turnip (mesa3d.org), with parts of github.com/Jbbrack03/Quest-3-Turnip-Driver", "MIT",
     "the graphics driver in the headset's app only (android/vr/gpu_driver.zip; changes: android/vr/turnip-quest3.patch)", "android/vr/turnip-LICENSE.txt"),
    ("Vulkan Memory Allocator (AMD)", "MIT", "GPU memory of the Vulkan renderer (runtime/third_party/vk_mem_alloc.h)",
     "runtime/third_party/vk_mem_alloc.h"),
    ("glad 2 loader", "(WTFPL OR CC0-1.0) AND Apache-2.0", "the OpenGL loader (runtime/src/glad.c, runtime/include/glad)", None),
    ("Khronos platform header", "MIT-style (Khronos)", "runtime/include/KHR/khrplatform.h", "runtime/include/KHR/khrplatform.h"),
    ("Mozilla CA certificate bundle (via curl.se)", "MPL-2.0", "the trusted roots of cloud sync (runtime/assets/ca/cacert.pem)", None),
    ("SDL_GameControllerDB (github.com/mdqinc/SDL_GameControllerDB)", "zlib", "the built-in controller mappings", None),
    ("Cinzel font", "SIL Open Font License 1.1", "menu titles", "runtime/assets/fonts/OFL-Cinzel.txt"),
    ("Crimson Text font", "SIL Open Font License 1.1", "menu text", "runtime/assets/fonts/OFL-CrimsonText.txt"),
    ("Noto Sans and Noto Sans Mono fonts", "SIL Open Font License 1.1", "menu text, the installer's build log", "runtime/assets/fonts/OFL-NotoSans.txt"),
    ("miniz", "MIT", "zip handling of the setup", "setup/third_party/LICENSE-miniz.txt"),
    ("portable-file-dialogs (Sam Hocevar)", "WTFPL", "file dialogs of the setup", "setup/third_party/LICENSE-pfd.txt"),
]


# Frame generation's helper programs (sdk/bin/psprecomp-fg-*), listed with --fg-helpers <platform> under a heading of their own:
# they are separate programs that the game starts, and none of this is linked into the game.
_LSFG = [
    ("LSFG4-VK (AreChen, github.com/AreChen/LSFG4-VK)", "GPL-3.0-only",
     "psprecomp-fg-lsfg, which as a whole is under the GPL version 3. Its complete corresponding source is the folders "
     "psprecomp/runtime/fg_helper, psprecomp/runtime/third_party/lsfg4-vk and psprecomp/runtime/third_party/bloodframe-mako/volk, "
     "and the file psprecomp/runtime/include/psp_fg_protocol.h (psprecomp/runtime/CMakeLists.txt "
     "adds them to the build), of https://github.com/schindlershadow/dissidia at the commit in release.json "
     "(components.game.commit). Nothing of "
     "Lossless Scaling is part of a release: it reads your own copy", "runtime/third_party/lsfg4-vk/LICENSE"),
    ("DXBC translator (from DXVK; in LSFG4-VK)", "zlib", "part of psprecomp-fg-lsfg", "runtime/third_party/lsfg4-vk/third_party/dxbc/LICENSE.md"),
    ("PicoSHA2 (okdshin; in LSFG4-VK)", "MIT", "part of psprecomp-fg-lsfg", "runtime/third_party/lsfg4-vk/third_party/picosha2/LICENSE"),
]
_VOLK = "runtime/third_party/bloodframe-mako/volk/LICENSE.md"
_MAKO = ("MAKO FG by Eugenio Segala (https://huggingface.co/eugeniosegala/MAKO-FG, CC BY-NC 4.0, "
         "https://creativecommons.org/licenses/by-nc/4.0/, unchanged, for non-commercial use)")
FG_HELPERS = {
    "windows": _LSFG + [
        ("Bloodframe MAKO runtime", "MIT", "psprecomp-fg-mako. The model it runs, " + _MAKO + ", is not part of a release: "
         "the game downloads it from its author when you turn frame generation on", "runtime/third_party/bloodframe-mako/LICENSE.md"),
        ("volk (Arseny Kapoulkine)", "MIT", "the Vulkan loader of both helper programs", _VOLK),
    ],
    "linux": _LSFG + [("volk (Arseny Kapoulkine)", "MIT", "the Vulkan loader of psprecomp-fg-lsfg", _VOLK)],
}
FG_HELPERS["android"] = FG_HELPERS["windows"]
FG_NOTES = {
    "android": "",
    "windows": "",
    "linux": "The MAKO FG engine is not part of a release: when you turn frame generation on, the game downloads the author's own "
             "host program (mako-fg-host V1.34) and its model from the author and runs that program. " + _MAKO + ".",
}


def header_licence(path):
    """The first comment block of a source file (its licence; an include guard before it is skipped), comment markers removed."""
    out, started = [], False
    for line in open(path, encoding="utf-8", errors="replace"):
        t = line.strip()
        is_comment = t.startswith(("//", "/*", "*"))
        if not started:
            if is_comment:
                started = True
            else:
                continue
        if not (is_comment or t == ""):
            break
        out.append(t.lstrip("/*").strip())
        if t.endswith("*/") and len(out) > 3:
            break
    return "\n".join(out).strip()


def repo_text(rel):
    p = os.path.join(REPO, rel)
    if not os.path.isfile(p):
        return None
    if p.endswith((".h", ".hpp", ".c", ".cpp")):
        return header_licence(p)
    return open(p, encoding="utf-8", errors="replace").read().strip()


def tarball_texts(cache, name, url):
    f = os.path.join(cache, url.rsplit("/", 1)[1])
    if not os.path.isfile(f):
        return []
    want = TARBALL_LICENSES.get(name, [])
    got = []
    with tarfile.open(f) as t:
        for m in t.getmembers():
            rel = m.name.split("/", 1)[1] if "/" in m.name else m.name
            if m.isfile() and rel in want:
                got.append((rel, t.extractfile(m).read().decode("utf-8", "replace").strip()))
    return sorted(got, key=lambda x: want.index(x[0]))
FFMPEG_FLAGS = ("--disable-everything --disable-autodetect --disable-programs --disable-doc --disable-debug --disable-network "
                "--disable-avformat --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample --disable-x86asm "
                "--enable-avcodec --enable-avutil --enable-decoder=atrac3,atrac3p,h264 --enable-static --disable-shared")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--versions", required=True)
    ap.add_argument("-o", "--output", required=True)
    ap.add_argument("--source-cache", help="folder with the pinned source tarballs: append their licence texts")
    ap.add_argument("--fg-helpers", choices=sorted(FG_HELPERS), help="the release of this platform ships frame generation helper programs")
    a = ap.parse_args()
    helpers = FG_HELPERS.get(a.fg_helpers, [])
    v = json.load(open(a.versions))
    if a.fg_helpers == "android":   # there both helpers link the custom-driver loader statically: part of the GPL program's source
        src = ["%s (sha256 %s)" % (v["sources"][n]["url"], v["sources"][n]["sha256"]) for n in ("libadrenotools", "liblinkernsbypass")]
        name, lic, use, text = helpers[0]
        helpers = [(name, lic, use + ". On Android it also links libadrenotools and liblinkernsbypass (both BSD-2-Clause) statically, so their "
                    "source tarballs %s and %s, and psprecomp/android/build_deps.py, which builds them, are part of that source" % tuple(src), text)] + helpers[1:]
    out = ["THIRD-PARTY NOTICES", "", "This release bundles the components below. Their license texts are in this folder (licenses/) and in",
           "toolchain/licenses/. The program itself (psprecomp) is under the license in psprecomp-LICENSE.txt. The game's own files are",
           "never part of a release: they are read from your own disc image on your machine.", ""]
    for name, e in sorted(v["sources"].items()):
        out += ["%s %s" % (name, e["version"]), "  license: %s" % LICENSES.get(name, "see the source"),
                "  use:     %s" % USES.get(name, ""), "  source:  %s" % e["url"], "  sha256:  %s" % e["sha256"], ""]
    out += ["zig %s (MIT) - the C/C++ compiler the game is built with: https://ziglang.org/" % v["zig"]["version"],
            "cmake %s (BSD-3-Clause), ninja %s (Apache-2.0) - build tools" % (v["cmake"]["version"], v["ninja"]["version"]),
            "portable-file-dialogs (WTFPL) - system file dialogs of the wizard",
            "SDL_GameControllerDB (zlib license, Copyright (C) 1997-2025 Sam Lantinga) - the controller mapping database built into the game: https://github.com/mdqinc/SDL_GameControllerDB", "", ""]
    ff = v["sources"]["ffmpeg"]
    out += ["WRITTEN OFFER AND NOTES FOR FFmpeg (LGPL 2.1 or later)", "",
            "FFmpeg %s is used unmodified except for two build-time edits made by toolchain/build_bundle.py: HAVE_SYSCTL is set to 0 in" % ff["version"],
            "the generated config.h (the target C library's headers lack <sys/sysctl.h>), and on Windows the unsupported linker option",
            "--pic-executable is dropped from configure. No GPL or non-free component is enabled. Configure options:", "",
            "  " + FFMPEG_FLAGS, "",
            "The complete corresponding source is the tarball %s (sha256 %s), also available from https://ffmpeg.org/." % (ff["url"], ff["sha256"]),
            "The build script is toolchain/build_bundle.py in the source repository of this release. If you want the source from the",
            "distributor of this release instead, open an issue at the project's GitHub page and it will be provided for at least three",
            "years after the release. You may replace libavcodec.a and libavutil.a in toolchain/deps/lib with your own build and rebuild",
            "the game (run the wizard's Rebuild); the game is linked on your machine, so this needs no tools beyond the bundle.", ""]
    out += ["", "COMPILED INTO THE GAME FROM THIS REPOSITORY", ""]
    for name, lic, use, _ in IN_REPO:
        out += [name, "  license: %s" % lic, "  use:     %s" % use, ""]
    if helpers:
        out += ["", "SEPARATE PROGRAMS SHIPPED BESIDE THE GAME (not linked into it)", "",
                "These run as processes of their own, which the game starts and talks to through pipes or sockets.", ""]
        for name, lic, use, _ in helpers:
            out += [name, "  license: %s" % lic, "  use:     %s" % use, ""]
        if FG_NOTES[a.fg_helpers]:
            out += [FG_NOTES[a.fg_helpers], ""]
    out += ["The game's HD texture pack (our own AI upscales, github.com/schindlershadow/dissidia-hd-textures) is not part of a release:",
            "the setup downloads it.", ""]
    bar = "=" * 100
    out += ["", "FULL LICENSE TEXTS", ""]
    for name, lic, _, rel in IN_REPO + helpers:
        text = repo_text(rel) if rel else None
        if text:
            out += [bar, "%s (%s) - %s" % (name, lic, rel), bar, "", text, ""]
    if a.source_cache:
        for name, e in sorted(v["sources"].items()):
            for rel, text in tarball_texts(a.source_cache, name, e["url"]):
                out += [bar, "%s %s - %s" % (name, e["version"], rel), bar, "", text, ""]
    open(a.output, "w", encoding="utf-8").write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
