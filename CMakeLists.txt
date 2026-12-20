cmake_minimum_required(VERSION 3.25)

project(Catena
    VERSION 0.1.0
    DESCRIPTION "Low-latency permissioned blockchain"
    LANGUAGES CXX
)

# ==============================================================================
# Language configuration
# ==============================================================================

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# Export compile_commands.json for clangd and tooling.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ==============================================================================
# Build options
# ==============================================================================

option(CATENA_BUILD_TESTS "Build unit and integration tests" OFF) # Tests
option(CATENA_BUILD_BENCHMARKS "Build performance benchmarks" OFF) # Benchmarks
option(CATENA_BUILD_API "Build validator HTTP API server" ON) # API server

option(CATENA_ENABLE_WARNINGS "Enable compiler warnings" ON) # Compiler warnings
option(CATENA_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF) # Warnings as errors

option(CATENA_ENABLE_ASAN "Enable AddressSanitizer" OFF) # AddressSanitizer
option(CATENA_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF) # UndefinedBehaviorSanitizer
option(CATENA_ENABLE_TSAN "Enable ThreadSanitizer" OFF) # ThreadSanitizer

option(CATENA_ENABLE_LTO "Enable Link-Time Optimization" OFF) # Link-Time Optimization

# ==============================================================================
# Build configuration
# ==============================================================================

include(cmake/CompilerWarnings.cmake)
include(cmake/Sanitizers.cmake)
include(cmake/IPO.cmake)

# ==============================================================================
# Dependencies
# ==============================================================================

include(cmake/Dependencies.cmake)

# ==============================================================================
# Project components
# ==============================================================================

add_subdirectory(src/validator)

if(CATENA_BUILD_API)
    add_subdirectory(src/api)
endif()

# ==============================================================================
# Tests
# ==============================================================================

if(CATENA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ==============================================================================
# Benchmarks
# ==============================================================================

if(CATENA_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()
