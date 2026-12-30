// Gauntlet Legends: Recompiled - feasibility spike entry point.
//
// Usage: GauntletRecompiled <path to Gauntlet Legends (US) .z64>
//
// No launcher UI: the ROM path comes from the command line and the game starts
// immediately. Keyboard: arrows = stick, X = A, C = B, Z = Z, Enter = Start,
// A/S = L/R, IJKL = C buttons. Up to four gamepads: the first shares port 1 with the
// keyboard, the others are ports 2 to 4 in the order they were connected. Input only counts
// while the game's window has the focus, so several copies can share a desk.
//
// GAUNTLET_PORTS=<1-4> reports that many controllers connected even without pads (the
// extra ports answer with nothing pressed), and GAUNTLET_KEYBOARD_PORT=<1-4> moves the
// keyboard to another port, so one person can drive any player.

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "ultramodern/ultra64.h"
#include "ultramodern/ultramodern.hpp"
#include "librecomp/game.hpp"
#include "librecomp/overlays.hpp"
#include "librecomp/rsp.hpp"

#include "fast3d_render_context.hpp"
#include "recomp_shell.h"
#ifdef GAUNTLET_RT64
#include "rt64_context.h"
#endif
#include "../generated/segments.h"
#include "../RecompiledFuncs/recomp_overlays.inl"

namespace gauntlet {
    void init_tlb(uint8_t* rdram);
}

extern "C" void recomp_entrypoint(uint8_t* rdram, recomp_context* ctx);
extern "C" void func_8020010C(uint8_t* rdram, recomp_context* ctx);
gpr get_entrypoint_address();

static const std::u8string game_id = u8"gauntlet.n64.us";

[[noreturn]] static void exit_error(const std::string& message) {
    fprintf(stderr, "%s\n", message.c_str());
    std::exit(EXIT_FAILURE);
}

// ---- Graphics -----------------------------------------------------------------

static const char* const window_title = "Gauntlet Legends: Recompiled";

// fast3d, or RT64 if this build has it and RECOMP_RENDERER=rt64 is set.
static bool rt64_requested() {
#ifdef GAUNTLET_RT64
    const char* renderer = getenv("RECOMP_RENDERER");
    return renderer != nullptr && std::string(renderer) == "rt64";
#else
    return false;
#endif
}

static std::unique_ptr<ultramodern::renderer::RendererContext> create_render_context(
    [[maybe_unused]] uint8_t* rdram, ultramodern::renderer::WindowHandle window, [[maybe_unused]] bool developer_mode) {
#ifdef GAUNTLET_RT64
    if (rt64_requested()) {
        return std::make_unique<gauntlet::RT64Context>(rdram, window, developer_mode);
    }
#endif
    return recomp_render::create_fast3d_context(window);
}

// Launched from an environment without WAYLAND_DISPLAY (ssh, some IDE terminals), the
// compositor can't be found even though one is running. Use the first wayland-N socket
// in XDG_RUNTIME_DIR in that case.
static void find_wayland_display() {
    const char* runtime_dir = getenv("XDG_RUNTIME_DIR");
    if (getenv("WAYLAND_DISPLAY") != nullptr || runtime_dir == nullptr) {
        return;
    }
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(runtime_dir, ec)) {
        std::string name = entry.path().filename().string();
        if (name.rfind("wayland-", 0) == 0 && name.find('.') == std::string::npos && entry.is_socket(ec)) {
            fprintf(stderr, "[gauntlet] WAYLAND_DISPLAY unset, using %s\n", name.c_str());
            setenv("WAYLAND_DISPLAY", name.c_str(), 0);
            return;
        }
    }
}

