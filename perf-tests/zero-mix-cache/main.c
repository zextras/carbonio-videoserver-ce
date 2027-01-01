#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <opus.h>

typedef struct { OpusEncoder *encoder; int encoder_cfg_gen; int encoder_epoch; int expected_loss; int opus_bitrate; int stereo; } participant_t;
typedef struct { int length; } mixedpkt_t;
typedef struct { int length; } outpkt_t;

int orig_run(participant_t *, mixedpkt_t *, opus_int16 *, unsigned char *, outpkt_t *);
void orig_set_shared(int);
void orig_reset_state(void);
int new_run(participant_t *, mixedpkt_t *, opus_int16 *, unsigned char *, outpkt_t *);
void new_set_shared(int);
void new_reset_state(void);
int new_served(void);
int new_runcount(void);

static uint64_t rng_state;
static uint32_t rnd(void) { rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL; return (uint32_t)(rng_state >> 33); }
static int rr(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

typedef struct { int rate, fec, loss, complexity, bitrate, stereo; } cfg_t;

static OpusEncoder *mk(const cfg_t *c) {
	int err = 0;
	OpusEncoder *e = opus_encoder_create(c->rate, c->stereo ? 2 : 1, OPUS_APPLICATION_VOIP, &err);
	if(!e) { fprintf(stderr, "encoder create failed\n"); exit(2); }
	int bw = c->rate == 8000 ? OPUS_BANDWIDTH_NARROWBAND : c->rate == 16000 ? OPUS_BANDWIDTH_WIDEBAND :
		c->rate == 24000 ? OPUS_BANDWIDTH_SUPERWIDEBAND : OPUS_BANDWIDTH_FULLBAND;
	opus_encoder_ctl(e, OPUS_SET_MAX_BANDWIDTH(bw));
	opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(c->fec));
	opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(c->loss));
	opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(c->complexity));
	if(c->bitrate > 0)
		opus_encoder_ctl(e, OPUS_SET_BITRATE(c->bitrate));
	return e;
}

static opus_int16 *resample(const opus_int16 *in, int n, int rate, int *nout) {
	int m = (int)((long)n * rate / 16000);
	opus_int16 *o = malloc((size_t)m * 2);
	for(int i = 0; i < m; i++) {
		double x = (double)i * 16000.0 / rate;
		int i0 = (int)x;
		double fr = x - i0;
		int i1 = i0 + 1 < n ? i0 + 1 : i0;
		o[i] = (opus_int16)(in[i0] * (1.0 - fr) + in[i1] * fr);
	}
	*nout = m;
	return o;
}

