#!/usr/bin/env python3
import re
import sys

START = "if(participant->encoder && !mixedpkt->encoded) {"
END = "} else if(participant->encoder) {"

SHIM = """#include <stdint.h>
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
"""


def block(text):
    lines = text.split("\n")
    s = next(i for i, l in enumerate(lines) if l.strip() == START)
    e = next(i for i in range(s + 1, len(lines)) if lines[i].strip() == END)
    return "\n".join(lines[s + 1:e]), s, e


def types(text):
    lines = text.split("\n")
    s = next((i for i, l in enumerate(lines) if l.startswith("#define janus_audiobridge_participant_encoder_ctl")), None)
    if s is None:
        return ""
    e = next(i for i in range(s, len(lines)) if lines[i].startswith("static gboolean janus_audiobridge_mix_is_zero"))
    while lines[e] != "}":
        e += 1
    return "\n".join(lines[s:e + 1])


def main():
    src, out, tag = sys.argv[1], sys.argv[2], sys.argv[3]
    text = open(src).read()
    body, s, e = block(text)
    t = types(text)
    state = "static janus_audiobridge_zero_mix_cache zcache;\n" if t else ""
    served = "int %s_served(void) { return zcache.served; }\nint %s_filled(void) { return zcache.filled; }\nint %s_runcount(void) { return zcache.run; }\nvoid %s_cache(int i, const unsigned char **d, int *n) { *d = zcache.data[i]; *n = zcache.len[i]; }\n" % (tag, tag, tag, tag) if t else "int %s_served(void) { return 0; }\nint %s_filled(void) { return 0; }\nint %s_runcount(void) { return 0; }\nvoid %s_cache(int i, const unsigned char **d, int *n) { *d = 0; *n = 0; }\n" % (tag, tag, tag, tag)
    t2 = re.sub(r"^#define janus_audiobridge_participant_encoder_ctl.*\n.*\n", "", t, flags=re.M)
    with open("%s/impl_%s.c" % (out, tag), "w") as f:
        f.write("/* Extracted from %s lines %d-%d by gen.py; Janus (GPL-3.0-only, Meetecho) plus the Carbonio patches */\n" % (src.split("/")[-1], s + 2, e))
        f.write(SHIM)
        f.write(t2 + "\n")
        f.write("static gboolean shared;\n" + state)
        f.write("void %s_set_shared(int v) { shared = v; }\n" % tag)
        f.write(served)
        f.write("void %s_reset_state(void) { shared = FALSE;%s }\n" % (tag, " memset(&zcache, 0, sizeof(zcache));" if t else ""))
        f.write("int %s_run(participant_t *participant, mixedpkt_t *mixedpkt, opus_int16 *outBuffer, unsigned char *payload, outpkt_t *outpkt) {\n" % tag)
        f.write(body + "\n")
        f.write("\treturn outpkt->length;\n}\n")



def check(path):
    lines = open(path).read().split("\n")
    bad = []
    create = next(i for i, l in enumerate(lines) if "participant->encoder = opus_encoder_create" in l)
    start = max(i for i in range(create) if lines[i].strip() == "if(participant->encoder == NULL) {")
    indent = lines[start][:len(lines[start]) - len(lines[start].lstrip())]
    cwin_end = next(i for i in range(create, len(lines)) if lines[i] == indent + "}")
    if not any("janus_mutex_lock(&participant->encoding_mutex)" in x for x in lines[start:create]):
        bad.append((create + 1, "encoder created without encoding_mutex", lines[create].strip()))
    free_fn = next(i for i, l in enumerate(lines) if l.startswith("static void janus_audiobridge_participant_free"))
    for i, l in enumerate(lines):
        if "opus_encoder_ctl(participant->encoder," in l and "OPUS_RESET_STATE" not in l:
            if not start <= i <= cwin_end:
                bad.append((i + 1, "raw opus_encoder_ctl outside the creation window", l.strip()))
        if "janus_audiobridge_participant_encoder_ctl(participant," in l and not l.startswith("#define"):
            last = next((x for x in reversed(lines[:i]) if "&participant->encoding_mutex" in x), "")
            if "janus_mutex_lock" not in last:
                bad.append((i + 1, "bumped ctl without encoding_mutex", l.strip()))
        if "participant->encoder = " in l or "opus_encoder_destroy(participant->encoder)" in l:
            if free_fn <= i <= free_fn + 8:
                continue
            nxt = lines[i:i + 14]
            if any("g_free(participant);" in x for x in nxt) or "participant->encoder = NULL;" in l and "participant->decoder = NULL;" in lines[i + 1]:
                continue
            win = lines[i:i + 45]
            k = next((j for j, x in enumerate(win) if "encoder_epoch" in x), None)
            if k is None or not any("janus_mutex_unlock(&participant->encoding_mutex)" in x for x in win[k:]):
                bad.append((i + 1, "encoder created or destroyed without an epoch bump under encoding_mutex", l.strip()))
    for b in bad:
        print("CHECK FAIL line %d: %s: %s" % b)
    print("static check: %s" % ("FAIL (%d)" % len(bad) if bad else "PASS"))
    return 1 if bad else 0


if len(sys.argv) == 3 and sys.argv[1] == "--check":
    sys.exit(check(sys.argv[2]))
main()
