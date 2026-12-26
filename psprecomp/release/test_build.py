#!/usr/bin/env python3
"""Release build test: a few made-up PSP instructions are translated and compiled with a just-assembled release folder, the way a player's PC
builds the game.

    release/test_build.py RELEASE_DIR --work DIR [--jobs N] [--zig-cache DIR] [--tools BUNDLE.host --recompiler PSPRECOMP]

A release leaves part of the compiler bundle out (assemble.py toolchain_skip), and its sdk/ holds what `cmake --install` picked. A file missing
from either would show on the players' PCs and nowhere else. build_release.py runs this test on every release it builds; it needs no game files.

For each shipped core (sdk, sdk_v3) and with an empty zig cache: CMake configures the release's SDK project with the translated code; zig compiles
that code, the SDK's main.cpp and a small program that uses every library of the bundle, and links the program, which is run when it is one for
this machine. The game itself is not linked: the core needs the overlays of the real one.

--zig-cache: use this cache instead of an empty one (a quick look by hand). With an empty one zig first builds its C++ library, on every core.
--tools and --recompiler: for a release of another system, whose own programs do not run here. The tools get the release's zig/lib and deps.
Exit code 0 = passed; the test's folder in --work is then removed. Python 3 standard library only.
"""
import argparse
import base64
import json
import os
import platform
import shutil
import struct
import subprocess
import sys

BASE = 0x08804000
ENTRY = (0x27BDFFF0, 0xAFBF000C,                            # addiu sp, sp, -16; sw ra, 12(sp)
         0x3C050880, 0x24A55000,                            # a1 = 0x08805000 (DATA)
         0xC4A00000, 0xC4A10004, 0x46010080, 0x460110C2,    # lwc1 x 2; add.s; mul.s
         0x46001903, 0x46002144, 0x460029A4, 0xE4A60008,    # div.s; sqrt.s; cvt.w.s; swc1
         0xD8A00010, 0xD8A10020, 0x60018082, 0x64818083,    # lv.q x 2; vadd.q; vdot.q
         0xD0100303, 0xD0120304, 0x65038282, 0xF8A20030,    # vrcp.s; vsin.s; vscl.q; sv.q
         0x0E201020, 0x00000000,                            # jal SUB
         0x8FBF000C, 0x03E00008, 0x27BD0010)                # lw ra, 12(sp); jr ra; addiu sp, sp, 16
SUB = (0x24020004, 0x2442FFFF, 0x1C40FFFE, 0x00000000,      # a loop
       0x03E00008, 0x00000000)
DATA = struct.pack("<12f", *range(1, 13))
PROGRAM = r"""
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <zlib.h>
#include <mbedtls/version.h>
#include <glslang/Include/glslang_c_interface.h>
extern "C" {
#include <libavcodec/avcodec.h>
}
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>

int main(int argc, char** argv) {
    std::map<std::string, std::unordered_map<int, float>> m; m["a"][argc] = std::sqrt(4.0f * argc);
    bool caught = false;
    std::thread([&] { try { throw std::runtime_error(argv[0]); } catch (const std::exception&) { caught = true; } }).join();
    std::error_code ec; const bool here = std::filesystem::exists(std::filesystem::u8path(argv[0]), ec);
    SDL_version sdl; SDL_GetVersion(&sdl);
    FT_Library ft = nullptr; const bool freetype = FT_Init_FreeType(&ft) == 0;
    char tls[32]; mbedtls_version_get_string(tls);
    const bool glsl = glslang_initialize_process() != 0;
    const bool h264 = avcodec_find_decoder(AV_CODEC_ID_H264) != nullptr;
    std::cout << "program ok: exceptions " << caught << ", files " << here << ", SDL " << int(sdl.major) << "." << int(sdl.minor) << ", FreeType " << freetype
              << ", zlib " << zlibVersion() << ", mbedTLS " << tls << ", glslang " << glsl << ", H.264 " << h264 << std::endl;
    return caught && freetype && glsl && h264 && m["a"][argc] > 0 ? 0 : 1;
}
"""
TARGET = """
add_executable(test_build_program program.cpp)
target_link_libraries(test_build_program PRIVATE PkgConfig::SDL2 PkgConfig::FREETYPE PkgConfig::MBEDTLS PkgConfig::GLSLANG PkgConfig::AVCODEC ZLIB::ZLIB)
"""


def die(msg):
    sys.exit("test_build: " + msg)


def run(cmd, env, **kw):
    cmd = [shutil.which(cmd[0], path=env["PATH"]) or cmd[0]] + cmd[1:]   # Windows would look in this process's PATH
    print("$ " + " ".join(cmd), flush=True)
    try:
        r = subprocess.run(cmd, env=env, **kw)
    except OSError as e:
        die("cannot start %s: %s" % (cmd[0], e))
    if r.returncode != 0:
        die("%s failed (exit code %d)" % (os.path.basename(cmd[0]), r.returncode))
    return r.stdout