static ultramodern::renderer::WindowHandle create_window(ultramodern::gfx_callbacks_t::gfx_data_t) {
    find_wayland_display();
    // RT64 only takes X11 windows.
    RecompShellWindow* window = recomp_shell_open(window_title, "GauntletRecompiled", 1280, 960,
        rt64_requested() ? RECOMP_SHELL_X11 : RECOMP_SHELL_ANY);
    if (window == nullptr) {
        std::string msg = "Failed to open a window.";
        for (const char* var : { "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "DISPLAY", "RECOMP_WINDOW_SYSTEM" }) {
            const char* value = getenv(var);
            msg += std::string("\n  ") + var + "=" + (value ? value : "(unset)");
        }
        exit_error(msg);
    }
    return window;
}

static void update_gfx(void*) {
    if (!recomp_shell_poll()) {
        ultramodern::quit();
    }
}

// Start the game only after the VI thread has run with its placeholder video mode.
// Starting earlier leaves the VI thread with no mode until the game sets one.
static void on_vi() {
    static int vi_count = 0;
    if (++vi_count == 2) {
        recomp::start_game(game_id);
    }
}

// ---- Input ----------------------------------------------------------------------

// N64 controller button bits (libultra's os_cont.h).
enum : uint16_t {
    A_BUTTON = 0x8000, B_BUTTON = 0x4000, Z_TRIG = 0x2000, START_BUTTON = 0x1000,
    U_JPAD = 0x0800, D_JPAD = 0x0400, L_JPAD = 0x0200, R_JPAD = 0x0100,
    L_TRIG = 0x0020, R_TRIG = 0x0010,
    U_CBUTTONS = 0x0008, D_CBUTTONS = 0x0004, L_CBUTTONS = 0x0002, R_CBUTTONS = 0x0001,
};

constexpr int max_ports = 4;

static int env_port(const char* name, int fallback) {
    const char* value = getenv(name);
    if (value == nullptr) {
        return fallback;
    }
    int port = atoi(value);
    return (port >= 1 && port <= max_ports) ? port - 1 : fallback;
}

// The zero-based port the keyboard drives, and how many ports report a controller anyway.
static int keyboard_port() {
    static const int port = env_port("GAUNTLET_KEYBOARD_PORT", 0);
    return port;
}

static int forced_ports() {
    static const int count = env_port("GAUNTLET_PORTS", 0) + 1;
    return count;
}

static void poll_input() {}

// GAUNTLET_INPUT_SCRIPT="10:A,12.5:START@2" holds each button for 0.2 s at the given
// number of seconds after the first input poll, on the keyboard's port or the port after
// '@', for reproducing bugs unattended.
static uint16_t scripted_buttons(int port) {
    struct Press { double time; uint16_t button; int port; };
    static const std::vector<Press> presses = [] {
        std::vector<Press> result;
        const char* script = getenv("GAUNTLET_INPUT_SCRIPT");
        if (script == nullptr) {
            return result;
        }
        static const std::pair<const char*, uint16_t> names[] = {
            { "A", A_BUTTON }, { "B", B_BUTTON }, { "Z", Z_TRIG }, { "START", START_BUTTON },
            { "L", L_TRIG }, { "R", R_TRIG }, { "UP", U_JPAD }, { "DOWN", D_JPAD },
            { "LEFT", L_JPAD }, { "RIGHT", R_JPAD },
        };
        std::string text = script;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t comma = text.find(',', pos);
            std::string item = text.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            size_t colon = item.find(':');
            if (colon != std::string::npos) {
                std::string button = item.substr(colon + 1);
                int press_port = keyboard_port();
                size_t at = button.find('@');
                if (at != std::string::npos) {
                    press_port = std::clamp(atoi(button.c_str() + at + 1), 1, max_ports) - 1;
                    button = button.substr(0, at);
                }
                for (const auto& [name, bit] : names) {
                    if (button == name) {
                        result.push_back({ std::stod(item.substr(0, colon)), bit, press_port });
                    }
                }
            }
            pos = comma == std::string::npos ? text.size() : comma + 1;
        }
        return result;
    }();
    if (presses.empty()) {
        return 0;
    }
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    double now = std::chrono::duration<double>(clock::now() - start).count();
    uint16_t pressed = 0;
    for (const Press& press : presses) {
        if (press.port == port && now >= press.time && now < press.time + 0.2) {
            pressed |= press.button;
        }
    }
    return pressed;
}

static bool port_connected(int port) {
    if (port < 0 || port >= max_ports) {
        return false;
    }
    if (port == keyboard_port() || port < forced_ports()) {
        return true;
    }
    return recomp_shell_pad(port, nullptr);
}

