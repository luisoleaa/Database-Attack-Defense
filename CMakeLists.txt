cmake_minimum_required(VERSION 3.25)
project(raft_kv LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Our targets link to this to get the strict warnings. Third-party code
# (GoogleTest) does not, so its warnings cannot break our build.
add_library(project_warnings INTERFACE)
target_compile_options(project_warnings INTERFACE -Wall -Wextra -Wpedantic -Werror)

add_subdirectory(raft)
add_subdirectory(wire)
add_subdirectory(kv)
add_subdirectory(check)
add_subdirectory(sim)

if(EMSCRIPTEN)
    add_subdirectory(apps/wasm)
else()
    enable_testing()
    add_subdirectory(storage)
    add_subdirectory(tests)
    add_subdirectory(apps/fuzz)
    add_subdirectory(apps/node)
endif()
