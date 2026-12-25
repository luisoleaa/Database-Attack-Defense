add_executable(fuzz main.cpp)
target_link_libraries(fuzz PRIVATE sim project_warnings)
