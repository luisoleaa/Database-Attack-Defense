// Command-line client.
//   kvclient <host:port,...> get <key>
//   kvclient <host:port,...> set <key> <value>
//   kvclient <host:port,...> delete <key>
//   kvclient <host:port,...> cas <key> <expected> <new value>

#include <chrono>
#include <cstdint>
#include <exception>
#include <iostream>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "apps/node/client.h"

namespace {

std::optional<kv::Command> parse(const std::vector<std::string>& words) {
    if (words.size() < 2) {
        return std::nullopt;
    }
    kv::Command command;
    command.key = words[1];
    if (words[0] == "get" && words.size() == 2) {
        command.operation = kv::Operation::Get;
    } else if (words[0] == "set" && words.size() == 3) {
        command.operation = kv::Operation::Set;
        command.value = words[2];
    } else if (words[0] == "delete" && words.size() == 2) {
        command.operation = kv::Operation::Delete;
    } else if (words[0] == "cas" && words.size() == 4) {
        command.operation = kv::Operation::Cas;
        command.expected = words[2];
        command.value = words[3];
    } else {
        return std::nullopt;
    }
    return command;
}

}  // namespace

int main(int argc, char** argv) {
    std::optional<std::vector<node::Address>> addresses;
    std::optional<kv::Command> command;
    if (argc > 2) {
        addresses = node::parse_addresses(argv[1]);
        command = parse({argv + 2, argv + argc});
    }
    if (!addresses || !command) {
        std::cerr << "usage: kvclient <host:port,...> get <key> | set <key> <value> | "
                     "delete <key> | cas <key> <expected> <new value>\n";
        return 2;
    }
    try {
        std::random_device device;
        node::Client client(*addresses, (std::uint64_t{device()} << 32U) | device());
        const std::optional<kv::Result> result = client.run(*command, std::chrono::seconds(5));
        if (!result) {
            std::cerr << "no answer: the result is unknown\n";
            return 1;
        }
        if (result->value) {
            std::cout << *result->value << '\n';
        } else if (command->operation == kv::Operation::Cas) {
            std::cout << (result->ok ? "swapped" : "not swapped: the value was different") << '\n';
        } else {
            std::cout << (result->ok ? "ok" : "not found") << '\n';
        }
        return result->ok ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