static bool get_input(int controller_num, uint16_t* buttons, float* x, float* y) {
    if (!port_connected(controller_num)) {
        return false;
    }

    uint16_t pressed = 0;
    float stick_x = 0.0f;
    float stick_y = 0.0f;
    const bool focused = recomp_shell_focused();

    if (focused && controller_num == keyboard_port()) {
        struct KeyBinding { uint8_t key; uint16_t button; };
        static const KeyBinding key_bindings[] = {
            { RECOMP_SHELL_KEY_X, A_BUTTON }, { RECOMP_SHELL_KEY_C, B_BUTTON }, { RECOMP_SHELL_KEY_Z, Z_TRIG },
            { RECOMP_SHELL_KEY_ENTER, START_BUTTON }, { RECOMP_SHELL_KEY_A, L_TRIG }, { RECOMP_SHELL_KEY_S, R_TRIG },
            { RECOMP_SHELL_KEY_I, U_CBUTTONS }, { RECOMP_SHELL_KEY_K, D_CBUTTONS },
            { RECOMP_SHELL_KEY_J, L_CBUTTONS }, { RECOMP_SHELL_KEY_L, R_CBUTTONS },
        };
        for (const KeyBinding& binding : key_bindings) {
            if (recomp_shell_key(binding.key)) {
                pressed |= binding.button;
            }
        }
        stick_x += recomp_shell_key(RECOMP_SHELL_KEY_RIGHT) - recomp_shell_key(RECOMP_SHELL_KEY_LEFT);
        stick_y += recomp_shell_key(RECOMP_SHELL_KEY_UP) - recomp_shell_key(RECOMP_SHELL_KEY_DOWN);
    }

    RecompShellPad pad;
    if (focused && recomp_shell_pad(controller_num, &pad)) {
        struct PadBinding { uint32_t pad; uint16_t button; };
        static const PadBinding pad_bindings[] = {
            { RECOMP_SHELL_PAD_SOUTH, A_BUTTON }, { RECOMP_SHELL_PAD_WEST, B_BUTTON },
            { RECOMP_SHELL_PAD_START, START_BUTTON }, { RECOMP_SHELL_PAD_L1, Z_TRIG },
            { RECOMP_SHELL_PAD_R1, R_TRIG },
            { RECOMP_SHELL_PAD_UP, U_JPAD }, { RECOMP_SHELL_PAD_DOWN, D_JPAD },
            { RECOMP_SHELL_PAD_LEFT, L_JPAD }, { RECOMP_SHELL_PAD_RIGHT, R_JPAD },
        };
        for (const PadBinding& binding : pad_bindings) {
            if (pad.buttons & binding.pad) {
                pressed |= binding.button;
            }
        }
        stick_x += pad.left_x;
        stick_y += pad.left_y;
    }

    pressed |= scripted_buttons(controller_num);

    static const bool log_input = getenv("GAUNTLET_LOG_INPUT") != nullptr;
    static uint16_t last_pressed[max_ports] = {};
    if (log_input && pressed != last_pressed[controller_num]) {
        fprintf(stderr, "[input] port %d buttons 0x%04X\n", controller_num + 1, pressed);
        last_pressed[controller_num] = pressed;
    }

    *buttons = pressed;
    *x = std::clamp(stick_x, -1.0f, 1.0f);
    *y = std::clamp(stick_y, -1.0f, 1.0f);
    return true;
}

static void set_rumble(int, bool) {}

static ultramodern::input::connected_device_info_t get_connected_device_info(int controller_num) {
    if (port_connected(controller_num)) {
        return { ultramodern::input::Device::Controller, ultramodern::input::Pak::None };
    }
    return { ultramodern::input::Device::None, ultramodern::input::Pak::None };
}

// ---- Audio ----------------------------------------------------------------------

static void queue_samples(int16_t* audio_data, size_t sample_count) {
    // The game's buffer is word-swapped by the runtime's endianness handling.
    std::vector<int16_t> swapped(sample_count);
    for (size_t i = 0; i + 1 < sample_count; i += 2) {
        swapped[i] = audio_data[i + 1];
        swapped[i + 1] = audio_data[i];
    }
    recomp_shell_audio_queue(swapped.data(), swapped.size());
}

