import sys
src, out, prefix, sdp = sys.argv[1:5]
L = open(src).read().split('\n')
def find(sub, start=0):
    for i in range(start, len(L)):
        if sub in L[i]:
            return i
    raise SystemExit("marker not found: " + sub)
h0 = find('#define SEQ_MISSING_WAIT')
h1 = find('/* Internal method for relaying RTCP messages, optionally filtering')
b0 = find('/* If this is video, check if this is a keyframe')
b1 = find('guint nacks_count = g_slist_length(nacks);', b0)
open(out + '/' + prefix + '_helpers.inc', 'w').write('\n'.join(L[h0:h1]) + '\n')
open(out + '/' + prefix + '_block.inc', 'w').write('\n'.join(L[b0:b1]) + '\n')

S = open(sdp).read().split('\n')
r0 = next(i for i, l in enumerate(S) if 'if(medium->last_seqs[vindex])' in l)
r1 = next(i for i in range(r0, len(S)) if 'janus_mutex_unlock(&medium->mutex);' in S[i])
open(out + '/' + prefix + '_sdpreset.inc', 'w').write('\n'.join(S[r0:r1]) + '\n')
