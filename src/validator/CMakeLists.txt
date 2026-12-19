add_library(catena_validator STATIC
    components/lock_free/spsc.cpp
    core/status.cpp
    core/crypto.cpp
    core/transaction.cpp
    core/batch.cpp
    networking/io.cpp
    storage/database.cpp
    storage/serialization/codec.cpp
    storage/batch_store.cpp
    storage/block_store.cpp
    storage/state_store.cpp
    storage/metadata_store.cpp
    storage/certificate_store.cpp
    primary/consensus.cpp
    primary/dag.cpp
    primary/bullshark.cpp
    primary/framing.cpp
    primary/primary_node.cpp
    execution/execution_node.cpp
    validator_node.cpp
    worker/framing.cpp
    worker/buffer_pool.cpp
    worker/batch_builder.cpp
    worker/dissemination_tracker.cpp
    worker/accept_thread.cpp
    worker/main_thread.cpp
    worker/propagate_thread.cpp
    worker/worker_node.cpp
)

target_include_directories(catena_validator
    PUBLIC
        ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(catena_validator
    PUBLIC
        catena_rocksdb
        catena_uring
        OpenSSL::Crypto
    PRIVATE
        catena_options
        catena_sanitizers
)

catena_enable_ipo(catena_validator)