def analysis():
    """What `psprecomp analyze` would write for a program of these two functions."""
    image = bytearray(0x1100)
    struct.pack_into("<%dI" % len(ENTRY), image, 0, *ENTRY)
    struct.pack_into("<%dI" % len(SUB), image, 0x80, *SUB)
    image[0x1000:0x1000 + len(DATA)] = DATA

    def fn(name, at, code):
        return {"name": name, "address": "0x%08X" % (BASE + at), "size": 4 * len(code), "is_external": False, "is_thunk": False, "source": "ghidra"}
    return {"binary_path": "test.bin", "module_name": "test", "heap_base": "0x08A00000",
            "module": {"name": "test", "entry": "0x%08X" % BASE, "gp": "0x0880D000", "text_start": "0x%08X" % BASE, "text_size": "0x00000200"},
            "functions": [fn("entry", 0, ENTRY), fn("FUN_%08x" % (BASE + 0x80), 0x80, SUB)],
            "imports": [{"nid": "0xD632ACDB", "stub_addr": "0x%08X" % (BASE + 0x100), "name": "sceKernelLoadModule", "module_name": "ModuleMgrForUser"}],
            "relocations": [], "xrefs": [], "constructors": [], "mid_entries": [],
            "segments": [{"p_vaddr": "0x%08X" % BASE, "p_filesz": len(image), "p_memsz": len(image), "p_flags": 7,
                          "data_b64": base64.b64encode(bytes(image)).decode()}]}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("release")
    ap.add_argument("--work", required=True)
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--zig-cache")
    ap.add_argument("--tools")
    ap.add_argument("--recompiler")
    a = ap.parse_args()
    rel = os.path.abspath(a.release)
    tc = os.path.join(rel, "toolchain")
    plat = json.load(open(os.path.join(tc, "toolchain.json"), encoding="utf-8"))["platform"]
    exe = ".exe" if plat.startswith("windows") else ""
    here = {"win32": "windows", "darwin": "darwin"}.get(sys.platform, sys.platform)
    native = plat == "%s-%s" % (here, {"AMD64": "x86_64"}.get(platform.machine(), platform.machine()))
    if not native and not (a.tools and a.recompiler):
        die("this release is for %s: --tools and --recompiler are needed" % plat)
    for n in ("bin/ninja", "bin/zig-cc", "bin/zig-c++", "bin/zig-ar", "bin/zig-ranlib", "cmake/bin/cmake", "zig/zig", "bin/pspdecrypt"):
        if not os.path.isfile(os.path.join(tc, n + exe)):
            die("toolchain/%s is missing" % (n + exe))

    work = os.path.join(os.path.abspath(a.work), "test-build")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    tools = os.path.abspath(a.tools) if a.tools else tc
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=os.path.abspath(a.zig_cache or os.path.join(work, "zig-cache")), PSPRECOMP_CROSS_MID="1",
               PATH=os.pathsep.join([os.path.join(tools, "bin"), os.path.join(tools, "cmake", "bin"), os.environ.get("PATH", "")]))
    env.pop("ZIG_LIB_DIR", None)
    tcfile = os.path.join(tc, "toolchain.cmake")
    if a.tools:
        env["ZIG_LIB_DIR"] = os.path.join(tc, "zig", "lib")
        tcfile = os.path.join(work, "toolchain.cmake")
        with open(tcfile, "w", encoding="utf-8") as f:
            f.write('include("%s")\nset(PSPRECOMP_DEPS_CMAKE "%s")\n' % tuple(
                os.path.join(*p).replace("\\", "/") for p in ((tools, "toolchain-cross.cmake"), (tc, "deps.cmake"))))

    out = os.path.join(work, "output")
    with open(os.path.join(work, "analysis.json"), "w", encoding="utf-8") as f:
        json.dump(analysis(), f)
    run([a.recompiler or os.path.join(rel, "bin", "psprecomp" + exe), "recompile", os.path.join(work, "analysis.json"), "-o", out], env)
    with open(os.path.join(out, "program.cpp"), "w", encoding="utf-8") as f:
        f.write(PROGRAM)
    with open(os.path.join(out, "CMakeLists.txt"), "a", encoding="utf-8") as f:
        f.write(TARGET)

    for sdk, level in (("sdk", ""), ("sdk_v3", "v3")):
        if not os.path.isdir(os.path.join(rel, sdk)):
            if level:
                continue
            die("sdk/ is missing")
        build = os.path.join(work, "build-" + sdk)
        run(["cmake", "-S", os.path.join(rel, sdk), "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_TOOLCHAIN_FILE=" + tcfile,
             "-DPSPRECOMP_OUTPUT_DIR=" + out, "-DPSPRECOMP_X86_LEVEL=" + level, "-DCMAKE_EXE_LINKER_FLAGS=-s"], env)
        rules = run(["ninja", "-C", build, "-t", "targets", "all"], env, stdout=subprocess.PIPE).decode("utf-8", "replace")
        names = [line.rsplit(": ", 1)[0] for line in rules.splitlines()]
        main_obj = [n for n in names if "psprecomp_runtime.dir/" in n and n.endswith((".o", ".obj"))]
        if not main_obj:
            die("the SDK project has no main.cpp to compile")
        run(["ninja", "-C", build, "-j", str(a.jobs), "test_recomp", "test_build_program"] + main_obj, env)
        prog = os.path.join(build, "recomp_build", "test_build_program" + exe)
        if native:
            run([prog], env)
        elif not os.path.isfile(prog):
            die("%s was not linked" % prog)
        print("test_build: %s ok" % sdk, flush=True)
    shutil.rmtree(work, ignore_errors=True)
    print("test_build: %s builds a game (%s)" % (os.path.basename(rel), plat))


if __name__ == "__main__":
    main()
