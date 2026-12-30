// Gauntlet Legends: Recompiled - feasibility spike entry point.
//
// Usage: GauntletRecompiled <path to Gauntlet Legends (US) .z64>
//
// No launcher UI: the ROM path comes from the command line and the game starts
// immediately. Keyboard: arrows = stick, X = A, C = B, Z = Z, Enter = Start,
// A/S = L/R, IJKL = C buttons. Up to four SDL game controllers: the first shares port 1
// with the keyboard, the others are ports 2 to 4 in the order they were connected. Input
// only counts while the game's window has the focus, so several copies can share a desk.
//
// GAUNTLET_PORTS=<1-4> reports that many controllers connected even without pads (the
// extra ports answer with nothing pressed), and GAUNTLET_KEYBOARD_PORT=<1-4> moves the
// keyboard to another port, so one person can drive any player.

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#define SDL_MAIN_HANDLED
#include "SDL2/SDL.h"
#include "SDL2/SDL_syswm.h"
#undef None
#undef Status
#undef LockMask
#undef ControlMask
#undef Success
#undef Always

#include "ultramodern/ultra64.h"
#include "ultramodern/ultramodern.hpp"
#include "librecomp/game.hpp"
#include "librecomp/overlays.hpp"
#include "librecomp/rsp.hpp"

#include "rt64_context.h"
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

static SDL_Window* window = nullptr;

// Launched from an environment without WAYLAND_DISPLAY (ssh, some IDE terminals), SDL
// can't find the compositor even though one is running. Use the first wayland-N socket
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

static ultramodern::gfx_callbacks_t::gfx_data_t create_gfx() {
    find_wayland_display();
    // Prefer native Wayland and fall back to X11. SDL_VIDEODRIVER overrides this.
    SDL_SetHint(SDL_HINT_VIDEODRIVER, "wayland,x11");
    // Keep the pads' state current without the focus; get_input ignores it then. Left to SDL,
    // a stick held while the window gets the focus would read as centered until it moves.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::string msg = std::string("Failed to initialize SDL: ") + SDL_GetError();
        SDL_version linked;
        SDL_GetVersion(&linked);
        msg += "\n  SDL " + std::to_string(linked.major) + "." + std::to_string(linked.minor) + "." + std::to_string(linked.patch) + ", video drivers:";
        for (int i = 0; i < SDL_GetNumVideoDrivers(); i++) {
            msg += std::string(" ") + SDL_GetVideoDriver(i);
        }
        for (const char* var : { "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "DISPLAY", "SDL_VIDEODRIVER" }) {
            const char* value = getenv(var);
            msg += std::string("\n  ") + var + "=" + (value ? value : "(unset)");
        }
        exit_error(msg);
    }
    return {};
}

static ultramodern::renderer::WindowHandle create_window(ultramodern::gfx_callbacks_t::gfx_data_t) {
    window = SDL_CreateWindow("Gauntlet Legends: Recompiled", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        1280, 960, SDL_WINDOW_RESIZABLE | SDL_WINDOW_VULKAN);
    if (window == nullptr) {
        exit_error(std::string("Failed to create window: ") + SDL_GetError());
    }
    return ultramodern::renderer::WindowHandle{ window };
}

// Input, below: game controllers come and go through SDL events.
static void add_pad(int device_index);
static void remove_pad(SDL_JoystickID instance);

// Whether the window has the focus: set on the main thread, read from game threads.
static std::atomic<bool> window_focused{ false };

static void update_gfx(void*) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) {
            ultramodern::quit();
        } else if (event.type == SDL_CONTROLLERDEVICEADDED) {
            add_pad(event.cdevice.which);
        } else if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
            remove_pad(event.cdevice.which);
        }
    }
    window_focused = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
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

// Pads by port, opened and closed on the main thread (update_gfx) and read from game threads.
static std::mutex pads_mutex;
static SDL_GameController* pads[max_ports] = {};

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

static void add_pad(int device_index) {
    SDL_GameController* pad = SDL_GameControllerOpen(device_index);
    if (pad == nullptr) {
        return;
    }
    std::lock_guard lock{ pads_mutex };
    for (int port = 0; port < max_ports; port++) {
        if (pads[port] == pad) {
            return;
        }
    }
    for (int port = 0; port < max_ports; port++) {
        if (pads[port] == nullptr) {
            pads[port] = pad;
            fprintf(stderr, "[input] %s on port %d\n", SDL_GameControllerName(pad), port + 1);
            return;
        }
    }
    SDL_GameControllerClose(pad);
}

static void remove_pad(SDL_JoystickID instance) {
    std::lock_guard lock{ pads_mutex };
    for (int port = 0; port < max_ports; port++) {
        if (pads[port] != nullptr && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[port])) == instance) {
            fprintf(stderr, "[input] port %d disconnected\n", port + 1);
            SDL_GameControllerClose(pads[port]);
            pads[port] = nullptr;
        }
    }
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
    static const Uint64 start = SDL_GetTicks64();
    double now = (SDL_GetTicks64() - start) / 1000.0;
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
    std::lock_guard lock{ pads_mutex };
    return pads[port] != nullptr;
}

