#include "shim.h"
#include "orig_helpers.inc"
void impl_reset(janus_ice_peerconnection_medium *medium, int vindex) {
#include "orig_sdpreset.inc"
}
void impl_run(janus_ice_handle *handle, janus_ice_peerconnection_medium *medium, rtcp_context *rtcp_ctx,
		guint16 new_seqn, int vindex, gboolean video, out_t *o) {
	const char *payload = NULL; int plen = 0;
	guint32 packet_ssrc = 1;
#include "orig_block.inc"
	o->n = 0;
	for(GSList *l = nacks; l; l = l->next)
		o->nacks[o->n++] = (guint16)GPOINTER_TO_UINT(l->data);
	g_slist_free(nacks);
	janus_mutex_unlock(&medium->mutex);
}
