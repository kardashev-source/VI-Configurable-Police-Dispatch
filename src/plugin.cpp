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
#include <span>
#include <type_traits>

namespace {

constexpr std::uint64_t RVA_SPAWN_NEW_RESOURCES = 0x006CD920;
constexpr std::size_t SERVICE_DISPATCH_TYPE_OFF = 0x08;
constexpr std::uint32_t POLICE_DISPATCH_MASK = 0x3FD6; // excludes fire=3 and ambulance=5

constexpr std::uint32_t DEFAULT_RESPONSE_DELAY_SECONDS = 30;
constexpr std::uint32_t MIN_RESPONSE_DELAY_SECONDS = 1;
constexpr std::uint32_t MAX_RESPONSE_DELAY_SECONDS = 500;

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
// One initial-response timer per wanted period. Once released, vanilla dispatch runs
// unrestricted until the player's wanted level returns to zero.
std::atomic<std::uint64_t> g_cooldown_started{0};
std::atomic<bool> g_wanted_active{false};
std::atomic<bool> g_cooldown_released{false};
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

void load_config() {
    const auto path = config_path();
    if (path.empty()) return;
    std::ifstream in(path);
    std::string key;
    std::uint32_t value{};
    if (in >> key >> value && key == "response_delay_seconds")
        g_response_delay_seconds.store(std::clamp(value, MIN_RESPONSE_DELAY_SECONDS, MAX_RESPONSE_DELAY_SECONDS), std::memory_order_release);
}

void save_config() {
    const auto path = config_path();
    if (path.empty()) return;
    const auto temp = path.wstring() + L".tmp";
    {
        std::ofstream out(temp, std::ios::trunc);
        if (!out) return;
        out << "response_delay_seconds " << g_response_delay_seconds.load(std::memory_order_acquire) << "\n";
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

    if (*wanted > 0) {
        if (!g_wanted_active.load(std::memory_order_acquire)) {
            g_cooldown_started.store(GetTickCount64(), std::memory_order_release);
            g_cooldown_released.store(false, std::memory_order_release);
            g_wanted_active.store(true, std::memory_order_release);
        }
    } else {
        g_wanted_active.store(false, std::memory_order_release);
        g_cooldown_started.store(0, std::memory_order_release);
        g_cooldown_released.store(false, std::memory_order_release);
    }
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
    if (vk == VK_F7) {
        g_menu_open.store(!g_menu_open.load(std::memory_order_relaxed), std::memory_order_release);
        return;
    }
    if (!g_menu_open.load(std::memory_order_acquire)) return;

    auto value = g_response_delay_seconds.load(std::memory_order_relaxed);
    if (vk == VK_LEFT || vk == VK_DOWN) value = value > 1 ? value - 1 : 1;
    else if (vk == VK_RIGHT || vk == VK_UP) value = value < 500 ? value + 1 : 500;
    else if (vk == VK_PRIOR) value = value > 10 ? value - 10 : 1;
    else if (vk == VK_NEXT) value = value < 490 ? value + 10 : 500;
    else return;

    g_response_delay_seconds.store(value, std::memory_order_release);
    save_config();
}

void VISE_CALL on_hud(void*, const vise_draw_api_v1* draw) {
    if (!draw || !g_menu_open.load(std::memory_order_acquire) || !draw->draw_rect || !draw->draw_text) return;
    const float w = 900.0f;
    const float h = 590.0f;
    const float x = (draw->viewport_width - w) * 0.5f;
    const float y = (draw->viewport_height - h) * 0.5f;
    draw->draw_rect(draw->ctx, x, y, w, h, 0.035f, 0.045f, 0.060f, 0.96f, 10.0f);
    draw->draw_rect(draw->ctx, x, y, w, 48.0f, 0.12f, 0.28f, 0.42f, 1.0f, 10.0f);
    auto text = [&](float tx, float ty, const std::string& value, float scale, float r, float g, float b) {
        draw->draw_text(draw->ctx, tx, ty, {value.data(), value.size()}, scale, r, g, b, 1.0f, VISE_TEXT_ALIGN_LEFT);
    };
    text(x + 30.0f, y + 10.0f, "POLICE RESPONSE TIME", 1.05f, 1, 1, 1);
    text(x + 30.0f, y + 82.0f, "Initial police response delay", 0.92f, 0.88f, 0.90f, 0.94f);
    const auto seconds = g_response_delay_seconds.load(std::memory_order_acquire);
    text(x + 30.0f, y + 140.0f, std::to_string(seconds) + " seconds", 1.40f, 0.45f, 0.88f, 1.0f);
    text(x + 30.0f, y + 218.0f, "LEFT / DOWN: -1 second", 0.82f, 0.82f, 0.84f, 0.88f);
    text(x + 450.0f, y + 218.0f, "RIGHT / UP: +1 second", 0.82f, 0.82f, 0.84f, 0.88f);
    text(x + 30.0f, y + 264.0f, "PAGE UP / PAGE DOWN: -/+10 seconds", 0.82f, 0.82f, 0.84f, 0.88f);
    text(x + 30.0f, y + 310.0f, "F7: close menu", 0.82f, 0.82f, 0.84f, 0.88f);
    text(x + 30.0f, y + 390.0f, "Dispatch attempts held: " + std::to_string(g_blocked.load(std::memory_order_relaxed)), 0.90f, 0.84f, 0.87f, 0.90f);
    text(x + 30.0f, y + 438.0f, "Spawn hook calls: " + std::to_string(g_spawn_hook_hits.load(std::memory_order_relaxed)), 0.90f, 0.84f, 0.87f, 0.90f);
    text(x + 30.0f, y + 500.0f, "Delays first response per wanted period; later dispatches are vanilla.", 0.76f, 0.82f, 0.84f, 0.88f);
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
    vise::Host api(host);
    if (const auto status = api.check(); status != VISE_OK) return status;
    if (!api.has_capability("hooks") || !api.has_capability("overlay_draw") ||
        !api.has_capability("keyboard") || !api.has_natives())
        return VISE_ERR_NOT_SUPPORTED;

    vise_target_image_info_v1 image{};
    image.size = sizeof(image);
    if (api.target_image(&image) != VISE_OK || !image.base_address) return VISE_ERR_NOT_SUPPORTED;
    if (vise::view(image.build) != "1.0.2.1") return VISE_ERR_NOT_SUPPORTED;

    if (const auto status = vise::fill_info(info, "Police Response Time (VISE port)", "0.8.0", "community VISE port"); status != VISE_OK)
        return status;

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
    g_host.log(VISE_LOG_INFO, "Police Response Time 0.8.0: initial response delay installed; F7 opens settings.");
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (g_host.get() != host) return;
    unregister_all();
    g_host.log(VISE_LOG_INFO, "Police Response Time: hooks removed.");
    g_host = vise::Host(nullptr);
}
