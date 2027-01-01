#include "shim.h"
#include <stdio.h>
#include <stdlib.h>
gint64 fake_now;
int rtx_flag;
void orig_impl_reset(janus_ice_peerconnection_medium *, int);
void new_impl_reset(janus_ice_peerconnection_medium *, int);
void orig_impl_run(janus_ice_handle *, janus_ice_peerconnection_medium *, rtcp_context *, guint16, int, gboolean, out_t *);
void new_impl_run(janus_ice_handle *, janus_ice_peerconnection_medium *, rtcp_context *, guint16, int, gboolean, out_t *);
void orig_seq_list_free(janus_seq_info **);
void new_seq_list_free(janus_seq_info **);

static uint64_t rs;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static int rr(int n) { return (int)(rnd() % (uint64_t)n); }
static gboolean kf_flag;
static gboolean is_kf(const char *p, int l) { return kf_flag; }

enum { C_INORDER, C_LOSS1, C_LOSS5, C_LOSS20, C_BURST, C_REORDER, C_DUP, C_WRAP, C_JUMP_FWD, C_JUMP_BACK, C_JUMP_BIG, C_KEYFRAME, C_RTX, C_SDPRESET, C_MIX, NCASES };
static const char *names[NCASES] = { "in-order", "loss-1%", "loss-5%", "loss-20%", "burst-loss", "reorder-swap1-10", "duplicates",
	"wrap-65535", "jump-fwd>160/>1000", "jump-back>160/>1000", "jump-random", "keyframe-resets", "rfc4588-rtx+loss", "sdp-ssrc-reset", "mix" };

static long mism;
static int in_range(guint16 seqn, guint16 start, guint16 len) {
	int n = seqn, nh = (1<<16) + n, s = start, e = s + len;
	return (s <= n && n < e) || (s <= nh && nh < e);
}
static int cmpu(gconstpointer a, gconstpointer b) { return (int)GPOINTER_TO_UINT(a) - (int)GPOINTER_TO_UINT(b); }
#define BAD(...) do { mism++; fprintf(stderr, "MISMATCH case %s seed %d pkt %ld: ", names[cs], seed, p); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); if(mism > 20) exit(1); return; } while(0)

static void check(janus_ice_peerconnection_medium *a, janus_ice_peerconnection_medium *b, out_t *oa, out_t *ob, int cs, int seed, long p, int vi) {
	if(oa->n != ob->n || memcmp(oa->nacks, ob->nacks, oa->n * sizeof(guint16)))
		BAD("nack lists differ (%d vs %d)", oa->n, ob->n);
	for(int v = 0; v < 3; v++) {
		janus_seq_info *x = a->last_seqs[v], *y = b->last_seqs[v];
		if((x == NULL) != (y == NULL)) BAD("emptiness vindex %d", v);
		int len = 0, pend = 0;
		if(x) do {
			if(x->seq != y->seq || x->state != y->state || x->ts != y->ts)
				BAD("node %u/%u state %u/%u ts %ld/%ld", x->seq, y->seq, x->state, y->state, (long)x->ts, (long)y->ts);
			if(y->state == SEQ_MISSING || y->state == SEQ_NACKED) pend++;
			len++; x = x->next; y = y->next;
		} while((x != a->last_seqs[v]) && (y != b->last_seqs[v]));
		if(x && ((x == a->last_seqs[v]) != (y == b->last_seqs[v]))) BAD("length");
		if(b->seq_len[v] != len || b->seq_pending[v] != pend)
			BAD("counters vindex %d len %d/%d pending %d/%d", v, b->seq_len[v], len, b->seq_pending[v], pend);
		GList *ka = a->rtx_nacked[v] ? g_hash_table_get_keys(a->rtx_nacked[v]) : NULL;
		GList *kb = b->rtx_nacked[v] ? g_hash_table_get_keys(b->rtx_nacked[v]) : NULL;
		ka = g_list_sort(ka, cmpu); kb = g_list_sort(kb, cmpu);
		int ok = g_list_length(ka) == g_list_length(kb);
		for(GList *i = ka, *j = kb; ok && i && j; i = i->next, j = j->next) if(i->data != j->data) ok = 0;
		g_list_free(ka); g_list_free(kb);
		if(!ok) BAD("rtx_nacked key sets differ vindex %d", v);
	}
	guint pa = a->pending_nacked_cleanup ? g_hash_table_size(a->pending_nacked_cleanup) : 0;
	guint pb = b->pending_nacked_cleanup ? g_hash_table_size(b->pending_nacked_cleanup) : 0;
	if(pa != pb) BAD("pending_nacked_cleanup entries %u/%u", pa, pb);
}

static void drop_sources(janus_ice_peerconnection_medium *m) {
	if(m->pending_nacked_cleanup) {
		GHashTableIter it; gpointer k, v;
		g_hash_table_iter_init(&it, m->pending_nacked_cleanup);
		while(g_hash_table_iter_next(&it, &k, &v)) g_source_destroy((GSource *)v);
		g_hash_table_destroy(m->pending_nacked_cleanup);
	}
	for(int i = 0; i < 3; i++) if(m->rtx_nacked[i]) g_hash_table_destroy(m->rtx_nacked[i]);
}

