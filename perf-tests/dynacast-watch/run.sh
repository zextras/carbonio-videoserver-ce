#!/bin/bash
set -e
# usage (inside ubuntu:22.04 container with /w = this dir): run.sh <patched janus_videoroom.c>
apt-get update -qq >/dev/null
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq gcc libglib2.0-dev libjansson-dev pkg-config python3 >/dev/null
cd /w
python3 gen.py "$1" /w
read -r -a CF <<<"$(pkg-config --cflags glib-2.0 jansson)"
read -r -a LF <<<"$(pkg-config --libs glib-2.0 jansson)"
gcc -O2 -Wall -Wextra -Wno-unused-parameter -I. main.c -o dynacast-test "${CF[@]}" "${LF[@]}"
./dynacast-test
