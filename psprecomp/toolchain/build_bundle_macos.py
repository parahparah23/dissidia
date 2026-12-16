#!/usr/bin/env python3
"""Build the toolchain bundle of a macOS release (ALPHA: built in CI, never run in game; docs/installer.md "macOS releases").

  build_bundle_macos.py darwin-arm64|darwin-x86_64 --out DIR [--cache DIR] [--work DIR] [--jobs N] [--keep]

Runs ON a Mac of that architecture (a GitHub macOS runner). Unlike the Linux / Windows bundle (build_bundle.py: zig clang + libc++),
the compiler is Apple's clang from the Xcode Command Line Tools: SDL2 and the runtime need Apple's frameworks (Cocoa, Metal, IOKit,
...), which only the macOS SDK has, so the player's Mac needs the Command Line Tools anyway (`xcode-select --install`; psp_build.py
checks). The C++ library is the system libc++ (its ABI is stable across Xcode versions); -mmacosx-version-min pins what the core and
the player's code may use. Layout, as the other bundles where it matters to the SDK and the installer:

  cmake/  bin/ninja      pinned cmake (the universal CMake.app contents) and ninja (versions.json)
  deps/{include,lib}     static zlib, FreeType, SDL2, mbedTLS, libavcodec (ATRAC3/ATRAC3+/H.264 only)
  bin/pspdecrypt         EBOOT.BIN decryptor (GPL-3.0, with a minimal static libcrypto)
  toolchain.cmake        compilers (/usr/bin/clang, clang++), architecture, deployment target, deps
  deps.cmake             the PkgConfig::SDL2 / FREETYPE / MBEDTLS / AVCODEC and ZLIB::ZLIB targets
  toolchain.json         the bundle's identity: bundle_version, platform, zig_target ("<arch>-macos"), zig ("apple-clang")

No Vulkan (runtime/CMakeLists.txt leaves it out on Apple: it would need MoltenVK), so no glslang. Python 3 standard library only.
"""
import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from build_bundle import log, die, fetch, extract, run   # noqa: E402  (the same pinned downloads and checks)


