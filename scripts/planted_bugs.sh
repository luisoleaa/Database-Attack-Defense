#!/usr/bin/env bash
# Breaks one rule at a time in a copy of the code and checks that the tests notice.
# "tests" are the direct unit tests, "fuzz" is the simulator with random seeds.
#   scripts/planted_bugs.sh [number of seeds]
# Build the release preset first: its downloaded libraries are reused.
set -u
cd "$(dirname "$0")/.."
seeds="${1:-2000}"
root="$PWD"
copy="$root/build/planted"
missed=0

rm -rf "$copy"
mkdir -p "$copy"
cp -r apps check kv raft sim storage tests wire CMakeLists.txt CMakePresets.json "$copy"
sed -i 's/ -Werror//' "$copy/CMakeLists.txt"   # Broken code may leave unused variables.
deps="$root/build/release/_deps"
command -v cygpath >/dev/null && deps="$(cygpath -m "$deps")"
cd "$copy"
cmake --preset release "-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=$deps/googletest-src" \
    "-DFETCHCONTENT_SOURCE_DIR_ASIO=$deps/asio-src" >/dev/null || exit 2

# Runs a command and sets $verdict. Some bugs make nodes send messages forever, which
# would use up all memory, so both time and memory are limited. Working code needs about
# 10 seconds and little memory, and the "no bug" run below checks that it fits.
judge() {
    (ulimit -v 4000000 2>/dev/null; exec timeout -k 5 60 "$@") >output.txt 2>&1
    case $? in
        0) verdict=missed ;;
        124 | 137) verdict=stuck ;;   # Never finished, which is also noticed.
        126 | 127) echo "cannot run $1"; exit 2 ;;
        *) verdict=caught ;;
    esac
}

# check <name>: builds the copy, then sets $tests and $fuzz.
check() {
    cmake --build --preset release --target unit_tests fuzz >output.txt 2>&1 ||
        { echo "the build failed for: $1"; tail -n 20 output.txt; exit 2; }
    judge build/release/tests/unit_tests --gtest_brief=1 --gtest_filter='-Simulator*:*Seeds*'
    tests=$verdict
    judge build/release/apps/fuzz/fuzz --seeds "$seeds"
    fuzz=$verdict
    why="$(grep -m1 -iE "fail|violat" output.txt | cut -c1-70)"
    printf '%-52s tests %-7s fuzz %-7s %s\n' "$1" "$tests" "$fuzz" "$why"
}

# plant <name> <file> <old text> <new text>. The old text must appear exactly once.
plant() {
    text="$(cat "$2"; printf x)"
    text="${text%x}"
    rest="${text#*"$3"}"
    if [[ "$rest" == "$text" || "$rest" == *"$3"* ]]; then
        echo "cannot plant: $1"
        exit 2
    fi
    printf '%s%s%s' "${text%%"$3"*}" "$4" "$rest" >"$2"
    check "$1"
    [[ "$tests" == missed && "$fuzz" == missed ]] && missed=$((missed + 1))
    printf '%s' "$text" >"$2"
}

check "no bug"
[[ "$tests" == missed && "$fuzz" == missed ]] || { echo "the unbroken code fails"; exit 2; }

n=raft/node.cpp
plant "forgets who it voted for" $n 'set_hard_state({hard_state_.term, message.from});' ''
plant "does not save its vote for itself" $n '{hard_state_.term + 1, config_.id}' '{hard_state_.term + 1, std::nullopt}'
plant "votes twice in a term" $n 'current && vote_available && up_to_date' 'current && up_to_date'
plant "votes for a node with an older log" $n 'current && vote_available && up_to_date' 'current && vote_available'
plant "votes in an old term" $n 'current && vote_available && up_to_date' 'vote_available && up_to_date'
plant "accepts 2 of 5 as a majority" $n 'count > cluster_size / 2' 'count >= cluster_size / 2'
plant "counts votes from an old election" $n 'message.term < hard_state_.term || role_ != Role::Candidate' 'role_ != Role::Candidate'
plant "counts refused votes" $n ' || !reply.granted' ''
plant "keeps leading after seeing a newer term" $n 'if (message.term > hard_state_.term) {' 'if (message.term > hard_state_.term && role_ != Role::Leader) {'
plant "restarts its timer when refusing a vote" $n 'const bool granted = ' 'reset_election_timer(); const bool granted = '
plant "ignores the leader when timing elections" $n 'reset_election_timer();  // Figure 2, Followers: heard' '// heard'
plant "commits old terms by counting copies" $n 'log_.term_at(index) != hard_state_.term' 'false'
plant "starts a term without an empty entry" $n 'append_to_own_log(EntryKind::NoOp, "");' ''
plant "accepts entries from an old leader" $n 'if (message.term < hard_state_.term) {' 'if (false) {'
plant "skips the check of the entry before" $n 'log_.term_at(request.prev_index) != request.prev_term' 'log_.last_index() < request.prev_index'
plant "commits entries the leader did not check" $n 'std::min(request.leader_commit, match_index)' 'std::min(request.leader_commit, log_.last_index())'
plant "claims its whole log matches" $n 'AppendReply{true, match_index, 0}' 'AppendReply{true, log_.last_index(), 0}'
plant "lets late replies move progress backwards" $n 'std::max(progress.match_index, reply.match_index)' 'reply.match_index'
plant "accepts append replies from an old term" $n 'message.term < hard_state_.term || role_ != Role::Leader' 'role_ != Role::Leader'
plant "never steps back after a refusal" $n '--progress.next_index;' ''
l=raft/log.cpp
plant "cuts its log without a conflict" $l 'term_at(index) == incoming[i].term' 'false'
plant "keeps conflicting entries" $l 'term_at(index) == incoming[i].term' 'index <= last_index()'
plant "thinks the longer log is always newer" $l 'candidate_last_term != last_term()' 'false'
plant "applies a retried request twice" kv/store.cpp 'command.request > session.last_request' 'command.request >= session.last_request'
plant "answers an old request with a newer result" kv/store.cpp 'command.request < session.last_request' 'false'
plant "swaps without comparing" kv/store.cpp 'if (matches) {' 'if (true) {'
w=storage/wal.cpp
plant "ignores the checksum in the log file" $w 'std::string(payload)) != expected' 'std::string(payload)) != expected && false'
plant "leaves a half-written record in the file" $w 'file_.truncate(position);' ''
plant "forgets that log entries were replaced" $w 'log_.resize(static_cast<std::size_t>(from_index - 1));' ''

echo "$missed planted bugs were missed by everything"
((missed == 0))
