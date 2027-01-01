# SUT check of the D Janus patch (watched/unwatched events)

Needs: the D build installed on the SUT (dt3-dev2), one simulcast bot publisher, one subscriber (a second bot or a browser), the room with `notify_events` on (VideoRoom `events = true`, the shipped default; event handlers enabled).
The transitions are logged at `LOG_VERB` (level 5); the SUTs run level 4, so raise it temporarily through the Admin API. No config file edit, no restart.

1. Raise the level (Admin API on the local interface, with the admin secret the SUT already uses; if none is set, omit the `admin_secret` field). Never print, echo, log or write the admin secret, and never put it on a command line: feed the JSON body over stdin the way the bench harness passes the API secret, e.g. `<harness stdin> | curl -s -X POST http://127.0.0.1:7088/admin -H 'Content-Type: application/json' --data-binary @-`, with the body `{"janus":"set_log_level","level":5,"transaction":"d1","admin_secret":"..."}`.
   Expected reply: `{"janus":"success", ..., "level":5}`.
2. Follow the log: `journalctl -u carbonio-videoserver -f | grep -E 'Dynacast|sending PLI'` (level 5 is chatty: always grep).
3. Start the simulcast bot publisher in a room with no subscriber. Expected, from the first video packet:
   - at t+0: `Dynacast: no viewers for stream #<mindex> of publisher <id>, debounce started`
   - at t+3 s (within about 0.1 s): `Dynacast: stream #<mindex> of publisher <id> is now unwatched`, and the plugin event `{"event":"unwatched","room":<room>,"id":<publisher id>}` on the event handler of the publisher's handle (WSC receives it from RabbitMQ with the publisher's `opaque_id`).
   - nothing else afterwards while nobody subscribes (no repeated lines).
   - if the room records the publisher: at t+3 s also one (only if the recorder is not already on substream 0) `Dynacast unwatched, sending PLI to <id> (#<mindex>, ...)`, and the `unwatched` line follows when the recorder reaches the lowest substream, at most 1 s later (at once if it is already there).
4. Start one subscriber on that publisher's video. Expected within one video packet (tens of ms): `Dynacast: stream #<mindex> of publisher <id> is now watched` and the event `{"event":"watched",...}`. Forwarding to the subscriber is unchanged.
5. Stop the subscriber. Expected: `debounce started` at once, no event if a subscriber returns within 3 s (`debounce cancelled`), `unwatched` after 3 s otherwise.
6. Negative checks: a non-simulcast publisher (screen share) and a publisher that leaves while `debounce started` is pending print no `unwatched`/`watched` line.
7. Restore the level: same call with `"level":4`, expect `"level":4` in the reply.
To read the events instead of the log: the same events reach any enabled event handler (the rabbitmq one in the Carbonio package); needing RabbitMQ credentials, the log route above is the one that needs none.
Limit: the evaluation runs on the publisher video RTP path inside `ps->active && !ps->muted`, so nothing is evaluated while the publisher is moderation-muted or sends no video (no uplink to save then).
Old clients: if the room records the publisher and the client ignores `unwatched` (keeps sending substreams 1/2), the log shows `still sends substream N after unwatched, recorder target restored` 2 s after the `unwatched` line, once per unwatched period.
