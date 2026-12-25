add_library(storage STATIC file.cpp wal.cpp)
target_link_libraries(storage PUBLIC raft wire PRIVATE project_warnings)
