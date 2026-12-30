# Gauntlet Legends Recompiled (spike)

An experimental static recompilation of Gauntlet Legends (N64, US) to native PC code,
built on [N64Recomp](https://github.com/N64Recomp/N64Recomp),
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime), a
[Rust port](https://github.com/Auxnon/N64Recomp/tree/rust-port) of much of that runtime, and
[fast3d-rs](https://github.com/Auxnon/fast3d-rs/tree/recomp-mm) for the graphics. It uses the
[gauntlet-legends decomp](https://github.com/Drahsid/gauntlet-legends) for symbols and
segment layout.

**Status:** the first level can be played, by up to four players, also online. There is no
audio (its microcode isn't recompiled yet) and no controller pak, so progress can't be saved.
It currently runs only on Linux (the TLB emulation uses `memfd` + `mmap`).

No ROM data is in this repo. You need your own US ROM
(sha1 `0489dcce749c6a5102681d288ed0616a4b94e99d`).

## Building (Linux)

Dependencies (Fedora names): `clang lld llvm ninja-build cmake vulkan-loader alsa-lib-devel
systemd-devel binutils-mips64-linux-gnu`, plus [uv](https://docs.astral.sh/uv/) and
[Rust](https://rustup.rs).

### 1. Build the decomp next to this repo

```sh
git clone --recursive https://github.com/Drahsid/gauntlet-legends ../gauntlet-legends
cd ../gauntlet-legends
git apply ../gauntlet-legends-recomp/tools/patches/decomp-glz-kwargs.patch
cp /path/to/baserom.z64 files/baserom.z64
uv venv && uv pip install -r requirements.txt 'splat64[mips]==0.40.0'
uv run python ./build.py setup
uv run python ./build.py
cd -
```

splat 0.50 generates symbol files that don't link, so pin 0.40.0. On Fedora the MIPS
binutils are named `mips64-linux-gnu-*`; the decomp expects `mips-linux-gnu-*`, so symlink
each tool into `~/.local/bin`, and make `mips-linux-gnu-ld` a wrapper:

```sh
#!/bin/sh
exec /usr/bin/mips64-linux-gnu-ld -m elf32btsmip "$@"
```

The build must end with a matching `build/gauntlet.z64`.

### 2. Build the tools

```sh
git submodule update --init --recursive
uv tool install cmake
cmake -S tools/N64Recomp -B tools/N64Recomp/build -DCMAKE_BUILD_TYPE=Release
cmake --build tools/N64Recomp/build -j6
git -C tools/n64sym apply ../patches/n64sym-no-static.patch
make -C tools/n64sym
```

### 3. Generate and recompile

```sh
mkdir -p generated
tools/n64sym/bin/n64sym ../gauntlet-legends/files/game -s -t -h 0xE0000400 -o generated/n64sym.game.txt
uv run --no-project --with pyelftools python tools/elf2syms.py ../gauntlet-legends generated --libultra generated/n64sym.game.txt
tools/find_unrecompilable.sh
```

This writes `generated/` (synthetic ROM + symbols) and `RecompiledFuncs/`, both derived
from the ROM and gitignored.

### 4. Build and run

The Rust parts come from the
[n64recomp fork](https://github.com/Auxnon/N64Recomp/tree/rust-port), checked out next to this
repo as `n64recomp`:

```sh
git clone --recursive -b rust-port https://github.com/Auxnon/N64Recomp ../n64recomp
git -C lib/N64ModernRuntime apply ../../../n64recomp/rust/integration/runtime.patch
CC=clang CXX=clang++ cmake -S . -B build-fast3d -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-fast3d -j6
./build-fast3d/GauntletRecompiled ../gauntlet-legends/files/baserom.z64
```

After updating `n64recomp`, undo the old patch and apply the new one:

```sh
git -C lib/N64ModernRuntime checkout -- librecomp ultramodern
git -C lib/N64ModernRuntime apply ../../../n64recomp/rust/integration/runtime.patch
```

Controls: arrows = stick, X = A, C = B, Z = Z, Enter = Start, A/S = L/R, IJKL = C buttons.
Up to four gamepads: the first shares port 1 with the keyboard, the others are ports 2 to 4
in the order they were connected (`[input] ... on port N` is logged). Keyboard and gamepads
only count while the game's window has the focus, so with two copies on one machine the same
gamepad plays whichever is focused.

For testing several players without four pads:
- `GAUNTLET_PORTS=4` reports four controllers connected; ports without a pad answer with
  nothing pressed.
- `GAUNTLET_KEYBOARD_PORT=2` moves the keyboard to port 2 (1 to 4).
- `GAUNTLET_INPUT_SCRIPT="2:A,4.5:START@2"` presses buttons at set times (seconds), on the
  keyboard's port or the port after `@`.
- `GAUNTLET_LOG_INPUT=1` logs button changes per port.

It runs natively on Wayland, and on X11 without it; set `RECOMP_WINDOW_SYSTEM=x11` to force
XWayland.

`-DGAUNTLET_RT64=ON` also builds the [RT64](https://github.com/rt64/rt64) renderer, to compare
pictures with: `RECOMP_RENDERER=rt64` picks it. It crashes in places, can't play online, and
needs more packages: `gtk3-devel freetype-devel vulkan-headers vulkan-loader-devel
sdl2-compat-devel libX11-devel libXrandr-devel`.

## Playing online

One player hosts, and up to three join, at any time:

```sh
./build-fast3d/GauntletRecompiled --host ../gauntlet-legends/files/baserom.z64
./build-fast3d/GauntletRecompiled --join 192.168.1.20 ../gauntlet-legends/files/baserom.z64
```

- Everyone plays with their own first controller or keyboard, and presses A on the character
  screen to get a hero. Everyone needs the same ROM and the same version of both repos.
- The host's **UDP port 6464** must be reachable: that is so on a home network or a VPN such as
  Tailscale (check the host's firewall); over the internet, forward it on the host's router.
  `--host=<port>` picks another, and then it's `--join <address>:<port>`.
- The game picks an input delay that fits the connection. `--delay <frames>` sets it.
- Lines starting with `[net]` say who joined and left, and how the connection is.
- If the host quits, the others play on alone.

`tools/online-check.sh` plays two copies against each other on one machine, makes one go wrong
on purpose, and checks that they end up the same.

## Layout

- `tools/elf2syms.py`: merges the decomp's ELFs into a synthetic ROM and N64Recomp symbol
  file, with extra function discovery (jal targets, function pointers, branch targets).
- `gauntlet.us.toml`: N64Recomp config, including instruction patches and the ignored list
  that `tools/find_unrecompilable.sh` maintains.
- `src/tlb.cpp`: TLB emulation (the game runs at `0xE0xxxxxx`), via aliased mappings of RDRAM.
- `src/boot.cpp`: native replacement for the boot loader, which drives PI DMA directly.
- `src/game_funcs.c`: native versions of functions the recompiler can't translate.

## License

GPL-3.0. `src/rt64_context.cpp` (only built with `GAUNTLET_RT64`) is adapted from
[Zelda64Recomp](https://github.com/Zelda64Recomp/Zelda64Recomp), which is GPL-3.0.
