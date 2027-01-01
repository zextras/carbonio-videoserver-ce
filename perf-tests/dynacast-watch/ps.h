typedef struct janus_videoroom_publisher_stream {
	int mindex;
	char *rid[3];
	uint32_t vssrc[3];
	janus_mutex rid_mutex;
	gboolean simulcast;
	GSList *subscribers;
	janus_mutex subscribers_mutex;
	janus_videoroom_dynacast dyn;
	volatile gint dyn_idle;
	volatile gint need_pli;
	volatile gint destroyed;
	janus_recorder *rc;
	janus_rtp_simulcasting_context rec_simctx;
} janus_videoroom_publisher_stream;
typedef struct janus_plugin { int dummy; } janus_plugin;
typedef struct janus_callbacks {
	void (*notify_event)(janus_plugin *plugin, void *handle, json_t *event);
	gboolean (*events_is_enabled)(void);
} janus_callbacks;
extern janus_callbacks *gateway;
extern janus_plugin janus_videoroom_plugin;
extern gboolean notify_events, string_ids;
void janus_videoroom_reqpli(janus_videoroom_publisher_stream *ps, const char *reason);
