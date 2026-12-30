//! Stands in for the loader in the game's boot code (`func_8020010C` in `src/boot/1050.c` of the
//! decomp).
//!
//! It copies the compressed game from the ROM by programming the cartridge interface directly,
//! which recompiled code can't. This takes the same steps, with the runtime's ROM instead, and
//! calls the recompiled functions for the rest.

use recomp_abi::{Gpr, GuestMemory, recomp_export, reg, sign_extend};
use recomp_runtime::pi::{ROM_BASE, rom_read};

use crate::functions::{MapTLB, game_entry_kseg0, inflate_decompress};

// From the decomp's build/boot.elf.
/// `sBootMetadataCopyStart`, and where it goes: `D_E01301C0`.
const METADATA: Gpr = sign_extend(0x8020_02B0);
const METADATA_COPY: Gpr = sign_extend(0xE013_01C0);
const METADATA_BYTES: u64 = 0x1E0;
/// `sBootRomFileTable`: a count, then from `ENTRIES` on an entry for each file.
const FILE_TABLE: Gpr = sign_extend(0x8020_02C4);
const ENTRIES: u64 = 0x1C;

/// `RomFileEntry`: a name, and at these offsets, where the file is and goes.
const ENTRY_BYTES: u64 = 0x30;
const ROM_OFFSET: u64 = 0x10;
const COMPRESSED_SIZE: u64 = 0x14;
const ADDRESS: u64 = 0x18;
const BSS: u64 = 0x20;
const BSS_SIZE: u64 = 0x24;

/// Where the compressed game is put.
const COMPRESSED: Gpr = sign_extend(0x8030_0000);
/// The most the cartridge interface copies at once.
const MAX_COPY: u32 = 0xF_FFF8;

/// Whether the C string at `address` is this one.
fn is_string(mem: &GuestMemory, address: Gpr, string: &str) -> bool {
    let bytes = string.bytes().chain([0]);
    bytes
        .zip(address..)
        .all(|(byte, at)| mem.read_u8(at) == byte)
}

recomp_export! {
    fn func_8020010C(mem: &GuestMemory, ctx: &mut RecompContext) {
        let argument = ctx.arg_i32(0);

        let count = u64::from(mem.read_u32(FILE_TABLE));
        let file = (0..count)
            .map(|n| FILE_TABLE + ENTRIES + n * ENTRY_BYTES)
            .find(|&file| is_string(mem, file, "game"))
            .expect("the game is in its boot code's list of files");

        let size = mem.read_u32(file + COMPRESSED_SIZE).next_multiple_of(8);
        let rom = ROM_BASE + mem.read_u32(file + ROM_OFFSET);
        rom_read(mem, COMPRESSED, rom, size.min(MAX_COPY));

        MapTLB(mem, ctx);
        ctx.r[reg::A0] = COMPRESSED;
        ctx.r[reg::A1] = sign_extend(mem.read_u32(file + ADDRESS));
        inflate_decompress(mem, ctx);

        let bss = sign_extend(mem.read_u32(file + BSS));
        for n in 0..u64::from(mem.read_u32(file + BSS_SIZE)) {
            mem.write_u8(bss + n, 0);
        }
        for n in 0..METADATA_BYTES {
            mem.write_u8(METADATA_COPY + n, mem.read_u8(METADATA + n));
        }

        ctx.r[reg::A0] = i64::from(argument) as Gpr;
        ctx.r[reg::A1] = METADATA + METADATA_BYTES;
        game_entry_kseg0(mem, ctx);
    }
}
