add_library(wire STATIC bytes.cpp raft_codec.cpp)
target_link_libraries(wire PUBLIC raft PRIVATE project_warnings)
