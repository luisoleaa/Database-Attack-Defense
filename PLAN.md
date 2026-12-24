# Fault-tolerant key-value store: build plan

A key-value database copied across 5 nodes with Raft, written from scratch in C++20. A browser demo lets anyone kill nodes, cut the network, and watch the cluster recover without losing data.

## What "done" looks like

- A public web page where you can crash nodes, split the network, and write keys while it happens.
- A test suite that runs thousands of random failure scenarios. Any failure can be replayed from its seed number.
- A README that explains the design and links to the demo.

## The idea in one minute

Five servers each keep a copy of the same log of commands (`set x=1`, `delete y`). If every server applies the same commands in the same order, they all hold the same data.

Raft is how they agree on that order:

1. The servers elect one leader. All writes go through it.
2. The leader sends each command to the others.
3. Once a majority (3 of 5) have saved it, it is **committed** and can never be lost.
4. If the leader dies, the others notice the silence and elect a new one.

Any two majorities of 5 share at least one server. So a new leader's majority always includes someone who has every committed command. That overlap is why the whole thing works.

It also means the cluster survives 2 dead nodes but not 3. With 3 down it must refuse writes. That is correct behavior, and worth showing in the demo.

## Decisions already made

| Decision | Choice | Why |
|---|---|---|
| Language | C++20, built with CMake | Full control over memory and disk, and it compiles to WebAssembly with Emscripten |
| Raft core | Pure state machine: no threads, clock, network, or disk inside it | Makes every bug reproducible, and the same code runs in tests, the browser, and real servers |
| Testing | Deterministic simulator driven by a seed | A failure on seed 48213 fails the same way every time |
| Tests | GoogleTest, plus address, undefined-behavior, and thread sanitizers | Catches memory bugs and data races, not just wrong answers |
| Correctness check | A small linearizability checker, written in this repo | Judges whether clients saw correct results, using only what they observed |
| Networking | Standalone Asio (Phase 5 only) | Avoids hand-writing socket event loops |
| Demo | The simulator compiled to WebAssembly, on a static page | No servers to pay for or keep running |
| Raft library | None | Writing it is the project |

**Linearizable** means that the cluster behaves as if there were one copy of the data, even while nodes are failing.

## Layout

```
raft/        consensus core, pure logic
kv/          key-value state machine and client sessions
sim/         simulated network, disk, clock, faults, invariant checks
check/       linearizability checker
storage/     write-ahead log and snapshots on a real disk
apps/node/   real server process
apps/fuzz/   runs many seeds and reports failures
apps/wasm/   browser entry point
tests/       unit and regression tests
web/         demo page
docs/        design notes and bug log
```

## Phases

Finish each phase's gate before starting the next. **Phases 0 to 4 make a complete, shippable project.** Phases 5 to 7 are upgrades, in order of value.

### Phase 0: Setup

- Create the repo, CMake presets (debug, release, sanitizers), folders, and `.clang-format`.
- Add a CI workflow that builds with warnings as errors and runs the tests under the address and undefined-behavior sanitizers.
- Install Emscripten and compile a hello-world page now, so a toolchain problem doesn't surprise you in Phase 4.
- **You:** skim the Raft paper ("In Search of an Understandable Consensus Algorithm"). Figure 2 is the spec for Phase 1.
- **Gate:** CI passes on one trivial test, and the hello-world page loads.

### Phase 1: Raft core

- The core takes inputs (a tick, a message, a client command) and returns outputs (messages to send, state to save, entries to apply).
- Build elections first and test them. Then build log replication.
- **Gate:** unit tests pass for elections, split votes, replication, and repairing a follower whose log has diverged.

### Phase 2: Simulator and fault injection

- Run 5 nodes in one process with a fake clock, network, and disk.
- Faults: crash, restart, partition, and dropped, delayed, duplicated, or reordered messages. A crash loses anything not yet synced to the fake disk.
- After every step, check:
  - At most one leader per term.
  - If two logs have an entry with the same index and term, the logs match up to that point.
  - Committed entries never change or disappear.
  - No two nodes apply different commands at the same index.
- Once faults stop, the cluster must elect a leader and accept writes again.
- **Gate:** 10,000 seeds pass, and running one seed twice gives an identical trace.

### Phase 3: Key-value store

- Commands: `get`, `set`, `delete`, `cas` (compare-and-swap).
- Send reads through the log too. It is slower, but simple and correct.
- Give each client an ID and request number, so a retried write is applied only once.
- Write the linearizability checker. It searches for an order of the operations that respects real time and explains every result. Every command touches one key, so check each key's history separately, which keeps the search small.
- Test the checker first on small hand-written histories, both valid and invalid. A checker that approves everything is worse than none.
- Record client histories during chaos runs and check them. A timed-out request has an unknown result, so record it that way, never as a failure.
- **Gate:** the checker rejects every invalid test history, and 10,000 chaos seeds pass it.

