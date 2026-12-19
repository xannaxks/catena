
include(FetchContent)

FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(googletest)

if(CATENA_ENABLE_TSAN)
    set(CATENA_GTEST_PROPERTIES
        PROPERTIES ENVIRONMENT
        "TSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/cmake/tsan.supp"
    )
else()
    set(CATENA_GTEST_PROPERTIES)
endif()

add_subdirectory(unit)
add_subdirectory(integration)
