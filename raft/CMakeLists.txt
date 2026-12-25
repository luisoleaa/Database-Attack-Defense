add_library(raft STATIC random.cpp log.cpp node.cpp)
target_include_directories(raft PUBLIC ${PROJECT_SOURCE_DIR})
target_link_libraries(raft PRIVATE project_warnings)
