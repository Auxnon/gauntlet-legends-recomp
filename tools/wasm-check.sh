#!/bin/bash
# Is the game the same in WebAssembly as on this machine? Builds both without a window, plays
# each from the same script of presses (tools/online-check.txt: into the first level) and then
# random ones, and compares the game's memory after every frame. Needs node, and once
# `rustup target add wasm32-wasip1-threads`. Takes about half a minute once built.
#
# tools/wasm-check.sh <rom> [<frames> [<seed of the random presses>]]
set -eu
rom=$(realpath "${1:?usage: tools/wasm-check.sh <rom> [<frames> [<seed>]]}")
frames=${2:-8000} seed=${3:-1}
cd "$(dirname "$0")/.."
dir=$(mktemp -d); trap 'rm -rf "${dir:?}"' EXIT
target=wasm32-wasip1-threads

# Its own folder, so as not to replace the game with a window.
cargo build --release --no-default-features --target-dir target/headless
cargo build --release --no-default-features --target $target

play() { # <name> <command...>
    local name=$1; shift
    mkdir "$dir/$name"
    XDG_DATA_HOME=$dir/$name GAUNTLET_PORTS=4 RECOMP_LOCKSTEP=1 RECOMP_UNTHROTTLED=1 \
        RECOMP_DRAW_FROM=never RECOMP_INPUT_SCRIPT=$(cat tools/online-check.txt) \
        RECOMP_INPUT_MONKEY=$seed@4600 RECOMP_STOP_FRAME=$frames \
        RECOMP_HASH_LOG=$dir/$name.hash "$@" "$rom" > "$dir/$name.log" 2>&1 \
        || { echo "$name: exit status $?"; cat "$dir/$name.log"; }
}
play here target/headless/release/GauntletRecompiled &
play wasm node ../n64recomp/rust/wasm/node.mjs "$PWD/target/$target/release/GauntletRecompiled.wasm" &
wait

[ "$(wc -l < "$dir/wasm.hash")" -eq $((frames + 1)) ] || { echo "FAILED: it stopped early"; exit 1; }
cmp "$dir/here.hash" "$dir/wasm.hash" && echo "ok: the same after each of $frames frames"
