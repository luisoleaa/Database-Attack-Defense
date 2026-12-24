# Produces build/wasm/web/, a folder that any static web server can serve.
add_executable(hello hello.cpp)
target_link_libraries(hello PRIVATE project_warnings)
set_target_properties(hello PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/web)
configure_file(${PROJECT_SOURCE_DIR}/web/index.html ${CMAKE_BINARY_DIR}/web/index.html COPYONLY)
