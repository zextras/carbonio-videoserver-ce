#include "impl_dynacast.c"
#include <stdio.h>
#include <stdlib.h>

gint64 fake_now;
int log_lines;
gboolean notify_events = TRUE, string_ids = FALSE, events_on = TRUE;
janus_plugin janus_videoroom_plugin;
static janus_callbacks cbs;
janus_callbacks *gateway = &cbs;

static janus_videoroom_publisher_stream *cur_ps;
static gint64 pli_latest;
static int n_unwatched, n_watched, n_pli, n_events;
static gint64 t_unwatched, t_watched, t_pli;
static char last_room[64], last_id[64];
static int last_room_int, last_id_int, last_room_is_str;
static int checks, fails;

#define CHECK(cond, ...) do { checks++; if(!(cond)) { fails++; fprintf(stderr, "FAIL %s:%d [%s] ", __FILE__, __LINE__, scenario); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while(0)
static const char *scenario = "";

static void fake_notify(janus_plugin *plugin, void *handle, json_t *event) {
	CHECK(cur_ps->subscribers_mutex.held == 0, "notify_event called while holding subscribers_mutex");
	CHECK(cur_ps->rid_mutex.held == 0, "notify_event called while holding rid_mutex");
	CHECK(handle != NULL, "notify_event without handle");
	const char *e = json_string_value(json_object_get(event, "event"));
	n_events++;
	if(!strcmp(e, "unwatched")) { n_unwatched++; t_unwatched = fake_now; }
	else if(!strcmp(e, "watched")) { n_watched++; t_watched = fake_now; }
	else CHECK(0, "unknown event %s", e);
	json_t *r = json_object_get(event, "room"), *i = json_object_get(event, "id");
	last_room_is_str = json_is_string(r);
	if(last_room_is_str) {
		snprintf(last_room, sizeof(last_room), "%s", json_string_value(r));
		snprintf(last_id, sizeof(last_id), "%s", json_string_value(i));
	} else {
		last_room_int = (int)json_integer_value(r);
		last_id_int = (int)json_integer_value(i);
	}
	CHECK(json_object_size(event) == 3, "event has %zu keys", json_object_size(event));
	json_decref(event);
}
static gboolean fake_events_enabled(void) { return events_on; }
void janus_videoroom_reqpli(janus_videoroom_publisher_stream *ps, const char *reason) {
	CHECK(ps->subscribers_mutex.held == 0, "PLI sent while holding subscribers_mutex");
	if(fake_now - pli_latest < 1000000) {
		g_atomic_int_set(&ps->need_pli, 1);
		return;
	}
	g_atomic_int_set(&ps->need_pli, 0);
	pli_latest = fake_now;
	n_pli++;
	t_pli = fake_now;
}

static janus_videoroom_session sess;
static janus_videoroom_publisher pub;
static janus_videoroom_publisher_stream ps;
static int ticks, rec_switch_at_ms, sc_mode, n_restore, pkt_no;
static gint64 t_restore;
static gint64 rec_switch_time;

static void reset(const char *name, gboolean simulcast, gboolean recording, int rec_sub) {
	scenario = name;
	memset(&ps, 0, sizeof(ps));
	memset(&pub, 0, sizeof(pub));
	pub.room_id = 1234; pub.user_id = 77;
	pub.room_id_str = "1234"; pub.user_id_str = "77";
	ps.mindex = 1;
	ps.rid[0] = "q"; ps.rid[1] = "h"; ps.rid[2] = "f";
	ps.simulcast = simulcast;
	static janus_recorder rc;
	ps.rc = recording ? &rc : NULL;
	ps.rec_simctx.substream = rec_sub;
	ps.rec_simctx.substream_target = 2;
	ps.rec_simctx.templayer_target = 2;
	cur_ps = &ps;
	memset(&sess, 0, sizeof(sess));
	sess.handle = (void *)1;
	fake_now = 1000000;
	n_unwatched = n_watched = n_pli = n_events = ticks = 0;
	t_unwatched = t_watched = t_pli = 0;
	rec_switch_at_ms = -1;
	sc_mode = 0; n_restore = 0; pkt_no = 0; t_restore = 0;
	pli_latest = -100000000;
	notify_events = TRUE; string_ids = FALSE; events_on = TRUE;
	cbs.notify_event = fake_notify;
	cbs.events_is_enabled = fake_events_enabled;
}

