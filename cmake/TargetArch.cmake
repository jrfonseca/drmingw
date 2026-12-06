# Determine the target architecture from the C compiler's predefined macros,
# normalised to one of x86, x86_64 or aarch64.
#
# CMAKE_SYSTEM_PROCESSOR can't be relied upon, as it names the host's
# processor when building natively with MSVC, whatever the target platform.

include (CheckCSourceCompiles)

function (target_arch OUTPUT_VARIABLE)
    set (_arches
        "x86_64:defined(__x86_64__) || defined(_M_X64)"
        "x86:defined(__i386__) || defined(_M_IX86)"
        "aarch64:defined(__aarch64__) || defined(_M_ARM64)"
    )
    foreach (_arch_cond IN LISTS _arches)
        string (FIND "${_arch_cond}" ":" _pos)
        string (SUBSTRING "${_arch_cond}" 0 ${_pos} _arch)
        math (EXPR _pos "${_pos} + 1")
        string (SUBSTRING "${_arch_cond}" ${_pos} -1 _cond)
        set (CMAKE_REQUIRED_QUIET ON)
        check_c_source_compiles ("#if !(${_cond})\n#error\n#endif\nint main(void) { return 0; }" TARGET_ARCH_IS_${_arch})
        if (TARGET_ARCH_IS_${_arch})
            set (${OUTPUT_VARIABLE} ${_arch} PARENT_SCOPE)
            return ()
        endif ()
    endforeach ()
    message (FATAL_ERROR "Unsupported target architecture")
endfunction ()
