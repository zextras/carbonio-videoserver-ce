/* Extracted from janus_audiobridge.c lines 9894-9952 by gen.py; Janus (GPL-3.0-only, Meetecho) plus the Carbonio patches */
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

#define ZERO_MIX_WARMUP 8
#define ZERO_MIX_AGREE 16
#define ZERO_MIX_MAX_BYTES 12
typedef struct janus_audiobridge_zero_mix_cache {
	gint epoch;			/* Encoder instance the state below refers to */
	int phase;			/* Frames encoded or served since the last encoder reset, mod 4 */
	int run;			/* All-zero mixes in a row */
	gboolean served;	/* The last mix came from the cache, the encoder did not see it */
	guint8 filled;		/* Bit mask of the phases with a cached packet */
	int agree;			/* Zero frames in a row whose packet equals the cached one of its phase */
	gint gen;			/* Encoder settings the cache was built for */
	int len[4];
	guint8 data[4][ZERO_MIX_MAX_BYTES];
} janus_audiobridge_zero_mix_cache;

static gboolean janus_audiobridge_mix_is_zero(const opus_int16 *buf, int n) {
	int i = 0;
	for(i=0; i<n; i++) {
		if(buf[i] != 0)
			return FALSE;
	}
	return TRUE;
}
static gboolean shared;
static janus_audiobridge_zero_mix_cache zcache;
void new_set_shared(int v) { shared = v; }
int new_served(void) { return zcache.served; }
int new_filled(void) { return zcache.filled; }
int new_runcount(void) { return zcache.run; }
void new_cache(int i, const unsigned char **d, int *n) { *d = zcache.data[i]; *n = zcache.len[i]; }
void new_reset_state(void) { shared = FALSE; memset(&zcache, 0, sizeof(zcache)); }
int new_run(participant_t *participant, mixedpkt_t *mixedpkt, opus_int16 *outBuffer, unsigned char *payload, outpkt_t *outpkt) {
					gint cfg_gen = g_atomic_int_get(&participant->encoder_cfg_gen);
					gint epoch = g_atomic_int_get(&participant->encoder_epoch);
					if(epoch != zcache.epoch) {
						memset(&zcache, 0, sizeof(zcache));
						zcache.epoch = epoch;
						zcache.gen = cfg_gen;
					} else if(cfg_gen != zcache.gen) {
						zcache.gen = cfg_gen;
						zcache.filled = 0;
						zcache.agree = 0;
						zcache.run = 0;
					}
					gboolean zero_mix = participant->expected_loss == 0 && participant->opus_bitrate == 0 && janus_audiobridge_mix_is_zero(outBuffer, mixedpkt->length);
					if(zero_mix && !shared && zcache.agree >= ZERO_MIX_AGREE) {
						int idx = zcache.phase & 3;
						memcpy(payload+12, zcache.data[idx], zcache.len[idx]);
						outpkt->length = zcache.len[idx];
						zcache.served = TRUE;
						zcache.phase++;
						zcache.run++;
					} else {
						if(zero_mix && !shared && !zcache.served && zcache.run == ZERO_MIX_WARMUP) {
							opus_encoder_ctl(participant->encoder, OPUS_RESET_STATE);
							zcache.phase = 0;
							zcache.filled = 0;
							zcache.agree = 0;
						}
						if(shared || zcache.served) {
							opus_encoder_ctl(participant->encoder, OPUS_RESET_STATE);
							zcache.phase = 0;
							zcache.run = 0;
							zcache.filled = 0;
							zcache.agree = 0;
						}
						zcache.served = FALSE;
						outpkt->length = opus_encode(participant->encoder, outBuffer,
							participant->stereo ? mixedpkt->length/2 : mixedpkt->length, payload+12, 1500-12);
						if(outpkt->length > 0) {
							if(!zero_mix) {
								zcache.run = 0;
								zcache.filled = 0;
								zcache.agree = 0;
							} else if(++zcache.run > ZERO_MIX_WARMUP && outpkt->length <= ZERO_MIX_MAX_BYTES) {
								int idx = zcache.phase & 3;
								if((zcache.filled & (1 << idx)) && zcache.len[idx] == outpkt->length &&
										memcmp(zcache.data[idx], payload+12, outpkt->length) == 0) {
									zcache.agree++;
								} else {
									memcpy(zcache.data[idx], payload+12, outpkt->length);
									zcache.len[idx] = outpkt->length;
									zcache.filled |= 1 << idx;
									zcache.agree = 0;
								}
							} else {
								zcache.agree = 0;
							}
							zcache.phase++;
						}
					}
	return outpkt->length;
}
