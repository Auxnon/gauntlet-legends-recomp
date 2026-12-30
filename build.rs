//! Compiles the recompiled game (`RecompiledFuncs/`), and turns `generated/segments.h` into
//! Rust constants. Both come from the player's ROM; the README says how to make them.

use std::fmt::Write;
use std::path::{Path, PathBuf};
use std::{env, fs};

const GAME: &str = "RecompiledFuncs";
const SEGMENTS: &str = "generated/segments.h";
/// The runtime's repo: `recomp.h`, and what goes with the recompiler's tables.
const RUNTIME: &str = "../n64recomp";

fn main() {
    for path in [GAME, SEGMENTS] {
        println!("cargo::rerun-if-changed={path}");
        if !Path::new(path).exists() {
            println!("cargo::error={path} is missing: see \"Generate and recompile\" in README.md");
            return;
        }
    }

    let mut sources: Vec<PathBuf> = fs::read_dir(GAME)
        .expect("read the recompiled game")
        .map(|entry| entry.expect("read the recompiled game").path())
        .filter(|path| path.extension().is_some_and(|extension| extension == "c"))
        .collect();
    sources.sort();
    let sections = format!("{RUNTIME}/rust/recomp-runtime/c/sections.c");
    println!("cargo::rerun-if-changed={sections}");
    println!("cargo::rerun-if-changed={RUNTIME}/rust/recomp-runtime/include");
    println!("cargo::rerun-if-changed={RUNTIME}/include/recomp.h");

    let mut build = cc::Build::new();
    // The recompiler's code is written for clang.
    if env::var_os("CC").is_none() {
        build.compiler("clang");
    }
    build
        .files(&sources)
        .file(&sections)
        .include(GAME)
        .include(format!("{RUNTIME}/include"))
        .include(format!("{RUNTIME}/rust/recomp-runtime/include"))
        .std("gnu17")
        .opt_level(2)
        .define("NDEBUG", None)
        .flag("-fno-strict-aliasing")
        // For the game's threads, which end by unwinding.
        .flag("-fexceptions")
        .warnings(false)
        .flag("-Wno-implicit-function-declaration")
        .compile("recompiled");

    let segments = fs::read_to_string(SEGMENTS).expect("read the segments");
    let out = PathBuf::from(env::var_os("OUT_DIR").expect("cargo sets it")).join("segments.rs");
    fs::write(out, segment_constants(&segments)).expect("write the segments");
}

/// `#define SEGMENT_GAME_ROM 0x01000000u` and the like, as Rust.
fn segment_constants(header: &str) -> String {
    let mut rust = String::new();
    for line in header.lines() {
        let words: Vec<&str> = line.split_whitespace().collect();
        if let ["#define", name, value] = words[..] {
            let value = value.trim_end_matches('u');
            writeln!(rust, "pub const {name}: u32 = {value};").expect("write to a string");
        }
    }
    rust
}
