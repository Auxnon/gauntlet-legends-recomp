#!/bin/bash
# Players join a game that has gone on for a while (20 minutes, played in under a minute), and
# must take the host's game rather than play every frame since the start: each has to be in
# within 10 seconds. Two join, a third player comes, the first leaves and comes back, and all
# their memory must be the host's. Takes about two minutes.
#
# tools/join-check.sh <rom> [<build directory> [<frames before the first joins>]]
set -u
rom=${1:?usage: tools/join-check.sh <rom> [<build directory> [<frames>]]}
build=${2:-target/release} before=${3:-72000}
tools=$(dirname "$0"); dir=$(mktemp -d); trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$dir"' EXIT
port=$((20000 + RANDOM % 20000)) end=$((before + 5400)) failed=0

play() { # <name> <port of its controller> <last frame> <option> [<variable>=<value>...]
    local name=$1 player=$2 stop=$3 option=$4; shift 4
    mkdir "$dir/$name"
    env XDG_DATA_HOME="$dir/$name" GAUNTLET_PORTS=4 RECOMP_INPUT_PORT=$player \
        RECOMP_INPUT_MONKEY=$player@0 RECOMP_DRAW_FROM=never RECOMP_STOP_FRAME=$stop \
        RECOMP_HASH_LOG="$dir/$name.hash" RECOMP_HASH_EVERY=60 "$@" \
        timeout 300 "$build/GauntletRecompiled" "$option" "$rom" > "$dir/$name.log" 2>&1 &
}
frame() { tail -1 "$dir/$1.hash" 2>/dev/null | cut -d' ' -f1; }
until_frame() { while [ "$(frame "$1")" -lt "$2" ] 2>/dev/null || [ ! -s "$dir/$1.hash" ]; do sleep 0.1; done; }
# Starts a player, and waits until the host says it has joined.
join() { # <name> <port> <last frame>
    local joined; joined=$(grep -c "joined at frame" "$dir/host.log")
    local since; since=$(date +%s%N)
    play "$1" "$2" "$3" "--join=127.0.0.1:$port"
    until [ "$(grep -c "joined at frame" "$dir/host.log")" -gt "$joined" ]; do
        sleep 0.05
        [ $(($(date +%s%N) - since)) -lt 60000000000 ] || { echo "$1: not in after 60 s"; exit 1; }
    done
    local ms=$((($(date +%s%N) - since) / 1000000))
    echo "$1: in after $ms ms; $(grep -h "took the host's game\|catching up" "$dir/$1.log" | tail -1)"
    [ $ms -lt 10000 ] || { echo "$1: too slow"; failed=1; }
}

play host 1 $((end + 600)) --host=$port RECOMP_UNTHROTTLED_UNTIL=$before \
    RECOMP_INPUT_SCRIPT="$(cat "$tools/online-check.txt")" RECOMP_INPUT_MONKEY=1@4600
until_frame host "$before"
join one 2 $((before + 1800))
join two 3 $end
# The first leaves, and comes back.
until_frame one $((before + 1800)); sleep 1
join again 2 $end
until_frame two $end; until_frame again $end

# The one who came back has the same port.
[ "$(grep -c "player 2 joined" "$dir/host.log")" = 2 ] && grep -q "player 3 joined" "$dir/host.log" \
    || { echo "the ports aren't right:"; grep "\[net\]" "$dir/host.log"; failed=1; }
for name in one two again; do
    grep -q "back in step" "$dir/$name.log" && { echo "$name: was out of step"; failed=1; }
    # The last time a frame was hashed counts.
    awk -v name=$name -v from="$before" '
        NR == FNR { host[$1] = $2; next }
        $1 >= from { mine[$1] = $2 }
        END {
            for (n in mine) { compared++; if (host[n] != mine[n]) different++ }
            print name ": " compared " memory hashes compared, " different + 0 " different"
            exit different > 0 || compared < 20
        }' "$dir/host.hash" "$dir/$name.hash" || failed=1
done
[ $failed = 0 ] && echo "ok: all joined at once, and in step" || { echo FAILED; exit 1; }
