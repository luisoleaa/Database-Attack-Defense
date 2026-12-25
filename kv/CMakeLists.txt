add_library(kv STATIC command.cpp store.cpp replica.cpp)
target_link_libraries(kv PUBLIC raft PRIVATE wire project_warnings)
