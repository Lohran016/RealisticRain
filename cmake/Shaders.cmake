# Shader list. Each entry compiles one entry point into generated/shaders/<Name>.h (embedded in the DLL).
set(RR_SHADER_HEADERS "")
set(SH ${CMAKE_SOURCE_DIR}/shaders)

file(GLOB RR_SHADER_SOURCES CONFIGURE_DEPENDS ${SH}/*.hlsl)
foreach(src IN LISTS RR_SHADER_SOURCES)
    # Entry points are declared in the first line of every .hlsl file:  // entries: cs:CSMain=Name ps:PSMain=Name2 ...
    file(STRINGS ${src} first_line LIMIT_COUNT 1)
    string(REGEX MATCHALL "(cs|vs|ps):[A-Za-z0-9_]+=[A-Za-z0-9_]+" entries "${first_line}")
    # A shader that includes another .hlsl is compiled again when that file changes. The .hlsli headers are every shader's
    # dependencies already (CompileShaders.cmake); a plain .hlsl was not - and the composite's variants (composite_play,
    # composite_side, composite_side_play: three lines each, `#include "composite.hlsl"`) kept the code of the last change to a
    # header. The game is PLAYED with those variants: a change to composite.hlsl alone reached only the debug view's shader
    # (found 2026-11-14, session e304: the door windows drawn by a shader two hours and four sessions old).
    file(STRINGS ${src} include_lines REGEX "^[ \t]*#include[ \t]+\"[^\"]+\\.hlsl\"")
    set(included "")
    foreach(line IN LISTS include_lines)
        string(REGEX REPLACE "^[ \t]*#include[ \t]+\"([^\"]+)\".*$" "\\1" inc "${line}")
        if(EXISTS "${SH}/${inc}")
            list(APPEND included "${SH}/${inc}")
        endif()
    endforeach()
    foreach(e IN LISTS entries)
        string(REGEX REPLACE "^(cs|vs|ps):([A-Za-z0-9_]+)=([A-Za-z0-9_]+)$" "\\1;\\2;\\3" parts "${e}")
        list(GET parts 0 stage)
        list(GET parts 1 entry)
        list(GET parts 2 name)
        # (the composite with its debug views - drawn only while a debug view is on, or in the harness's 'override variants 0' A/B -: no
        # optimisation, /Od without /WX: 73 s to compile against 1010 s at /O3, which alone set the whole build's length (2026-11-17,
        # measured). It runs slower, in a debug view only; every variant the game plays with stays at /O3 - CompileShaders.cmake)
        if(name STREQUAL "composite_ps" OR name STREQUAL "composite_side_ps")
            rr_compile_shader(RR_SHADER_HEADERS FILE ${src} ENTRY ${entry} PROFILE ${stage}_5_0 NAME ${name} OPT /Od NO_WX DEPENDS ${included})
        else()
            rr_compile_shader(RR_SHADER_HEADERS FILE ${src} ENTRY ${entry} PROFILE ${stage}_5_0 NAME ${name} OPT /O3 DEPENDS ${included})
        endif()
    endforeach()
endforeach()
