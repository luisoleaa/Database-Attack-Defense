#include "kv/command.h"

#include "wire/bytes.h"

namespace kv {

std::string encode(const Command& command) {
    wire::Writer out;
    out.number(command.client);
    out.number(command.request);
    out.number(static_cast<std::uint64_t>(command.operation));
    out.text(command.key);
    out.text(command.value);
    out.number(command.expected ? 1 : 0);
    if (command.expected) {
        out.text(*command.expected);
    }
    return out.take();
}

std::optional<Command> decode(std::string_view bytes) {
    wire::Reader in(bytes);
    Command command;
    command.client = in.number();
    command.request = in.number();
    command.operation = static_cast<Operation>(in.number_up_to(3));
    command.key = in.text();
    command.value = in.text();
    if (in.number_up_to(1) == 1) {
        command.expected = in.text();
    }
    if (!in.finished()) {
        return std::nullopt;
    }
    return command;
}

}  // namespace kv
