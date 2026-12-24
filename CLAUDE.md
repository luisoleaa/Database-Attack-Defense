# Project rules

A Raft-based replicated key-value store in C++20. PLAN.md has the phases and gates. Work on one phase at a time.

## Commands

Phase 0 creates these presets. Update this list if a name changes.

- Build: `cmake --preset debug && cmake --build --preset debug`
- Test: `ctest --preset debug --output-on-failure`
- Test with address and undefined-behavior sanitizers: the same commands with preset `asan`
- Test with the thread sanitizer (Phase 5 on): the same commands with preset `tsan`
- Fuzz (from Phase 2), after building preset `release`: `./build/release/apps/fuzz/fuzz --seeds 10000`
- Replay one seed: `./build/release/apps/fuzz/fuzz --seed <n> --trace`

## Architecture rules

- `raft/` is pure logic: no threads, clocks, network, disk, or global randomness. Pass in ticks and a seeded random source.
- `sim/` must be deterministic. Never let `unordered_map` order, pointer values, or uninitialized memory affect behavior.
- Use the repo's own random generator and range function, never `std::` distributions, so seeds match between native and WebAssembly builds.
- State returned for saving must be durable before any message that depends on it is sent.
- Do not use an existing Raft library or copy code from one.
- Ask before adding a dependency. Approved: GoogleTest for tests, standalone Asio for `apps/node/`.
- All project code is C++, apart from the web page and small shell scripts.

## C++ style

- Use RAII and value types. No raw owning pointers or manual `new` and `delete`.
- Build with `-Wall -Wextra -Wpedantic -Werror`.
- Prefer clear code over clever templates. Luis must be able to explain every line of `raft/`.

## Working rules

- Before each phase, show a short design and test list, then wait for approval.
- When a seed fails, explain the cause before editing code. Keep the seed as a regression test.
- Never make a test pass by weakening an invariant, skipping a seed, reducing faults, or raising a timeout. If a test itself is wrong, explain why and ask.
- A gate passes only when its command has been run. Show the output.
- In `raft/`, comment each rule with the part of the Raft paper it implements.
- Put only measured numbers in the README.

## Explaining things to Luis

- Start with the intuition, then the details, one step at a time.
- Explain any modern C++ feature the first time it appears, such as `std::variant`, `std::span`, or move semantics.
- For checkpoint questions, give hints before answers.
