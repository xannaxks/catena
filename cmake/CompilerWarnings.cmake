add_library(catena_options INTERFACE)

if(CATENA_ENABLE_WARNINGS)
    if(MSVC)
        target_compile_options(catena_options INTERFACE
            /W4
            /permissive-
            /EHsc
            /Zc:__cplusplus
            /utf-8
        )
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(catena_options INTERFACE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
            -Wshadow
            -Wnon-virtual-dtor
            -Wold-style-cast
            -Woverloaded-virtual
            -Wnull-dereference
            -Wdouble-promotion
            -Wformat=2
        )
    endif()

    if(CATENA_WARNINGS_AS_ERRORS)
        if(MSVC)
            target_compile_options(catena_options INTERFACE /WX)
        else()
            target_compile_options(catena_options INTERFACE -Werror)
        endif()
    endif()
endif()

# Apply common project options to a target.
function(catena_configure_target target)
    target_link_libraries(${target} PRIVATE catena_options)
endfunction()
