
if(CATENA_ENABLE_LTO)
    include(CheckIPOSupported)

    check_ipo_supported(
        RESULT CATENA_IPO_SUPPORTED
        OUTPUT CATENA_IPO_ERROR
        LANGUAGES CXX
    )

    if(NOT CATENA_IPO_SUPPORTED)
        message(FATAL_ERROR
            "LTO is unsupported: ${CATENA_IPO_ERROR}"
        )
    endif()
endif()

function(catena_enable_ipo target)
    if(CATENA_ENABLE_LTO)
        set_property(TARGET ${target}
            PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE
        )
    endif()
endfunction()
