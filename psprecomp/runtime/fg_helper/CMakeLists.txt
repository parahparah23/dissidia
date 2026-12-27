# psprecomp-fg-lsfg and psprecomp-fg-mako (main.cpp): separate programs, so that neither LSFG4-VK (GPL-3.0-only) nor the MAKO
# runtime is ever linked into the game. Added by runtime/CMakeLists.txt where frame generation is built.
# Not at the game's x86-64-v3 level on Windows: DXVK's shader translator refuses AVX there (stack alignment), and the work is the graphics card's.
if(WIN32 AND PSPRECOMP_X86_LEVEL STREQUAL "v3")
    get_directory_property(opts COMPILE_OPTIONS)
    list(REMOVE_ITEM opts -march=x86-64-v3 -mtune=znver2 -mno-sse4a)
    set_directory_properties(PROPERTIES COMPILE_OPTIONS "${opts}")
endif()
set(third ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)
set(vk_includes ${PSP_VKGL_INCLUDES})
if(PSPRECOMP_BUNDLED_DEPS)
    get_target_property(vk_includes PkgConfig::GLSLANG INTERFACE_INCLUDE_DIRECTORIES)   # the Vulkan headers are beside glslang
endif()

# Vulkan is opened at run time: a release has no libvulkan to link (and these programs need none at build time).
add_library(volk STATIC ${third}/bloodframe-mako/volk/volk.c)
if(WIN32)
    target_compile_definitions(volk PUBLIC VK_USE_PLATFORM_WIN32_KHR)
    set(channel channel_win.cpp)
else()
    set(channel channel_posix.cpp)
endif()
target_include_directories(volk SYSTEM PUBLIC ${third}/bloodframe-mako/volk ${vk_includes})
target_compile_definitions(volk PUBLIC VK_NO_PROTOTYPES)
target_link_libraries(volk PUBLIC ${CMAKE_DL_LIBS})

function(psp_fg_helper name)
    add_executable(${name} main.cpp ${channel} ${ARGN})
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_link_libraries(${name} PRIVATE volk)
    if(ANDROID)   # run from the app's library folder, so named like a library; the game's custom GPU driver is opened here too
        set_target_properties(${name} PROPERTIES OUTPUT_NAME lib${name}.so)
        target_link_options(${name} PRIVATE -Wl,-z,max-page-size=16384 -Wl,-z,noexecstack -Wl,-s)
        if(TARGET PkgConfig::ADRENOTOOLS)
            target_compile_definitions(${name} PRIVATE PSPRECOMP_HAVE_ADRENOTOOLS)
            target_link_libraries(${name} PRIVATE PkgConfig::ADRENOTOOLS)
        endif()
    endif()
    if(WIN32)
        target_link_libraries(${name} PRIVATE shell32)
    endif()
    if(PSPRECOMP_BUNDLED_DEPS)
        target_link_options(${name} PRIVATE -s)   # no debug info in a release
    endif()
    # release/build_release.py puts them into sdk/bin (build_android_sdk.py: android/fg). MAKO's is for Windows and Android: on Linux
    # the game runs the author's own host.
    if(WIN32 OR ANDROID OR NOT "${name}" STREQUAL "psprecomp-fg-mako")
        install(TARGETS ${name} RUNTIME DESTINATION bin COMPONENT fg)
    endif()
endfunction()

file(GLOB translator CONFIGURE_DEPENDS ${third}/lsfg4-vk/third_party/dxbc/src/*/*.cpp)
add_library(lsfg4 STATIC ${third}/lsfg4-vk/src/session.cpp ${translator})
target_compile_features(lsfg4 PUBLIC cxx_std_20)
target_include_directories(lsfg4 PUBLIC ${third}/lsfg4-vk/include PRIVATE ${third}/lsfg4-vk/src ${third}/lsfg4-vk/third_party/picosha2)
foreach(dir dxbc spirv util dxvk)
    target_include_directories(lsfg4 SYSTEM PRIVATE ${third}/lsfg4-vk/third_party/dxbc/include/${dir})
endforeach()
target_compile_options(lsfg4 PRIVATE -w -include volk.h)   # third party; volk's function pointers instead of libvulkan
target_link_libraries(lsfg4 PUBLIC volk)
psp_fg_helper(psprecomp-fg-lsfg engine_lsfg.cpp)
target_link_libraries(psprecomp-fg-lsfg PRIVATE lsfg4)

# The MAKO runtime's own shaders are compiled here.
find_program(BLOODFRAME_GLSLANG NAMES glslangValidator glslang NO_CMAKE_FIND_ROOT_PATH)
if(BLOODFRAME_GLSLANG)
    add_subdirectory(${third}/bloodframe-mako/mako bloodframe-mako)
    psp_fg_helper(psprecomp-fg-mako engine_mako.cpp)
    target_link_libraries(psprecomp-fg-mako PRIVATE bloodframe-mako)
else()
    message(STATUS "psprecomp: psprecomp-fg-mako left out (needs glslangValidator)")
endif()
