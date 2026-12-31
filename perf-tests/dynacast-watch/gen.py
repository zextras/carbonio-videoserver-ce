import sys
import re
src, out = sys.argv[1:3]
L = open(src).read().split('\n')
bad = []
for i, l in enumerate(L):
    m = re.match(r'\s*(\w+)->subscribers = (g_slist_\w+\(|NULL)', l)
    if not m:
        continue
    v = m.group(1)
    ok = False
    for j in range(i + 1, min(i + 60, len(L))):
        if ('g_atomic_int_set(&%s->dyn_idle, 0);' % v) in L[j] or ('janus_videoroom_dynacast_reset(&%s->dyn)' % v) in L[j]:
            ok = True
            break
        if 'subscribers_mutex' in L[j] and 'unlock' in L[j]:
            break
    if not ok:
        bad.append('%d: %s' % (i + 1, l.strip()))
if bad:
    raise SystemExit('write to a publisher stream subscribers list without dyn_idle reset:\n' + '\n'.join(bad))
def find(sub, start=0):
    for i in range(start, len(L)):
        if L[i].startswith(sub):
            return i
    raise SystemExit("marker not found: " + sub)
def func_end(i):
    j = i
    while L[j] != '}':
        j += 1
    return j + 1
b0 = find('#define JANUS_VIDEOROOM_DYNACAST_DEBOUNCE_US')
s0 = find('typedef struct janus_videoroom_dynacast_actions')
b1 = func_end(find('static void janus_videoroom_dynacast_reset(', s0))
t0 = find('static void janus_videoroom_dynacast_tick(')
t1 = func_end(t0)
guard = 'if(video && ps->simulcast && !g_atomic_int_get(&ps->dyn_idle))'
g = find('\t\t' + guard)
assert 'janus_videoroom_dynacast_tick(session, participant, ps, sc);' in L[g + 1]
assert 'janus_mutex_unlock_nodebug(&ps->subscribers_mutex);' in L[g - 2]
open(out + '/impl_dynacast.c', 'w').write(
    '#include "shim.h"\n' + '\n'.join(L[b0:b1]) + '\n#include "ps.h"\n' + '\n'.join(L[t0:t1]) + '\n')