int main(int argc, char **argv) {
	if(argc < 4) { fprintf(stderr, "usage: %s speech.raw seeds frames_per_seed [first_seed]\n", argv[0]); return 2; }
	FILE *f = fopen(argv[1], "rb");
	if(!f) { perror("speech"); return 2; }
	fseek(f, 0, SEEK_END);
	int ns16 = (int)(ftell(f) / 2);
	fseek(f, 0, SEEK_SET);
	opus_int16 *sp16 = malloc((size_t)ns16 * 2);
	if(fread(sp16, 2, (size_t)ns16, f) != (size_t)ns16) return 2;
	fclose(f);
	int rates[4] = { 8000, 16000, 24000, 48000 };
	opus_int16 *spr[4];
	int nsr[4];
	for(int i = 0; i < 4; i++) spr[i] = resample(sp16, ns16, rates[i], &nsr[i]);
	int seeds = atoi(argv[2]), base_frames = atoi(argv[3]), first_seed = argc > 4 ? atoi(argv[4]) : 1;
	long total = 0, served = 0, onsets = 0, mism = 0, shared_frames = 0, zero_frames = 0, cases_bad = 0, cfgchanges = 0, recreates = 0, longcases = 0, longserved = 0;
	long served_rate[4] = { 0 }, cases_rate[4] = { 0 };
	int stereo_cases = 0;
	printf("opus: %s\n", opus_get_version_string());
	for(int seed = first_seed; seed < first_seed + seeds; seed++) {
		rng_state = (uint64_t)seed * 7919u + 17;
		int islong = seed % 25 == 0;
		cfg_t c;
		int ri = islong ? 1 : (rr(0, 2) ? 1 : rr(0, 3));
		c.rate = rates[ri];
		c.fec = islong ? 0 : rr(0, 1);
		c.loss = c.fec ? (rr(0, 2) ? 0 : 10) : 0;
		c.complexity = islong ? 4 : (rr(0, 3) == 0 ? 10 : 4);
		c.bitrate = islong ? 0 : (rr(0, 3) == 0 ? 20000 : 0);
		c.stereo = islong ? 0 : rr(0, 7) == 0;
		stereo_cases += c.stereo;
		cases_rate[ri]++;
		int frame = c.rate / 50, ch = c.stereo ? 2 : 1;
		int frames = islong ? 40000 : base_frames;
		longcases += islong;
		opus_int16 *sp = spr[ri];
		int ns = nsr[ri];
		opus_int16 *pcm = calloc((size_t)frames * frame * ch, 2);
		unsigned char *isz = calloc((size_t)frames, 1);
		unsigned char *ish = calloc((size_t)frames, 1);
		int t = 0, firstzero = 1;
		while(t < frames) {
			int sl = rr(1, 60), zl;
			int pick = rr(0, 9);
			zl = pick < 3 ? rr(1, 14) : pick < 6 ? rr(8, 24) : pick < 9 ? rr(20, 200) : rr(200, 600);
			if(islong && firstzero) { zl = rr(30000, 33000); firstzero = 0; }
			int off = rr(0, ns / frame - sl - 1) * frame;
			for(int k = 0; k < sl && t < frames; k++, t++)
				for(int j = 0; j < frame; j++)
					for(int cc = 0; cc < ch; cc++)
						pcm[((size_t)t * frame + j) * ch + cc] = sp[off + k * frame + j];
			for(int k = 0; k < zl && t < frames; k++, t++)
				isz[t] = 1;
		}
		for(int k = 0; k < frames; k++)
			if(rr(0, 199) == 0) { int l = rr(1, 6); for(int q = 0; q < l && k + q < frames; q++) ish[k + q] = 1; k += l; }
		participant_t pa = { mk(&c), 0, 0, c.loss, c.bitrate, c.stereo }, pb = { mk(&c), 0, 0, c.loss, c.bitrate, c.stereo };
		new_reset_state();
		orig_reset_state();
		int bad = 0, prev_served = 0, pend_shared = 0;
		long seed_served = 0;
		for(int k = 0; k < frames; k++) {
			opus_int16 *fr = pcm + (size_t)k * frame * ch;
			total++;
			if(isz[k]) zero_frames++;
			if(ish[k]) {
				shared_frames++;
				pend_shared = 1;
				new_set_shared(1);
				orig_set_shared(1);
				continue;
			}
			int ev = rr(0, 5999), changed_now = ev < 3;
			if(ev < 2) {
				int kind = rr(0, 2);
				if(kind == 0) c.complexity = rr(1, 10);
				else if(kind == 1) c.bitrate = rr(0, 1) ? 0 : rr(8000, 40000);
				else { c.fec = rr(0, 1); c.loss = c.fec ? 10 : 0; }
				for(int w = 0; w < 2; w++) {
					OpusEncoder *e = w ? pb.encoder : pa.encoder;
					if(kind == 0) opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(c.complexity));
					else if(kind == 1) opus_encoder_ctl(e, OPUS_SET_BITRATE(c.bitrate ? c.bitrate : OPUS_AUTO));
					else { opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(c.fec)); opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(c.loss)); }
				}
				pa.expected_loss = pb.expected_loss = c.loss;
				pa.opus_bitrate = pb.opus_bitrate = c.bitrate;
				pa.encoder_cfg_gen++;
				pb.encoder_cfg_gen++;
				cfgchanges++;
			} else if(ev == 2) {
				opus_encoder_destroy(pa.encoder);
				opus_encoder_destroy(pb.encoder);
				pa.encoder = mk(&c);
				pb.encoder = mk(&c);
				pa.encoder_epoch++;
				pb.encoder_epoch++;
				recreates++;
			}
			mixedpkt_t ma = { frame * ch }, mb = { frame * ch };
			outpkt_t oa = { 0 }, ob = { 0 };
			unsigned char pla[4000], plb[4000];
			memset(pla, 0, sizeof(pla));
			memset(plb, 0, sizeof(plb));
			int r0 = new_runcount();
			new_run(&pa, &ma, fr, pla + 12, &oa);
			int sv = new_served();
			if(sv) { served++; seed_served++; }
			int onset = prev_served && !sv;
			if(onset) { orig_set_shared(1); onsets++; }
			if(!changed_now && !pend_shared && isz[k] && r0 == 8 && !sv && !prev_served) orig_set_shared(1);
			pend_shared = 0;
			prev_served = sv;
			orig_run(&pb, &mb, fr, plb + 12, &ob);
			new_set_shared(0);
			orig_set_shared(0);
			if(oa.length != ob.length || memcmp(pla + 12, plb + 12, (size_t)(oa.length > 0 ? oa.length : 0)) != 0) {
				mism++;
				if(!bad) printf("seed %d first mismatch frame %d rate %d zero=%d sv=%d len %d vs %d\n", seed, k, c.rate, isz[k], sv, oa.length, ob.length);
				bad++;
			}
		}
		served_rate[ri] += seed_served;
		if(islong) longserved += seed_served;
		if(bad) cases_bad++;
		opus_encoder_destroy(pa.encoder);
		opus_encoder_destroy(pb.encoder);
		free(pcm); free(isz); free(ish);
	}
	printf("cases %d (stereo %d, long-run %ld), frames %ld, zero frames %ld, shared frames %ld, setting changes %ld, encoder destroy/create %ld\n", seeds, stereo_cases, longcases, total, zero_frames, shared_frames, cfgchanges, recreates);
	for(int i = 0; i < 4; i++)
		printf("rate %d: cases %ld, frames served from the cache %ld\n", rates[i], cases_rate[i], served_rate[i]);
	printf("long runs (30000+ zero frames, 16 kHz, default bitrate): %ld cases, %ld frames served\n", longcases, longserved);
	printf("onsets with reset %ld\n", onsets);
	printf("L1 vs today+reset-at-onset: packets differing %ld, cases with a difference %ld\n", mism, cases_bad);
	int ok = mism == 0 && served > 0;
	printf("%s\n", ok ? "RESULT: PASS" : "RESULT: FAIL");
	return ok ? 0 : 1;
}
