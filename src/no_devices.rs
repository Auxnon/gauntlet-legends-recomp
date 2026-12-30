//! In place of `devices.rs` in a build without a window: nothing is connected.

use recomp_runtime::host::Controller;

pub fn has_pad(_port: usize) -> bool {
    false
}

pub fn read(_port: usize, _has_keyboard: bool) -> Controller {
    Controller::default()
}
