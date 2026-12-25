include(FetchContent)
# Pinned to the exact commit of asio-1-40-0.
FetchContent_Declare(
    asio
    GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
    GIT_TAG e9ae08dad6e9cf0de5291e6c28d58257d718736c
    # Asio is only headers, so just download it. "none" is a folder that does not exist.
    SOURCE_SUBDIR none
)
FetchContent_MakeAvailable(asio)
find_package(Threads REQUIRED)

add_library(standalone_asio INTERFACE)
# SYSTEM: do not report warnings from inside Asio's headers.
target_include_directories(standalone_asio SYSTEM INTERFACE ${asio_SOURCE_DIR}/include)
# ASIO_HAS_THREADS: Asio does not notice that MinGW has threads. It would quietly leave
# out its locks, and fail when it starts its timer thread.
target_compile_definitions(standalone_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED
                                                     ASIO_HAS_THREADS=1)
target_link_libraries(standalone_asio INTERFACE Threads::Threads)
if(WIN32)
    target_compile_definitions(standalone_asio INTERFACE _WIN32_WINNT=0x0A00)
    target_link_libraries(standalone_asio INTERFACE ws2_32 mswsock)
endif()

add_library(node_network STATIC protocol.cpp connection.cpp server.cpp client.cpp)
target_link_libraries(node_network PUBLIC standalone_asio raft kv wire storage
                                   PRIVATE project_warnings)

add_executable(node main.cpp)
target_link_libraries(node PRIVATE node_network project_warnings)
add_executable(kvclient kvclient.cpp)
target_link_libraries(kvclient PRIVATE node_network project_warnings)
add_executable(load load.cpp)
target_link_libraries(load PRIVATE node_network check project_warnings)
