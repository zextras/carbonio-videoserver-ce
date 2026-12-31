#include <glib.h>
#include <stdint.h>
#include <string.h>
#include <arpa/inet.h>
#define JANUS_LOG(...) do { } while(0)
#define SCNu64 "lu"
#define SCNu16 "hu"
#define SCNu32 "u"
#define LAST_SEQS_MAX_LEN 160
#define JANUS_ICE_HANDLE_WEBRTC_RFC4588_RTX 1
extern int rtx_flag;
#define janus_flags_is_set(f, b) (rtx_flag)
#define janus_mutex_lock(m) do { } while(0)
#define janus_mutex_unlock(m) do { } while(0)
typedef struct janus_seq_info {
	gint64 ts;
	guint16 seq;
	guint16 state;
	struct janus_seq_info *next;
	struct janus_seq_info *prev;
} janus_seq_info;
enum { SEQ_MISSING, SEQ_NACKED, SEQ_GIVEUP, SEQ_RECVED };
typedef struct rtcp_ctx_s { guint16 max_seq_nr; } rtcp_context;
typedef struct medium_s {
	int mutex;
	janus_seq_info *last_seqs[3];
	gint seq_pending[3], seq_len[3];
	GHashTable *rtx_nacked[3];
	GHashTable *pending_nacked_cleanup;
	gboolean (*video_is_keyframe)(const char *payload, int plen);
	guint16 mindex;
} janus_ice_peerconnection_medium;
typedef struct handle_s { guint64 handle_id; int webrtc_flags; void *mainctx; } janus_ice_handle;
typedef struct janus_ice_nacked_packet {
	janus_ice_peerconnection_medium *medium;
	guint16 seq_number;
	int vindex;
	guint source_id;
} janus_ice_nacked_packet;
extern gint64 fake_now;
#define janus_get_monotonic_time() (fake_now)
static gboolean janus_ice_nacked_packet_cleanup(gpointer p) { return G_SOURCE_REMOVE; }
typedef struct out_s { int n; guint16 nacks[1024]; } out_t;
void impl_reset(janus_ice_peerconnection_medium *medium, int vindex);
void impl_run(janus_ice_handle *handle, janus_ice_peerconnection_medium *medium, rtcp_context *rtcp_ctx,
	guint16 new_seqn, int vindex, gboolean video, out_t *o);
