#include <glib.h>
#include <jansson.h>
#include <stdint.h>
#include <string.h>
#define LOG_VERB 5
extern int log_lines;
#define JANUS_LOG(level, ...) do { log_lines++; } while(0)
typedef struct janus_mutex { int held; } janus_mutex;
#define janus_mutex_lock(m) do { (m)->held++; } while(0)
#define janus_mutex_unlock(m) do { (m)->held--; } while(0)
#define janus_mutex_lock_nodebug(m) janus_mutex_lock(m)
#define janus_mutex_unlock_nodebug(m) janus_mutex_unlock(m)
extern gint64 fake_now;
#define janus_get_monotonic_time() (fake_now)
typedef struct janus_rtp_simulcasting_context { int substream, substream_target, templayer_target; } janus_rtp_simulcasting_context;
typedef struct janus_recorder { int dummy; } janus_recorder;
typedef struct janus_videoroom_session { void *handle; volatile gint destroyed, hangingup; } janus_videoroom_session;
typedef struct janus_videoroom_publisher {
	gboolean remote;
	volatile gint destroyed;
	guint64 room_id, user_id;
	char *room_id_str, *user_id_str;
} janus_videoroom_publisher;
