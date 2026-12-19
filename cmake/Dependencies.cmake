find_package(OpenSSL REQUIRED)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(ROCKSDB IMPORTED_TARGET rocksdb)
endif()

if(TARGET PkgConfig::ROCKSDB)
    add_library(catena_rocksdb ALIAS PkgConfig::ROCKSDB)
else()
    find_path(ROCKSDB_INCLUDE_DIR NAMES rocksdb/db.h REQUIRED)
    find_library(ROCKSDB_LIBRARY NAMES rocksdb REQUIRED)
    add_library(catena_rocksdb UNKNOWN IMPORTED)
    set_target_properties(catena_rocksdb PROPERTIES
        IMPORTED_LOCATION "${ROCKSDB_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${ROCKSDB_INCLUDE_DIR}"
    )
endif()

if(PkgConfig_FOUND)
    pkg_check_modules(LIBURING IMPORTED_TARGET liburing)
endif()

if(TARGET PkgConfig::LIBURING)
    add_library(catena_uring ALIAS PkgConfig::LIBURING)
else()
    find_path(LIBURING_INCLUDE_DIR NAMES liburing.h REQUIRED)
    find_library(LIBURING_LIBRARY NAMES uring REQUIRED)
    add_library(catena_uring UNKNOWN IMPORTED)
    set_target_properties(catena_uring PROPERTIES
        IMPORTED_LOCATION "${LIBURING_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LIBURING_INCLUDE_DIR}"
    )
endif()
