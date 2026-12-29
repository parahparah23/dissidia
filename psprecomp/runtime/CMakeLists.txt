cmake_minimum_required(VERSION 3.20)
project(psprecomp_runtime CXX C)

# Online play is lock-step: every machine runs the same simulation and the state is compared bit for bit (NETSYNC). Clang for
# ARM (Android, Apple silicon) fuses a * b + c into one FMA instruction by default (-ffp-contract=on), rounding once where an x86
# build rounds twice, so an Android copy and a PC copy drifted apart in the last bits of the fighters' positions from frame 1
# (it split ARM and x86 online battles). No contraction anywhere: the generated
# code, the VFPU and the game's own C++ round every operation the same way on every platform.
add_compile_options(-ffp-contract=off)

# No debug info in the objects: zig's clang writes it without being asked, and it is four fifths of every object and library. It changes
# no code, and the release's link leaves it out. PSPRECOMP_DEBUG_INFO=ON puts it in (source lines for a debugger, addr2line or the
# module offset in a player's crash report; link without -s then).
option(PSPRECOMP_DEBUG_INFO "Debug info in the objects" OFF)
if(PSPRECOMP_DEBUG_INFO)
    add_compile_options(-g)
elseif(ANDROID OR NOT CMAKE_CXX_FLAGS MATCHES "(^| )-g")   # a -g of your own stays; the NDK always passes one
    add_compile_options($<$<NOT:$<CONFIG:Debug,RelWithDebInfo>>:-g0>)
endif()

# Optional x86-64-v3 build (AVX2/BMI/F16C/LZCNT/MOVBE, tuned for Zen 2). Contraction stays off, so results are bit-identical to the
# baseline build. Shipped as psprecomp_runtime.v3 next to the baseline binary, which execs it when the CPU supports it (main.cpp).
set(PSPRECOMP_X86_LEVEL "" CACHE STRING "x86-64 level for this build: empty = baseline, v3 = -march=x86-64-v3 -mtune=znver2")
if(PSPRECOMP_X86_LEVEL STREQUAL "v3")
    # -mno-sse4a: clang turns the znver2 tuning into SSE4a (insertq/extrq), an AMD-only ISA that faults on Intel; v3 must run on both.
    add_compile_options(-march=x86-64-v3 -mtune=znver2 -mno-sse4a -ffp-contract=off)
    add_compile_definitions(PSPRECOMP_X86_V3=1)
endif()

# Android arm64: LSE atomics (ARMv8.1+, e.g. Snapdragon 8 Gen 2) with the plain ARMv8.0 LL/SC loop as fallback, picked at run time by the
# compiler runtime (__aarch64_have_lse_atomics, set from getauxval(AT_HWCAP) & HWCAP_ATOMICS). One binary, no float change (the flag only
# touches atomic RMW / CAS instructions). NDK r27 clang already does this by default; stated so the zig builds on the phone do too.
if(ANDROID AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-moutline-atomics PSPRECOMP_HAVE_OUTLINE_ATOMICS)
    if(PSPRECOMP_HAVE_OUTLINE_ATOMICS)
        add_compile_options(-moutline-atomics)
    endif()
endif()