// ---- RSP --------------------------------------------------------------------------

// The audio microcode isn't recompiled yet, so audio tasks complete without output.
static RspExitReason skip_audio_task(uint8_t*, uint32_t) {
    return RspExitReason::Broke;
}

static RspUcodeFunc* get_rsp_microcode(const OSTask* task) {
    if (task->t.type == M_AUDTASK) {
        return skip_audio_task;
    }
    fprintf(stderr, "Unknown RSP task type: %" PRIu32 "\n", task->t.type);
    return nullptr;
}

// ---- Game -----------------------------------------------------------------------

// Runs after librecomp has loaded boot and before any game code runs.
static void on_init(uint8_t* rdram, recomp_context*) {
    gauntlet::init_tlb(rdram);

    // Native replacements that recompiled code reaches through indirect jumps.
    recomp::overlays::add_loaded_function((int32_t)0x8020010C, func_8020010C);

    // The game code and level overlays are decompressed by the game itself, never
    // DMA'd straight from ROM, so register their recompiled functions up front. Their
    // virtual address ranges don't overlap, so they can all be resident at once.
    load_overlays(SEGMENT_GAME_ENTRY_KSEG0_ROM, (int32_t)SEGMENT_GAME_ENTRY_KSEG0_VRAM, SEGMENT_GAME_ENTRY_KSEG0_SIZE);
    load_overlays(SEGMENT_GAME_ROM, (int32_t)SEGMENT_GAME_VRAM, SEGMENT_GAME_SIZE);
    load_overlays(SEGMENT_TRANSITIONS_ROM, (int32_t)SEGMENT_TRANSITIONS_VRAM, SEGMENT_TRANSITIONS_SIZE);
    load_overlays(SEGMENT_TOWER_ROM, (int32_t)SEGMENT_TOWER_VRAM, SEGMENT_TOWER_SIZE);
    load_overlays(SEGMENT_BOSS_ROM, (int32_t)SEGMENT_BOSS_VRAM, SEGMENT_BOSS_SIZE);
}

static void register_overlays() {
    recomp::overlays::overlay_section_table_data_t sections{
        .code_sections = section_table,
        .num_code_sections = ARRLEN(section_table),
        .total_num_sections = num_sections,
    };
    recomp::overlays::overlays_by_index_t overlays{
        .table = overlay_sections_by_index,
        .len = ARRLEN(overlay_sections_by_index),
    };
    recomp::overlays::register_overlays(sections, overlays);
}

static void message_box(const char* message) {
    recomp_shell_error(window_title, message);
}

// Where the ROM is stored and saves go. Created if it isn't there.
static std::filesystem::path data_folder() {
    const char* data_home = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    std::filesystem::path folder;
    if (data_home != nullptr && data_home[0] == '/') {
        folder = data_home;
    }
    else if (home != nullptr) {
        folder = std::filesystem::path(home) / ".local/share";
    }
    else {
        exit_error("Neither XDG_DATA_HOME nor HOME is set.");
    }
    folder /= "gauntlet-recomp/GauntletLegendsRecompiled";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        exit_error("Can't create " + folder.string() + ": " + ec.message());
    }
    return folder;
}

static const char* const usage =
    "Usage: GauntletRecompiled [options] <path to Gauntlet Legends (US) .z64>\n"
    "\n"
    "Online play, for up to four players with the same ROM and the same version of this program:\n"
    "  --host[=<port>]     host a game on this UDP port (6464 if not given)\n"
    "  --join <address>    join the game at this address (or <address>:<port>), at any time\n"
    "  --delay <frames>    fixed input delay, instead of one that fits the connection\n"
    "\n"
    "Each player uses their own first controller or the keyboard.";