int main(int argc, char **argv) {
	int seeds = atoi(argv[1]); long per = atol(argv[2]);
	printf("cases=%d seeds=1..%d packets_per_case_seed=%ld\n", NCASES, seeds, per);
	printf("per seed variants: vindex = seed%%3 (audio seeds use vindex 0), audio = (seed/3)%%2, clock step mode = seed%%4 (0: 1..30ms, 1: 0ms, 2: 200..400ms, 3: mixed 0/1..30/200..400ms)\n");
	long total = 0;
	for(int cs = 0; cs < NCASES; cs++) {
		long cf = 0, cslow = 0, cnw = 0, cn = 0, rtxk = 0, resets = 0;
		for(int seed = 1; seed <= seeds; seed++) {
			rs = 0x9E3779B97F4A7C15ULL * (uint64_t)(seed * 131 + cs) + 99; for(int i = 0; i < 8; i++) rnd();
			janus_ice_peerconnection_medium A, B; memset(&A, 0, sizeof(A)); memset(&B, 0, sizeof(B));
			A.video_is_keyframe = B.video_is_keyframe = is_kf;
			janus_ice_handle h = { 1, 0, NULL };
			rtcp_context ca, cb;
			int audio = (seed / 3) % 2, vindex = audio ? 0 : seed % 3, clk = seed % 4;
			gboolean video = !audio;
			rtx_flag = (cs == C_RTX || (cs == C_MIX && seed % 2 == 0)) ? 1 : 0;
			guint16 s = (cs == C_WRAP || seed % 7 == 0) ? (guint16)(65535 - rr(300)) : (guint16)rr(65536);
			guint16 hist[64]; int hn = 0;
			fake_now = 1000000;
			int lossp = cs == C_LOSS1 ? 1 : cs == C_LOSS5 ? 5 : cs == C_LOSS20 ? 20 : cs == C_BURST ? 3 : cs == C_RTX ? 8 : cs == C_SDPRESET ? 5 : cs == C_MIX ? 1 + rr(20) : 0;
			for(long p = 0; p < per; p++) {
				int step = clk == 0 ? 1 + rr(30) : clk == 1 ? 0 : clk == 2 ? 200 + rr(200) : (rr(3) == 0 ? 0 : rr(2) ? 1 + rr(30) : 200 + rr(200));
				fake_now += step * 1000;
				guint16 q; int do_kf = 0, ev = 0;
				if(cs == C_REORDER || cs == C_MIX || cs == C_RTX) ev |= (rr(100) < 8) ? 1 : 0;
				if(cs == C_DUP || cs == C_MIX) ev |= (rr(100) < 5) ? 2 : 0;
				if(cs == C_JUMP_FWD || cs == C_JUMP_BACK || cs == C_JUMP_BIG || cs == C_MIX) ev |= (rr(1000) < (cs == C_MIX ? 4 : 15)) ? 4 : 0;
				if(cs == C_KEYFRAME || cs == C_MIX || cs == C_RTX) do_kf = rr(100) < (cs == C_KEYFRAME ? 4 : 2);
				if(cs == C_SDPRESET || cs == C_MIX) {
					if(rr(100) < 2) { orig_impl_reset(&A, vindex); new_impl_reset(&B, vindex); resets++; out_t z; z.n = 0; check(&A, &B, &z, &z, cs, seed, p, vindex); }
				}
				if((ev & 4) && hn > 0) {
					int d = rr(2) ? 1001 + rr(2000) : 161 + rr(400);
					if(cs == C_JUMP_BIG || (cs == C_MIX && rr(3) == 0)) { s = (guint16)rr(65536); q = s; }
					else if(cs == C_JUMP_BACK || (cs == C_MIX && rr(2))) { q = (guint16)(s - d); }
					else { s += d; q = s; }
				} else if((ev & 2) && hn > 0) q = hist[rr(hn)];
				else if((ev & 1) && hn > 0) q = (guint16)(s - 1 - rr(hn < 10 ? hn : 10));
				else {
					int l = 0;
					if(rr(100) < lossp) l = (cs == C_BURST) ? 1 + rr(12) : 1;
					s += 1 + l; q = s;
				}
				hist[hn < 64 ? hn++ : (p & 63)] = q;
				kf_flag = do_kf;
				ca.max_seq_nr = cb.max_seq_nr = (guint16)(q - 1);
				janus_seq_info *tl = B.last_seqs[vindex];
				int bucket;
				if((do_kf && video) || !tl) bucket = 2;
				else {
					guint16 curn = tl->prev->seq;
					if(!in_range(q, curn, LAST_SEQS_MAX_LEN) && !in_range(curn, q, 1000)) bucket = 2;
					else if(in_range(q, curn, LAST_SEQS_MAX_LEN) && q != curn && B.seq_pending[vindex] == 0) bucket = 0;
					else bucket = 1;
				}
				out_t oa, ob;
				orig_impl_run(&h, &A, &ca, q, vindex, video, &oa);
				new_impl_run(&h, &B, &cb, q, vindex, video, &ob);
				check(&A, &B, &oa, &ob, cs, seed, p, vindex);
				if(bucket == 0) cf++; else if(bucket == 1) cslow++; else cnw++;
				cn += oa.n; total++;
			}
			if(A.pending_nacked_cleanup) rtxk += g_hash_table_size(A.pending_nacked_cleanup);
			drop_sources(&A); drop_sources(&B);
			for(int v = 0; v < 3; v++) { orig_seq_list_free(&A.last_seqs[v]); new_seq_list_free(&B.last_seqs[v]); }
		}
		printf("case %-20s packets=%ld nacks_emitted=%ld fast=%ld slow=%ld no-walk(empty/reset)=%ld rtx_cleanup_entries_at_end=%ld sdp_resets=%ld\n", names[cs], (long)seeds * per, cn, cf, cslow, cnw, rtxk, resets);
		static long F, S, N; F += cf; S += cslow; N += cnw;
		if(cs == NCASES - 1) printf("TOTAL packets=%ld mismatches=%ld fast=%ld slow=%ld no-walk=%ld\n", total, mism, F, S, N);
	}
	return mism != 0;
}
