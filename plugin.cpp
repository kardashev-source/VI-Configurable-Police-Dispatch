#include <windows.h>
#include <vise.hpp>
#include <vise_natives.hpp>
#include <vise_game.hpp>

#include <array>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <sstream>
#include <cctype>
#include <span>
#include <type_traits>

namespace {

constexpr std::uint64_t RVA_SPAWN_NEW_RESOURCES = 0x006CD920;
constexpr std::size_t SERVICE_DISPATCH_TYPE_OFF = 0x08;
constexpr std::uint32_t POLICE_DISPATCH_MASK = 0x3FD6; // excludes fire=3 and ambulance=5

constexpr std::uint32_t DEFAULT_RESPONSE_DELAY_SECONDS = 30;
constexpr std::uint32_t MIN_RESPONSE_DELAY_SECONDS = 1;
constexpr std::uint32_t MAX_RESPONSE_DELAY_SECONDS = 500;
constexpr std::uint32_t DEFAULT_HEAT_RESET_SECONDS = 0;
constexpr std::uint32_t MAX_HEAT_RESET_SECONDS = 500;

constexpr std::array<std::uint8_t, 16> EXPECT_SPAWN_RES = {
    0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x55,0x53,0x48,0x83,0xEC,0x58
};

using SpawnResourcesFn = void(void*, void*, void*);

vise::Host g_host(nullptr);
vise_handle_t g_hud{};
vise_handle_t g_key{};
vise_handle_t g_hook{};
vise_handle_t g_tick{};
bool g_hook_live{};
SpawnResourcesFn* g_orig_spawn_resources{};

std::atomic<bool> g_enabled{true};
std::atomic<bool> g_menu_open{false};
std::atomic<std::uint32_t> g_response_delay_seconds{DEFAULT_RESPONSE_DELAY_SECONDS};
std::atomic<std::uint32_t> g_heat_reset_seconds{DEFAULT_HEAT_RESET_SECONDS};
std::atomic<bool> g_edit_heat_reset{false};
std::atomic<std::uint32_t> g_menu_key{VK_F7};
// One initial-response timer per wanted period. Once released, vanilla dispatch runs
// unrestricted until the player's wanted level returns to zero.
std::atomic<std::uint64_t> g_cooldown_started{0};
std::atomic<bool> g_wanted_active{false};
std::atomic<bool> g_cooldown_released{false};
std::atomic<std::uint64_t> g_heat_reset_started{0};
std::atomic<bool> g_heat_reset_done{false};
// A heat period ends only after our own clear command succeeds. Temporary
// zero wanted-level readings do not re-arm the initial-response delay.
std::atomic<bool> g_clear_heat_requested{false};
std::atomic<bool> g_heat_period_closed{false};
std::atomic<std::uint32_t> g_blocked{0};
std::atomic<std::uint32_t> g_spawn_hook_hits{0};

void module_path_anchor() {}

std::filesystem::path config_path() {
    HMODULE module{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&module_path_anchor), &module)) return {};
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return {};
    path.resize(length);
    return std::filesystem::path(path).replace_extension(L".ini");
}

std::string key_name(std::uint32_t vk) {
    if (vk >= VK_F1 && vk <= VK_F12) return "F" + std::to_string(vk - VK_F1 + 1);
    switch (vk) {
        case VK_INSERT: return "INSERT";
        case VK_HOME: return "HOME";
        case VK_END: return "END";
        case VK_DELETE: return "DELETE";
        case VK_PAUSE: return "PAUSE";
        case VK_SCROLL: return "SCROLLLOCK";
        case VK_F7: return "F7";
        default:
            if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
            return "F7";
    }
}

std::uint32_t parse_key(std::string value) {
    for (auto& c : value) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (value.size() >= 2 && value[0] == 'F') {
        try {
            const int n = std::stoi(value.substr(1));
            if (n >= 1 && n <= 12) return VK_F1 + static_cast<std::uint32_t>(n - 1);
        } catch (...) {}
    }
    if (value == "INSERT") return VK_INSERT;
    if (value == "HOME") return VK_HOME;
    if (value == "END") return VK_END;
    if (value == "DELETE" || value == "DEL") return VK_DELETE;
    if (value == "PAUSE") return VK_PAUSE;
    if (value == "SCROLLLOCK") return VK_SCROLL;
    if (value.size() == 1 && value[0] >= 'A' && value[0] <= 'Z') return static_cast<std::uint32_t>(value[0]);
    return VK_F7;
}

