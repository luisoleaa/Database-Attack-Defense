#pragma once

#include <map>
#include <optional>
#include <string>

#include "kv/command.h"

namespace kv {

// The key-value state machine. Every node applies the same commands in the same
// order, so apply() must depend on nothing but the commands themselves.
class Store {
  public:
    // Applies a command once. A repeat of the client's latest request changes nothing
    // and returns the original result (section 8). Empty means the request is older
    // than one already applied, so its client has moved on.
    std::optional<Result> apply(const Command& command);

    const std::map<std::string, std::string>& data() const { return data_; }

  private:
    Result execute(const Command& command);

    // Remembering one result is enough, because a client sends its next request only
    // after it has finished with the previous one.
    struct Session {
        RequestId last_request = 0;
        Result last_result;
    };

    std::map<std::string, std::string> data_;
    std::map<ClientId, Session> sessions_;
};

}  // namespace kv
