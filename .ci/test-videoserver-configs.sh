#!/bin/bash

# SPDX-FileCopyrightText: 2026 Zextras <https://www.zextras.com>
#
# SPDX-License-Identifier: AGPL-3.0-only

set -e

REPO_ROOT=$(cd "$(dirname "$0")/.." && pwd)
CONFIGS="$REPO_ROOT/videoserver/videoserver/carbonio-videoserver-configs"
SHIPPED_CFG="$REPO_ROOT/videoserver/videoserver/livekit.yaml"
TEST_DIR=$(mktemp -d)
trap 'rm -rf "$TEST_DIR"' EXIT
mkdir "$TEST_DIR/bin" "$TEST_DIR/etc" "$TEST_DIR/kv"

export LIVEKIT_CONF_DIR="$TEST_DIR/etc"
export JANUS_CFG="$TEST_DIR/janus.jcfg"
LIVEKIT_CFG="$LIVEKIT_CONF_DIR/livekit.yaml"
LIVEKIT_KEYS="$LIVEKIT_CONF_DIR/livekit-keys.yaml"
KV_API_KEY="carbonio-videoserver/livekit/api-key"
KV_API_SECRET="carbonio-videoserver/livekit/api-secret"
cp "$SHIPPED_CFG" "$LIVEKIT_CFG"

cat >"$TEST_DIR/bin/consul" <<'EOF'
#!/bin/bash
[ -n "$STUB_CONSUL_DOWN" ] && exit 1
ARGS="$*"
CMD="$1 $2"
shift 2
CAS=""
while [[ "$1" == -?* ]]; do
  case "$1" in
    -cas) CAS=1 ;;
    -modify-index=*) [[ "${1#*=}" == 0 ]] || CAS="" ;;
  esac
  shift
done
KEY=$1
FILE="$STUB_KV/$(printf '%s' "$KEY" | tr / %)"
case "$CMD" in
  "kv get")
    [ -f "$FILE" ] || exit 1
    cat "$FILE"
    echo
    ;;
  "kv put")
    printf '%s\n' "$ARGS" >>"$STUB_CONSUL_PUTS"
    if [ "$2" = "-" ]; then VALUE=$(cat); else VALUE=$2; fi
    if [ -n "$CAS" ]; then
      if [ "$KEY" = "$STUB_RACE_KEY" ] && [ ! -f "$FILE" ]; then
        printf '%s' "$STUB_RACE_VALUE" >"$FILE"
      fi
      [ -f "$FILE" ] && exit 1
    fi
    printf '%s' "$VALUE" >"$FILE"
    ;;
  *) exit 1 ;;
esac
EOF
cat >"$TEST_DIR/bin/chown" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" >>"$STUB_CHOWNS"
[ "$1" != "$STUB_CHOWN_FAIL_OWNER" ]
EOF
cat >"$TEST_DIR/bin/curl" <<'EOF'
#!/bin/sh
[ -n "$STUB_PUBLIC_IP" ] && printf '%s' "$STUB_PUBLIC_IP"
EOF
printf '#!/bin/sh\necho "10.0.0.5 172.17.0.1 "\n' >"$TEST_DIR/bin/hostname"
chmod +x "$TEST_DIR/bin/"*

export PATH="$TEST_DIR/bin:$PATH"
export STUB_KV="$TEST_DIR/kv"
export STUB_CONSUL_PUTS="$TEST_DIR/consul-puts"
export STUB_CHOWNS="$TEST_DIR/chowns"
export STUB_PUBLIC_IP='203.0.113.7'
touch "$STUB_CONSUL_PUTS"

fail() {
  echo "FAIL: $1" >&2
  exit 1
}

assert_contains() {
  grep -Fq -- "$2" "$1" || fail "$(basename "$1") does not contain: $2"
}

assert_line() {
  grep -Fxq -- "$2" "$1" || fail "$(basename "$1") has no line: $2"
}

