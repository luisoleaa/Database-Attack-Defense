# Fault-tolerant key-value store

A key-value database copied across five nodes with the Raft consensus algorithm, written
from scratch in C++20. It keeps working when nodes crash or the network splits, and it does
not lose writes it has confirmed.

The same Raft code runs in two places: in a simulator that can replay any failure from its
seed, and as real servers with real files and network connections.

## Try the demo

The browser demo runs the same C++ code, compiled to WebAssembly. Crash nodes, cut the
network, and write keys while it happens. It needs
[Emscripten](https://emscripten.org/docs/getting_started/downloads.html) and Ninja:

```
cmake --preset wasm && cmake --build --preset wasm
python3 -m http.server 8000 -d build/wasm/web
```

Then open http://localhost:8000. Add `#seed=7` to watch one exact chaos run.

## Run real servers

After building the `release` preset (see below), start five servers:

```
nodes=127.0.0.1:7001,127.0.0.1:7002,127.0.0.1:7003,127.0.0.1:7004,127.0.0.1:7005
for i in 1 2 3 4 5; do ./build/release/apps/node/node --id $i --dir data/$i --nodes $nodes & done

./build/release/apps/node/kvclient $nodes set color blue
./build/release/apps/node/kvclient $nodes get color
```

Kill any two and it keeps working. There is no encryption or password, so use it only on a
network you trust.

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
| `wire/` | The byte format used on disk and on the network |
| `storage/` | The write-ahead log: every change is on disk before it is confirmed |
| `apps/node/` | The real server, a command-line client and a load tool |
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

Real servers get a rougher test. `scripts/kill_test.sh` runs `kill -9` on one to five of them
at a time while clients read and write, then gives everything the clients saw to the same
checker. It cannot show that data survives a power cut, because after `kill -9` the operating
system still finishes writing the files.

CI runs all of this on every push, along with the unit tests under the address,
undefined-behavior and thread sanitizers. [docs/bugs.md](docs/bugs.md) lists the bugs this found.

## Build and test

You need Clang, CMake 3.25 or newer, and Ninja.

```
cmake --preset debug && cmake --build --preset debug
ctest --preset debug --output-on-failure
```
