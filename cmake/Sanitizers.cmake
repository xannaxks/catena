
if(CATENA_ENABLE_ASAN AND CATENA_ENABLE_TSAN)
    message(FATAL_ERROR "ASan and TSan cannot be enabled together.")
endif()

if(MSVC AND (CATENA_ENABLE_UBSAN OR CATENA_ENABLE_TSAN))
    message(FATAL_ERROR "Requested sanitizer is unsupported by this MSVC configuration.")
endif()

add_library(catena_sanitizers INTERFACE)

if(MSVC)
    if(CATENA_ENABLE_ASAN)
        target_compile_options(catena_sanitizers INTERFACE
            /fsanitize=address
            /Zi
        )
        target_link_options(catena_sanitizers INTERFACE
            /INCREMENTAL:NO
        )
    endif()

elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    set(_sanitizers "")

    if(CATENA_ENABLE_ASAN)
        list(APPEND _sanitizers address)
    endif()

    if(CATENA_ENABLE_UBSAN)
        list(APPEND _sanitizers undefined)
    endif()

    if(CATENA_ENABLE_TSAN)
        list(APPEND _sanitizers thread)
    endif()

    if(_sanitizers)
        list(JOIN _sanitizers "," _sanitizer_flags)

        target_compile_options(catena_sanitizers INTERFACE
            "-fsanitize=${_sanitizer_flags}"
            -fno-omit-frame-pointer
        )

        target_link_options(catena_sanitizers INTERFACE
            "-fsanitize=${_sanitizer_flags}"
        )
    endif()
endif()