### Phase 4: Browser demo

- Compile the simulator to WebAssembly with Emscripten.
- Show 5 nodes with role and term, messages moving between them, each node's log, and committed versus uncommitted entries.
- Controls: click a node to crash or restart it, partition the network, write a key, pause, step, change speed.
- Add a "chaos" button and a shareable URL containing the seed.
- Add three guided scenarios: kill the leader, isolate the leader, lose the majority.
- **Gate:** it is deployed, works on a phone, and a friend understands it without help.

**Shippable here.** Until Phase 5 is done, call it a simulated cluster in the README.

### Phase 5: Real servers

- Add a write-ahead log with checksums and `fsync`. On startup, detect and discard a half-written final record.
- Run 5 real processes that talk over the network with Asio, plus a small command-line client.
- Write a script that repeatedly runs `kill -9` on random nodes under load, then checks the results with the linearizability checker.
- Run the servers under the thread sanitizer, since this is the first phase with real concurrency.
- **Gate:** the kill script runs for 10 minutes with no lost acknowledged writes.

### Phase 6: Bug hunt

- Break the code on purpose, one rule at a time, and confirm the tests notice. Examples: skip saving the vote, commit with 2 of 5, or count an old term's entries as committed.
- If the tests miss a planted bug, improve them until they catch it.
- Have a fresh Claude Code session review `raft/` against Figure 2 without seeing earlier reasoning.
- Record each real bug in `docs/bugs.md`: seed, symptom, cause, fix.
- **Gate:** every planted bug is caught.

### Phase 7: Snapshots and benchmarks

- Add snapshots so the log does not grow forever, including sending one to a node that is far behind.
- Measure throughput, latency, and recovery time after a leader dies. Record the hardware and settings.
- **Gate:** all earlier chaos tests pass with snapshots on.

## Bugs to expect

- **Committing old entries too early.** A leader may only count copies for entries from its own term. Older ones commit along with them. See Figure 8 in the paper.
- **Replying before saving.** Term, vote, and log must be on disk before a node answers.
- **Resetting the election timer too often.** Reset it only on granting a vote, starting an election, or hearing from the current leader.
- **Cutting the log too eagerly.** Delete entries only on a real conflict, because an old delayed message can look like a shorter log.
- **Trusting stale replies.** Ignore replies from an earlier term.
- **Hidden randomness.** `std::unordered_map` order and pointer addresses can vary, which breaks replay. Use `std::map` or sorted keys wherever order matters.
- **Seeds that differ in the browser.** `std::uniform_int_distribution` can give different numbers on different standard libraries. Write a small random generator and range function in the repo, so a seed behaves the same natively and in WebAssembly.
- **Dangling references.** Growing the log vector invalidates references and iterators into it. Pass entries by index or by value.

## Who does what

**Claude Code:** writes code and tests, runs seeds, tracks down failures.

**You:**

- Approve each phase's design before code is written.
- Read all of `raft/`. It is the part interviewers will ask about.
- Answer the checkpoint questions before moving on.
- Commit after every gate.

### Checkpoint questions

- **Phase 1:** Why are election timeouts random? Why must a vote be saved to disk?
- **Phase 2:** An isolated leader still thinks it is in charge. Why is that safe?
- **Phase 3:** A write timed out. Did it happen? What should the client do? Why is it safe to check each key separately?
- **Phase 5:** What goes wrong if you skip `fsync`?
- **Phase 7:** What information must a snapshot keep besides the data?

## Prompts to paste

**Start:**

> Read PLAN.md and CLAUDE.md. Do Phase 0, then propose the design for Phase 1: the types, the inputs and outputs of the core, and the test list. Stop for my approval before writing any Raft code.

**Each later phase:**

> Start Phase N. Show me a short design and the tests you'll write, then wait for my approval. Build until the gate passes, and show me the command and output that prove it.

**When a seed fails:**

> Seed S fails. Replay it and explain the shortest chain of events that causes it before changing any code. Then fix the cause and keep the seed as a regression test.

**Fresh review (new session):**

> Review raft/ against Figure 2 of the Raft paper, rule by rule. Assume there is at least one bug. For each suspected bug, write a failing test before proposing a fix.

**Quiz:**

> Quiz me on raft/ like an interviewer, one question at a time. If I'm wrong, give me a hint, not the answer.