static void packet(void) {
	gboolean video = TRUE;
	if(rec_switch_at_ms >= 0 && ps.rec_simctx.substream != 0 && ps.rec_simctx.substream_target == 0 &&
			fake_now >= rec_switch_time)
		ps.rec_simctx.substream = 0;
	if(video && ps.simulcast && !g_atomic_int_get(&ps.dyn_idle)) {
		ticks++;
		int prev = ps.rec_simctx.substream_target;
		janus_videoroom_dynacast_tick(&sess, &pub, &ps, sc_mode ? pkt_no % 3 : 0);
		if(prev == 0 && ps.rec_simctx.substream_target == 2) {
			n_restore++;
			t_restore = fake_now;
		}
	}
	pkt_no++;
}
static void run_ms(int ms) {
	for(int i = 0; i < ms; i += 10) {
		packet();
		fake_now += 10000;
	}
}
static gint64 t0(void) { return 1000000; }
static void add_viewer(void) {
	janus_mutex_lock(&ps.subscribers_mutex);
	ps.subscribers = g_slist_append(ps.subscribers, GINT_TO_POINTER(1 + g_slist_length(ps.subscribers)));
	g_atomic_int_set(&ps.dyn_idle, 0);
	janus_mutex_unlock(&ps.subscribers_mutex);
}
static void del_viewer(void) {
	janus_mutex_lock(&ps.subscribers_mutex);
	ps.subscribers = g_slist_remove(ps.subscribers, ps.subscribers->data);
	g_atomic_int_set(&ps.dyn_idle, 0);
	janus_mutex_unlock(&ps.subscribers_mutex);
}
static void teardown(void) {
	janus_mutex_lock(&ps.subscribers_mutex);
	g_slist_free(ps.subscribers);
	ps.subscribers = NULL;
	janus_videoroom_dynacast_reset(&ps.dyn);
	g_atomic_int_set(&ps.dyn_idle, 0);
	ps.rid[0] = ps.rid[1] = ps.rid[2] = NULL;
	memset(ps.vssrc, 0, sizeof(ps.vssrc));
	janus_mutex_unlock(&ps.subscribers_mutex);
}
static void end(void) { g_slist_free(ps.subscribers); }