assert_in_section() {
  awk -v section="$2:" -v line="$3" '
    /^[^[:space:]#]/ { inside = ($0 == section) }
    inside && $0 == line { found = 1 }
    END { exit !found }
  ' "$1" || fail "$(basename "$1") has no line '$3' under $2"
}

file_mode() {
  stat -c '%a' "$1" 2>/dev/null || stat -f '%Lp' "$1"
}

file_inode() {
  stat -c '%i' "$1" 2>/dev/null || stat -f '%i' "$1"
}

kv() {
  cat "$STUB_KV/$(printf '%s' "$1" | tr / %)"
}

edit() {
  sed -e "$2" "$1" >"$1.edit" && mv "$1.edit" "$1"
}

set_node_ip_line() {
  edit "$LIVEKIT_CFG" "s|^  \(# \)\{0,1\}node_ip:.*|$1|"
}

assert_only_node_ip_changed() {
  diff <(grep -v '^  node_ip:' "$SHIPPED_CFG") <(grep -v '^  node_ip:' "$LIVEKIT_CFG") >/dev/null ||
    fail "livekit.yaml changed outside rtc.node_ip"
}

# The shipped configuration keeps the API on loopback, media on the Janus port range and no STUN, TURN or ICE/TCP.
assert_line "$SHIPPED_CFG" 'port: 7880'
assert_in_section "$SHIPPED_CFG" bind_addresses '  - "127.0.0.1"'
assert_line "$SHIPPED_CFG" 'key_file: /etc/carbonio/videoserver/livekit-keys.yaml'
assert_in_section "$SHIPPED_CFG" rtc '  node_ip: ""'
assert_in_section "$SHIPPED_CFG" rtc '  use_external_ip: false'
assert_in_section "$SHIPPED_CFG" rtc '  port_range_start: 20000'
assert_in_section "$SHIPPED_CFG" rtc '  port_range_end: 40000'
assert_in_section "$SHIPPED_CFG" rtc '  tcp_port: 0'
assert_in_section "$SHIPPED_CFG" room '  auto_create: false'
assert_in_section "$SHIPPED_CFG" turn '  enabled: false'
CODECS=$(awk '/^[^[:space:]#]/ { room = ($0 == "room:") } room && /^[[:space:]]+- mime:/ { print $3 }' "$SHIPPED_CFG" | paste -sd ' ' -)
[[ "$CODECS" == "audio/opus video/VP8 video/H264" ]] || fail "room.enabled_codecs is '$CODECS', not Opus, VP8 and H264"
if grep -Eq '^(prometheus|prometheus_port|development|debug_handler|redis|webhook):|stun_servers|turn_servers|udp_port' "$SHIPPED_CFG"; then
  fail "livekit.yaml enables Prometheus, development mode, Redis, webhooks, STUN/TURN servers or a UDP mux"
fi

# First run: a key pair is created in Consul without a race and written to the key file; node_ip gets the public IP.
OUT=$("$CONFIGS" 2>&1)
API_KEY=$(kv "$KV_API_KEY")
API_SECRET=$(kv "$KV_API_SECRET")
[[ "$API_KEY" =~ ^API[0-9a-f]{12}$ ]] || fail "unexpected api key: $API_KEY"
[[ "$API_SECRET" =~ ^[0-9a-f]{64}$ ]] || fail "api secret is not 64 hex characters"
assert_line "$LIVEKIT_KEYS" "$API_KEY: \"$API_SECRET\""
[[ "$(wc -l <"$LIVEKIT_KEYS")" -eq 1 ]] || fail "key file has more than one line"
[[ "$(file_mode "$LIVEKIT_KEYS")" == 640 ]] || fail "fresh key file has mode $(file_mode "$LIVEKIT_KEYS")"
grep -q "^root:videoserver .*/livekit-keys.yaml.tmp" "$STUB_CHOWNS" || fail "key file not given to root:videoserver"
[[ "$(grep -c -- "-cas -modify-index=0 carbonio-videoserver/livekit/api-[a-z]* -$" "$STUB_CONSUL_PUTS")" -eq 2 ]] ||
  fail "key pair not created with check-and-set from stdin"
[[ "$(grep -c carbonio-videoserver/livekit/ "$STUB_CONSUL_PUTS")" -eq 2 ]] || fail "unexpected Consul writes"
if grep -Fq -- "$API_SECRET" "$STUB_CONSUL_PUTS" || grep -Fq -- "$API_SECRET" <<<"$OUT"; then
  fail "api secret leaked on a command line or in the output"
fi
assert_line "$LIVEKIT_CFG" '  node_ip: "203.0.113.7"'
assert_contains <(printf '%s' "$OUT") 'LiveKit rtc.node_ip: 203.0.113.7 (public address detected with ifconfig.me)'
assert_only_node_ip_changed
[[ "$(file_mode "$LIVEKIT_CFG")" == 644 ]] || fail "livekit.yaml has mode $(file_mode "$LIVEKIT_CFG")"
grep -q "^root:root .*/livekit.yaml.tmp" "$STUB_CHOWNS" || fail "livekit.yaml not given to root:root"

# Second run: the stored pair is reused, Consul is not written again and the key file keeps its content.
KEYS_BEFORE=$(cat "$LIVEKIT_KEYS")
PUTS=$(wc -l <"$STUB_CONSUL_PUTS")
"$CONFIGS" >/dev/null
[[ "$(wc -l <"$STUB_CONSUL_PUTS")" -eq "$PUTS" ]] || fail "second run wrote to Consul"
[[ "$(cat "$LIVEKIT_KEYS")" == "$KEYS_BEFORE" ]] || fail "second run changed the key file"
[[ "$(kv "$KV_API_SECRET")" == "$API_SECRET" ]] || fail "second run changed the stored secret"

# Another node wins the race for each key: both nodes end up with the stored values.
for RACE in "$KV_API_KEY" "$KV_API_SECRET"; do
  rm -f "$STUB_KV"/* "$LIVEKIT_KEYS"
  case "$RACE" in
    "$KV_API_KEY") WINNER='APIwinner0000' ;;
    *) WINNER='winner0000000000000000000000000000000000000000000000000000000000' ;;
  esac
  STUB_RACE_KEY=$RACE STUB_RACE_VALUE=$WINNER "$CONFIGS" >/dev/null
  [[ "$(kv "$RACE")" == "$WINNER" ]] || fail "the race winner was overwritten in $RACE"
  assert_contains "$LIVEKIT_KEYS" "$WINNER"
  assert_line "$LIVEKIT_KEYS" "$(kv "$KV_API_KEY"): \"$(kv "$KV_API_SECRET")\""
done
API_KEY=$(kv "$KV_API_KEY")
API_SECRET=$(kv "$KV_API_SECRET")

# A node IP set by the admin is never changed, comment included, and the file is not rewritten.
set_node_ip_line '  node_ip: "198.51.100.1" # office NAT'
cp "$LIVEKIT_CFG" "$TEST_DIR/admin.yaml"
INODE=$(file_inode "$LIVEKIT_CFG")
OUT=$(STUB_PUBLIC_IP='192.0.2.99' "$CONFIGS" 2>&1)
cmp -s "$LIVEKIT_CFG" "$TEST_DIR/admin.yaml" || fail "admin node_ip changed"
[[ "$(file_inode "$LIVEKIT_CFG")" == "$INODE" ]] || fail "livekit.yaml rewritten although node_ip was set"
assert_contains <(printf '%s' "$OUT") 'LiveKit rtc.node_ip: 198.51.100.1 (already set, left unchanged)'

# Every empty form is filled, and a comment on the line survives.
for EMPTY in '  node_ip:' "  node_ip: ''" '  node_ip: ""   # filled by setup'; do
  set_node_ip_line "$EMPTY"
  "$CONFIGS" >/dev/null
  case "$EMPTY" in
    *'#'*) assert_line "$LIVEKIT_CFG" '  node_ip: "203.0.113.7"   # filled by setup' ;;
    *) assert_line "$LIVEKIT_CFG" '  node_ip: "203.0.113.7"' ;;
  esac
done

# A node_ip the admin commented out is not brought back.
set_node_ip_line '  # node_ip: ""'
cp "$LIVEKIT_CFG" "$TEST_DIR/commented.yaml"
OUT=$("$CONFIGS" 2>&1)
cmp -s "$LIVEKIT_CFG" "$TEST_DIR/commented.yaml" || fail "commented node_ip was edited"
assert_contains <(printf '%s' "$OUT") 'rtc.node_ip not found'

# Upgrade from Janus: the nat_1_1_mapping the admin set becomes the node IP; placeholders do not.
printf 'nat: {\n\tnat_1_1_mapping = "198.51.100.9,10.0.0.1"\n\tkeep_private_host = true\n}\n' >"$JANUS_CFG"
set_node_ip_line '  node_ip: ""'
"$CONFIGS" >/dev/null
assert_line "$LIVEKIT_CFG" '  node_ip: "198.51.100.9"'
for JANUS_LINE in "\tnat_1_1_mapping = \"\${PUBLIC_IP_ADDRESS}\"" '\tnat_1_1_mapping = ""' '\t#nat_1_1_mapping = "198.51.100.9"'; do
  # shellcheck disable=SC2059
  printf "nat: {\n${JANUS_LINE}\n}\n" >"$JANUS_CFG"
  set_node_ip_line '  node_ip: ""'
  "$CONFIGS" >/dev/null
  assert_line "$LIVEKIT_CFG" '  node_ip: "203.0.113.7"'
done
rm "$JANUS_CFG"

# Without a usable public IP the first local address is used, so LiveKit never asks a public STUN server.
for PUBLIC in '' '<html>error</html>' '203.0.113.300'; do
  set_node_ip_line '  node_ip: ""'
  OUT=$(STUB_PUBLIC_IP=$PUBLIC "$CONFIGS" 2>&1)
  assert_line "$LIVEKIT_CFG" '  node_ip: "10.0.0.5"'
  assert_contains <(printf '%s' "$OUT") '(public address not detected, first local address)'
done
assert_only_node_ip_changed

# Rendering is atomic: the file is replaced, never edited in place, and a failed render keeps the old one.
INODE=$(file_inode "$LIVEKIT_KEYS")
"$CONFIGS" >/dev/null
[[ "$(file_inode "$LIVEKIT_KEYS")" != "$INODE" ]] || fail "key file edited in place"
KEYS_BEFORE=$(cat "$LIVEKIT_KEYS")
if STUB_CHOWN_FAIL_OWNER=root:videoserver "$CONFIGS" >/dev/null 2>&1; then
  fail "configs succeeded although the key file could not be installed"
fi
[[ "$(cat "$LIVEKIT_KEYS")" == "$KEYS_BEFORE" ]] || fail "failed render touched the key file"
set_node_ip_line '  node_ip: ""'
cp "$LIVEKIT_CFG" "$TEST_DIR/before.yaml"
if STUB_CHOWN_FAIL_OWNER=root:root "$CONFIGS" >/dev/null 2>&1; then
  fail "configs succeeded although livekit.yaml could not be installed"
fi
cmp -s "$LIVEKIT_CFG" "$TEST_DIR/before.yaml" || fail "failed render touched livekit.yaml"
if compgen -G "$LIVEKIT_CONF_DIR/*.tmp.*" >/dev/null; then
  fail "temporary files left in $LIVEKIT_CONF_DIR"
fi

# Consul unreachable: the key file in place is kept and node_ip is still filled.
OUT=$(STUB_CONSUL_DOWN=1 "$CONFIGS" 2>&1)
[[ "$(cat "$LIVEKIT_KEYS")" == "$KEYS_BEFORE" ]] || fail "key file changed while Consul was down"
assert_contains <(printf '%s' "$OUT") "keeping the existing $LIVEKIT_KEYS"
assert_line "$LIVEKIT_CFG" '  node_ip: "203.0.113.7"'

# Consul unreachable and no usable key file: fail and write nothing.
: >"$LIVEKIT_KEYS"
if STUB_CONSUL_DOWN=1 "$CONFIGS" >/dev/null 2>&1; then
  fail "configs succeeded with no Consul and an empty key file"
fi
rm "$LIVEKIT_KEYS"
if OUT=$(STUB_CONSUL_DOWN=1 "$CONFIGS" 2>&1); then
  fail "configs succeeded with no Consul and no key file"
fi
assert_contains <(printf '%s' "$OUT") 'or Consul is not reachable'
[[ ! -e "$LIVEKIT_KEYS" ]] || fail "key file written without Consul"

# A key pair Consul returns with characters the key file cannot carry is refused, the old file stays.
"$CONFIGS" >/dev/null
KEYS_BEFORE=$(cat "$LIVEKIT_KEYS")
printf '%s' 'bad"secret' >"$STUB_KV/$(printf '%s' "$KV_API_SECRET" | tr / %)"
if "$CONFIGS" >/dev/null 2>&1; then
  fail "configs accepted a secret with a double quote"
fi
[[ "$(cat "$LIVEKIT_KEYS")" == "$KEYS_BEFORE" ]] || fail "refused secret reached the key file"
printf '%s' "$API_SECRET" >"$STUB_KV/$(printf '%s' "$KV_API_SECRET" | tr / %)"

# The key file is never left readable by others, also when an older one was.
chmod 644 "$LIVEKIT_KEYS"
"$CONFIGS" >/dev/null
[[ "$(file_mode "$LIVEKIT_KEYS")" == 640 ]] || fail "re-render left the key file with mode $(file_mode "$LIVEKIT_KEYS")"

# Without livekit.yaml nothing is written.
mv "$LIVEKIT_CFG" "$TEST_DIR/cfg.away"
rm "$LIVEKIT_KEYS"
if "$CONFIGS" >/dev/null 2>&1; then
  fail "configs succeeded without livekit.yaml"
fi
[[ ! -e "$LIVEKIT_KEYS" ]] || fail "key file written without livekit.yaml"
mv "$TEST_DIR/cfg.away" "$LIVEKIT_CFG"

if compgen -G "$LIVEKIT_CONF_DIR/*.tmp.*" >/dev/null; then
  fail "temporary files left in $LIVEKIT_CONF_DIR"
fi

echo "carbonio-videoserver-configs: all tests passed"
