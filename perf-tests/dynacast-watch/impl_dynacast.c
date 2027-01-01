#include "shim.h"
#define JANUS_VIDEOROOM_DYNACAST_DEBOUNCE_US (3*G_USEC_PER_SEC)
#define JANUS_VIDEOROOM_DYNACAST_RECWAIT_US G_USEC_PER_SEC
#define JANUS_VIDEOROOM_DYNACAST_OLDCLIENT_US (2*G_USEC_PER_SEC)
#define JANUS_VIDEOROOM_DYNACAST_SETTLE_US (3*G_USEC_PER_SEC)
enum {
	JANUS_VIDEOROOM_DYNACAST_IDLE = 0,
	JANUS_VIDEOROOM_DYNACAST_DEBOUNCE,
	JANUS_VIDEOROOM_DYNACAST_RECWAIT,
	JANUS_VIDEOROOM_DYNACAST_CHECK
};
typedef struct janus_videoroom_dynacast {
	int phase;
	gboolean unwatched;
	gboolean rec_lowered;
	gint64 deadline;
	guint epoch;
} janus_videoroom_dynacast;
typedef struct janus_videoroom_dynacast_actions {
	gboolean emit_unwatched;
	gboolean emit_watched;
	gboolean rec_lower;
	gboolean rec_restore;
	gboolean send_pli;
	gboolean old_client;
	gboolean quiet;
} janus_videoroom_dynacast_actions;
static void janus_videoroom_dynacast_step(janus_videoroom_dynacast *d, int count, gint64 now,
		gboolean recording, int rec_substream, gboolean can_emit, int sc, janus_videoroom_dynacast_actions *a) {
	memset(a, 0, sizeof(*a));
	if(count > 0) {
		if(d->unwatched && d->phase != JANUS_VIDEOROOM_DYNACAST_RECWAIT)
			a->emit_watched = TRUE;
		d->phase = JANUS_VIDEOROOM_DYNACAST_IDLE;
		d->deadline = 0;
		d->unwatched = FALSE;
		if(d->rec_lowered) {
			d->rec_lowered = FALSE;
			a->rec_restore = TRUE;
		}
		a->quiet = TRUE;
		return;
	}
	if(d->phase == JANUS_VIDEOROOM_DYNACAST_IDLE) {
		if(d->unwatched) {
			a->quiet = TRUE;
			return;
		}
		d->phase = JANUS_VIDEOROOM_DYNACAST_DEBOUNCE;
		d->deadline = now + JANUS_VIDEOROOM_DYNACAST_DEBOUNCE_US;
		return;
	}
	if(d->phase == JANUS_VIDEOROOM_DYNACAST_CHECK) {
		if(now >= d->deadline) {
			d->phase = JANUS_VIDEOROOM_DYNACAST_IDLE;
			d->deadline = 0;
			a->quiet = TRUE;
		} else if(sc > 0 && now >= d->deadline - (JANUS_VIDEOROOM_DYNACAST_SETTLE_US - JANUS_VIDEOROOM_DYNACAST_OLDCLIENT_US)) {
			d->phase = JANUS_VIDEOROOM_DYNACAST_IDLE;
			d->deadline = 0;
			d->rec_lowered = FALSE;
			a->rec_restore = TRUE;
			a->old_client = TRUE;
			a->quiet = TRUE;
		}
		return;
	}
	if(d->phase == JANUS_VIDEOROOM_DYNACAST_DEBOUNCE) {
		if(now < d->deadline)
			return;
		if(recording && can_emit) {
			d->rec_lowered = TRUE;
			a->rec_lower = TRUE;
			if(rec_substream != 0) {
				a->send_pli = TRUE;
				d->phase = JANUS_VIDEOROOM_DYNACAST_RECWAIT;
				d->deadline = now + JANUS_VIDEOROOM_DYNACAST_RECWAIT_US;
				d->unwatched = TRUE;
				return;
			}
		}
	} else if(recording && rec_substream != 0 && now < d->deadline) {
		return;
	}
	d->phase = JANUS_VIDEOROOM_DYNACAST_IDLE;
	d->deadline = 0;
	d->unwatched = TRUE;
	a->emit_unwatched = TRUE;
	if(d->rec_lowered) {
		d->phase = JANUS_VIDEOROOM_DYNACAST_CHECK;
		d->deadline = now + JANUS_VIDEOROOM_DYNACAST_SETTLE_US;
	} else {
		a->quiet = TRUE;
	}
}
static void janus_videoroom_dynacast_reset(janus_videoroom_dynacast *d) {
	guint epoch = d->epoch + 1;
	memset(d, 0, sizeof(*d));
	d->epoch = epoch;
}
#include "ps.h"
static void janus_videoroom_dynacast_tick(janus_videoroom_session *session,
		janus_videoroom_publisher *participant, janus_videoroom_publisher_stream *ps, int sc) {
	gint64 now = janus_get_monotonic_time();
	gboolean recording = (ps->rc != NULL);
	int rec_substream = recording ? ps->rec_simctx.substream : -1;
	gboolean can_emit = notify_events && gateway->events_is_enabled();
	janus_videoroom_dynacast_actions a;
	janus_mutex_lock_nodebug(&ps->subscribers_mutex);
	janus_mutex_lock(&ps->rid_mutex);
	gboolean eligible = !participant->remote && session->handle != NULL &&
		(ps->rid[1] != NULL || ps->vssrc[1] != 0);
	janus_mutex_unlock(&ps->rid_mutex);
	if(!eligible) {
		g_atomic_int_set(&ps->dyn_idle, 1);
		janus_mutex_unlock_nodebug(&ps->subscribers_mutex);
		return;
	}
	int phase = ps->dyn.phase;
	guint epoch = ps->dyn.epoch;
	int count = g_slist_length(ps->subscribers);
	janus_videoroom_dynacast_step(&ps->dyn, count, now, recording, rec_substream, can_emit, sc, &a);
	int new_phase = ps->dyn.phase;
	if(a.quiet)
		g_atomic_int_set(&ps->dyn_idle, 1);
	janus_mutex_unlock_nodebug(&ps->subscribers_mutex);
	if(phase == JANUS_VIDEOROOM_DYNACAST_IDLE && new_phase == JANUS_VIDEOROOM_DYNACAST_DEBOUNCE) {
		JANUS_LOG(LOG_VERB, "[%s] Dynacast: no viewers for stream #%d of publisher %s, debounce started\n",
			participant->room_id_str, ps->mindex, participant->user_id_str);
	} else if((phase == JANUS_VIDEOROOM_DYNACAST_DEBOUNCE || phase == JANUS_VIDEOROOM_DYNACAST_RECWAIT) &&
			new_phase == JANUS_VIDEOROOM_DYNACAST_IDLE && !a.emit_unwatched) {
		JANUS_LOG(LOG_VERB, "[%s] Dynacast: stream #%d of publisher %s has viewers again, debounce cancelled\n",
			participant->room_id_str, ps->mindex, participant->user_id_str);
	}
	if(a.old_client) {
		JANUS_LOG(LOG_VERB, "[%s] Dynacast: stream #%d of publisher %s still sends substream %d after unwatched, recorder target restored\n",
			participant->room_id_str, ps->mindex, participant->user_id_str, sc);
	}
	if(a.rec_restore) {
		ps->rec_simctx.substream_target = 2;
		ps->rec_simctx.templayer_target = 2;
	}
	if(a.rec_lower)
		ps->rec_simctx.substream_target = 0;
	if(a.send_pli || (new_phase == JANUS_VIDEOROOM_DYNACAST_RECWAIT && g_atomic_int_get(&ps->need_pli)))
		janus_videoroom_reqpli(ps, "Dynacast unwatched");
	if(a.emit_unwatched || a.emit_watched) {
		if(g_atomic_int_get(&session->destroyed) || g_atomic_int_get(&session->hangingup) ||
				g_atomic_int_get(&participant->destroyed) || g_atomic_int_get(&ps->destroyed))
			return;
		janus_mutex_lock_nodebug(&ps->subscribers_mutex);
		gboolean current = (ps->dyn.epoch == epoch);
		janus_mutex_unlock_nodebug(&ps->subscribers_mutex);
		if(!current)
			return;
		const char *name = a.emit_unwatched ? "unwatched" : "watched";
		JANUS_LOG(LOG_VERB, "[%s] Dynacast: stream #%d of publisher %s is now %s\n",
			participant->room_id_str, ps->mindex, participant->user_id_str, name);
		if(can_emit) {
			json_t *info = json_object();
			json_object_set_new(info, "event", json_string(name));
			json_object_set_new(info, "room", string_ids ? json_string(participant->room_id_str) : json_integer(participant->room_id));
			json_object_set_new(info, "id", string_ids ? json_string(participant->user_id_str) : json_integer(participant->user_id));
			gateway->notify_event(&janus_videoroom_plugin, session->handle, info);
		}
	}
}
