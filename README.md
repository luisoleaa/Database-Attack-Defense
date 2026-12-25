# Fault-tolerant key-value store

A key-value database copied across five nodes with the Raft consensus algorithm, written
from scratch in C++20. It keeps working when nodes crash or the network splits, and it does
not lose writes it has confirmed.

This is a **simulated cluster**: five nodes run in one process, on a fake network, clock and
disk. Real servers are a later phase.

## Try the demo

The browser demo runs the same C++ code, compiled to WebAssembly. Crash nodes, cut the
network, and write keys while it happens. It needs
[Emscripten](https://emscripten.org/docs/getting_started/downloads.html) and Ninja:

```
cmake --preset wasm && cmake --build --preset wasm
python3 -m http.server 8000 -d build/wasm/web
```

Then open http://localhost:8000. Add `#seed=7` to watch one exact chaos run.

## How it works

Every node keeps the same log of commands. If all nodes apply the same commands in the same
order, they hold the same data. Raft keeps the logs the same:

1. The nodes elect one leader, and all writes go through it.
2. The leader copies each command to the others.
3. Once three of five have saved it, it is committed. Any later leader needs votes from a
   majority, which always includes a node that has it.

With three nodes down, the cluster refuses to answer. That is the correct behavior.

| Folder | What it does |
|---|---|
| `raft/` | The consensus rules as pure logic. No threads, clock, network or disk |
| `kv/` | The key-value store. A retried request is applied only once |
| `sim/` | Fake network, disks, clients and faults, all decided by one seed |
| `check/` | Judges whether clients saw correct answers |
| `apps/fuzz/` | Runs many seeds and reports failures |
| `apps/wasm/`, `web/` | The browser demo |

## How it is tested

Each seed picks its own mix of crashes, network splits, slow clocks, and lost, repeated,
late or reordered messages. While it runs, the simulator checks after every change that:

- a term has at most one leader, and a new leader has every committed entry
- logs that share an entry match up to that point
- committed entries stay on a majority of disks
- all nodes apply the same commands in the same order

Afterwards the cluster must recover, and the linearizability checker must find an order of
events that explains every answer the clients got.

```
cmake --preset release && cmake --build --preset release
./build/release/apps/fuzz/fuzz --seeds 10000
./build/release/apps/fuzz/fuzz --seed 7 --trace
```

CI runs those 10,000 seeds on every push, along with the unit tests under the address and
undefined-behavior sanitizers. [docs/bugs.md](docs/bugs.md) lists the bugs this found.

## Build and test

You need Clang, CMake 3.25 or newer, and Ninja.

```
cmake --preset debug && cmake --build --preset debug
ctest --preset debug --output-on-failure
```