void load_config() {
    const auto path = config_path();
    if (path.empty()) return;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == ';' || line[first] == '#') continue;
        line.erase(0, first);
        const auto split = line.find_first_of("= \t");
        if (split == std::string::npos) continue;
        const auto name = line.substr(0, split);
        const auto value_start = line.find_first_not_of("= \t", split);
        if (value_start == std::string::npos) continue;
        const auto value = line.substr(value_start);
        if (name == "response_delay_seconds") {
            try {
                const auto parsed = static_cast<std::uint32_t>(std::stoul(value));
                g_response_delay_seconds.store(std::clamp(parsed, MIN_RESPONSE_DELAY_SECONDS, MAX_RESPONSE_DELAY_SECONDS), std::memory_order_release);
            } catch (...) {}
        } else if (name == "heat_reset_seconds") {
            try {
                const auto parsed = static_cast<std::uint32_t>(std::stoul(value));
                g_heat_reset_seconds.store(std::min(parsed, MAX_HEAT_RESET_SECONDS), std::memory_order_release);
            } catch (...) {}
        } else if (name == "menu_key") {
            g_menu_key.store(parse_key(value), std::memory_order_release);
        }
    }
}

void save_config() {
    const auto path = config_path();
    if (path.empty()) return;
    const auto temp = path.wstring() + L".tmp";
    {
        std::ofstream out(temp, std::ios::trunc);
        if (!out) return;
        out << "; Police Response Time settings\n"
            << "response_delay_seconds=" << g_response_delay_seconds.load(std::memory_order_acquire) << "\n"
            << "heat_reset_seconds=" << g_heat_reset_seconds.load(std::memory_order_acquire) << "\n"
            << "menu_key=" << key_name(g_menu_key.load(std::memory_order_acquire)) << "\n";
    }
    MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

bool is_police_dispatch_type(std::int32_t type) noexcept {
    return type >= 0 && type <= 13 && ((POLICE_DISPATCH_MASK >> type) & 1u) != 0;
}

template <typename T>
T read_at(const void* base, std::size_t offset) noexcept {
    T value{};
    if (base) std::memcpy(&value, static_cast<const std::uint8_t*>(base) + offset, sizeof(T));
    return value;
}

// Delay all police dispatches only during the initial-response window. Once
// that window expires, vanilla dispatch runs unrestricted for this wanted period.
bool should_delay_initial_response() noexcept {
    if (!g_enabled.load(std::memory_order_relaxed) ||
        !g_wanted_active.load(std::memory_order_acquire) ||
        g_cooldown_released.load(std::memory_order_acquire))
        return false;

    auto started = g_cooldown_started.load(std::memory_order_acquire);
    if (started == 0) {
        const auto now = GetTickCount64();
        std::uint64_t empty = 0;
        if (g_cooldown_started.compare_exchange_strong(empty, now,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            g_blocked.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        started = empty;
    }

    const auto delay_ms = static_cast<std::uint64_t>(
        g_response_delay_seconds.load(std::memory_order_acquire)) * 1000u;
    if (GetTickCount64() - started < delay_ms) {
        g_blocked.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    // Permanently release dispatch for the remainder of this wanted period.
    g_cooldown_released.store(true, std::memory_order_release);
    return false;
}

void VISE_CALL on_tick(void*, double) {
    // Distinguish a failed native call from a genuine zero wanted level, so a
    // transient player lookup failure cannot reset the response timer.
    vise::game::NativeInvoker inv(g_host);
    vise::game::Player player(inv, 0);
    const auto ped = player.ped_handle();
    if (!ped.valid()) return;

    const auto wanted = inv.try_call<std::int32_t>(
        vise::natives::PLAYER::GET_PLAYER_WANTED_LEVEL, ped);
    if (!wanted.has_value()) return;

    // Once our own clear command has succeeded, wait for GTA to report zero
    // before allowing the next wanted run to initialise a fresh heat period.
    if (g_heat_period_closed.load(std::memory_order_acquire)) {
        if (*wanted == 0) {
            g_heat_period_closed.store(false, std::memory_order_release);
            g_wanted_active.store(false, std::memory_order_release);
            g_cooldown_started.store(0, std::memory_order_release);
            g_cooldown_released.store(false, std::memory_order_release);
            g_heat_reset_started.store(0, std::memory_order_release);
            g_heat_reset_done.store(false, std::memory_order_release);
        }
        return;
    }

    // Manual Clear Heat is processed on the game tick, not the keyboard
    // callback, so the native is invoked from the normal script context.
    if (g_clear_heat_requested.exchange(false, std::memory_order_acq_rel)) {
        if (player.clear_wanted_level()) {
            g_heat_reset_done.store(true, std::memory_order_release);
            g_heat_period_closed.store(true, std::memory_order_release);
            return;
        }
    }

    if (*wanted > 0 && !g_wanted_active.load(std::memory_order_acquire)) {
        const auto now = GetTickCount64();
        g_cooldown_started.store(now, std::memory_order_release);
        g_cooldown_released.store(false, std::memory_order_release);
        g_heat_reset_started.store(now, std::memory_order_release);
        g_heat_reset_done.store(false, std::memory_order_release);
        g_wanted_active.store(true, std::memory_order_release);
    }

    // Independent trainer-style heat timer. It continues even if GTA briefly
    // reports zero wanted level during the same active heat period.
    const auto heat_seconds = g_heat_reset_seconds.load(std::memory_order_acquire);
    if (g_wanted_active.load(std::memory_order_acquire) && heat_seconds > 0 &&
        !g_heat_reset_done.load(std::memory_order_acquire)) {
        const auto started = g_heat_reset_started.load(std::memory_order_acquire);
        if (started != 0 && GetTickCount64() - started >=
                static_cast<std::uint64_t>(heat_seconds) * 1000u) {
            if (player.clear_wanted_level()) {
                g_heat_reset_done.store(true, std::memory_order_release);
                g_heat_period_closed.store(true, std::memory_order_release);
            }
        }
    }
    // Deliberately do nothing when wanted level reads zero during an active
    // heat period. GTA can briefly report zero during a continuing pursuit;
    // only the configured auto-clear or manual Clear Heat ends the period.
}

void detour_spawn_resources(void* service, void* incident, void* orders) {
    g_spawn_hook_hits.fetch_add(1, std::memory_order_relaxed);
    if (service) {
        const auto type = read_at<std::int32_t>(service, SERVICE_DISPATCH_TYPE_OFF);
        if (is_police_dispatch_type(type) && should_delay_initial_response()) return;
    }
    if (g_orig_spawn_resources) (*g_orig_spawn_resources)(service, incident, orders);
}

void VISE_CALL on_key(void*, std::uint32_t vk, std::int32_t down, std::uint32_t) {
    if (!down) return;
    if (vk == g_menu_key.load(std::memory_order_acquire)) {
        g_menu_open.store(!g_menu_open.load(std::memory_order_relaxed), std::memory_order_release);
        return;
    }
    if (!g_menu_open.load(std::memory_order_acquire)) return;

    if (vk == 'C') {
        g_clear_heat_requested.store(true, std::memory_order_release);
        return;
    }

    if (vk == VK_TAB) {
        g_edit_heat_reset.store(!g_edit_heat_reset.load(std::memory_order_relaxed), std::memory_order_release);
        return;
    }

    const bool edit_heat = g_edit_heat_reset.load(std::memory_order_acquire);
    auto value = edit_heat ? g_heat_reset_seconds.load(std::memory_order_relaxed)
                           : g_response_delay_seconds.load(std::memory_order_relaxed);
    const std::uint32_t minimum = edit_heat ? 0u : 1u;
    if (vk == VK_LEFT || vk == VK_DOWN) value = value > minimum ? value - 1 : minimum;
    else if (vk == VK_RIGHT || vk == VK_UP) value = value < 500 ? value + 1 : 500;
    else if (vk == VK_PRIOR) value = value > minimum + 9 ? value - 10 : minimum;
    else if (vk == VK_NEXT) value = value < 490 ? value + 10 : 500;
    else return;

    if (edit_heat) g_heat_reset_seconds.store(value, std::memory_order_release);
    else g_response_delay_seconds.store(value, std::memory_order_release);
    save_config();
}

void VISE_CALL on_hud(void*, const vise_draw_api_v1* draw) {
    if (!draw || !draw->draw_rect || !draw->draw_text) return;

    static float menu_alpha = 0.0f;
    static std::uint64_t previous_frame_ms = 0;
    const auto now = GetTickCount64();
    const float frame_seconds = previous_frame_ms == 0 ? 0.016f :
        std::clamp(static_cast<float>(now - previous_frame_ms) / 1000.0f, 0.0f, 0.1f);
    previous_frame_ms = now;
    const float target_alpha = g_menu_open.load(std::memory_order_acquire) ? 1.0f : 0.0f;
    const float blend = std::clamp(frame_seconds * 11.0f, 0.0f, 1.0f);
    menu_alpha += (target_alpha - menu_alpha) * blend;
    if (menu_alpha < 0.008f) return;

    const float resolution_scale = std::clamp(
        std::min(draw->viewport_width / 1920.0f, draw->viewport_height / 1080.0f),
        0.90f, 1.65f);
    const float s = resolution_scale;
    const float w = 570.0f * s;
    const float h = 548.0f * s;
    const float margin = 42.0f * s;
    const float slide = (1.0f - menu_alpha) * 18.0f * s;
    const float x = draw->viewport_width - w - margin + slide;
    const float y = (draw->viewport_height - h) * 0.5f;
    const auto response_seconds = g_response_delay_seconds.load(std::memory_order_acquire);
    const auto heat_seconds = g_heat_reset_seconds.load(std::memory_order_acquire);
    const bool edit_heat = g_edit_heat_reset.load(std::memory_order_acquire);
    const bool wanted = g_wanted_active.load(std::memory_order_acquire);
    const bool released = g_cooldown_released.load(std::memory_order_acquire);
    const bool waiting = wanted && !released && g_cooldown_started.load(std::memory_order_acquire) != 0;
    const auto held = g_blocked.load(std::memory_order_relaxed);
    const auto hooks = g_spawn_hook_hits.load(std::memory_order_relaxed);

    auto rect = [&](float rx, float ry, float rw, float rh,
                    float r, float g, float b, float a, float radius = 7.0f) {
        draw->draw_rect(draw->ctx, rx, ry, rw, rh, r, g, b,
                        std::clamp(a * menu_alpha, 0.0f, 1.0f), radius * s);
    };
    auto label = [&](float tx, float ty, const std::string& value, float font_scale,
                     float r, float g, float b, float a = 1.0f,
                     int32_t align = VISE_TEXT_ALIGN_LEFT) {
        draw->draw_text(draw->ctx, tx, ty, {value.data(), value.size()}, font_scale * s,
                        r, g, b, std::clamp(a * menu_alpha, 0.0f, 1.0f), align);
    };

    rect(x, y, w, h, 0.018f, 0.027f, 0.042f, 0.97f, 10.0f);
    rect(x, y, w, 58.0f * s, 0.055f, 0.105f, 0.155f, 1.0f, 10.0f);
    rect(x, y + 56.0f * s, w, 2.5f * s, 0.18f, 0.68f, 0.92f, 1.0f, 0.0f);
    label(x + 25.0f * s, y + 17.0f * s, "POLICE RESPONSE TIME", 1.18f,
          0.96f, 0.98f, 1.0f);
    label(x + w - 24.0f * s, y + 21.0f * s,
          key_name(g_menu_key.load(std::memory_order_acquire)) + "  CLOSE", 0.82f,
          0.67f, 0.77f, 0.85f, 1.0f, VISE_TEXT_ALIGN_RIGHT);

    label(x + 26.0f * s, y + 78.0f * s, "INITIAL RESPONSE DELAY", 0.88f,
          edit_heat ? 0.52f : 0.40f, edit_heat ? 0.68f : 0.85f, edit_heat ? 0.78f : 1.0f);
    label(x + 26.0f * s, y + 103.0f * s, "Police wait this long before the first response.", 0.88f,
          0.83f, 0.87f, 0.91f);
    rect(x + 22.0f * s, y + 128.0f * s, w - 44.0f * s, 90.0f * s,
         0.052f, 0.082f, 0.112f, 1.0f, 8.0f);
    rect(x + 22.0f * s, y + 128.0f * s, 4.0f * s, 90.0f * s,
         edit_heat ? 0.18f : 0.18f, 0.68f, 0.92f, 1.0f, 0.0f);
    label(x + 45.0f * s, y + 140.0f * s, "CURRENT DELAY", 0.72f,
          0.55f, 0.68f, 0.77f);
    label(x + 45.0f * s, y + 164.0f * s, std::to_string(response_seconds) + " SEC", 1.85f,
          0.40f, 0.85f, 1.0f);
    label(x + w - 25.0f * s, y + 181.0f * s, "1 TO 500", 0.72f,
          0.61f, 0.72f, 0.80f, 1.0f, VISE_TEXT_ALIGN_RIGHT);

    label(x + 26.0f * s, y + 241.0f * s, "AUTOMATIC HEAT RESET", 0.88f,
          edit_heat ? 0.40f : 0.52f, edit_heat ? 0.85f : 0.68f, edit_heat ? 1.0f : 0.78f);
    label(x + 26.0f * s, y + 266.0f * s, "Clear wanted level after this many seconds. 0 = OFF.", 0.84f,
          0.83f, 0.87f, 0.91f);
    rect(x + 22.0f * s, y + 291.0f * s, w - 44.0f * s, 82.0f * s,
         0.052f, 0.082f, 0.112f, 1.0f, 8.0f);
    rect(x + 22.0f * s, y + 291.0f * s, 4.0f * s, 82.0f * s,
         0.18f, 0.68f, 0.92f, 1.0f, 0.0f);
    label(x + 45.0f * s, y + 301.0f * s, "HEAT RESET TIMER", 0.72f,
          0.55f, 0.68f, 0.77f);
    label(x + 45.0f * s, y + 323.0f * s,
          heat_seconds == 0 ? "OFF" : std::to_string(heat_seconds) + " SEC", 1.65f,
          0.40f, 0.85f, 1.0f);
    label(x + w - 25.0f * s, y + 343.0f * s, "0 TO 500", 0.72f,
          0.61f, 0.72f, 0.80f, 1.0f, VISE_TEXT_ALIGN_RIGHT);

    label(x + 26.0f * s, y + 390.0f * s, "TAB: SELECT SETTING", 0.76f,
          0.52f, 0.68f, 0.78f);
    const float box_y = y + 413.0f * s;
    const float box_h = 43.0f * s;
    const float box_gap = 9.0f * s;
    const float box_w = (w - 44.0f * s - 2.0f * box_gap) / 3.0f;
    for (int i = 0; i < 3; ++i)
        rect(x + 22.0f * s + i * (box_w + box_gap), box_y, box_w, box_h,
             0.075f, 0.12f, 0.16f, 1.0f, 6.0f);
    label(x + 22.0f * s + box_w * 0.5f, box_y + 13.0f * s,
          "LEFT / RIGHT  1 SEC", 0.72f, 0.91f, 0.94f, 0.97f, 1.0f, VISE_TEXT_ALIGN_CENTER);
    label(x + 22.0f * s + box_w + box_gap + box_w * 0.5f, box_y + 13.0f * s,
          "UP / DOWN  1 SEC", 0.72f, 0.91f, 0.94f, 0.97f, 1.0f, VISE_TEXT_ALIGN_CENTER);
    label(x + 22.0f * s + 2.0f * (box_w + box_gap) + box_w * 0.5f, box_y + 13.0f * s,
          "PGUP / PGDN  10 SEC", 0.66f, 0.91f, 0.94f, 0.97f, 1.0f, VISE_TEXT_ALIGN_CENTER);

    const char* status = !wanted ? "WAITING FOR WANTED LEVEL" :
        (released ? "VANILLA DISPATCH ACTIVE" :
        (waiting ? "INITIAL DELAY ACTIVE" : "INITIAL RESPONSE PENDING"));
    const float sr = released ? 0.35f : (waiting ? 1.0f : 0.62f);
    const float sg = released ? 0.88f : (waiting ? 0.72f : 0.70f);
    const float sb = released ? 0.58f : (waiting ? 0.30f : 0.78f);
    label(x + 25.0f * s, y + 476.0f * s, status, 0.76f, sr, sg, sb);
    label(x + 25.0f * s, y + 507.0f * s,
          "DISPATCH CALLS HELD: " + std::to_string(held), 0.72f, 0.78f, 0.86f, 0.91f);
    label(x + w - 25.0f * s, y + 507.0f * s,
          "HOOK CALLS: " + std::to_string(hooks), 0.72f, 0.78f, 0.86f, 0.91f, 1.0f, VISE_TEXT_ALIGN_RIGHT);
    label(x + 25.0f * s, y + 529.0f * s,
          "C: CLEAR HEAT", 0.72f, 0.98f, 0.68f, 0.42f);
}

void unregister_all() noexcept {
    g_enabled.store(false, std::memory_order_release);
    if (g_tick.id != 0) { g_host.unregister_tick(g_tick); g_tick = {}; }
    if (g_hud.id != 0) { g_host.unregister_hud(g_hud); g_hud = {}; }
    if (g_key.id != 0) { g_host.unregister_key(g_key); g_key = {}; }
    if (g_hook_live) {
        g_host.unregister_hook(g_hook);
        g_hook_live = false;
    }
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    // This plugin only uses host API slots available in ABI 1.6/1.7.
    // The SDK headers are newer (ABI 1.10), so vise::Host::check() would
    // incorrectly reject a valid ABI 1.7 host because it compares against
    // the full 1.10 struct size and minor version.
    constexpr std::size_t REQUIRED_HOST_SIZE =
        offsetof(vise_host_api_v1, unregister_hook) + sizeof(host->unregister_hook);
    if (!host || host->abi_major != 1 || host->abi_minor < 6 ||
        host->size < REQUIRED_HOST_SIZE)
        return VISE_ERR_ABI_MISMATCH;
    vise::Host api(host);
    if (!api.has_capability("hooks") || !api.has_capability("overlay_draw") ||
        !api.has_capability("keyboard") || !api.has_natives())
        return VISE_ERR_NOT_SUPPORTED;

    vise_target_image_info_v1 image{};
    image.size = sizeof(image);
    if (api.target_image(&image) != VISE_OK || !image.base_address) return VISE_ERR_NOT_SUPPORTED;
    if (vise::view(image.build) != "1.0.2.1") return VISE_ERR_NOT_SUPPORTED;

    if (const auto status = vise::fill_info(info, "Police Response Time (VISE port)", "0.9.2", "community VISE port"); status != VISE_OK)
        return status;
    // Advertise the minimum ABI used by this plugin, not the newer SDK header.
    info->abi_minor = 6;

    g_host = api;
    load_config();
    const auto* image_bytes = reinterpret_cast<const std::uint8_t*>(image.base_address);
    (void)image_bytes;

    auto install = [&](std::uint64_t rva, auto* detour, auto** original, const auto& expected) {
        using Fn = std::remove_pointer_t<decltype(detour)>;
        return g_host.register_hook<Fn>(rva, detour, original, &g_hook,
            std::span<const std::uint8_t>(expected.data(), expected.size()));
    };

    auto status = install(RVA_SPAWN_NEW_RESOURCES, &detour_spawn_resources,
                          &g_orig_spawn_resources, EXPECT_SPAWN_RES);
    if (status == VISE_OK) g_hook_live = true;
    if (status == VISE_OK) status = g_host.register_tick(on_tick, nullptr, &g_tick);
    if (status == VISE_OK) status = g_host.register_hud(on_hud, nullptr, &g_hud);
    if (status == VISE_OK) status = g_host.register_key(on_key, nullptr, &g_key);
    if (status != VISE_OK) {
        unregister_all();
        g_host = vise::Host(nullptr);
        return status;
    }

    g_enabled.store(true, std::memory_order_release);
    g_host.log(VISE_LOG_INFO, "Police Response Time 0.9.2: heat-period persistence and manual Clear Heat enabled.");
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (g_host.get() != host) return;
    unregister_all();
    g_host.log(VISE_LOG_INFO, "Police Response Time: hooks removed.");
    g_host = vise::Host(nullptr);
}