static bool get_input(int controller_num, uint16_t* buttons, float* x, float* y) {
    if (!port_connected(controller_num)) {
        return false;
    }

    uint16_t pressed = 0;
    float stick_x = 0.0f;
    float stick_y = 0.0f;
    const bool focused = window_focused;

    if (focused && controller_num == keyboard_port()) {
        const Uint8* keys = SDL_GetKeyboardState(nullptr);
        struct KeyBinding { SDL_Scancode key; uint16_t button; };
        static const KeyBinding key_bindings[] = {
            { SDL_SCANCODE_X, A_BUTTON }, { SDL_SCANCODE_C, B_BUTTON }, { SDL_SCANCODE_Z, Z_TRIG },
            { SDL_SCANCODE_RETURN, START_BUTTON }, { SDL_SCANCODE_A, L_TRIG }, { SDL_SCANCODE_S, R_TRIG },
            { SDL_SCANCODE_I, U_CBUTTONS }, { SDL_SCANCODE_K, D_CBUTTONS },
            { SDL_SCANCODE_J, L_CBUTTONS }, { SDL_SCANCODE_L, R_CBUTTONS },
        };
        for (const KeyBinding& binding : key_bindings) {
            if (keys[binding.key]) {
                pressed |= binding.button;
            }
        }
        stick_x += keys[SDL_SCANCODE_RIGHT] - keys[SDL_SCANCODE_LEFT];
        stick_y += keys[SDL_SCANCODE_UP] - keys[SDL_SCANCODE_DOWN];
    }

    if (focused) {
        std::lock_guard lock{ pads_mutex };
        SDL_GameController* pad = pads[controller_num];
        if (pad != nullptr) {
            struct PadBinding { SDL_GameControllerButton pad; uint16_t button; };
            static const PadBinding pad_bindings[] = {
                { SDL_CONTROLLER_BUTTON_A, A_BUTTON }, { SDL_CONTROLLER_BUTTON_X, B_BUTTON },
                { SDL_CONTROLLER_BUTTON_START, START_BUTTON }, { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, Z_TRIG },
                { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, R_TRIG },
                { SDL_CONTROLLER_BUTTON_DPAD_UP, U_JPAD }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, D_JPAD },
                { SDL_CONTROLLER_BUTTON_DPAD_LEFT, L_JPAD }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, R_JPAD },
            };
            for (const PadBinding& binding : pad_bindings) {
                if (SDL_GameControllerGetButton(pad, binding.pad)) {
                    pressed |= binding.button;
                }
            }
            stick_x += SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX) / 32768.0f;
            stick_y -= SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY) / 32768.0f;
        }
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

static SDL_AudioDeviceID audio_device = 0;
static uint32_t sample_rate = 44100;

static void open_audio(uint32_t frequency) {
    if (audio_device != 0) {
        SDL_CloseAudioDevice(audio_device);
    }
    SDL_AudioSpec spec{};
    spec.freq = (int)frequency;
    spec.format = AUDIO_S16SYS;
    spec.channels = 2;
    spec.samples = 0x100;
    audio_device = SDL_OpenAudioDevice(nullptr, false, &spec, nullptr, 0);
    if (audio_device != 0) {
        SDL_PauseAudioDevice(audio_device, 0);
    }
    sample_rate = frequency;
}

static void queue_samples(int16_t* audio_data, size_t sample_count) {
    if (audio_device == 0) {
        return;
    }
    // The game's buffer is word-swapped by the runtime's endianness handling.
    std::vector<int16_t> swapped(sample_count);
    for (size_t i = 0; i + 1 < sample_count; i += 2) {
        swapped[i] = audio_data[i + 1];
        swapped[i + 1] = audio_data[i];
    }
    SDL_QueueAudio(audio_device, swapped.data(), (Uint32)(swapped.size() * sizeof(int16_t)));
}

static size_t get_frames_remaining() {
    return audio_device == 0 ? 0 : SDL_GetQueuedAudioSize(audio_device) / (2 * sizeof(int16_t));
}

static void set_frequency(uint32_t frequency) {
    open_audio(frequency);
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
    fprintf(stderr, "%s\n", message);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gauntlet Legends: Recompiled", message, window);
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
#ifdef RECOMP_FAST3D
        setenv(host.empty() ? "RECOMP_NET_JOIN" : "RECOMP_NET_HOST", (host.empty() ? join : host).c_str(), 1);
        if (!delay.empty()) {
            setenv("RECOMP_NET_DELAY", delay.c_str(), 1);
        }
        // The renderer that leaves game memory alone, so every machine's stays the same.
        setenv("RECOMP_RENDERER", "fast3d", 1);
#else
        exit_error("This build has no online play. It needs the CMake options RECOMP_RUST_RUNTIME and RECOMP_RUST_FAST3D.");
#endif
    }
    return rom;
}

int main(int argc, char** argv) {
    std::string rom_path = parse_arguments(argc, argv);

    recomp::Version version{};
    recomp::Version::from_string("0.1.0", version);

    SDL_InitSubSystem(SDL_INIT_AUDIO);
    open_audio(sample_rate);

    std::filesystem::path config_path = std::filesystem::path(SDL_GetPrefPath("gauntlet-recomp", "GauntletLegendsRecompiled"));
    recomp::register_config_path(config_path);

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
        ultramodern::renderer::callbacks_t{ .create_render_context = gauntlet::create_render_context },
        ultramodern::audio_callbacks_t{
            .queue_samples = queue_samples,
            .get_frames_remaining = get_frames_remaining,
            .set_frequency = set_frequency,
        },
        ultramodern::input::callbacks_t{
            .poll_input = poll_input,
            .get_input = get_input,
            .set_rumble = set_rumble,
            .get_connected_device_info = get_connected_device_info,
        },
        ultramodern::gfx_callbacks_t{
            .create_gfx = create_gfx,
            .create_window = create_window,
            .update_gfx = update_gfx,
        },
        ultramodern::events::callbacks_t{ .vi_callback = on_vi },
        ultramodern::error_handling::callbacks_t{ .message_box = message_box },
        ultramodern::threads::callbacks_t{}
    );

    return EXIT_SUCCESS;
}
