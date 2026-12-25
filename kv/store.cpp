#include "kv/store.h"

namespace kv {

std::optional<Result> Store::apply(const Command& command) {
    Session& session = sessions_[command.client];
    if (command.request < session.last_request) {
        return std::nullopt;
    }
    if (command.request > session.last_request) {
        session.last_result = execute(command);
        session.last_request = command.request;
    }
    return session.last_result;
}

Result Store::execute(const Command& command) {
    const auto found = data_.find(command.key);
    const bool exists = found != data_.end();
    switch (command.operation) {
        case Operation::Get:
            return exists ? Result{true, found->second} : Result{false, std::nullopt};
        case Operation::Set:
            data_[command.key] = command.value;
            return {true, std::nullopt};
        case Operation::Delete:
            if (exists) {
                data_.erase(found);
            }
            return {exists, std::nullopt};
        case Operation::Cas: {
            const bool matches =
                command.expected ? exists && found->second == *command.expected : !exists;
            if (matches) {
                data_[command.key] = command.value;
            }
            return {matches, std::nullopt};
        }
    }
    return {};
}

}  // namespace kv