int main(void) {
	reset("publish with 0 viewers", TRUE, FALSE, -1);
	run_ms(2980);
	CHECK(n_events == 0, "event before 3 s");
	run_ms(100);
	CHECK(n_unwatched == 1 && n_events == 1, "expected exactly one unwatched, got %d/%d", n_unwatched, n_events);
	CHECK(t_unwatched - t0() >= 3000000 && t_unwatched - t0() <= 3010000, "unwatched at %ld us", (long)(t_unwatched - t0()));
	CHECK(n_pli == 0, "PLI without recording");
	CHECK(ps.rec_simctx.substream_target == 2, "target changed without recording");
	int tk = ticks;
	run_ms(10000);
	CHECK(n_events == 1, "extra events while unwatched");
	CHECK(ticks == tk, "hot path still ticking while unwatched and quiet (%d)", ticks - tk);
	CHECK(log_lines > 0, "no LOG_VERB lines");
	end();

	reset("viewer joins within 3 s", TRUE, FALSE, -1);
	run_ms(2000); add_viewer(); run_ms(10000);
	CHECK(n_events == 0, "event with viewer present");
	tk = ticks; run_ms(5000);
	CHECK(ticks == tk, "ticking while watched");
	end();

	reset("1->0->1 within 3 s", TRUE, FALSE, -1);
	add_viewer(); run_ms(5000);
	del_viewer(); run_ms(2000); add_viewer(); run_ms(10000);
	CHECK(n_events == 0, "event on 1->0->1 within debounce");
	del_viewer(); run_ms(2900);
	CHECK(n_events == 0, "debounce restarted from the new drop: early event");
	run_ms(200);
	CHECK(n_unwatched == 1, "expected unwatched after second drop");
	end();

	reset("2 viewers, one leaves", TRUE, FALSE, -1);
	add_viewer(); add_viewer(); run_ms(1000); del_viewer(); run_ms(10000);
	CHECK(n_events == 0, "event with one viewer left");
	end();

	reset("unwatched -> watched immediate", TRUE, FALSE, -1);
	run_ms(3100);
	CHECK(n_unwatched == 1, "setup");
	add_viewer();
	gint64 t_add = fake_now;
	run_ms(30);
	CHECK(n_watched == 1 && n_events == 2, "expected watched, got %d/%d", n_watched, n_events);
	CHECK(t_watched - t_add <= 10000, "watched not immediate: %ld us", (long)(t_watched - t_add));
	run_ms(10000);
	CHECK(n_events == 2, "extra events after watched");
	del_viewer(); run_ms(3100);
	CHECK(n_unwatched == 2, "second unwatched cycle");
	end();

	reset("recording, rec reaches substream 0 after 300 ms", TRUE, TRUE, 2);
	rec_switch_at_ms = 0;
	run_ms(2990);
	CHECK(n_events == 0 && n_pli == 0 && ps.rec_simctx.substream_target == 2, "acted before debounce");
	rec_switch_time = t0() + 3000000 + 300000;
	run_ms(100);
	CHECK(ps.rec_simctx.substream_target == 0, "rec target not lowered");
	CHECK(n_pli == 1, "expected one PLI, got %d", n_pli);
	CHECK(n_events == 0, "event before recorder reached substream 0");
	run_ms(1000);
	CHECK(n_unwatched == 1 && n_events == 1, "expected one unwatched");
	CHECK(t_unwatched - t0() >= 3300000 && t_unwatched - t0() <= 3320000, "unwatched at %ld us (want ~3.3 s)", (long)(t_unwatched - t0()));
	add_viewer(); run_ms(30);
	CHECK(ps.rec_simctx.substream_target == 2 && ps.rec_simctx.templayer_target == 2, "rec target not restored");
	CHECK(n_watched == 1, "watched not emitted");
	end();

	reset("recording, rec never reaches substream 0", TRUE, TRUE, 2);
	run_ms(3000 + 990);
	CHECK(n_events == 0 && n_pli == 1 && ps.rec_simctx.substream_target == 0, "state before the 1 s cap");
	run_ms(30);
	CHECK(n_unwatched == 1, "no unwatched at the 1 s cap");
	CHECK(t_unwatched - t0() >= 4000000 && t_unwatched - t0() <= 4020000, "unwatched at %ld us (want ~4 s)", (long)(t_unwatched - t0()));
	run_ms(5000);
	CHECK(n_events == 1 && n_pli == 1, "extra events/PLI");
	end();

	reset("recording, rec already on substream 0", TRUE, TRUE, 0);
	run_ms(3100);
	CHECK(n_unwatched == 1 && t_unwatched - t0() <= 3010000, "should emit at once at expiry");
	CHECK(n_pli == 0 && ps.rec_simctx.substream_target == 0, "no PLI when the recorder is already on 0, target 0");
	end();

	reset("old client keeps sending substreams 1/2 after unwatched", TRUE, TRUE, 2);
	rec_switch_at_ms = 0;
	rec_switch_time = t0() + 3300000;
	sc_mode = 1;
	run_ms(3000 + 400);
	CHECK(n_unwatched == 1 && ps.rec_simctx.substream_target == 0, "setup, unwatched at ~3.3 s with target 0");
	gint64 t_un = t_unwatched;
	run_ms(1800);
	CHECK(n_restore == 0 && ps.rec_simctx.substream_target == 0, "restored before 2 s");
	run_ms(400);
	CHECK(n_restore == 1, "target not restored at ~2 s, n_restore %d", n_restore);
	CHECK(t_restore - t_un >= 2000000 && t_restore - t_un <= 2030000, "restored %ld us after unwatched", (long)(t_restore - t_un));
	CHECK(ps.rec_simctx.substream_target == 2 && ps.rec_simctx.templayer_target == 2, "default target");
	tk = ticks;
	run_ms(10000);
	CHECK(n_restore == 1 && ticks == tk && n_events == 1, "second restore, still ticking or extra events");
	add_viewer(); run_ms(30);
	CHECK(n_watched == 1 && n_restore == 1, "watched after restore");
	end();

	reset("well-behaved client sends only substream 0 after unwatched", TRUE, TRUE, 2);
	rec_switch_at_ms = 0;
	rec_switch_time = t0() + 3300000;
	run_ms(3000 + 400);
	CHECK(n_unwatched == 1, "setup");
	run_ms(2900);
	CHECK(ps.rec_simctx.substream_target == 0 && g_atomic_int_get(&ps.dyn_idle) == 0, "still checking inside the window");
	run_ms(300);
	CHECK(g_atomic_int_get(&ps.dyn_idle) == 1, "not quiet after the window");
	tk = ticks;
	run_ms(10000);
	CHECK(ps.rec_simctx.substream_target == 0 && n_restore == 0 && ticks == tk, "target changed or still ticking");
	add_viewer(); run_ms(30);
	CHECK(n_watched == 1 && ps.rec_simctx.substream_target == 2 && n_restore == 1, "watched must restore the target");
	end();

	reset("watched during the check phase", TRUE, TRUE, 0);
	run_ms(4000);
	CHECK(n_unwatched == 1 && ps.rec_simctx.substream_target == 0, "setup");
	add_viewer(); run_ms(30);
	CHECK(n_watched == 1 && n_restore == 1 && ps.rec_simctx.substream_target == 2, "watched in check phase");
	run_ms(10000);
	CHECK(n_events == 2 && n_restore == 1, "extra events or restores");
	end();

	reset("gate off: no recorder change, no PLI", TRUE, TRUE, 2);
	notify_events = FALSE;
	sc_mode = 1;
	run_ms(8000);
	CHECK(n_events == 0 && n_pli == 0 && ps.rec_simctx.substream_target == 2 && n_restore == 0 && ps.dyn.unwatched, "gate off must be silent and leave the recorder alone");
	CHECK(g_atomic_int_get(&ps.dyn_idle) == 1, "gate off: not quiet");
	end();

	reset("recording, viewer joins during recorder wait", TRUE, TRUE, 2);
	run_ms(3100);
	CHECK(ps.rec_simctx.substream_target == 0 && n_events == 0, "setup");
	add_viewer(); run_ms(2000);
	CHECK(n_events == 0, "events although unwatched was never emitted");
	CHECK(ps.rec_simctx.substream_target == 2, "rec target not restored");
	end();

	reset("recording, PLI rate-limited at expiry is retried from the tick", TRUE, TRUE, 2);
	run_ms(2500);
	janus_videoroom_reqpli(&ps, "other");
	CHECK(n_pli == 1, "setup");
	run_ms(500 + 100);
	CHECK(ps.rec_simctx.substream_target == 0 && n_pli == 1 && g_atomic_int_get(&ps.need_pli), "PLI should be deferred");
	run_ms(500);
	CHECK(n_pli == 2, "deferred PLI not retried, n_pli %d", n_pli);
	run_ms(1000);
	CHECK(n_pli == 2 && n_unwatched == 1, "extra PLI or no unwatched");
	end();

	reset("hangup in progress suppresses the event", TRUE, FALSE, -1);
	run_ms(2990);
	sess.hangingup = 1;
	run_ms(100);
	CHECK(n_events == 0, "event while hanging up");
	end();

	reset("non-simulcast never emits", FALSE, FALSE, -1);
	run_ms(20000);
	CHECK(n_events == 0 && ticks == 0, "non-simulcast ticked/emitted");
	end();

	reset("simulcast with a single layer never emits", TRUE, FALSE, -1);
	ps.rid[1] = ps.rid[2] = NULL;
	run_ms(20000);
	CHECK(n_events == 0 && ticks == 1, "single layer: events %d ticks %d", n_events, ticks);
	end();

	reset("remote publisher never emits", TRUE, FALSE, -1);
	pub.remote = TRUE;
	run_ms(20000);
	CHECK(n_events == 0, "remote emitted");
	end();

	reset("teardown with pending debounce", TRUE, FALSE, -1);
	run_ms(1500); teardown();
	run_ms(20000);
	CHECK(n_events == 0, "event after teardown");
	CHECK(g_atomic_int_get(&ps.dyn_idle) == 1, "not quiet after teardown");
	end();

	reset("teardown while unwatched", TRUE, FALSE, -1);
	run_ms(3100); teardown();
	run_ms(20000);
	CHECK(n_unwatched == 1 && n_watched == 0, "teardown emitted watched");
	end();

	reset("notify_events off", TRUE, FALSE, -1);
	notify_events = FALSE;
	run_ms(3100);
	CHECK(n_events == 0 && ps.dyn.unwatched, "gate notify_events");
	end();

	reset("events handlers disabled", TRUE, FALSE, -1);
	events_on = FALSE;
	run_ms(3100);
	CHECK(n_events == 0 && ps.dyn.unwatched, "gate events_is_enabled");
	end();

	reset("string ids", TRUE, FALSE, -1);
	string_ids = TRUE;
	run_ms(3100);
	CHECK(last_room_is_str && !strcmp(last_room, "1234") && !strcmp(last_id, "77"), "string ids event");
	end();

	reset("numeric ids", TRUE, FALSE, -1);
	run_ms(3100);
	CHECK(!last_room_is_str && last_room_int == 1234 && last_id_int == 77, "numeric ids event");
	end();

	printf("checks %d failures %d\n", checks, fails);
	printf(fails ? "FAIL\n" : "PASS\n");
	return fails ? 1 : 0;
}
