add_library(sim STATIC client.cpp disk.cpp invariants.cpp trace.cpp simulator.cpp seed_run.cpp)
target_link_libraries(sim PUBLIC raft kv check PRIVATE project_warnings)
