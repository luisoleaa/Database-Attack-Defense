# Produces build/wasm/web/, a folder that any static web server can serve.
add_executable(demo demo.cpp)
target_link_libraries(demo PRIVATE sim project_warnings)
set_target_properties(demo PROPERTIES OUTPUT_NAME cluster)
target_link_options(demo PRIVATE -sALLOW_MEMORY_GROWTH -sEXPORTED_RUNTIME_METHODS=cwrap --no-entry)
set_target_properties(demo PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/web)
foreach(file index.html style.css demo.js)
    configure_file(${PROJECT_SOURCE_DIR}/web/${file} ${CMAKE_BINARY_DIR}/web/${file} COPYONLY)
endforeach()
