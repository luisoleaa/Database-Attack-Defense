// Runs many simulated scenarios and reports every seed that breaks a rule.
//   fuzz --seeds 10000 [--start 1]
//   fuzz --seed 42 [--trace]

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string_view>
#include <system_error>
#include <vector>

#include "sim/simulator.h"

namespace {

struct Options {
    std::uint64_t start = 1;
    std::uint64_t count = 1000;
    bool single = false;
    bool trace = false;
};

std::optional<std::uint64_t> parse_number(std::string_view text) {
    std::uint64_t value = 0;
    const char* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc{} || stop != end) {
        return std::nullopt;
    }
    return value;
}

std::optional<Options> parse(const std::vector<std::string_view>& arguments) {
    Options options;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string_view name = arguments[i];
        if (name == "--trace") {
            options.trace = true;
            continue;
        }
        if (i + 1 == arguments.size()) {
            return std::nullopt;
        }
        ++i;
        const std::optional<std::uint64_t> value = parse_number(arguments[i]);
        if (!value) {
            return std::nullopt;
        }
        if (name == "--seeds" && *value > 0) {
            options.count = *value;
        } else if (name == "--start") {
            options.start = *value;
        } else if (name == "--seed") {
            options.start = *value;
            options.count = 1;
            options.single = true;
        } else {
            return std::nullopt;
        }
    }
    if (options.trace && !options.single) {
        return std::nullopt;
    }
    return options;
}

}  // namespace

int main(int argc, char** argv) {
    const std::optional<Options> options = parse({argv + 1, argv + argc});
    if (!options) {
        std::cerr << "usage: fuzz --seeds <count> [--start <seed>]\n"
                     "       fuzz --seed <seed> [--trace]\n";
        return 2;
    }

    std::uint64_t failures = 0;
    std::uint64_t combined_hash = 0;
    sim::Stats total;
    for (std::uint64_t i = 0; i < options->count; ++i) {
        const std::uint64_t seed = options->start + i;
        const sim::RunResult result = sim::run_seed(seed, options->trace ? &std::cout : nullptr);
        if (result.failure) {
            ++failures;
            std::cout << "seed " << seed << " FAILED in round " << result.rounds << ": "
                      << *result.failure << "\n  replay: fuzz --seed " << seed << " --trace\n";
        }
        combined_hash = combined_hash * 31 + result.trace_hash;
        total.leaders += result.stats.leaders;
        total.committed += result.stats.committed;
        total.crashes += result.stats.crashes;
        total.partitions += result.stats.partitions;
        total.dropped += result.stats.dropped;
        total.duplicated += result.stats.duplicated;
        total.entries_overwritten += result.stats.entries_overwritten;
        total.requests_answered += result.stats.requests_answered;
        total.requests_unknown += result.stats.requests_unknown;
    }

    std::cout << options->count - failures << " of " << options->count << " seeds passed\n"
              << "leaders elected " << total.leaders << ", entries committed " << total.committed
              << ", entries overwritten " << total.entries_overwritten << "\ncrashes "
              << total.crashes << ", partitions " << total.partitions << ", messages dropped "
              << total.dropped << ", duplicated " << total.duplicated
              << "\nclient requests answered " << total.requests_answered << ", unknown "
              << total.requests_unknown << "\ntrace hash " << std::hex << std::setw(16)
              << std::setfill('0') << combined_hash << '\n';
    return failures == 0 ? 0 : 1;
}