// Reads the command line, and returns the ROM's path. The runtime's lockstep mode takes its
// settings from environment variables, so that is where the options go.
static std::string parse_arguments(int argc, char** argv) {
    std::string rom;
    std::string host;
    std::string join;
    std::string delay;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        std::string value;
        size_t equals = arg.find('=');
        bool has_value = arg.starts_with("--") && equals != std::string::npos;
        if (has_value) {
            value = arg.substr(equals + 1);
            arg.resize(equals);
        }
        auto need_value = [&] {
            if (!has_value && i + 1 < argc) {
                value = argv[++i];
            }
            if (value.empty()) {
                exit_error(arg + " needs a value.\n\n" + usage);
            }
            return value;
        };
        if (arg == "--help" || arg == "-h") {
            puts(usage);
            exit(EXIT_SUCCESS);
        }
        else if (arg == "--host") {
            host = has_value ? need_value() : "6464";
        }
        else if (arg == "--join") {
            join = need_value();
        }
        else if (arg == "--delay") {
            delay = need_value();
        }
        else if (arg.starts_with("-")) {
            exit_error("Unknown option " + arg + ".\n\n" + usage);
        }
        else if (!rom.empty()) {
            exit_error("More than one ROM given: " + rom + " and " + arg + ".\n\n" + usage);
        }
        else {
            rom = arg;
        }
    }
    if (rom.empty()) {
        exit_error(usage);
    }

    auto is_number = [](const std::string& text, int least, int most) {
        return text.size() <= 5 && text.find_first_not_of("0123456789") == std::string::npos
            && std::stoi(text) >= least && std::stoi(text) <= most;
    };
    if (!host.empty() && !join.empty()) {
        exit_error("Choose one of --host and --join.");
    }
    if (!host.empty() && !is_number(host, 2, 65535)) {
        exit_error("--host: no such port: " + host);
    }
    if (!delay.empty() && !is_number(delay, 0, 30)) {
        exit_error("--delay takes a number of frames from 0 to 30.");
    }
    if (!host.empty() || !join.empty()) {
        setenv(host.empty() ? "RECOMP_NET_JOIN" : "RECOMP_NET_HOST", (host.empty() ? join : host).c_str(), 1);
        if (!delay.empty()) {
            setenv("RECOMP_NET_DELAY", delay.c_str(), 1);
        }
        // The renderer that leaves game memory alone, so every machine's stays the same.
        setenv("RECOMP_RENDERER", "fast3d", 1);
    }
    return rom;
}

int main(int argc, char** argv) {
    std::string rom_path = parse_arguments(argc, argv);

    recomp::Version version{};
    recomp::Version::from_string("0.1.0", version);

    recomp_shell_audio_open();
    recomp::register_config_path(data_folder());

    recomp::register_game({
        .rom_hash = 0x88845DB2CBC34EE7ULL,
        .internal_name = "GAUNTLET LEGENDS",
        .game_id = game_id,
        .mod_game_id = "",
        .save_type = recomp::SaveType::AllowAll,
        .is_enabled = true,
        .entrypoint_address = get_entrypoint_address(),
        .entrypoint = recomp_entrypoint,
        .on_init_callback = on_init,
    });
    register_overlays();

    std::u8string selected_game = game_id;
    recomp::RomValidationError rom_error = recomp::select_rom(rom_path, selected_game);
    if (rom_error != recomp::RomValidationError::Good) {
        exit_error("ROM rejected (error " + std::to_string((int)rom_error) + "). Expected Gauntlet Legends (US), sha1 0489dcce749c6a5102681d288ed0616a4b94e99d.");
    }

    recomp::start(
        version,
        {},
        recomp::rsp::callbacks_t{ .get_rsp_microcode = get_rsp_microcode },
        ultramodern::renderer::callbacks_t{ .create_render_context = create_render_context },
        ultramodern::audio_callbacks_t{
            .queue_samples = queue_samples,
            .get_frames_remaining = recomp_shell_audio_queued_frames,
            .set_frequency = recomp_shell_audio_set_rate,
        },
        ultramodern::input::callbacks_t{
            .poll_input = poll_input,
            .get_input = get_input,
            .set_rumble = set_rumble,
            .get_connected_device_info = get_connected_device_info,
        },
        ultramodern::gfx_callbacks_t{
            .create_window = create_window,
            .update_gfx = update_gfx,
        },
        ultramodern::events::callbacks_t{ .vi_callback = on_vi },
        ultramodern::error_handling::callbacks_t{ .message_box = message_box },
        ultramodern::threads::callbacks_t{}
    );

    return EXIT_SUCCESS;
}
