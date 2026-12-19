add_library(catena_validator STATIC
    components/lock_free/spsc.cpp
)

target_include_directories(catena_validator
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(catena_validator
    PRIVATE
        catena_options
        catena_sanitizers
)

catena_enable_ipo(catena_validator)
