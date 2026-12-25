#!/usr/bin/env bash
# Starts 5 real servers, keeps them busy, and repeatedly runs kill -9 on some of them.
# At the end, the linearizability checker judges everything the clients saw.
#
# Often all 5 are killed at once. That matters: while a majority stays alive, it still
# has everything in memory, so even servers that never saved anything would pass.
#   scripts/kill_test.sh [preset] [seconds] [first port]
set -u

bin="$(cd "$(dirname "$0")/.." && pwd)/build/${1:-release}/apps/node"
seconds="${2:-600}"
port="${3:-7101}"
data="$(mktemp -d)"
nodes=""
for i in 0 1 2 3 4; do nodes+="${nodes:+,}127.0.0.1:$((port + i))"; done

pids=()
starts=(0 0 0 0 0 0)
start() {
    starts[$1]=$((starts[$1] + 1))
    "$bin/node" --id "$1" --dir "$data/$1" --nodes "$nodes" >>"$data/$1.log" 2>&1 &
    pids[$1]=$!
    disown $!   # Keeps bash from announcing every kill.
}
# Git Bash on Windows can lose a kill sent while a program is still starting, so wait
# until the node has reported every start.
wait_started() {
    for ((n = 0; n < 200; n++)); do
        [[ "$(grep -c " started in term " "$data/$1.log")" == "${starts[$1]}" ]] && return
        sleep 0.05
    done
    fail "node $1 did not start"
}
# kill -9 returns before the process is really gone. Until then it still holds its port,
# and a new copy would rightly refuse to start.
wait_gone() {
    for ((n = 0; n < 200; n++)); do
        kill -0 "${pids[$1]}" 2>/dev/null || return
        sleep 0.05
    done
    fail "node $1 survived kill -9"
}
load=""
stop_all() { kill -9 $load "${pids[@]}" 2>/dev/null; }
trap stop_all EXIT

fail() {
    echo "FAILED: $1"
    tail -n 20 "$data"/*.log
    echo "The data is kept in $data"
    exit 1
}

for i in 1 2 3 4 5; do start "$i"; done
"$bin/load" --nodes "$nodes" --seconds "$seconds" &
load=$!

kills=0
end=$((SECONDS + seconds))
while ((SECONDS < end)); do
    sleep "$((RANDOM % 2)).$((RANDOM % 10))"
    counts=(1 2 3 5)
    count=${counts[$((RANDOM % 4))]}
    first=$((RANDOM % 5))
    victims=()
    for ((n = 0; n < count; n++)); do victims+=($(((first + n) % 5 + 1))); done
    for i in "${victims[@]}"; do wait_started "$i"; done
    for i in "${victims[@]}"; do
        # A node that is already gone stopped by itself, which must never happen.
        kill -9 "${pids[$i]}" 2>/dev/null || fail "node $i had stopped by itself"
        kills=$((kills + 1))
    done
    for i in "${victims[@]}"; do wait_gone "$i"; done
    sleep "0.$((RANDOM % 10))"
    for i in "${victims[@]}"; do start "$i"; done
done

wait "$load"
result=$?
for i in 1 2 3 4 5; do wait_started "$i"; done
for i in 1 2 3 4 5; do kill -0 "${pids[$i]}" 2>/dev/null || fail "node $i had stopped by itself"; done
grep -lE "Sanitizer|runtime error" "$data"/*.log && fail "a sanitizer reported a problem"
((result == 0)) || fail "the load test failed"
echo "$kills kills in $seconds seconds"
stop_all
sleep 1   # Windows needs a moment to release the files.
rm -r "$data"
