add_library(check STATIC linearizability.cpp)
target_link_libraries(check PUBLIC kv PRIVATE project_warnings)
