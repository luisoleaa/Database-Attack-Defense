// One server of the cluster.
//   node --id 1 --dir data1 --nodes 127.0.0.1:7001,127.0.0.1:7002,127.0.0.1:7003
//
// There is no encryption or password. Run it only on a network you trust.

#include <asio.hpp>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#include "apps/node/server.h"

int main(int argc, char** argv) {
    node::ServerOptions options;
    std::optional<std::vector<node::Address>> addresses;
    unsigned long id = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string_view name = argv[i];
        if (name == "--id") {
            id = std::strtoul(argv[i + 1], nullptr, 10);
        } else if (name == "--dir") {
            options.directory = argv[i + 1];
        } else if (name == "--nodes") {
            addresses = node::parse_addresses(argv[i + 1]);
        }
    }
    if (!addresses || id < 1 || id > addresses->size() || options.directory.empty()) {
        std::cerr << "usage: node --id <1..n> --dir <folder> --nodes <host:port,host:port,...>\n";
        return 2;
    }
    options.id = static_cast<raft::NodeId>(id);
    options.addresses = *addresses;

    try {
        std::filesystem::create_directories(options.directory);
        asio::io_context io;
        node::Server server(io, options);
        server.start();
        io.run();
    } catch (const std::exception& error) {
        std::cerr << "node " << id << " stopped: " << error.what() << std::endl;
        return 1;
    }
    return 0;
}