def framework_libs(pc):
    """What a static link of SDL2 needs besides itself, from sdl2.pc (Libs.private): -l names and frameworks as -Wl,-framework,X."""
    out = []
    if not os.path.isfile(pc):
        return out
    for line in open(pc, encoding="utf-8"):
        if not line.startswith(("Libs.private:", "Libs:")):
            continue
        toks = line.split(":", 1)[1].split()
        i = 0
        while i < len(toks):
            t = toks[i]
            if t == "-framework" and i + 1 < len(toks):
                out.append("-Wl,-framework," + toks[i + 1]); i += 2; continue
            if t.startswith("-Wl,-framework,") or t.startswith("-Wl,-weak_framework,"):
                out.append(t)
            elif t.startswith("-l") and t[2:] not in ("SDL2", "SDL2main"):
                out.append(t[2:])
            i += 1
    seen = []
    for x in out:
        if x not in seen:
            seen.append(x)
    return seen


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("platform", choices=["darwin-arm64", "darwin-x86_64"])
    ap.add_argument("--out", required=True)
    ap.add_argument("--cache")
    ap.add_argument("--work")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    if sys.platform != "darwin":
        die("a macOS bundle is built on a Mac (its compiler is the Xcode Command Line Tools' clang)")
    ver = json.load(open(os.path.join(HERE, "versions.json")))
    plat = a.platform
    pinfo = ver["platforms"][plat]
    arch = pinfo["arch"]
    if platform.machine() != arch:
        die("this Mac is %s; build the %s bundle on a %s Mac" % (platform.machine(), plat, arch))
    if subprocess.run(["xcrun", "--find", "clang"], capture_output=True).returncode != 0:
        die("the Xcode Command Line Tools are missing (xcode-select --install)")
    clang_ver = subprocess.run(["/usr/bin/clang", "--version"], capture_output=True, text=True).stdout.splitlines()[0].strip()
    sdk = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True).stdout.strip()
    out = os.path.abspath(a.out)
    cache = os.path.abspath(a.cache or out + ".cache")
    work = os.path.abspath(a.work or out + ".work")
    j = str(a.jobs)
    minos = pinfo["macos_min"]
    cflags = "-arch %s -mmacosx-version-min=%s" % (arch, minos)

    files = {"cmake": fetch(ver["cmake"]["files"][plat], cache), "ninja": fetch(ver["ninja"]["files"][plat], cache)}
    for name in ("zlib", "freetype", "sdl2", "mbedtls", "openssl", "pspdecrypt", "ffmpeg"):
        files[name] = fetch(ver["sources"][name], cache)

    for d in (out, work):
        if os.path.isdir(d):
            shutil.rmtree(d)
    os.makedirs(os.path.join(out, "bin"))
    os.makedirs(work)
    log("unpacking cmake / ninja")
    extract(files["cmake"], os.path.join(out, "cmake"), strip=ver["cmake"]["files"][plat].get("strip", 1))
    extract(files["ninja"], os.path.join(out, "bin"), strip=0)
    os.chmod(os.path.join(out, "bin", "ninja"), 0o755)
    cmake = os.path.join(out, "cmake", "bin", "cmake")
    ninja = os.path.join(out, "bin", "ninja")
    env = dict(os.environ, MACOSX_DEPLOYMENT_TARGET=minos)
    env["PATH"] = os.pathsep.join([os.path.join(out, "bin"), os.path.join(out, "cmake", "bin"), env["PATH"]])

    tcf = os.path.join(work, "deps_toolchain.cmake")
    with open(tcf, "w") as f:
        f.write('set(CMAKE_C_COMPILER /usr/bin/clang)\nset(CMAKE_CXX_COMPILER /usr/bin/clang++)\n')
        f.write('set(CMAKE_OSX_ARCHITECTURES %s CACHE STRING "")\nset(CMAKE_OSX_DEPLOYMENT_TARGET %s CACHE STRING "")\n' % (arch, minos))
        f.write('set(CMAKE_MAKE_PROGRAM "%s" CACHE FILEPATH "")\nset(CMAKE_POSITION_INDEPENDENT_CODE ON)\n' % ninja)

    deps = os.path.join(out, "deps")
    os.makedirs(os.path.join(deps, "lib"))
    os.makedirs(os.path.join(deps, "include"))

    def src(name):
        d = os.path.join(work, "src-" + name)
        log("unpacking " + name)
        extract(files[name], d, 1)
        return d

    def cmake_build(name, srcdir, opts):
        bd = os.path.join(work, "build-" + name)
        run([cmake, "-S", srcdir, "-B", bd, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_TOOLCHAIN_FILE=" + tcf,
             "-DCMAKE_INSTALL_PREFIX=" + deps, "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"] + opts, env=env)
        run([cmake, "--build", bd, "-j", j], env=env)
        run([cmake, "--install", bd], env=env)

    log("building zlib")   # the static library only (as build_bundle.py)
    zsrc = src("zlib")
    zbd = os.path.join(work, "build-zlib")
    run([cmake, "-S", zsrc, "-B", zbd, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_TOOLCHAIN_FILE=" + tcf,
         "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"], env=env)
    run([cmake, "--build", zbd, "-j", j, "--target", "zlibstatic"], env=env)
    built = [f for f in os.listdir(zbd) if f in ("libz.a", "libzlibstatic.a", "libzlib.a")]
    if not built:
        die("zlib static library not found in " + zbd)
    shutil.copy2(os.path.join(zbd, built[0]), os.path.join(deps, "lib", "libz.a"))
    shutil.copy2(os.path.join(zsrc, "zlib.h"), os.path.join(deps, "include", "zlib.h"))
    shutil.copy2(os.path.join(zbd, "zconf.h"), os.path.join(deps, "include", "zconf.h"))
    log("building FreeType")
    cmake_build("freetype", src("freetype"), ["-DBUILD_SHARED_LIBS=OFF", "-DFT_DISABLE_ZLIB=ON", "-DFT_DISABLE_BZIP2=ON",
                                              "-DFT_DISABLE_PNG=ON", "-DFT_DISABLE_HARFBUZZ=ON", "-DFT_DISABLE_BROTLI=ON"])
    log("building SDL2")
    cmake_build("sdl2", src("sdl2"), ["-DSDL_SHARED=OFF", "-DSDL_STATIC=ON", "-DSDL_TEST=OFF", "-DSDL_TESTS=OFF",
                                      "-DSDL_INSTALL_TESTS=OFF", "-DSDL_ASSERTIONS=disabled", "-DSDL_LIBSAMPLERATE=OFF"])
    log("building mbedTLS")
    cmake_build("mbedtls", src("mbedtls"), ["-DENABLE_TESTING=OFF", "-DENABLE_PROGRAMS=OFF", "-DUSE_SHARED_MBEDTLS_LIBRARY=OFF",
                                            "-DUSE_STATIC_MBEDTLS_LIBRARY=ON", "-DGEN_FILES=OFF"])
    log("building FFmpeg (libavcodec: ATRAC3/ATRAC3+/H.264 decoders only)")
    fsrc = src("ffmpeg")
    fbd = os.path.join(work, "build-ffmpeg")
    os.makedirs(fbd)
    run([os.path.join(fsrc, "configure"), "--prefix=" + deps, "--cc=/usr/bin/clang", "--arch=" + pinfo["ffmpeg_arch"],
         "--target-os=darwin", "--disable-everything", "--disable-autodetect", "--disable-programs", "--disable-doc", "--disable-debug",
         "--disable-network", "--disable-avformat", "--disable-avdevice", "--disable-avfilter", "--disable-swscale",
         "--disable-swresample", "--disable-x86asm", "--disable-asm", "--enable-avcodec", "--enable-avutil",
         "--enable-decoder=atrac3,atrac3p,h264", "--enable-pthreads", "--enable-static", "--disable-shared", "--enable-pic",
         "--extra-cflags=" + cflags, "--extra-ldflags=" + cflags], env=env, cwd=fbd)
    run(["make", "-j", j], env=env, cwd=fbd)
    run(["make", "install"], env=env, cwd=fbd)

    log("building OpenSSL libcrypto (static, for pspdecrypt)")
    osrc = src("openssl")
    run(["perl", os.path.join(osrc, "Configure"), pinfo["openssl_target"], "no-shared", "no-asm", "no-tests", "no-threads", "no-dso",
         "no-engine", "no-module", "no-legacy", "no-autoload-config", "no-ssl", "no-tls", "no-dtls", "no-comp", "no-ocsp", "no-cms",
         "no-ts", "no-ct", "no-srp", "no-psk", "-mmacosx-version-min=" + minos], env=env, cwd=osrc)
    run(["make", "-j", j, "build_libs"], env=env, cwd=osrc)
    log("building pspdecrypt")
    psrc = src("pspdecrypt")
    pobj = os.path.join(work, "pspdecrypt-obj")
    os.makedirs(pobj)
    objs = []
    for sub in ("", "libkirk"):
        for fn in sorted(os.listdir(os.path.join(psrc, sub))):
            base, ext = os.path.splitext(fn)
            if ext not in (".c", ".cpp") or (sub == "" and base == "kl4e_test"):
                continue
            o = os.path.join(pobj, (sub + "_" if sub else "") + base + ".o")
            cc = "/usr/bin/clang" if ext == ".c" else "/usr/bin/clang++"
            run([cc] + cflags.split() + ["-O3", "-I" + osrc + "/include", "-I" + os.path.join(deps, "include"), "-I" + psrc] +
                (["-std=c++17"] if ext == ".cpp" else []) + ["-c", os.path.join(psrc, sub, fn), "-o", o], env=env)
            objs.append(o)
    run(["/usr/bin/clang++"] + cflags.split() + ["-o", os.path.join(out, "bin", "pspdecrypt")] + objs +
        [os.path.join(deps, "lib", "libz.a"), os.path.join(osrc, "libcrypto.a")], env=env)
    shutil.copy2(os.path.join(psrc, "LICENSE.TXT"), os.path.join(out, "bin", "pspdecrypt-LICENSE.txt"))

    os.makedirs(os.path.join(out, "licenses"))
    for lname, lfiles in (("ffmpeg", ["COPYING.LGPLv2.1", "LICENSE.md"]), ("sdl2", ["LICENSE.txt"]), ("zlib", ["LICENSE"]),
                          ("freetype", ["docs/FTL.TXT", "docs/LICENSE.TXT"]), ("openssl", ["LICENSE.txt"]),
                          ("mbedtls", ["LICENSE", "apache-2.0.txt"])):
        for lf in lfiles:
            lp = os.path.join(work, "src-" + lname, lf)
            if os.path.isfile(lp):
                shutil.copy2(lp, os.path.join(out, "licenses", "%s-%s" % (lname, os.path.basename(lf))))

    libdir = os.path.join(deps, "lib")
    for fn in os.listdir(libdir):
        p = os.path.join(libdir, fn)
        if re.search(r"\.dylib$", fn) or os.path.islink(p):
            os.remove(p)
    for sub in ("bin", "share"):
        shutil.rmtree(os.path.join(deps, sub), ignore_errors=True)

    def lib(*names):
        for n in names:
            if os.path.isfile(os.path.join(libdir, n)):
                return n
        die("none of %s in %s (have: %s)" % (names, libdir, sorted(os.listdir(libdir))))

    sdl_lib, ft_lib, z_lib = lib("libSDL2.a"), lib("libfreetype.a"), lib("libz.a")
    mbed_libs = [lib("libmbedtls.a"), lib("libmbedx509.a"), lib("libmbedcrypto.a")] + \
        [n for n in ("libeverest.a", "libp256m.a") if os.path.isfile(os.path.join(libdir, n))]
    sdl_sys = framework_libs(os.path.join(libdir, "pkgconfig", "sdl2.pc"))
    if not any("Cocoa" in x for x in sdl_sys):
        die("sdl2.pc names no Cocoa framework (Libs.private: %s): the static SDL would not link" % sdl_sys)
    pcd = os.path.join(libdir, "pkgconfig")
    if os.path.isdir(pcd):
        for fn in os.listdir(pcd):
            if fn.endswith(".pc"):
                pp = os.path.join(pcd, fn)
                txt = re.sub(r"^prefix=.*$", "prefix=${pcfiledir}/../..", open(pp).read(), flags=re.M)
                open(pp, "w").write(txt)

    with open(os.path.join(out, "deps.cmake"), "w") as f:
        f.write("""# Generated by build_bundle_macos.py. The dependency targets under the names the runtime's CMake uses for the pkg-config ones.
get_filename_component(_psp_deps "${CMAKE_CURRENT_LIST_DIR}/deps" ABSOLUTE)
set(PSPRECOMP_BUNDLED_DEPS TRUE)
function(_psp_dep name incdirs libs)
    add_library(PkgConfig::${name} INTERFACE IMPORTED GLOBAL)
    set_property(TARGET PkgConfig::${name} PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${incdirs}")
    set_property(TARGET PkgConfig::${name} PROPERTY INTERFACE_LINK_LIBRARIES "${libs}")
endfunction()
""")
        f.write('_psp_dep(SDL2 "${_psp_deps}/include/SDL2" "${_psp_deps}/lib/%s;%s")\n' % (sdl_lib, ";".join(sdl_sys)))
        f.write('_psp_dep(FREETYPE "${_psp_deps}/include/freetype2" "${_psp_deps}/lib/%s")\n' % ft_lib)
        f.write('set(SDL2_FOUND TRUE)\nset(SDL2_INCLUDE_DIRS "${_psp_deps}/include/SDL2")\nset(SDL2_VERSION "%s")\n' % ver["sources"]["sdl2"]["version"])
        f.write('set(FREETYPE_FOUND TRUE)\nset(FREETYPE_VERSION "%s")\n' % ver["sources"]["freetype"]["version"])
        f.write('_psp_dep(MBEDTLS "${_psp_deps}/include" "%s")\n' % ";".join("${_psp_deps}/lib/" + n for n in mbed_libs))
        f.write('set(MBEDTLS_FOUND TRUE)\nset(MBEDTLS_VERSION "%s")\n' % ver["sources"]["mbedtls"]["version"])
        f.write('set(GLSLANG_FOUND FALSE)\nset(VULKAN_HEADERS_FOUND FALSE)\n')
        f.write('_psp_dep(AVCODEC "${_psp_deps}/include" "${_psp_deps}/lib/%s;${_psp_deps}/lib/%s;m;pthread")\n' %
                (lib("libavcodec.a"), lib("libavutil.a")))
        f.write('set(AVCODEC_FOUND TRUE)\nset(AVCODEC_VERSION "%s")\n' % ver["sources"]["ffmpeg"]["version"])
        f.write('add_library(ZLIB::ZLIB STATIC IMPORTED GLOBAL)\n'
                'set_target_properties(ZLIB::ZLIB PROPERTIES IMPORTED_LOCATION "${_psp_deps}/lib/%s" INTERFACE_INCLUDE_DIRECTORIES "${_psp_deps}/include")\n'
                'set(ZLIB_FOUND TRUE)\n' % z_lib)

    with open(os.path.join(out, "toolchain.cmake"), "w") as f:
        f.write("""# Generated by build_bundle_macos.py: the macOS bundle's CMake toolchain file (ALPHA).
# The compiler is the Xcode Command Line Tools' clang (the macOS SDK and Apple's frameworks come with it); the bundle pins the
# architecture and the oldest macOS the core and the player's code may use, and brings cmake, ninja and the static libraries.
get_filename_component(_psp_tc "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
set(CMAKE_C_COMPILER   /usr/bin/clang)
set(CMAKE_CXX_COMPILER /usr/bin/clang++)
set(CMAKE_OSX_ARCHITECTURES %(arch)s CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET %(minos)s CACHE STRING "")
set(CMAKE_MAKE_PROGRAM "${_psp_tc}/bin/ninja" CACHE FILEPATH "")
set(PSPRECOMP_DEPS_CMAKE "${_psp_tc}/deps.cmake")
set(PSPRECOMP_TOOLCHAIN_JSON "${_psp_tc}/toolchain.json")
""" % {"arch": arch, "minos": minos})

    meta = {"bundle_version": ver["bundle_version"], "platform": plat, "zig_target": arch + "-macos", "zig": "apple-clang",
            "compiler_built_with": clang_ver, "macos_min": minos, "sdk": os.path.basename(sdk), "alpha": True,
            "cmake": ver["cmake"]["version"], "ninja": ver["ninja"]["version"],
            "libraries": {n: ver["sources"][n]["version"] for n in ("zlib", "freetype", "sdl2", "mbedtls", "openssl", "pspdecrypt", "ffmpeg")}}
    json.dump(meta, open(os.path.join(out, "toolchain.json"), "w"), indent=2)

    log("smoke test: C++17 + SDL2 + FreeType + zlib + libavcodec")
    t = os.path.join(work, "smoke")
    os.makedirs(t)
    open(os.path.join(t, "main.cpp"), "w").write("""#include <string>
#include <map>
#include <cstdio>
#include <SDL.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <zlib.h>
extern "C" {
#include <libavcodec/avcodec.h>
}
int main() {
  std::map<std::string, int> m{{"a", 1}}; FT_Library l; FT_Init_FreeType(&l);
  SDL_version v; SDL_GetVersion(&v);
  std::printf("libc++ ok (%zu) SDL %d.%d.%d zlib %s atrac3p=%d\\n", m.size(), v.major, v.minor, v.patch, zlibVersion(),
              avcodec_find_decoder(AV_CODEC_ID_ATRAC3P) != nullptr);
  return 0;
}
""")
    link = [os.path.join(libdir, n) for n in (sdl_lib, ft_lib, z_lib, "libavcodec.a", "libavutil.a")]
    link += [x if x.startswith("-Wl,") else "-l" + x for x in sdl_sys]
    run(["/usr/bin/clang++"] + cflags.split() + ["-std=c++17", "-O2", os.path.join(t, "main.cpp"), "-o", os.path.join(t, "smoke"),
         "-I" + os.path.join(deps, "include"), "-I" + os.path.join(deps, "include", "SDL2"),
         "-I" + os.path.join(deps, "include", "freetype2")] + link, env=env)
    run([os.path.join(t, "smoke")], env=env)
    if not a.keep:
        shutil.rmtree(work, ignore_errors=True)
    log("bundle ready: " + out)


if __name__ == "__main__":
    main()
