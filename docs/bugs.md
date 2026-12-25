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
