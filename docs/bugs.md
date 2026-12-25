# Bug log

A seed replays a failure only with the simulator of its time, because any change to the
simulator changes what each seed does. Each bug therefore also has a direct test.

## 1. Followers that were behind never caught up

- **Seed:** 8529 (Phase 3)
- **Symptom:** `cluster did not recover after faults stopped`. No data was lost, and writes
  still committed, but two of the five nodes stayed hundreds of entries behind.
- **Cause:** the new limit on entries per message. The leader sent one message, then waited
  for the reply. With a limit of 2 entries and a round trip of 2 rounds, a follower gained
  1 entry per round, while clients added about 1 entry per round.
- **Fix:** once the leader knows where a follower's log matches, it sends up to
  `max_appends_at_once` messages together.
- **Test:** `Replication.SendsLongLogsInLimitedBatches`

## 2. The same server could run twice on Windows

- **Found by:** the Phase 5 kill test, which left servers behind that should have been dead.
- **Symptom:** two processes with one ID shared a port and a log file.
- **Cause:** Asio turns on "reuse address" by default. On Linux that only allows a quick
  restart. On Windows it lets two running programs share a port. Two copies of a node could
  each vote in the same term.
- **Fix:** the server turns it off on Windows, so the second copy cannot start.
- **Test:** `Server.ASecondCopyRefusesToStart`

## 3. Damaged messages were believed

- **Found by:** a fresh review of `raft/` against Figure 2 (Phase 6). It has no seed, because
  the simulator loses, repeats and delays messages but never damages them.
- **Symptom:** none seen. A correct node never sends such messages.
- **Cause:** a follower did not check that new entries follow each other, so it could confirm
  entries it did not have, or save a log that it could not load again. A leader believed a
  reply that confirmed more entries than it had ever sent.
- **Fix:** the node stops before it saves or confirms anything wrong.
- **Tests:** `Replication.StopsOnEntriesThatDoNotFollowEachOther`,
  `Replication.StopsOnAReplyThatClaimsMoreThanTheLeaderHas`

## 4. A huge entry limit stopped replication

- **Found by:** the same review. The default limit of 64 was never affected.
- **Cause:** adding the limit to an index overflowed, so the leader sent empty messages.
- **Fix:** compare the limit with the number of entries left instead.
- **Test:** `Replication.AHugeEntryLimitMeansNoLimit`

# Planted bugs

`scripts/planted_bugs.sh` breaks one rule at a time, 29 in all, and checks that something
notices. The direct tests catch all 29. The simulator, with 2,000 seeds, catches 21.

Three of the eight it misses are in `storage/`, which it does not use. The likely reasons for
the others, from reading the code:

- **Votes in an old term:** the reply carries the newer term, so the old candidate steps down.
- **Restarts its timer when refusing a vote**, and **starts a term without an empty entry:**
  these delay progress but break no promise, and the cluster still recovers in time.
- **Commits entries the leader did not check**, and **claims its whole log matches:** the
  leader steps back one entry at a time, so the first message that fits also removes any
  conflicting entries. A faster search would remove that protection, so the direct tests for
  these two matter.
- **Answers an old request with a newer result:** our client has moved on and ignores it.
