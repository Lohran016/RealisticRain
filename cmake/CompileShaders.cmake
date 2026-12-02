# Compiles HLSL shaders with fxc.exe (Windows SDK) into C headers that are embedded in the plugin DLL.
# Shipping precompiled bytecode means the plugin has no runtime dependency on d3dcompiler_47.dll and
# shader errors are caught at build time.

find_program(RR_FXC fxc
    HINTS
        "$ENV{WindowsSdkVerBinPath}/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
    REQUIRED)
message(STATUS "fxc: ${RR_FXC}")

# rr_compile_shader(<out_var_list> FILE <hlsl> ENTRY <entry> PROFILE <cs_5_0|vs_5_0|ps_5_0> NAME <symbol> [OPT /O1] [DEFINES ...])
# OPT: fxc's optimisation level, /O3 unless given - the heaviest, for every shader the game runs; a shader only a debug view draws may
# take /Od (none) with NO_WX: the same code, minutes less to compile - unoptimised, fxc warns of "potentially uninitialized variables"
# (X4000) that /O3's analysis clears, so its warnings are not made errors there (2026-11-17, measured one fxc at a time: composite_ps
# 1010 s at /O3, 73 s at /Od with 130 such warnings).
function(rr_compile_shader out_list)
    cmake_parse_arguments(SH "NO_WX" "FILE;ENTRY;PROFILE;NAME;OPT" "DEFINES;DEPENDS" ${ARGN})
    if(NOT SH_OPT)
        set(SH_OPT /O3)
    endif()
    set(wx_arg /WX)
    if(SH_NO_WX)
        set(wx_arg "")
    endif()
    set(out_dir "${CMAKE_BINARY_DIR}/generated/shaders")
    set(out_header "${out_dir}/${SH_NAME}.h")
    set(define_args "")
    foreach(d IN LISTS SH_DEFINES)
        list(APPEND define_args "/D${d}")
    endforeach()
    file(GLOB_RECURSE shader_includes "${CMAKE_SOURCE_DIR}/shaders/*.hlsli")
    add_custom_command(
        OUTPUT "${out_header}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${out_dir}"
        COMMAND "${RR_FXC}" /nologo ${SH_OPT} ${wx_arg} /Ges /Qstrip_debug /Qstrip_priv
                /T ${SH_PROFILE} /E ${SH_ENTRY} ${define_args}
                /I "${CMAKE_SOURCE_DIR}/shaders"
                /Vn ${SH_NAME} /Fh "${out_header}" "${SH_FILE}"
        DEPENDS "${SH_FILE}" ${shader_includes} ${SH_DEPENDS}
        COMMENT "fxc ${SH_PROFILE} ${SH_NAME}"
        VERBATIM)
    set(${out_list} ${${out_list}} "${out_header}" PARENT_SCOPE)
endfunction()
