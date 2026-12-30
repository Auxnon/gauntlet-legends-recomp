#!/bin/bash
# Two copies play each other on this machine from a script of presses (tools/online-check.txt:
# through the menus and the hub into the first level) and then random ones. At frame 5000 the
# second is given wrong inputs, and has to get back in step. Takes about 40 seconds.
#
# tools/online-check.sh <rom> [<build directory> [<the second copy's build directory>]]
set -u
rom=${1:?usage: tools/online-check.sh <rom> [<build directory> [<second build directory>]]}
one=${2:-target/release}; two=${3:-$one}
tools=$(dirname "$0"); dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
port=$((20000 + RANDOM % 20000)); frames=8000

play() { # <name> <build> <port of the script to play> <options...>
    local name=$1 build=$2 player=$3; shift 3
    # Its own data folder: the C++ build stores the ROM there.
    mkdir "$dir/$name"
    XDG_DATA_HOME=$dir/$name GAUNTLET_PORTS=4 RECOMP_INPUT_PORT=$player \
        RECOMP_INPUT_SCRIPT=$(cat "$tools/online-check.txt") RECOMP_INPUT_MONKEY=1@4600 \
        RECOMP_SPEED=4 RECOMP_DRAW_FROM=never RECOMP_STOP_FRAME=$frames \
        RECOMP_HASH_LOG=$dir/$name.hash timeout 120 "$build/GauntletRecompiled" "$@" "$rom" \
        > "$dir/$name.log" 2>&1 || echo "$name: exit status $?"
    sed -n "s/^\[net\]/$name:/p" "$dir/$name.log"
}
play host "$one" 1 --host=$port &
sleep 0.5
RECOMP_DESYNC_TEST=5000 play client "$two" 2 --join 127.0.0.1:$port &
wait

# The client's log has the frames it played again twice: the last one counts.
awk -v frames=$frames '
    NR == FNR { host[$1] = $2; next }
    { client[$1] = $2 }
    END {
        for (n = 0; n < frames - 120; n++) {
            if (!(n in host) || !(n in client)) { print "frame " n " is missing"; exit 1 }
            if (host[n] != client[n]) { different++; last = n }
        }
        print different + 0 " frames different" (different ? ", the last one " last : "")
        # Wrong from frame 5001 until the game it took over; right again soon after.
        exit !(different > 0 && host[5000] == client[5000] && last < 5400)
    }' "$dir/host.hash" "$dir/client.hash" && echo "ok: they got back in step" || { echo FAILED; exit 1; }
