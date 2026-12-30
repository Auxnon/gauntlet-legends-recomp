//! Functions of the game that the recompiler can't translate, parts of libultra that the runtime
//! doesn't have, and the recompiled functions that [`crate::boot`] calls.

use std::sync::atomic::{AtomicU32, Ordering};

use recomp_abi::{Gpr, GuestMemory, RecompContext, recomp_export, reg};
use recomp_runtime::host::functions::add_function;
use recomp_runtime::host::libultra::count;

use crate::boot::func_8020010C;

/// Lets the game call this module's functions by address, where it does.
pub fn add() {
    add_function(0x8020_010C, func_8020010C);
}

/// Declares recompiled functions, for Rust to call.
macro_rules! recompiled {
    ($($name:ident)*) => {$(
        #[allow(non_snake_case, unsafe_code)]
        pub fn $name(mem: &GuestMemory, ctx: &mut RecompContext) {
            unsafe extern "C-unwind" {
                fn $name(rdram: *mut u8, ctx: *mut RecompContext);
            }
            // SAFETY: a recompiled function, given the game's memory and a thread's registers.
            unsafe { $name(mem.as_ptr(), ctx) }
        }
    )*};
}

recompiled! { MapTLB inflate_decompress game_entry_kseg0 }

/// Changes the word `$a0` points to, and returns those of the bits in `$a1` that it had.
fn change_bits(mem: &GuestMemory, ctx: &mut RecompContext, change: fn(u32, u32) -> u32) {
    let (address, mask) = (ctx.r[reg::A0], ctx.arg_u32(1));
    let old = mem.read_u32(address);
    mem.write_u32(address, change(old, mask));
    ctx.set_return_u32(old & mask);
}

// Loops that try until nothing interrupted them. Here nothing does: the game's threads take
// turns.
recomp_export! {
    /// `u32 atomic_fetch_or_masked(u32*, u32 mask)`
    fn func_game_E0080C54_80854(mem: &GuestMemory, ctx: &mut RecompContext) {
        change_bits(mem, ctx, |old, mask| old | mask);
    }

    /// `u32 atomic_fetch_clear_masked(u32*, u32 mask)`
    fn func_game_E0080C74_80874(mem: &GuestMemory, ctx: &mut RecompContext) {
        change_bits(mem, ctx, |old, mask| old & !mask);
    }
}

// Writing back the CPU's cache, one line and a range of them. There is none here.
recomp_export! {
    fn func_game_E0080CDC_808DC(_mem: &GuestMemory, _ctx: &mut RecompContext) {}

    fn func_game_E00A6420_A6020(_mem: &GuestMemory, _ctx: &mut RecompContext) {}
}

/// The CPU's counter runs at this rate, and the video at 60 pictures of 525 lines a second.
const COUNTS_PER_SECOND: u32 = 46_875_000;
const LINES: u32 = 525;

/// How many writes to the cartridge are logged.
const LOGGED_WRITES: u32 = 8;

recomp_export! {
    /// `u32 osViGetCurrentLine(void)`: the line the video would be at by the CPU's counter,
    /// which is the same on every machine in an online game.
    fn osViGetCurrentLine_recomp(_mem: &GuestMemory, ctx: &mut RecompContext) {
        let line = count() / (COUNTS_PER_SECOND / 60 / LINES) % LINES;
        ctx.r[reg::V0] = Gpr::from(line);
    }

    /// `s32 osPiWriteIo(u32 address, u32 data)`: writes to the cartridge. Nothing listens there,
    /// but the first few are logged in case one matters.
    fn osPiWriteIo_recomp(_mem: &GuestMemory, ctx: &mut RecompContext) {
        static WRITES: AtomicU32 = AtomicU32::new(0);
        if WRITES.fetch_add(1, Ordering::Relaxed) < LOGGED_WRITES {
            let (address, data) = (ctx.arg_u32(0), ctx.arg_u32(1));
            eprintln!("[gauntlet] ignoring osPiWriteIo({address:#010X}, {data:#010X})");
        }
        ctx.r[reg::V0] = 0;
    }
}

/// Ends the program: a function was called that nothing should reach.
macro_rules! unreachable_functions {
    ($($name:ident)*) => {
        recomp_export! {$(
            fn $name(_mem: &GuestMemory, _ctx: &mut RecompContext) {
                eprintln!("[gauntlet] unexpected call to {}", stringify!($name));
                std::process::abort();
            }
        )*}
    };
}

// Insides of libultra. Only code that the runtime replaces calls them: the video manager's
// thread, the thread dispatcher and the controller pak functions.
unreachable_functions! {
    __osContAddressCrc_recomp
    __osContDataCrc_recomp
    __osContRamRead_recomp
    __osContRamWrite_recomp
    __osEnqueueThread_recomp
    __osPfsSelectBank_recomp
    __osPopThread_recomp
    __osSiRawStartDma_recomp
    __osTimerInterrupt_recomp
    __osViGetCurrentContext_recomp
    __osViSwapContext_recomp
}
