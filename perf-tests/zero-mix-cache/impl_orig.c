/* Extracted from janus_audiobridge.c lines 9853-9856 by gen.py; Janus (GPL-3.0-only, Meetecho) plus the Carbonio patches */
#include <stdint.h>
#include <string.h>
#include <opus.h>
typedef int gboolean;
typedef int gint;
typedef unsigned char guint8;
#define TRUE 1
#define FALSE 0
#define g_atomic_int_get(p) (*(p))
#define g_atomic_int_inc(p) ((*(p))++)
typedef struct { OpusEncoder *encoder; gint encoder_cfg_gen; gint encoder_epoch; gint expected_loss; gint opus_bitrate; gboolean stereo; } participant_t;
typedef struct { int length; } mixedpkt_t;
typedef struct { int length; } outpkt_t;

static gboolean shared;
void orig_set_shared(int v) { shared = v; }
int orig_served(void) { return 0; }
int orig_filled(void) { return 0; }
int orig_runcount(void) { return 0; }
void orig_cache(int i, const unsigned char **d, int *n) { *d = 0; *n = 0; }
void orig_reset_state(void) { shared = FALSE; }
int orig_run(participant_t *participant, mixedpkt_t *mixedpkt, opus_int16 *outBuffer, unsigned char *payload, outpkt_t *outpkt) {
					if(shared)
						opus_encoder_ctl(participant->encoder, OPUS_RESET_STATE);
					outpkt->length = opus_encode(participant->encoder, outBuffer,
						participant->stereo ? mixedpkt->length/2 : mixedpkt->length, payload+12, 1500-12);
	return outpkt->length;
}
