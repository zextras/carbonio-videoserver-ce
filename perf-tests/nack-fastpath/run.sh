#!/bin/bash
set -e
# usage (inside ubuntu:22.04 container with /w = this dir): run.sh <orig ice.c> <new ice.c> <orig sdp.c> <new sdp.c>
apt-get update -qq >/dev/null
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq gcc libglib2.0-dev pkg-config python3 >/dev/null
cd /w
python3 gen.py "$1" /w orig "$3"
python3 gen.py "$2" /w new "$4"
read -r -a CF <<<"$(pkg-config --cflags glib-2.0)"
read -r -a LF <<<"$(pkg-config --cflags --libs glib-2.0)"
gcc -O2 -Wall -Wno-unused -I. -Djanus_seq_list_free=orig_seq_list_free -Dimpl_reset=orig_impl_reset -Dimpl_run=orig_impl_run -c impl_orig.c -o impl_orig.o "${CF[@]}"
gcc -O2 -Wall -Wno-unused -I. -Djanus_seq_list_free=new_seq_list_free -Dimpl_reset=new_impl_reset -Dimpl_run=new_impl_run -c impl_new.c -o impl_new.o "${CF[@]}"
gcc -O2 -Wall -Wno-unused -I. -c main.c -o main.o "${CF[@]}"
gcc -o nackdiff main.o impl_orig.o impl_new.o "${LF[@]}"
./nackdiff "${SEEDS:-100}" "${PACKETS:-10000}"
