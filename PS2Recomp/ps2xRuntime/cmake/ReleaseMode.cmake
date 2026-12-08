include(CheckIPOSupported)

check_ipo_supported(RESULT IPO_SUPPORTED OUTPUT IPO_ERROR)

# The instruction set the release builds may use. A program built for AVX2 stops at once with an illegal instruction
# (0xC000001D) on a processor without it, so a build for another PC sets this from that PC's processor:
# empty = x64's own baseline (SSE2; the runtime's intrinsics still need SSE4.1).
set(PS2X_MSVC_ARCH "AVX2" CACHE STRING "MSVC /arch for the release builds: AVX2, AVX, or empty for the x64 default")

function(EnableFastReleaseMode TargetName)
    message("> Enabling optimization for: ${TargetName}")
    if(MSVC)
        set(arch_flag "")
        if(PS2X_MSVC_ARCH)
            set(arch_flag "/arch:${PS2X_MSVC_ARCH}")
        endif()
        target_compile_options(${TargetName} PRIVATE
            $<$<CONFIG:Release>:
                /O2 # speed
                /Ob2 # inline aggressively
                /Oi # intrinsics
                /GL # whole program opt
                /Gy # function-level linking
                /Gw # global data in COMDAT
                /GF # string pooling
                /Zc:inline # remove unreferenced inline
                /fp:precise # exact float maths: the game's float code and the VU model must not be reordered or fused
                /DNDEBUG
                ${arch_flag} # PS2X_MSVC_ARCH (AVX2 by default)
                /GS- # Disable Buffer Security Check (faster)
                /Qspectre- # Disable Spectre mitigations (faster)
            >
        )

        if(TARGET ${TargetName})
            target_link_options(${TargetName} PRIVATE
                $<$<CONFIG:Release>:
                    /LTCG # link-time code generation
                    /OPT:REF # remove unreferenced
                    /OPT:ICF # fold identical COMDATs
                >
            )
        endif()
    endif()

    if(IPO_SUPPORTED)
        set_property(TARGET ${TargetName} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    else()
        message(WARNING "Interprocedural optimization not supported: ${ipo_error}")
    endif()
endfunction()