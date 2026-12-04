#include "nerf_core/flash_pause.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace flash_pause {
namespace {

constexpr int kMaxHooks = 8;

struct State {
    StaticSemaphore_t buf;
    SemaphoreHandle_t lock;
    State() { lock = xSemaphoreCreateRecursiveMutexStatic(&buf); }
};
State g;

Hook g_hooks[kMaxHooks];
int g_nhooks = 0;
int g_scopes = 0;
bool g_ping = false;
bool g_paused = false;
esp_timer_handle_t g_timer = nullptr;

struct Lock {
    Lock() { xSemaphoreTakeRecursive(g.lock, portMAX_DELAY); }
    ~Lock() { xSemaphoreGiveRecursive(g.lock); }
};

// Called with the lock held.
void update() {
    bool want = g_scopes > 0 || g_ping;
    if (want == g_paused) return;
    g_paused = want;
    for (int i = 0; i < g_nhooks; ++i) g_hooks[i](want);
}

void on_timer(void*) {
    Lock l;
    g_ping = false;
    update();
}

}  // namespace

void add_hook(Hook hook) {
    Lock l;
    if (g_nhooks < kMaxHooks)
        g_hooks[g_nhooks++] = hook;
    else
        ESP_LOGE("flash_pause", "too many hooks");
}

bool paused() {
    Lock l;
    return g_paused;
}

Scope::Scope() {
    Lock l;
    ++g_scopes;
    update();
}

Scope::~Scope() {
    Lock l;
    --g_scopes;
    update();
}

void ping(uint32_t hold_ms) {
    Lock l;
    if (!g_timer) {
        esp_timer_create_args_t args = {};
        args.callback = on_timer;
        args.name = "flash_pause";
        if (esp_timer_create(&args, &g_timer) != ESP_OK) return;
    }
    g_ping = true;
    update();
    esp_timer_stop(g_timer);  // not running is fine
    esp_timer_start_once(g_timer, static_cast<uint64_t>(hold_ms) * 1000);
}

}  // namespace flash_pause
