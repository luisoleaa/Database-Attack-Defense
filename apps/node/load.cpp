// Keeps a cluster busy from several threads, records what every client saw, and then
// asks the linearizability checker whether it all makes sense.
//   load --nodes <host:port,...> [--seconds 10] [--clients 8]

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "apps/node/client.h"
#include "check/linearizability.h"
#include "raft/random.h"

namespace {

using Clock = std::chrono::steady_clock;
using History = std::vector<check::Observation>;

// Gives every start and finish its own number, in the order they really happened. It
// is atomic because all threads share it.
std::atomic<std::uint64_t> history_clock{0};

check::Observation observe(node::Client& client, kv::Command command,
                           std::chrono::milliseconds timeout) {
    check::Observation seen;
    seen.command = command;
    seen.started = ++history_clock;
    seen.result = client.run(std::move(command), timeout);
    if (seen.result) {
        seen.finished = ++history_clock;
    }
    return seen;
}

// One client. Threads collide on 3 keys at a time, and move on to new keys every
// second, which keeps each key's history short enough to check.
History run_client(const std::vector<node::Address>& addresses, std::uint64_t id,
                   Clock::time_point start, Clock::time_point end) {
    History history;
    node::Client client(addresses, id);
    raft::Random random(id);
    std::map<std::string, std::optional<std::string>> last_seen;
    std::uint64_t count = 0;
    while (Clock::now() < end) {
        const auto second = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - start);
        kv::Command command;
        command.operation = static_cast<kv::Operation>(random.between(0, 3));
        command.key = std::to_string(second.count()) + "-" + std::to_string(random.between(0, 2));
        command.value = std::to_string(id) + "-" + std::to_string(++count);
        std::optional<std::string>& seen = last_seen[command.key];
        if (command.operation == kv::Operation::Cas) {
            command.expected = seen;
        }
        const check::Observation observed =
            observe(client, command, std::chrono::milliseconds(3000));
        if (observed.result) {
            if (command.operation == kv::Operation::Get) {
                seen = observed.result->value;
            } else if (command.operation == kv::Operation::Delete) {
                seen.reset();
            } else if (observed.result->ok) {
                seen = command.value;
            }
        }
        history.push_back(observed);
    }
    return history;
}

}  // namespace

int main(int argc, char** argv) {
    std::optional<std::vector<node::Address>> addresses;
    std::uint64_t seconds = 10;
    std::uint64_t clients = 8;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string_view name = argv[i];
        if (name == "--nodes") {
            addresses = node::parse_addresses(argv[i + 1]);
        } else if (name == "--seconds") {
            seconds = std::strtoull(argv[i + 1], nullptr, 10);
        } else if (name == "--clients") {
            clients = std::strtoull(argv[i + 1], nullptr, 10);
        }
    }
    if (!addresses || seconds == 0 || clients == 0) {
        std::cerr << "usage: load --nodes <host:port,...> [--seconds 10] [--clients 8]\n";
        return 2;
    }

    try {
        std::random_device device;
        const std::uint64_t first_id = std::uint64_t{device()} << 32U;
        const Clock::time_point start = Clock::now();
        const Clock::time_point end = start + std::chrono::seconds(seconds);
        std::vector<History> histories(clients);  // One per thread, so nothing is shared.
        {
            std::vector<std::jthread> threads;  // A jthread waits for its thread at the end.
            for (std::uint64_t i = 0; i < clients; ++i) {
                threads.emplace_back([&, i] {
                    try {
                        histories[i] = run_client(*addresses, first_id + i, start, end);
                    } catch (const std::exception& error) {
                        std::cerr << "client stopped: " << error.what() << std::endl;
                        std::exit(1);
                    }
                });
            }
        }
        History history;
        std::set<std::string> keys;
        std::uint64_t answered = 0;
        for (const History& part : histories) {
            for (const check::Observation& observed : part) {
                keys.insert(observed.command.key);
                answered += observed.finished ? 1 : 0;
                history.push_back(observed);
            }
        }
        const std::uint64_t unknown = history.size() - answered;

        // Read every key once more at the end. This catches writes that were confirmed
        // early in the run and lost much later.
        node::Client auditor(*addresses, first_id + clients);
        std::uint64_t audited = 0;
        for (const std::string& key : keys) {
            kv::Command read;
            read.key = key;
            history.push_back(observe(auditor, read, std::chrono::seconds(20)));
            if (!history.back().finished) {
                break;  // The cluster is not answering. Do not wait for every key.
            }
            ++audited;
        }

        std::cout << "answered " << answered << ", unknown " << unknown << ", final reads "
                  << audited << " of " << keys.size() << std::endl;
        const std::optional<std::string> bad_key = check::find_violation(history);
        if (bad_key) {
            std::cout << "FAILED: history is not linearizable for key " << *bad_key << std::endl;
            return 1;
        }
        if (answered == 0 || audited != keys.size()) {
            std::cout << "FAILED: the cluster did not answer" << std::endl;
            return 1;
        }
        std::cout << "PASSED: history is linearizable" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
