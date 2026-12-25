add_library(sim STATIC disk.cpp network.cpp invariants.cpp trace.cpp simulator.cpp)
target_link_libraries(sim PUBLIC raft PRIVATE project_warnings)