set(PSP_VFPU_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/psp_vfpu_core.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/psp_vfpu_ops.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/vfpu_ppsspp/psp_vfpu_support.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/vfpu_ppsspp/Core/MIPS/InterpreterVFPU.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/vfpu_ppsspp/Core/MIPS/MIPSVFPUUtils.cpp
)
set_source_files_properties(${PSP_VFPU_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-fno-strict-aliasing;-w"
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src/vfpu_ppsspp")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find SDL2 via pkg-config (Homebrew installs pkg-config file)
# A release builds with the portable toolchain bundle (toolchain/build_bundle.py): its toolchain file sets PSPRECOMP_DEPS_CMAKE,
# whose deps.cmake defines the same PkgConfig::SDL2 / FREETYPE / AVCODEC and ZLIB::ZLIB targets from static libraries built
# with the bundled compiler (no pkg-config, no system libraries). Otherwise the system's are found with pkg-config.
if(PSPRECOMP_DEPS_CMAKE)
    include("${PSPRECOMP_DEPS_CMAKE}")
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    # FreeType renders the sceLibFont (sceFont*) HLE glyphs
    pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
endif()

# GL-on-Vulkan backend (PSPRECOMP_RENDERER=vulkan at run time; docs/VULKAN_PORT.md). Desktop only for now.
option(PSPRECOMP_VULKAN "Build the Vulkan backend" ON)
set(PSP_VKGL_SOURCES "")
set(PSP_VKGL_LIBS "")
set(PSP_VKGL_INCLUDES "")
# The Vulkan loader is opened at run time through SDL (src/vk/psp_vk_loader.cpp), never linked: a release has no Vulkan SDK or
# import library to link, and a machine without a Vulkan driver must still start and fall back to OpenGL. What the build needs
# is the Vulkan headers and glslang (GLSL -> SPIR-V at run time; Android uses the SPIR-V cache instead and needs neither glslang).
# Release builds get both from the toolchain bundle (toolchain/build_bundle.py: deps.cmake defines PkgConfig::GLSLANG); other
# builds from the system. If either is missing the backend is left out, which is a FATAL_ERROR when PSPRECOMP_REQUIRE_VULKAN is
# set (the release workflow sets it: a green release build must not silently ship OpenGL-only).
option(PSPRECOMP_REQUIRE_VULKAN "Fail the configure when the Vulkan backend cannot be built (release builds)" OFF)
set(PSP_VKGL_ENABLED OFF)
if(PSPRECOMP_VULKAN AND NOT APPLE)
    if(ANDROID)
        set(PSP_VKGL_ENABLED ON)   # NDK headers
        if(TARGET PkgConfig::GLSLANG)   # android/build_deps.py built glslang: shaders missing from the SPIR-V cache are compiled on the device
            set(PSP_VKGL_LIBS PkgConfig::GLSLANG)
            set(PSP_ANDROID_GLSLANG ON)
        endif()
    elseif(PSPRECOMP_BUNDLED_DEPS)
        if(TARGET PkgConfig::GLSLANG AND VULKAN_HEADERS_FOUND)
            set(PSP_VKGL_LIBS PkgConfig::GLSLANG)
            set(PSP_VKGL_ENABLED ON)
        endif()
    else()
        find_path(PSP_VULKAN_INCLUDE_DIR vulkan/vulkan.h)
        find_library(PSP_GLSLANG_LIB glslang)
        if(PSP_VULKAN_INCLUDE_DIR AND PSP_GLSLANG_LIB)
            set(PSP_VKGL_LIBS glslang SPIRV MachineIndependent GenericCodeGen OSDependent
                glslang-default-resource-limits SPIRV-Tools-opt SPIRV-Tools pthread)
            set(PSP_VKGL_INCLUDES ${PSP_VULKAN_INCLUDE_DIR} /usr/include/glslang)
            set(PSP_VKGL_ENABLED ON)
        endif()
    endif()
    if(PSP_VKGL_ENABLED)
        set(PSP_VKGL_SOURCES src/vk/psp_vk_loader.cpp src/vk/psp_vk_context.cpp src/vk/psp_hdr_display.cpp src/vk/psp_vk_glsl.cpp src/vk/vkgl_core.cpp src/vk/vkgl_api.cpp src/vk/vkgl_present.cpp src/vk/psp_vk_warmup.cpp src/vk/psp_vk_selftest.cpp)
        if(ANDROID)
            list(APPEND PSP_VKGL_SOURCES src/psp_gl_table.cpp)
        endif()
        if(APPLE)   # no headset software there. Android: the phone app has the code too, only the VR app's package turns it on (psp_android.cpp)
            set(psp_openxr_default "")
        else()
            set(psp_openxr_default ${CMAKE_CURRENT_SOURCE_DIR}/third_party/openxr)
        endif()
        set(PSPRECOMP_OPENXR_INCLUDE "${psp_openxr_default}" CACHE PATH "Folder with openxr/openxr.h: builds the VR headset output (docs/VR.md); empty = left out")
        if(PSPRECOMP_OPENXR_INCLUDE)
            list(APPEND PSP_VKGL_SOURCES src/vk/psp_xr.cpp)
        endif()
        list(APPEND PSP_VKGL_SOURCES src/vk/psp_vk_rt.cpp)   # ray-queried shadows (desktop; Android with a custom driver that has ray query)
        list(APPEND PSP_VKGL_SOURCES src/vk/vkgl_share.cpp)   # images shared with the frame generation host (stubs without PSPRECOMP_HAVE_FG)
        if((CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows)$" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64") OR (ANDROID AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64"))
            set(PSP_HAVE_FG ON)
        endif()
        message(STATUS "psprecomp: Vulkan backend enabled")
    elseif(PSPRECOMP_REQUIRE_VULKAN)
        message(FATAL_ERROR "psprecomp: the Vulkan backend was required but the Vulkan headers or glslang were not found")
    else()
        message(STATUS "psprecomp: Vulkan backend disabled (needs the Vulkan headers and glslang)")
    endif()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/psp_mbedtls.cmake")

# The Mozilla CA root bundle for HTTPS (assets/ca/README.md), embedded like the fonts.
set(PSP_CACERT_CPP ${CMAKE_CURRENT_BINARY_DIR}/gen/psp_cacert.cpp)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/assets/ca/cacert.pem
             ${CMAKE_CURRENT_SOURCE_DIR}/assets/embed_cacert.cmake)
execute_process(COMMAND ${CMAKE_COMMAND}
    -DPEM=${CMAKE_CURRENT_SOURCE_DIR}/assets/ca/cacert.pem -DOUT=${PSP_CACERT_CPP}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/assets/embed_cacert.cmake)

# Cloud sync: save sync through a folder / WebDAV / Google Drive (psp_cloudsync.h). HTTPS needs mbedTLS (optional, above).
set(PSP_CLOUD_SOURCES
    src/hle/psp_cloudsync.cpp src/hle/psp_cloud_providers.cpp src/hle/psp_cloud_service.cpp src/hle/psp_cloud_glue.cpp
    src/hle/psp_http.cpp ${PSP_CACERT_CPP}
    src/hle/psp_qr.cpp third_party/qrcodegen/qrcodegen.cpp)   # the QR code of the sign-in screen (MIT, third_party/qrcodegen/LICENSE)

# Save management: folders across regions, backups, archives, the Settings > Saves page, the system's file dialog.
set(PSP_SAVE_SOURCES
    src/hle/psp_savemgr.cpp src/hle/psp_savebackup.cpp src/hle/psp_savearchive.cpp src/hle/psp_saves_page.cpp src/hle/psp_conflict_view.cpp src/psp_file_dialog.cpp)

# Savedata-dialog fonts (OFL: Cinzel + Crimson Text) are embedded in the binary.
set(PSP_UI_FONTS_CPP ${CMAKE_CURRENT_BINARY_DIR}/gen/psp_ui_fonts.cpp)
file(GLOB PSP_UI_FONT_FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/*.ttf)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PSP_UI_FONT_FILES}
             ${CMAKE_CURRENT_SOURCE_DIR}/assets/embed_fonts.cmake)
execute_process(COMMAND ${CMAKE_COMMAND}
    -DFONT_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts -DOUT=${PSP_UI_FONTS_CPP}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/assets/embed_fonts.cmake)

# Optional: libavcodec for ATRAC3/ATRAC3+ decoding (sceAtrac HLE). Without it
# the sceAtrac HLE keeps its bookkeeping but decodes to silence.
if(NOT PSPRECOMP_DEPS_CMAKE)
    pkg_check_modules(AVCODEC IMPORTED_TARGET libavcodec libavutil)
endif()

# OpenGL: the runtime loads every GL entry point through SDL_GL_GetProcAddress (glad), so a bundled build links no GL library.
if(NOT PSPRECOMP_DEPS_CMAKE)
    find_package(OpenGL REQUIRED)
endif()

# Find zlib (system zlib on macOS; pkg-config-discoverable on Linux)
if(NOT TARGET ZLIB::ZLIB)
    find_package(ZLIB REQUIRED)
endif()

# ── Recompiled game output directory (issue #47 Phase 1) ────────────────────
# The runtime is game-agnostic: it builds against ANY `psprecomp recompile`
# output directory. Default is the in-repo layout (../output). Another output dir:
#   cmake -B build -S runtime -DPSPRECOMP_OUTPUT_DIR=/abs/path/output
set(PSPRECOMP_OUTPUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../output" CACHE PATH
    "Recompiled game output directory (psprecomp recompile -o <dir>)")
get_filename_component(PSPRECOMP_OUTPUT_DIR "${PSPRECOMP_OUTPUT_DIR}" ABSOLUTE)
message(STATUS "psprecomp: output dir = ${PSPRECOMP_OUTPUT_DIR}")

if(NOT EXISTS "${PSPRECOMP_OUTPUT_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "PSPRECOMP_OUTPUT_DIR does not contain a recompiled game "
        "(${PSPRECOMP_OUTPUT_DIR}/CMakeLists.txt not found).\n"
        "Generate it first:\n"
        "    PSPRECOMP_CROSS_MID=1 cargo run --release -- recompile "
        "<analysis.json> -o ${PSPRECOMP_OUTPUT_DIR}\n"
        "or point at an existing output:\n"
        "    cmake ... -DPSPRECOMP_OUTPUT_DIR=/abs/path/to/output")
endif()

# ── Build fingerprint staleness check (issue #36) ───────────────────────────
# output/ is gitignored; building against a stale output/ after an emitter
# change silently invalidates all conclusions. At configure time, recompute
# the emitter-source content hash and compare with output/fingerprint.json
# (written by `psprecomp recompile`). Recipe: crates/psp-cli/src/fingerprint.rs
# and runtime/cmake/check_fingerprint.py (kept in sync; recipe version 1).
option(PSPRECOMP_ALLOW_STALE
    "Allow configuring against a stale output/ (fingerprint mismatch becomes a warning)" OFF)

set(PSPRECOMP_REGEN_CMD
    "PSPRECOMP_CROSS_MID=1 cargo run --release -- recompile analysis.json --config games/<id>/game.toml -o ${PSPRECOMP_OUTPUT_DIR}")

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    execute_process(
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_fingerprint.py
            --fingerprint ${PSPRECOMP_OUTPUT_DIR}/fingerprint.json
            --repo-root ${CMAKE_CURRENT_SOURCE_DIR}/..
        RESULT_VARIABLE PSPRECOMP_FP_RESULT
        OUTPUT_VARIABLE PSPRECOMP_FP_OUTPUT
        ERROR_VARIABLE PSPRECOMP_FP_ERROR
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(PSPRECOMP_FP_RESULT EQUAL 0)
        message(STATUS "${PSPRECOMP_FP_OUTPUT}")
    elseif(PSPRECOMP_FP_RESULT EQUAL 2)
        if(PSPRECOMP_ALLOW_STALE)
            message(WARNING
                "BUILDING AGAINST STALE output/ (PSPRECOMP_ALLOW_STALE=ON):\n"
                "${PSPRECOMP_FP_OUTPUT}\n"
                "Runtime behavior will NOT reflect the current emitter sources.")
        else()
            message(FATAL_ERROR
                "output/ is stale relative to the emitter sources — run:\n"
                "    ${PSPRECOMP_REGEN_CMD}\n"
                "${PSPRECOMP_FP_OUTPUT}\n"
                "(override with -DPSPRECOMP_ALLOW_STALE=ON at your own risk)")
        endif()
    elseif(PSPRECOMP_FP_RESULT EQUAL 3)
        message(WARNING
            "output/fingerprint.json not found (output/ predates issue #36). "
            "Staleness cannot be checked — regenerate to enable it:\n"
            "    ${PSPRECOMP_REGEN_CMD}")
    else()
        message(WARNING
            "Fingerprint check could not verify output/ freshness "
            "(exit ${PSPRECOMP_FP_RESULT}):\n"
            "${PSPRECOMP_FP_OUTPUT}${PSPRECOMP_FP_ERROR}")
    endif()
else()
    message(WARNING
        "Python3 not found — skipping the output/ staleness check (issue #36).")
endif()

# Build the recompiler output as a subdirectory.
# The generated CMakeLists.txt produces lib{module_name}_recomp.a and the
# stable alias psp::recomp that the runtime links (issue #47 Phase 1).
add_subdirectory(${PSPRECOMP_OUTPUT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/recomp_build)

if(NOT TARGET psp::recomp)
    message(FATAL_ERROR
        "${PSPRECOMP_OUTPUT_DIR} does not define the psp::recomp ALIAS — "
        "it was generated by a psprecomp older than issue #47 Phase 1. "
        "Regenerate it:\n    ${PSPRECOMP_REGEN_CMD}")
endif()

# Runtime sources
# xz-embedded: the .xz / LZMA2 decoder for xdelta3 patches with LZMA secondary compression (src/psp_vcdiff.cpp)
set(PSP_XZ_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xz-embedded/xz_crc32.c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xz-embedded/xz_crc64.c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xz-embedded/xz_dec_lzma2.c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xz-embedded/xz_dec_stream.c
)
set_source_files_properties(${PSP_XZ_SOURCES} PROPERTIES COMPILE_DEFINITIONS "XZ_USE_CRC64;XZ_DEC_ANY_CHECK" COMPILE_OPTIONS "-w")
set_source_files_properties(src/psp_vcdiff.cpp PROPERTIES COMPILE_DEFINITIONS "XZ_USE_CRC64")

# rcheevos: the RetroAchievements client (src/psp_achievements.cpp; MIT, third_party/rcheevos/LICENSE)
file(GLOB PSP_RCHEEVOS_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos/src/*.c ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos/src/*/*.c)
set_source_files_properties(${PSP_RCHEEVOS_SOURCES} PROPERTIES COMPILE_OPTIONS "-w"
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos/include;${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos/src")

# ARM astc-encoder: decodes the phone texture pack's .astc files and, on a phone, makes them from the pictures of a mod that is sent
# to it (src/psp_astc.cpp, issue #145; Apache-2.0, third_party/astcenc/LICENSE.txt). Its SIMD path follows the target's compiler flags (NEON on arm64, plain C++ on baseline x86-64).
file(GLOB PSP_ASTCENC_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/astcenc/astcenc_*.cpp)
# Compiled into psprecomp_core itself (the Android SDK ships that one archive): per-file C++20 (upstream uses std::bit_cast), no warnings.
# NDEBUG: its asserts stop at cases the release build handles (astcenc_weight_align.cpp, "missing-candidate sentinel").
set_source_files_properties(${PSP_ASTCENC_SOURCES} PROPERTIES COMPILE_DEFINITIONS "NDEBUG" COMPILE_OPTIONS "-w;-std=c++20")
# x86: the SSE4.1 decoder (about 4x the plain C++ one); psp_astc_cpu_ok() keeps CPUs without it away from it.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i.86)$" AND NOT MSVC)
    set_property(SOURCE ${PSP_ASTCENC_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "-msse4.1;-mpopcnt")
endif()

set(RUNTIME_SOURCES
    ${PSP_XZ_SOURCES}
    ${PSP_RCHEEVOS_SOURCES} src/psp_achievements.cpp
    ${PSP_ASTCENC_SOURCES}
    src/psp_vcdiff.cpp
    src/psp_file_dialog.cpp
    src/psp_memory.cpp
    src/psp_mem_report.cpp
    src/psp_dispatch.cpp
    src/psp_fn_watch.cpp
    src/psp_scheduler.cpp
    src/psp_render_queue.cpp
    src/psp_spike.cpp
    src/psp_event_loop.cpp
    src/psp_rumble.cpp
    src/psp_debug_cam.cpp
    src/psp_vr.cpp
    src/psp_vr_marks.cpp
    src/psp_vr_room.cpp
    src/psp_vr_mirror.cpp
    src/psp_padmap.cpp
    src/psp_present_sync.cpp
    src/psp_env_win.cpp
    src/psp_wait.cpp
    src/psp_readahead.cpp
    src/psp_window_hold.cpp
    src/psp_replay.cpp
    src/psp_startup.cpp
    src/psp_settings.cpp
    src/psp_report.cpp
    src/psp_keeplogs.cpp
    src/psp_crashreport.cpp
    src/psp_ge.cpp
    src/psp_ge_vertex.cpp
    src/psp_simd.cpp
    src/psp_ge_texture.cpp
    src/psp_relief.cpp
    src/psp_grass.cpp
    src/psp_livefx.cpp
    src/psp_relief_height.cpp
    src/psp_mark.cpp
    src/psp_mark_pick.cpp
    src/psp_tex_pack.cpp
    src/psp_astc.cpp
    src/psp_astc_gl.cpp   # ASTC pack files as GPU blocks (issue #145)
    src/psp_texpacks.cpp
    src/psp_download.cpp
    src/psp_fg_install.cpp
    src/psp_fg_pace.cpp
    src/psp_fg.cpp
    src/psp_fx_manifest.cpp
    src/psp_fx_shader.cpp
    src/psp_fep_log.cpp
    src/psp_ge_shader.cpp
    src/psp_ge_draw.cpp
    src/psp_splash.cpp
    src/psp_par_copy.cpp
    src/psp_model_lod.cpp
    src/psp_draw_variant.cpp
    src/psp_ge_viewport.cpp
    src/psp_ge_test.cpp
    src/hle/psp_hle_dispatch.cpp
    src/hle/psp_hle_kernel_thread.cpp
    src/hle/psp_hle_kernel_memory.cpp
    src/hle/psp_hle_kernel_sema.cpp
    src/hle/psp_hle_kernel_mutex.cpp
    src/hle/psp_hle_kernel_lwmutex.cpp
    src/hle/psp_hle_kernel_eventflag.cpp
    src/hle/psp_hle_io.cpp
    src/hle/psp_hle_display.cpp
    src/hle/psp_hle_ge.cpp
    src/hle/psp_hle_power.cpp
    src/hle/psp_hle_ctrl.cpp
    src/hle/psp_hle_utility.cpp
    src/hle/psp_hle_adhoc.cpp
    src/hle/psp_adhoc_pro.cpp
    src/hle/psp_adhoc_pro_server.cpp
    src/hle/psp_upnp.cpp
    src/hle/psp_netplay.cpp
    src/hle/psp_savedata_crypto.cpp
    src/hle/psp_npdrm.cpp
    src/hle/psp_savedata_dialog.cpp
    ${PSP_SAVE_SOURCES}
    ${PSP_CLOUD_SOURCES}
    ${PSP_UI_FONTS_CPP}
    src/hle/psp_hle_font.cpp
    src/hle/psp_hle_sas.cpp
    src/hle/psp_hle_atrac.cpp
    src/hle/psp_hle_mpeg.cpp
    src/hle/psp_audio_sink.cpp
    ${PSP_VFPU_SOURCES}
    $<$<NOT:$<PLATFORM_ID:Android>>:src/glad.c>   # Android uses libGLESv3 directly (include/psp_gl.h)
    $<$<PLATFORM_ID:Android>:src/psp_android.cpp>
    src/psp_touch.cpp
    src/psp_post.cpp
    src/psp_smaa_data.cpp
    src/psp_screenfx.cpp
    src/psp_refl_table.cpp
    src/psp_glow_set.cpp
    src/psp_debug_socket.cpp
    src/psp_discord.cpp      # Discord Rich Presence (local IPC; no-op on Android)
    src/psp_rank_notify.cpp # rank-change notifications while the game is closed (desktop helper, Android job)
    src/psp_spectate_cfg.cpp # spectator-site sharing settings state (docs/SPECTATOR_PROTOCOL.md)
    src/psp_gl_stats.cpp
    src/psp_gpu_driver.cpp   # custom Vulkan drivers (Android/Adreno); the list + zip parts build everywhere
    src/psp_fg_host.cpp      # frame generation host client; stubs without PSPRECOMP_HAVE_FG
    fg_helper/lossless_find.cpp   # the player's Lossless.dll, for the LSFG engine
    src/psp_fg_host_win.cpp  # its Windows side; empty elsewhere
    ${PSP_VKGL_SOURCES}
)

# ── Game-module selection (issues #46/#47 Phase 4) ──────────────────────────
# Everything address-keyed or title-specific lives in games/<id>/runtime/,
# compiled in only when selected here (exactly one strong psp_game_module()
# definition per build). Default "dissidia"; "none" builds the pure generic
# runtime with ZERO game hooks compiled in or registered.
#   cmake -B runtime/build -S runtime                       # Dissidia (default)
#   cmake -B runtime/build-none -S runtime -DPSPRECOMP_GAME=none   # generic
set(PSPRECOMP_GAME "dissidia" CACHE STRING
    "games/<id> module to compile in ('none' = generic build, zero game hooks)")
if(PSPRECOMP_GAME STREQUAL "none" OR PSPRECOMP_GAME STREQUAL "")
    list(APPEND RUNTIME_SOURCES src/psp_game_default.cpp)
    message(STATUS "psprecomp: game module = (none — generic build)")
else()
    # CONFIGURE_DEPENDS: newly added hook files are picked up without a manual
    # reconfigure (plan risk R7 — same trap class as the batch_*.cpp glob).
    file(GLOB PSP_GAME_SOURCES CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/../games/${PSPRECOMP_GAME}/runtime/*.cpp)
    if(NOT PSP_GAME_SOURCES)
        message(FATAL_ERROR
            "games/${PSPRECOMP_GAME}/runtime/ has no sources — unknown game id "
            "'${PSPRECOMP_GAME}' (use -DPSPRECOMP_GAME=none for a generic build).")
    endif()
    list(APPEND RUNTIME_SOURCES ${PSP_GAME_SOURCES})
    # Game-private headers (games/<id>/runtime/*.h) resolve only when the game module is compiled in — the
    # generic build cannot even include them by construction.
    set(PSP_GAME_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../games/${PSPRECOMP_GAME}/runtime)
    message(STATUS "psprecomp: game module = ${PSPRECOMP_GAME}")
endif()

# The runtime proper is a static library (psprecomp_core); the executable is src/main.cpp (the only file that needs the
# game's funcs.h) linked against it, the recompiled code and the overlay libraries. A release ships libpsprecomp_core.a
# prebuilt (cmake --install, see runtime/sdk/CMakeLists.txt): the player's machine then compiles only the generated code.
# Release version shown in the performance overlay: -DPSPRECOMP_RELEASE_VERSION=<x.y.z> (release builds), else the git
# description of the checkout (a tag like v0.1.8, or tag-N-gabcdef), else "dev". Only psp_ge_draw.cpp sees it, so a new
# version recompiles one file.
set(PSPRECOMP_RELEASE_VERSION "" CACHE STRING "Release version shown in the performance overlay (default: git describe)")
if(NOT PSPRECOMP_RELEASE_VERSION)
    execute_process(COMMAND git describe --tags --always --dirty WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                    OUTPUT_VARIABLE PSP_GIT_DESC OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE PSP_GIT_RC)
    if(PSP_GIT_RC EQUAL 0 AND PSP_GIT_DESC)
        set(PSPRECOMP_RELEASE_VERSION "${PSP_GIT_DESC}")
    else()
        set(PSPRECOMP_RELEASE_VERSION "dev")
    endif()
endif()
set_source_files_properties(src/psp_ge_draw.cpp PROPERTIES COMPILE_DEFINITIONS "PSPRECOMP_RELEASE_VERSION=\"${PSPRECOMP_RELEASE_VERSION}\"")
# The commit the report button states (psp_report.cpp); "unknown" where there is no git (the setup app's on-device build of a source archive).
# The build id is the last commit that changed code (docs / markdown-only commits do not change what the game does, so builds before and after
# one still match online instead of warning "another player runs build ...").
# --no-merges: a merge commit and the branch commit it brings in hold the same code; without it the desktop (GIT_COMMIT written right after a
# merge) and a build configured before the merge got different ids for identical code ("another player runs build ...").
execute_process(COMMAND git log -1 --no-merges --format=%h --abbrev=12 -- .. ":(top,exclude,glob)**/*.md" ":(top,exclude,glob)**/docs/**" WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE PSP_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE PSP_GIT_COMMIT_RC)
if(NOT PSP_GIT_COMMIT_RC EQUAL 0 OR NOT PSP_GIT_COMMIT)
    # no git (a tree rsynced without .git, e.g. the desktop test build): the commit comes from $PSPRECOMP_GIT_COMMIT or the one-line file
    # psprecomp/GIT_COMMIT (written by the sync script). Without it the other players see this build as "unknown" and warn about a mismatch.
    set(PSP_GIT_COMMIT "")
    if(DEFINED ENV{PSPRECOMP_GIT_COMMIT})
        set(PSP_GIT_COMMIT "$ENV{PSPRECOMP_GIT_COMMIT}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../GIT_COMMIT")
        file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../GIT_COMMIT" PSP_GIT_COMMIT LIMIT_COUNT 1)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../GIT_COMMIT")
    endif()
    string(SUBSTRING "${PSP_GIT_COMMIT}" 0 12 PSP_GIT_COMMIT)
    if(NOT PSP_GIT_COMMIT)
        set(PSP_GIT_COMMIT "unknown")
    endif()
endif()
# re-run cmake (so the commit above is current) whenever HEAD moves: the commit is also the online build id (net_packs.cpp)
execute_process(COMMAND git rev-parse --git-path HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE PSP_GIT_HEAD_FILE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(PSP_GIT_HEAD_FILE)
    get_filename_component(PSP_GIT_HEAD_FILE "${PSP_GIT_HEAD_FILE}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PSP_GIT_HEAD_FILE}")
endif()
# On a branch HEAD only says "ref: refs/heads/<branch>" and does not change when the branch gets new commits: a build dir configured once
# kept its first commit as the build id (Deck test build 95fa7599 vs the RP6's ad3f99eb for the same tree: "another player runs build ...").
# Also depend on the branch's ref file and on packed-refs (a ref that was packed moves there).
execute_process(COMMAND git symbolic-ref -q HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE PSP_GIT_REF OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(PSP_GIT_REF)
    foreach(psp_ref_path "${PSP_GIT_REF}" "packed-refs")
        execute_process(COMMAND git rev-parse --git-path "${psp_ref_path}" WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                        OUTPUT_VARIABLE PSP_GIT_REF_FILE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(PSP_GIT_REF_FILE)
            get_filename_component(PSP_GIT_REF_FILE "${PSP_GIT_REF_FILE}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
            if(EXISTS "${PSP_GIT_REF_FILE}")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PSP_GIT_REF_FILE}")
            endif()
        endif()
    endforeach()
endif()
set_source_files_properties(src/psp_report.cpp PROPERTIES COMPILE_DEFINITIONS "PSPRECOMP_GIT_COMMIT=\"${PSP_GIT_COMMIT}\"")
add_library(psprecomp_core STATIC ${RUNTIME_SOURCES})
add_executable(psprecomp_runtime src/main.cpp)
# The zig toolchain (release, Deck and Windows builds) links byte-by-byte memcmp / bcmp: psp_memcmp.cpp replaces them (OFF = zig's).
execute_process(COMMAND ${CMAKE_CXX_COMPILER} --version OUTPUT_VARIABLE PSP_CXX_VERSION ERROR_QUIET)
if(PSP_CXX_VERSION MATCHES "zig" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    set(PSP_ZIG_X64 ON)
else()
    set(PSP_ZIG_X64 OFF)
endif()
option(PSPRECOMP_FASTCMP "fast memcmp / bcmp in place of the toolchain's" ${PSP_ZIG_X64})
if(PSPRECOMP_FASTCMP)
    target_sources(psprecomp_runtime PRIVATE src/psp_memcmp.cpp)
endif()
target_link_libraries(psprecomp_runtime PRIVATE psprecomp_core)
# The shader pack (android/shaders/ -> shaders.pack) next to the executable: every platform compiles it at start ("Preparing graphics").
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../android/pack_shaders.py")
    add_custom_command(TARGET psprecomp_runtime POST_BUILD
        COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/../android/pack_shaders.py" -o "$<TARGET_FILE_DIR:psprecomp_runtime>/shaders.pack"
        VERBATIM)
    # Developer builds (a git checkout, not CI) first bring android/shaders/ up to date from the test devices, and repack even when nothing
    # relinks. A device that is off is skipped. Players' builds from a release package have no .git and contact nothing.
    set(_psp_sync_default OFF)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../.git" AND NOT DEFINED ENV{CI})
        set(_psp_sync_default ON)
    endif()
    option(PSPRECOMP_SHADER_SYNC "Pull recorded shaders from the test devices at every build" ${_psp_sync_default})
    if(PSPRECOMP_SHADER_SYNC)
        add_custom_target(shader_sync
            COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/../android/sync_shader_list.py" --quiet
            COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/../android/pack_shaders.py" -o "${CMAKE_CURRENT_BINARY_DIR}/shaders.pack"
            VERBATIM)
        add_dependencies(psprecomp_runtime shader_sync)
    endif()
endif()

target_include_directories(psprecomp_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PSPRECOMP_OUTPUT_DIR}/include  # recomp.h
    ${SDL2_INCLUDE_DIRS}
    ${PSP_GAME_INCLUDE_DIR}          # game-private headers (empty when generic)
)

target_include_directories(psprecomp_runtime PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PSPRECOMP_OUTPUT_DIR}/include  # recomp.h
    ${PSPRECOMP_OUTPUT_DIR}          # funcs.h
    ${SDL2_INCLUDE_DIRS}
    ${PSP_GAME_INCLUDE_DIR}          # game-private headers (empty when generic)
)

# ── Code overlays (optional) ─────────────────────────────────────────────────
# A game that swaps code overlays at runtime passes the directories of its
# extra recompiled function sets (one per overlay, produced with a symbol
# prefix so they can coexist — see games/dissidia/tools/build_overlay.py).
# Each becomes its own static library of batch_*.cpp + dispatch.cpp +
# mid_entries.cpp; the game module registers a resolver that picks between
# them (psp_dispatch_set_overlay_resolver).
set(PSPRECOMP_OVERLAY_DIRS "" CACHE STRING
    "Semicolon-separated overlay output dirs (prefixed recompiled function sets)")
set(PSP_OVERLAY_LIBS "")
foreach(ovl_dir ${PSPRECOMP_OVERLAY_DIRS})
    get_filename_component(ovl_dir "${ovl_dir}" ABSOLUTE)
    get_filename_component(ovl_name "${ovl_dir}" NAME)
    file(GLOB OVL_SOURCES CONFIGURE_DEPENDS "${ovl_dir}/generated/batch_*.cpp")
    list(APPEND OVL_SOURCES "${ovl_dir}/dispatch.cpp" "${ovl_dir}/mid_entries.cpp")
    # A --module set (a PRX the runtime loads itself) also carries its data
    # sections and import-stub table, renamed under its prefix.
    if(EXISTS "${ovl_dir}/overlay.txt")
        file(READ "${ovl_dir}/overlay.txt" OVL_META)
        if(OVL_META MATCHES "^0 ")
            list(APPEND OVL_SOURCES "${ovl_dir}/data_sections.cpp" "${ovl_dir}/syscall_table.cpp")
        endif()
    endif()
    add_library(psp_overlay_${ovl_name} STATIC ${OVL_SOURCES})
    # The overlay's own funcs.h first; recomp.h and friends from the main output.
    target_include_directories(psp_overlay_${ovl_name} PRIVATE
        "${ovl_dir}" "${PSPRECOMP_OUTPUT_DIR}/include" "${PSPRECOMP_OUTPUT_DIR}")
    target_compile_options(psp_overlay_${ovl_name} PRIVATE -O2 -fno-lto -fno-strict-aliasing)
    list(APPEND PSP_OVERLAY_LIBS psp_overlay_${ovl_name})
    message(STATUS "psprecomp: overlay set ${ovl_name} from ${ovl_dir}")
endforeach()

# Generated-code fingerprint for the online build id (net_packs.cpp): the git commit only names the RUNTIME source, so a build made from a
# stale generated tree (an old work/output: call sites without r[31], every ra-keyed hook saw ra 0) matched a correct build online and diverged.
# Hash of the generated CODE (batch_*.cpp, dispatch.cpp, mid_entries.cpp, init_array.cpp, funcs.h of the main output and every overlay set) in a
# fixed order. Left out: data_sections.cpp (region strings; the US and EU EBOOTs share their code) and include/recomp_fingerprint.h (timestamp).
# A regeneration rewrites fingerprint.json, which re-runs cmake and so this hash. PSPRECOMP_GEN_FINGERPRINT=OFF: no hash (old build id).
option(PSPRECOMP_GEN_FINGERPRINT "Put a hash of the generated code into the online build id" ON)
set(PSP_GEN_FP "")
if(PSPRECOMP_GEN_FINGERPRINT)
    # the overlay folders sorted by name: the Android build lists them in another order (supacc first), which gave the same code another id
    # ("Fights may desync" between the RP6 and the desktop / Deck with the same build). PSPRECOMP_GEN_FP_ORDER_OLD=ON: the list order (old).
    option(PSPRECOMP_GEN_FP_ORDER_OLD "Hash the overlay folders in list order (old generated-code fingerprint)" OFF)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/psp_gen_fp.cmake")
    psp_gen_fingerprint(PSP_GEN_FP psp_gen_fp_n "${PSPRECOMP_OUTPUT_DIR}" "${PSPRECOMP_OVERLAY_DIRS}" "${PSPRECOMP_GEN_FP_ORDER_OLD}")
    foreach(psp_gen_dir "${PSPRECOMP_OUTPUT_DIR}" ${PSPRECOMP_OVERLAY_DIRS})
        if(EXISTS "${psp_gen_dir}/fingerprint.json")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${psp_gen_dir}/fingerprint.json")
        endif()
    endforeach()
    message(STATUS "psprecomp: generated code fingerprint ${PSP_GEN_FP} (${psp_gen_fp_n} files)")
endif()
set_property(SOURCE src/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS "PSPRECOMP_GEN_FP=\"${PSP_GEN_FP}\"")

if(AVCODEC_FOUND)
    message(STATUS "psprecomp: libavcodec found (${AVCODEC_VERSION}) -> ATRAC3/ATRAC3+ + sceMpeg (H.264/ATRAC3+) decoding enabled")
    target_compile_definitions(psprecomp_core PUBLIC PSPRECOMP_HAVE_AVCODEC)
    target_link_libraries(psprecomp_core PUBLIC PkgConfig::AVCODEC)
else()
    message(STATUS "psprecomp: libavcodec NOT found -> sceAtrac decodes silence")
endif()

if(TARGET PkgConfig::MBEDTLS)
    message(STATUS "psprecomp: mbedTLS found (${MBEDTLS_VERSION}) -> HTTPS (cloud sync) enabled")
    target_compile_definitions(psprecomp_core PUBLIC PSPRECOMP_HAVE_MBEDTLS)
    target_link_libraries(psprecomp_core PUBLIC PkgConfig::MBEDTLS)
else()
    message(STATUS "psprecomp: mbedTLS 3.6+ NOT found -> no HTTPS (cloud sync limited to folder sync)")
endif()

# Custom GPU drivers on Android: libadrenotools (android/build_deps.py builds it; deps.cmake defines the target). The four hook
# libraries it needs at run time are packed into the APK next to libmain.so (games/dissidia/tools/android_build.py).
if(ANDROID AND TARGET PkgConfig::ADRENOTOOLS)
    message(STATUS "psprecomp: libadrenotools found -> custom GPU drivers enabled")
    target_compile_definitions(psprecomp_core PRIVATE PSPRECOMP_HAVE_ADRENOTOOLS)
    target_link_libraries(psprecomp_core PUBLIC PkgConfig::ADRENOTOOLS)
endif()

target_link_libraries(psprecomp_core PUBLIC
    PkgConfig::SDL2
    PkgConfig::FREETYPE
    $<TARGET_NAME_IF_EXISTS:OpenGL::GL>
    ZLIB::ZLIB
    $<$<NOT:$<OR:$<PLATFORM_ID:Windows>,$<PLATFORM_ID:Android>>>:pthread>
    $<$<PLATFORM_ID:Android>:GLESv3 log android>
    $<$<PLATFORM_ID:Windows>:ws2_32>   # debug socket + ad-hoc (Winsock)
    $<$<PLATFORM_ID:Windows>:ole32 oleaut32 shell32 comdlg32 uuid user32>   # the system file dialog (psp_file_dialog.cpp: portable-file-dialogs, COM)
)
# The core calls into the recompiled code (dispatch tables) and the recompiled code calls the HLE in the core: one group.
target_link_libraries(psprecomp_runtime PRIVATE
    $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--start-group> psprecomp_core ${PSP_OVERLAY_LIBS} psp::recomp
    $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--end-group>
)

# Suppress OpenGL deprecation warnings on macOS
if(PSP_VKGL_SOURCES)
    target_compile_definitions(psprecomp_core PUBLIC PSPRECOMP_HAVE_VKGL)
    if(PSP_HAVE_FG)
        target_compile_definitions(psprecomp_core PUBLIC PSPRECOMP_HAVE_FG)
        if(WIN32)
            target_link_libraries(psprecomp_core PUBLIC advapi32)   # psp_fg_host_win.cpp, fg_helper/lossless_find.cpp
        endif()
    endif()
    target_include_directories(psprecomp_core PRIVATE ${PSP_VKGL_INCLUDES})
    if(PSPRECOMP_OPENXR_INCLUDE)
        target_compile_definitions(psprecomp_core PRIVATE PSPRECOMP_OPENXR)
        target_include_directories(psprecomp_core PRIVATE ${PSPRECOMP_OPENXR_INCLUDE})
    endif()
    if(ANDROID AND NOT PSP_ANDROID_GLSLANG)
        target_compile_definitions(psprecomp_core PRIVATE PSPVK_NO_GLSLANG)   # no compiler: only the SPIR-V cache
    endif()
    target_compile_definitions(psprecomp_core PRIVATE VK_NO_PROTOTYPES)
    if(PSP_VKGL_LIBS)
        target_link_libraries(psprecomp_core PUBLIC ${PSP_VKGL_LIBS})
    endif()
    # The SDK link project (sdk/CMakeLists.txt) links the prebuilt core and has to add the same libraries.
    string(REPLACE ";" " " _vkgl_sp "${PSP_VKGL_LIBS}")
    file(WRITE "${CMAKE_BINARY_DIR}/psp_vkgl_link.cmake" "# generated by runtime/CMakeLists.txt: the core was built with the Vulkan backend; libraries it needs\nset(PSP_VKGL_ENABLED ON)\nset(PSP_VKGL_LIBS ${_vkgl_sp})\n")
    install(FILES "${CMAKE_BINARY_DIR}/psp_vkgl_link.cmake" DESTINATION . COMPONENT sdk)
endif()

target_compile_definitions(psprecomp_core PRIVATE
    GL_SILENCE_DEPRECATION
)

target_compile_options(psprecomp_core PRIVATE
    $<IF:$<CONFIG:Debug>,-O0,-O2>
    -Wall
    -Wextra
    -Wno-unused-parameter
    -Werror=format -Werror=format-extra-args -Wno-error=format-truncation -Wno-error=format-overflow   # a printf argument of the wrong type crashes at run time
)

# VFPU unit test target (links only VFPU sources, no SDL2/GL dependency)
set(VFPU_TEST_SOURCES
    tests/test_vfpu.cpp
    tests/stub_wmap.cpp
    ${PSP_VFPU_SOURCES}
)

add_executable(test_vfpu ${VFPU_TEST_SOURCES})

target_include_directories(test_vfpu PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PSPRECOMP_OUTPUT_DIR}/include  # recomp.h
)

target_compile_options(test_vfpu PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
)

target_compile_definitions(test_vfpu PRIVATE
    GL_SILENCE_DEPRECATION
)

enable_testing()
add_test(NAME vfpu_tests COMMAND test_vfpu)

# atan2 (FUN_089A457C) host test; also runnable standalone via tests/run_vfpu_atan2.sh
add_executable(test_vfpu_atan2 tests/test_vfpu_atan2.cpp tests/stub_wmap.cpp
    ${PSP_VFPU_SOURCES})
target_include_directories(test_vfpu_atan2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${PSPRECOMP_OUTPUT_DIR}/include)
add_test(NAME vfpu_atan2 COMMAND test_vfpu_atan2)

# Savedata crypto / list dialog / sceUtilitySavedata HLE host tests (no
# SDL2/GL; also runnable standalone via tests/run_savedata_*.sh).
add_executable(test_savedata_crypto tests/test_savedata_crypto.cpp src/hle/psp_savedata_crypto.cpp)
add_test(NAME savedata_crypto COMMAND test_savedata_crypto)
# NPDRM EDAT (PGD) decryption, the DLC files of a PSP game
add_executable(test_npdrm tests/test_npdrm.cpp src/hle/psp_npdrm.cpp src/hle/psp_savedata_crypto.cpp)
add_test(NAME npdrm COMMAND test_npdrm)
# PPSSPP-compatible texture pack keys (hashes + lookup in a throw-away folder).
add_executable(test_texpacks tests/test_texpacks.cpp src/psp_texpacks.cpp)
target_include_directories(test_texpacks PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_texpacks PRIVATE ZLIB::ZLIB)
add_test(NAME texpacks COMMAND test_texpacks)
add_executable(test_tex_pack_ppsspp tests/test_tex_pack_ppsspp.cpp src/psp_tex_pack.cpp src/psp_astc.cpp src/psp_mem_report.cpp ${PSP_ASTCENC_SOURCES})
target_include_directories(test_tex_pack_ppsspp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_tex_pack_ppsspp PRIVATE ZLIB::ZLIB $<$<NOT:$<OR:$<PLATFORM_ID:Windows>,$<PLATFORM_ID:Android>>>:pthread>)
add_test(NAME tex_pack_ppsspp COMMAND test_tex_pack_ppsspp)
add_executable(test_astc_levels tests/test_astc_levels.cpp src/psp_tex_pack.cpp src/psp_astc.cpp src/psp_mem_report.cpp ${PSP_ASTCENC_SOURCES})
target_include_directories(test_astc_levels PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_astc_levels PRIVATE ZLIB::ZLIB $<$<NOT:$<OR:$<PLATFORM_ID:Windows>,$<PLATFORM_ID:Android>>>:pthread>)
add_test(NAME astc_levels COMMAND test_astc_levels)
add_executable(test_refl_table tests/test_refl_table.cpp src/psp_refl_table.cpp)
target_include_directories(test_refl_table PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME refl_table COMMAND test_refl_table)
add_executable(test_vkgl_memfit tests/test_vkgl_memfit.cpp)
target_include_directories(test_vkgl_memfit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/vk)
add_test(NAME vkgl_memfit COMMAND test_vkgl_memfit)
add_executable(test_vkgl_record tests/test_vkgl_record.cpp)
target_link_libraries(test_vkgl_record PRIVATE $<$<NOT:$<OR:$<PLATFORM_ID:Windows>,$<PLATFORM_ID:Android>>>:pthread>)
add_test(NAME vkgl_record COMMAND test_vkgl_record)
add_executable(test_dynres tests/test_dynres.cpp)
target_include_directories(test_dynres PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME dynres COMMAND test_dynres)
add_executable(test_present_queue tests/test_present_queue.cpp)
target_include_directories(test_present_queue PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_present_queue PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME present_queue COMMAND test_present_queue)
set_tests_properties(present_queue PROPERTIES TIMEOUT 120)   # a wrong queue hangs it
add_executable(test_glow_set tests/test_glow_set.cpp src/psp_glow_set.cpp)
target_include_directories(test_glow_set PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME glow_set COMMAND test_glow_set)
add_executable(test_model_lod tests/test_model_lod.cpp src/psp_model_lod.cpp)
target_include_directories(test_model_lod PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME model_lod COMMAND test_model_lod)
add_executable(test_box_view tests/test_box_view.cpp)
target_include_directories(test_box_view PRIVATE include)
add_test(NAME box_view COMMAND test_box_view)
add_executable(test_rt_level tests/test_rt_level.cpp)
target_include_directories(test_rt_level PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME rt_level COMMAND test_rt_level)
add_executable(test_fg_pace tests/test_fg_pace.cpp src/psp_fg_pace.cpp)
target_include_directories(test_fg_pace PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_fg_pace PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME fg_pace COMMAND test_fg_pace)
add_test(NAME fg_pace_max_host COMMAND test_fg_pace max_host)
set_tests_properties(fg_pace_max_host PROPERTIES ENVIRONMENT "PSPRECOMP_FG_MAX_HOST_MS=28")
get_target_property(fg_pace_inc test_fg_pace INCLUDE_DIRECTORIES)
add_executable(test_fg_pace_android tests/test_fg_pace.cpp src/psp_fg_pace.cpp)   # Android's default limit, without an Android build
target_include_directories(test_fg_pace_android PRIVATE ${fg_pace_inc})
target_compile_definitions(test_fg_pace_android PRIVATE PSP_FG_TEST_ANDROID)
target_link_libraries(test_fg_pace_android PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME fg_pace_android_default COMMAND test_fg_pace_android max_host)
add_executable(test_fg_logic tests/test_fg_logic.cpp src/psp_fg_pace.cpp)
target_include_directories(test_fg_logic PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME fg_logic COMMAND test_fg_logic)
add_executable(test_fps_count tests/test_fps_count.cpp)
target_include_directories(test_fps_count PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_fps_count PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME fps_count COMMAND test_fps_count)
add_executable(test_replay_gate tests/test_replay_gate.cpp)
target_include_directories(test_replay_gate PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME replay_gate COMMAND test_replay_gate)
if(NOT ANDROID)
    # The finder of the player's Lossless.dll (fg_helper/lossless_find.h) on made-up files.
    add_executable(test_lossless_find tests/test_lossless_find.cpp fg_helper/lossless_find.cpp
        src/hle/psp_cloudsync.cpp src/hle/psp_savemgr.cpp src/hle/psp_savebackup.cpp src/hle/psp_savedata_crypto.cpp)
    target_include_directories(test_lossless_find PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src/hle)
    target_link_libraries(test_lossless_find PRIVATE $<IF:$<PLATFORM_ID:Windows>,advapi32,pthread>)
    add_test(NAME lossless_find COMMAND test_lossless_find)
    add_executable(test_fg_install tests/test_fg_install.cpp src/psp_fg_install.cpp src/psp_download.cpp src/hle/psp_http.cpp ${PSP_CACERT_CPP}
        src/hle/psp_cloudsync.cpp src/hle/psp_savemgr.cpp src/hle/psp_savebackup.cpp src/hle/psp_savedata_crypto.cpp)
    target_include_directories(test_fg_install PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src/hle)
    if(WIN32)   # run by hand against tests/http_test_server.py (no bash there)
        target_link_libraries(test_fg_install PRIVATE ws2_32 advapi32)
        if(TARGET PkgConfig::MBEDTLS)
            target_link_libraries(test_fg_install PRIVATE PkgConfig::MBEDTLS)
        endif()
    else()
        target_link_libraries(test_fg_install PRIVATE pthread)
        add_test(NAME fg_install COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_fg_install.sh $<TARGET_FILE:test_fg_install>)
    endif()
endif()
add_executable(test_quality tests/test_quality.cpp)
target_include_directories(test_quality PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME quality COMMAND test_quality)
add_executable(test_xr_runtime tests/test_xr_runtime.cpp)
add_test(NAME xr_runtime COMMAND test_xr_runtime)
add_executable(test_memcmp tests/test_memcmp.cpp)
if(PSPRECOMP_FASTCMP)
    target_sources(test_memcmp PRIVATE src/psp_memcmp.cpp)
endif()
add_test(NAME memcmp COMMAND test_memcmp)
add_executable(test_present_sync tests/test_present_sync.cpp)
target_include_directories(test_present_sync PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_present_sync PRIVATE PkgConfig::SDL2)
add_test(NAME present_sync COMMAND test_present_sync)
add_executable(test_edid tests/test_edid.cpp)
target_include_directories(test_edid PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME edid COMMAND test_edid)
add_executable(test_surround tests/test_surround.cpp)
target_include_directories(test_surround PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/hle)
add_test(NAME surround COMMAND test_surround)
add_executable(test_achievements tests/test_achievements.cpp src/psp_achievements.cpp ${PSP_RCHEEVOS_SOURCES})
target_include_directories(test_achievements PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_achievements PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME achievements COMMAND test_achievements)
add_executable(test_relief_height tests/test_relief_height.cpp src/psp_relief_height.cpp)
target_include_directories(test_relief_height PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME relief_height COMMAND test_relief_height)
add_executable(test_wind tests/test_wind.cpp)
target_include_directories(test_wind PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME wind COMMAND test_wind)
add_executable(test_livefx tests/test_livefx.cpp)
target_include_directories(test_livefx PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME livefx COMMAND test_livefx)
add_executable(test_mark tests/test_mark.cpp src/psp_mark_pick.cpp)
target_include_directories(test_mark PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME mark COMMAND test_mark)
add_executable(test_splash tests/test_splash.cpp)
target_include_directories(test_splash PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME splash COMMAND test_splash)
add_executable(test_frame_hint tests/test_frame_hint.cpp)
target_include_directories(test_frame_hint PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME frame_hint COMMAND test_frame_hint)
add_executable(test_discord tests/test_discord.cpp src/psp_discord.cpp)
target_include_directories(test_discord PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_discord PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME discord COMMAND test_discord)
add_executable(test_sas_keyon tests/test_sas_keyon.cpp tests/stub_wmap.cpp)
target_include_directories(test_sas_keyon PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src ${PSPRECOMP_OUTPUT_DIR}/include)
add_test(NAME sas_keyon COMMAND test_sas_keyon)
add_executable(test_exit_record tests/test_exit_record.cpp)
target_include_directories(test_exit_record PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME exit_record COMMAND test_exit_record)
add_executable(test_savedata_dialog tests/test_savedata_dialog.cpp src/hle/psp_savedata_dialog.cpp ${PSP_UI_FONTS_CPP})
target_include_directories(test_savedata_dialog PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(test_savedata_dialog PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_savedata_dialog PRIVATE PkgConfig::FREETYPE)
add_test(NAME savedata_dialog COMMAND test_savedata_dialog)
add_executable(test_settings_ui tests/test_settings_ui.cpp src/hle/psp_savedata_dialog.cpp src/hle/psp_qr.cpp third_party/qrcodegen/qrcodegen.cpp ${PSP_UI_FONTS_CPP})
target_include_directories(test_settings_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_settings_ui PRIVATE PkgConfig::FREETYPE)
add_test(NAME settings_ui COMMAND test_settings_ui)
if(NOT WIN32 AND NOT ANDROID)
    # The Frame Generation row of the real menu, with the download and the GPU faked; once more as a build without it.
    foreach(t test_settings_fg test_settings_nofg)
        add_executable(${t} tests/test_settings_fg.cpp)
        target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src ${PSPRECOMP_OUTPUT_DIR}/include ${PSP_VKGL_INCLUDES})
        target_compile_definitions(${t} PRIVATE GL_SILENCE_DEPRECATION $<$<BOOL:${PSP_VKGL_SOURCES}>:VK_NO_PROTOTYPES>)
        target_link_libraries(${t} PRIVATE psprecomp_core)
    endforeach()
    target_compile_definitions(test_settings_nofg PRIVATE TEST_NO_FG)
    add_test(NAME settings_fg COMMAND test_settings_fg)
    add_test(NAME settings_fg_unsupported COMMAND test_settings_nofg)
endif()
add_executable(test_savedata_hle tests/test_savedata_hle.cpp tests/stub_spectate_key.cpp tests/stub_wmap.cpp
    src/hle/psp_savedata_crypto.cpp src/hle/psp_savedata_dialog.cpp
    ${PSP_SAVE_SOURCES} ${PSP_CLOUD_SOURCES} ${PSP_UI_FONTS_CPP})
get_target_property(_hle_src test_savedata_hle SOURCES)
list(REMOVE_ITEM _hle_src src/hle/psp_cloud_glue.cpp)   # the test stubs the glue itself
set_target_properties(test_savedata_hle PROPERTIES SOURCES "${_hle_src}")
target_include_directories(test_savedata_hle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src/hle ${PSPRECOMP_OUTPUT_DIR}/include)
target_link_libraries(test_savedata_hle PRIVATE pthread PkgConfig::FREETYPE ZLIB::ZLIB)
if(TARGET PkgConfig::MBEDTLS)
    target_compile_definitions(test_savedata_hle PRIVATE PSPRECOMP_HAVE_MBEDTLS)
    target_link_libraries(test_savedata_hle PRIVATE PkgConfig::MBEDTLS)
endif()
add_test(NAME savedata_hle COMMAND test_savedata_hle)
add_executable(test_savemgr tests/test_savemgr.cpp ${PSP_SAVE_SOURCES}
    src/hle/psp_savedata_crypto.cpp src/hle/psp_savedata_dialog.cpp ${PSP_UI_FONTS_CPP})
target_include_directories(test_savemgr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src/hle)
target_link_libraries(test_savemgr PRIVATE pthread PkgConfig::FREETYPE ZLIB::ZLIB)
add_test(NAME savemgr COMMAND test_savemgr)
add_executable(test_cloudsync tests/test_cloudsync.cpp src/hle/psp_cloudsync.cpp src/hle/psp_savemgr.cpp src/hle/psp_savebackup.cpp
    src/hle/psp_savedata_crypto.cpp)
add_test(NAME cloud_providers_and_service COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cloud.sh)
target_include_directories(test_cloudsync PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src/hle)
add_test(NAME cloudsync COMMAND test_cloudsync)
if(TARGET PkgConfig::MBEDTLS AND PSPRECOMP_MBEDTLS_PREFIX)
    add_test(NAME http COMMAND ${CMAKE_COMMAND} -E env MBEDTLS_PREFIX=${PSPRECOMP_MBEDTLS_PREFIX}
             bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_http.sh)
endif()

# Debug socket v2 unit test target (issue #35). Links ONLY the socket
# layer -- the I/S commands reach game state through the PspDebugHooks
# seams, so no SDL2/GL/recomp dependency is needed.
set(DEBUG_SOCKET_TEST_SOURCES
    tests/test_debug_socket.cpp
    tests/stub_wmap.cpp
    src/psp_debug_socket.cpp
)

add_executable(test_debug_socket ${DEBUG_SOCKET_TEST_SOURCES})

target_include_directories(test_debug_socket PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(test_debug_socket PRIVATE
    pthread
    ZLIB::ZLIB
)

target_compile_options(test_debug_socket PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
)

add_test(NAME debug_socket_tests COMMAND test_debug_socket)

# Refer*Status layout unit test target. The header under
# test (hle/psp_hle_refer_info.h) is pure layout/encoding logic, so the
# test links nothing beyond its own translation unit (test_vfpu convention:
# no SDL2/GL).
add_executable(test_refer_info tests/test_refer_info.cpp tests/stub_wmap.cpp)

target_include_directories(test_refer_info PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PSPRECOMP_OUTPUT_DIR}/include  # recomp.h (psp_mem_read/write)
)

target_compile_options(test_refer_info PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
)

add_test(NAME refer_info_tests COMMAND test_refer_info)

# Callback table unit tests (hle/psp_callbacks.h): order, owner, deletion and notification while a callback runs, several threads.
add_executable(test_callbacks tests/test_callbacks.cpp)
target_include_directories(test_callbacks PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(test_callbacks PRIVATE -O2 -Wall -Wextra)
target_link_libraries(test_callbacks PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME callback_tests COMMAND test_callbacks)

# Two threads that read one open file, each with a seek of its own.
add_executable(test_file_seek tests/test_file_seek.cpp)
target_include_directories(test_file_seek PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(test_file_seek PRIVATE -O2 -Wall -Wextra)
target_link_libraries(test_file_seek PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME file_seek_tests COMMAND test_file_seek)

# The read ahead: what is read, the wait for the game's own reads, the limit, missing files, the end of the thread.
add_executable(test_readahead tests/test_readahead.cpp src/psp_readahead.cpp)
target_include_directories(test_readahead PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(test_readahead PRIVATE -O2 -Wall -Wextra)
target_link_libraries(test_readahead PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
add_test(NAME readahead_tests COMMAND test_readahead)

# The adaptive depth of the sound queue: its rules, and half an hour of a modelled queue with stalls of the mixer thread.
add_executable(test_audio_depth tests/test_audio_depth.cpp)
target_include_directories(test_audio_depth PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(test_audio_depth PRIVATE -O2 -Wall -Wextra)
add_test(NAME audio_depth_tests COMMAND test_audio_depth)

# Host-heap allocator unit tests: psp_hle_kernel_memory.cpp is included into the test (file-static
# heap state) and built once per stand-in recomp_game_config.h — no host-heap keys (the historical
# 0x0B000000 cap) and Dissidia's two-region config. The stand-in dir comes first on the
# include path so it shadows the generated header.
foreach(kmem_cfg default two_region)
    set(kmem_tgt test_kmem_${kmem_cfg})
    add_executable(${kmem_tgt} tests/test_kmem.cpp)
    target_include_directories(${kmem_tgt} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/kmem_cfg_${kmem_cfg}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${PSPRECOMP_OUTPUT_DIR}/include
    )
    target_compile_options(${kmem_tgt} PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    if(kmem_cfg STREQUAL "two_region")
        target_compile_definitions(${kmem_tgt} PRIVATE KMEM_TEST_TWO_REGION=1)
    endif()
    add_test(NAME kmem_${kmem_cfg} COMMAND ${kmem_tgt})
endforeach()

# GE vertex transform unit test target. Links the real
# psp_ge_vertex.cpp and calls ge_transform_vertices directly to verify
# through-mode UV texel->[0,1] normalization. No SDL2/GL/scheduler deps
# (the function is pure float math); only needs recomp.h for the TU.
add_executable(test_ge_vertex
    tests/test_ge_vertex.cpp
    tests/stub_ge_texture_id.cpp   # ge_texture_id_at (spread HUD) without the texture cache
    src/psp_ge_vertex.cpp
    src/psp_simd.cpp
    src/psp_par_copy.cpp
)
find_package(Threads REQUIRED)
target_link_libraries(test_ge_vertex PRIVATE Threads::Threads)

target_include_directories(test_ge_vertex PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PSPRECOMP_OUTPUT_DIR}/include  # recomp.h (psp_mem_read/write)
)

target_compile_options(test_ge_vertex PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
)

add_test(NAME ge_vertex_tests COMMAND test_ge_vertex)

# Copies shared between threads (psp_par_copy.h).
add_executable(test_par_copy tests/test_par_copy.cpp src/psp_par_copy.cpp)
target_include_directories(test_par_copy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(test_par_copy PRIVATE -O2 -Wall -Wextra)
find_package(Threads REQUIRED)
target_link_libraries(test_par_copy PRIVATE Threads::Threads)
add_test(NAME par_copy_tests COMMAND test_par_copy)

# GE viewport/depth-range mapping unit test (issue #23). Pure math: links
# psp_ge_viewport.cpp only -- no SDL2/GL/scheduler deps.
add_executable(test_ge_viewport
    tests/test_ge_viewport.cpp
    src/psp_ge_viewport.cpp
)

target_include_directories(test_ge_viewport PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(test_ge_viewport PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
)

add_test(NAME ge_viewport_tests COMMAND test_ge_viewport)

# Eye matrices of the stereo prototype (issue #132). Pure math.
add_executable(test_vr tests/test_vr.cpp src/psp_vr.cpp src/psp_vr_marks.cpp)
target_include_directories(test_vr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME vr_tests COMMAND test_vr)

# Frames in between: the rules for effect meshes (psp_pieces.h) and turning objects (psp_turn.h). Headers only.
add_executable(test_blend tests/test_blend.cpp)
target_include_directories(test_blend PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(test_blend PRIVATE -O2 -Wall -Wextra)
add_test(NAME blend_tests COMMAND test_blend)

# GE list FIFO unit test: stall / resume bookkeeping in psp_render_queue.cpp,
# with the GE interpreter, presenter and scheduler stubbed -- no SDL2/GL.
add_executable(test_render_queue
    tests/test_render_queue.cpp
    tests/stub_ge_skip_draws.cpp
    src/psp_render_queue.cpp
    src/psp_spike.cpp
)

target_include_directories(test_render_queue PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PSPRECOMP_OUTPUT_DIR}/include  # recomp.h (psp_scheduler.h)
)

target_link_libraries(test_render_queue PRIVATE
    pthread
)

target_compile_options(test_render_queue PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
)

add_test(NAME render_queue_tests COMMAND test_render_queue)

# FX shader overrides (FX_SHADERS.md): manifest parsing, hash matching, effect
# ages, compile-failure fallback (no GL), plus a check of the shipped manifest.
add_executable(test_fx_shader
    tests/test_fx_shader.cpp
    src/psp_fx_manifest.cpp
)
target_include_directories(test_fx_shader PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(test_fx_shader PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
# With glslangValidator (brew install glslang / apt install glslang-tools) every
# shipped shader is also compiled by the Khronos reference compiler, which is as
# strict as Apple's GL (Mesa accepts things the Mac rejects).
find_program(GLSLANG_VALIDATOR glslangValidator)
if(GLSLANG_VALIDATOR)
    add_test(NAME fx_shader_tests COMMAND test_fx_shader ${CMAKE_CURRENT_SOURCE_DIR}/../work/mods/fx_shaders
             --glslang ${GLSLANG_VALIDATOR})
else()
    message(STATUS "psprecomp: glslangValidator not found - fx_shader_tests lint the shaders without compiling them")
    add_test(NAME fx_shader_tests COMMAND test_fx_shader ${CMAKE_CURRENT_SOURCE_DIR}/../work/mods/fx_shaders)
endif()

# PSPRECOMP_FEP_LOG measuring (psp_fep_log.h): the pure half, no GL / guest memory.
add_executable(test_fep_log
    tests/test_fep_log.cpp
    src/psp_fep_log.cpp
)
target_include_directories(test_fep_log PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_definitions(test_fep_log PRIVATE PSP_FEP_LOG_PURE)
target_compile_options(test_fep_log PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
add_test(NAME fep_log_tests COMMAND test_fep_log)

add_executable(test_local_seats tests/test_local_seats.cpp)
target_compile_features(test_local_seats PRIVATE cxx_std_17)
add_test(NAME local_seats_tests COMMAND test_local_seats)

# The [MEM] line's numbers (psp_mem_report.h) against memory the test itself takes and gives back.
add_executable(test_mem_report tests/test_mem_report.cpp src/psp_mem_report.cpp)
target_include_directories(test_mem_report PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(test_mem_report PRIVATE $<$<NOT:$<OR:$<PLATFORM_ID:Windows>,$<PLATFORM_ID:Android>>>:pthread>)
target_compile_options(test_mem_report PRIVATE -O1 -Wall -Wextra)
add_test(NAME mem_report_tests COMMAND test_mem_report)

# The game's texture cache over a stand-in for OpenGL: what every draw samples, the byte count, the limit, the trim. No window.
if(NOT ANDROID)   # it stands in for glad's function pointers
    add_executable(test_ge_texture_cache tests/test_ge_texture_cache.cpp src/psp_ge_texture.cpp src/psp_astc_gl.cpp src/psp_mem_report.cpp src/psp_relief_height.cpp src/glad.c)
    target_include_directories(test_ge_texture_cache PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src ${PSPRECOMP_OUTPUT_DIR}/include)
    target_link_libraries(test_ge_texture_cache PRIVATE $<$<NOT:$<PLATFORM_ID:Windows>>:pthread> ${CMAKE_DL_LIBS})
    target_compile_options(test_ge_texture_cache PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    add_test(NAME ge_texture_cache COMMAND test_ge_texture_cache)
endif()


# ── SDK install (release builds) ─────────────────────────────────────────────
# cmake --install <build> --prefix <sdk> --component sdk  puts the prebuilt runtime core and what a player's machine needs to
# link it with their own recompiled game next to sdk/CMakeLists.txt (see there). No game-derived file is part of it.
install(TARGETS psprecomp_core ARCHIVE DESTINATION lib COMPONENT sdk)
install(DIRECTORY include/ DESTINATION include COMPONENT sdk FILES_MATCHING PATTERN "*.h")
install(FILES src/main.cpp src/psp_x86_level.h DESTINATION src COMPONENT sdk)   # main.cpp includes psp_x86_level.h (v3 hand-over)
install(FILES src/vk/vkgl.h DESTINATION src/vk COMPONENT sdk)   # main.cpp and include/psp_gl_window.h include it
install(FILES sdk/CMakeLists.txt cmake/psp_mbedtls.cmake cmake/psp_gen_fp.cmake DESTINATION . COMPONENT sdk)
# The ABI identity of the toolchain bundle this core was built with: psp_build.py refuses to link it with code compiled by another.
if(PSPRECOMP_TOOLCHAIN_JSON)
    install(FILES "${PSPRECOMP_TOOLCHAIN_JSON}" DESTINATION . COMPONENT sdk)
endif()
install(DIRECTORY ${PSP_GAME_INCLUDE_DIR}/ DESTINATION include COMPONENT sdk FILES_MATCHING PATTERN "*.h")

# ASTC texture-pack files as GPU blocks on a real GL driver (issue #145). Skips without a display or without ASTC in the driver;
# Mesa's llvmpipe has ASTC: xvfb-run ctest -R astc_gl on a machine without a GPU that does.
if(NOT ANDROID)
    add_executable(test_astc_gl tests/test_astc_gl.cpp src/psp_astc_gl.cpp src/psp_astc.cpp src/glad.c ${PSP_ASTCENC_SOURCES})
    target_include_directories(test_astc_gl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(test_astc_gl PRIVATE PkgConfig::SDL2)
    add_test(NAME astc_gl COMMAND test_astc_gl)
endif()

# Button prompts: which input or key is named, the hints of the dialogs, the symbols stored as halves (SDL only for the names of the keys).
if(NOT ANDROID)
    add_executable(test_prompts tests/test_prompts.cpp src/psp_padmap.cpp)
    target_include_directories(test_prompts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(test_prompts PRIVATE PkgConfig::SDL2)
    add_test(NAME prompts COMMAND test_prompts)
    add_executable(test_lock_input tests/test_lock_input.cpp)
    target_include_directories(test_lock_input PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/../games/dissidia/runtime)
    target_link_libraries(test_lock_input PRIVATE PkgConfig::SDL2)
    add_test(NAME lock_input COMMAND test_lock_input)
endif()

# Vulkan backend foundation (docs/VULKAN_PORT.md). Standalone test: headless device + clear/readback, and with --window
# an SDL Vulkan swapchain. These dev-machine tests need the system Vulkan headers; the loader (psp_vk_loader.cpp) opens libvulkan at run time.
find_path(PSP_VULKAN_INCLUDE_DIR vulkan/vulkan.h)
if(PSP_VULKAN_INCLUDE_DIR AND NOT ANDROID AND NOT PSPRECOMP_BUNDLED_DEPS)
    add_executable(test_vk_context tests/test_vk_context.cpp src/vk/psp_vk_context.cpp src/vk/psp_hdr_display.cpp src/vk/psp_vk_loader.cpp)
    target_include_directories(test_vk_context PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include ${SDL2_INCLUDE_DIRS} ${PSP_VULKAN_INCLUDE_DIR})
    target_link_libraries(test_vk_context PRIVATE PkgConfig::SDL2 $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
    target_compile_options(test_vk_context PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
    add_test(NAME vk_context_tests COMMAND test_vk_context)
    add_executable(test_hdr_display tests/test_hdr_display.cpp src/vk/psp_hdr_display.cpp)
    target_include_directories(test_hdr_display PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include ${SDL2_INCLUDE_DIRS} ${PSP_VULKAN_INCLUDE_DIR})
    target_link_libraries(test_hdr_display PRIVATE PkgConfig::SDL2)
    add_test(NAME hdr_display COMMAND test_hdr_display)
    add_executable(test_hdr_store tests/test_hdr_store.cpp)
    target_include_directories(test_hdr_store PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    add_test(NAME hdr_store COMMAND test_hdr_store)
endif()

# Frame generation host client (psp_fg_host.h) against a fake host; with PSPRECOMP_MAKO_FG_DIR set also against MAKO FG's own.
if(PSP_HAVE_FG AND ANDROID)
    add_subdirectory(fg_helper)   # libpsprecomp-fg-*.so: programs the APK carries with its libraries
elseif(PSP_HAVE_FG)
    add_executable(fake_fg_host $<IF:$<PLATFORM_ID:Windows>,tests/fake_fg_host_win.cpp,tests/fake_fg_host.cpp>)
    target_include_directories(fake_fg_host PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    if(WIN32)
        target_link_libraries(fake_fg_host PRIVATE shell32)
    endif()
    add_executable(test_fg_host tests/test_fg_host.cpp)
    target_compile_definitions(test_fg_host PRIVATE FAKE_FG_HOST="$<TARGET_FILE:fake_fg_host>" TEST_FG_REAL)
    target_include_directories(test_fg_host PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${PSPRECOMP_OUTPUT_DIR}/include ${SDL2_INCLUDE_DIRS} ${PSP_VKGL_INCLUDES})
    target_link_libraries(test_fg_host PRIVATE psprecomp_core)
    add_dependencies(test_fg_host fake_fg_host)
    # The Vulkan parts are tests of their own: CTest shows them as skipped where they cannot run.
    add_test(NAME fg_host COMMAND test_fg_host --no-vulkan)
    add_test(NAME fg_host_vulkan COMMAND test_fg_host unsignalled_timeline_never_blocks)
    add_test(NAME fg_host_wait COMMAND test_fg_host waits_for_the_last_frame)
    add_test(NAME fg_host_real COMMAND test_fg_host real_host_midpoint)   # needs PSPRECOMP_MAKO_FG_DIR or PSPRECOMP_FG_HELPER
    set_tests_properties(fg_host fg_host_vulkan fg_host_wait fg_host_real PROPERTIES FAIL_REGULAR_EXPRESSION "\\[VK ERROR\\]" TIMEOUT 600 SKIP_RETURN_CODE 77)
    add_subdirectory(fg_helper)   # psprecomp-fg-lsfg / -mako; test_fg_host runs them with PSPRECOMP_FG_HELPER set
    foreach(helper psprecomp-fg-lsfg psprecomp-fg-mako)   # built beside the game, where it looks for them
        if(TARGET ${helper})
            set_target_properties(${helper} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
            add_dependencies(psprecomp_runtime ${helper})
        endif()
    endforeach()
endif()

# How long a game module's layer (the team HUD) stays without a new one (psp_layer_clock.h).
add_executable(test_layer_clock tests/test_layer_clock.cpp)
target_include_directories(test_layer_clock PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_test(NAME layer_clock COMMAND test_layer_clock)

# Custom GPU driver module: release-list parsing, meta.json, zip unpacking (no network, no Android).
add_executable(test_gpu_driver tests/test_gpu_driver.cpp src/psp_gpu_driver.cpp src/hle/psp_http.cpp)
target_include_directories(test_gpu_driver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src/hle)
target_link_libraries(test_gpu_driver PRIVATE ZLIB::ZLIB $<$<NOT:$<PLATFORM_ID:Windows>>:pthread>)
target_compile_options(test_gpu_driver PRIVATE -O1 -Wall -Wextra -Wno-unused-parameter)
add_test(NAME gpu_driver_tests COMMAND test_gpu_driver)

if(PSP_VULKAN_INCLUDE_DIR AND NOT ANDROID AND NOT PSPRECOMP_BUNDLED_DEPS)
    find_library(GLSLANG_LIB glslang)
    if(GLSLANG_LIB)
        add_executable(test_vk_glsl tests/test_vk_glsl.cpp src/vk/psp_vk_glsl.cpp)
        target_include_directories(test_vk_glsl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include /usr/include/glslang)
        target_link_libraries(test_vk_glsl PRIVATE glslang SPIRV MachineIndependent GenericCodeGen OSDependent
            glslang-default-resource-limits SPIRV-Tools-opt SPIRV-Tools pthread)
        target_compile_options(test_vk_glsl PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
        target_compile_definitions(test_vk_glsl PRIVATE PSPVK_SHADER_LIST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../android/shaders")
        add_test(NAME vk_glsl_tests COMMAND test_vk_glsl)
        add_executable(vk_spirv_tool tests/vk_spirv_tool.cpp src/vk/psp_vk_glsl.cpp)
        target_include_directories(vk_spirv_tool PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include /usr/include/glslang)
        target_link_libraries(vk_spirv_tool PRIVATE glslang SPIRV MachineIndependent GenericCodeGen OSDependent
            glslang-default-resource-limits SPIRV-Tools-opt SPIRV-Tools pthread)
        add_executable(test_vk_fx tests/test_vk_fx.cpp src/vk/psp_vk_glsl.cpp src/psp_fx_manifest.cpp)
        target_include_directories(test_vk_fx PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include /usr/include/glslang)
        target_link_libraries(test_vk_fx PRIVATE glslang SPIRV MachineIndependent GenericCodeGen OSDependent
            glslang-default-resource-limits SPIRV-Tools-opt SPIRV-Tools pthread)
        target_compile_options(test_vk_fx PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
        add_test(NAME vk_fx_tests COMMAND test_vk_fx ${CMAKE_CURRENT_SOURCE_DIR}/../games/dissidia/fx_shaders)
        # Ray-queried shadows prototype (src/vk/psp_vk_rt.h): GPU ray casts vs a CPU reference. SKIPs without a ray-query device.
        add_executable(test_vk_rt tests/test_vk_rt.cpp src/vk/psp_vk_rt.cpp src/psp_par_copy.cpp src/vk/psp_vk_context.cpp src/vk/psp_hdr_display.cpp src/vk/psp_vk_loader.cpp src/vk/psp_vk_glsl.cpp)
        target_include_directories(test_vk_rt PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include ${SDL2_INCLUDE_DIRS} /usr/include/glslang)
        target_link_libraries(test_vk_rt PRIVATE PkgConfig::SDL2 glslang SPIRV MachineIndependent GenericCodeGen OSDependent
            glslang-default-resource-limits SPIRV-Tools-opt SPIRV-Tools pthread)
        target_compile_options(test_vk_rt PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
        add_test(NAME vk_rt_tests COMMAND test_vk_rt)
    endif()
endif()
