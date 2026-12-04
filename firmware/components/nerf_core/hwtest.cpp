#include "nerf_core/hwtest.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <deque>
#include <vector>

#include "esp_check.h"
#include "esp_console.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nerf_core/json.h"

namespace hwtest {
namespace {

const char* TAG = "hwtest";
constexpr int kMaxArgs = 16;
constexpr size_t kMaxLine = 256;

struct Mutex {
    StaticSemaphore_t buf;
    SemaphoreHandle_t h;
    Mutex() { h = xSemaphoreCreateMutexStatic(&buf); }
};
Mutex g_reg;  // registry
Mutex g_cmd;  // one command at a time

std::deque<Command> g_cmds;  // deque: console keeps pointers into it
std::vector<std::pair<const char*, StatusFn>> g_status;
std::vector<std::pair<const char*, esp_err_t>> g_init;

struct Guard {
    SemaphoreHandle_t h;
    explicit Guard(Mutex& m) : h(m.h) { xSemaphoreTake(h, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(h); }
};

const Command* find(const char* name) {
    Guard g(g_reg);
    for (const auto& c : g_cmds)
        if (strcmp(c.name, name) == 0) return &c;
    return nullptr;
}

void print(Sink& out, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void print(Sink& out, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0) out.write(buf, n < (int)sizeof buf ? n : sizeof buf - 1);
}

// Machine-readable end of every command, for tools/fw_test.py and the web page.
void print_result(Sink& out, const char* name, Result r) { print(out, "@result %s %s\n", name, to_string(r)); }

Result run_locked(const Command& c, Sink& out, int argc, char** argv) {
    Context ctx(out, argc, argv);
    Result r = c.fn(ctx);
    print_result(out, c.name, r);
    return r;
}

void print_help(Sink& out) {
    print(out, "Commands (A = in `all`, I = needs a person, D = destructive):\n");
    print(out, "  help | status | all\n");
    Guard g(g_reg);
    for (const auto& c : g_cmds) {
        char fl[4] = "   ";
        if (c.flags & kAuto) fl[0] = 'A';
        if (c.flags & kInteractive) fl[1] = 'I';
        if (c.flags & kDestructive) fl[2] = 'D';
        print(out, "  %s %-14s %-18s %s\n", fl, c.name, c.args ? c.args : "", c.help ? c.help : "");
    }
}

Result run_all(Sink& out) {
    int pass = 0, fail = 0, skip = 0;
    std::vector<Command> cmds;
    {
        Guard g(g_reg);
        cmds.assign(g_cmds.begin(), g_cmds.end());
    }
    for (const auto& c : cmds) {
        if (!(c.flags & kAuto) || (c.flags & (kInteractive | kDestructive))) continue;
        print(out, "== %s\n", c.name);
        char* argv[1] = {const_cast<char*>(c.name)};
        Result r = run_locked(c, out, 1, argv);
        if (r == Result::Fail)
            ++fail;
        else if (r == Result::Skip)
            ++skip;
        else
            ++pass;
    }
    print(out, "== all: %d passed, %d failed, %d skipped\n", pass, fail, skip);
    Result r = fail ? Result::Fail : Result::Pass;
    print_result(out, "all", r);
    return r;
}

void init_status(JsonWriter& w) {
    w.begin_object();
    Guard g(g_reg);
    for (const auto& [mod, err] : g_init) w.kv(mod, err == ESP_OK ? "ok" : esp_err_to_name(err));
    w.end_object();
}

}  // namespace

void StdoutSink::write(const char* data, size_t len) {
    fwrite(data, 1, len, stdout);
    fflush(stdout);
}

const char* to_string(Result r) {
    switch (r) {
        case Result::Pass: return "PASS";
        case Result::Fail: return "FAIL";
        case Result::Skip: return "SKIP";
        case Result::Info: return "INFO";
    }
    return "?";
}

const char* Context::arg(int i, const char* def) const { return (i > 0 && i < argc_) ? argv_[i] : def; }

long Context::arg_int(int i, long def) const {
    const char* s = arg(i);
    if (!s) return def;
    char* end;
    long v = strtol(s, &end, 0);
    return (end == s) ? def : v;
}

float Context::arg_float(int i, float def) const {
    const char* s = arg(i);
    if (!s) return def;
    char* end;
    float v = strtof(s, &end);
    return (end == s) ? def : v;
}

void Context::vprintf(const char* fmt, va_list ap) {
    char buf[256];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n > 0 && n < (int)sizeof buf) {
        out_.write(buf, n);
    } else if (n > 0) {  // longer than the stack buffer: format again on the heap
        std::string big(n + 1, '\0');
        vsnprintf(big.data(), big.size(), fmt, ap2);
        out_.write(big.data(), n);
    }
    va_end(ap2);
}

void Context::printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

void add(const Command& cmd) {
    Guard g(g_reg);
    for (const auto& c : g_cmds) {
        if (strcmp(c.name, cmd.name) == 0) {
            ESP_LOGE(TAG, "command %s registered twice; keeping the first", cmd.name);
            return;
        }
    }
    g_cmds.push_back(cmd);
}

void add_status(const char* key, StatusFn fn) {
    Guard g(g_reg);
    g_status.emplace_back(key, fn);
}

void note_init(const char* module, esp_err_t err) {
    {
        Guard g(g_reg);
        g_init.emplace_back(module, err);
    }
    if (err == ESP_OK)
        ESP_LOGI(TAG, "%s: ok", module);
    else
        ESP_LOGE(TAG, "%s: %s", module, esp_err_to_name(err));
}

void write_status(JsonWriter& w) {
    std::vector<std::pair<const char*, StatusFn>> st;
    {
        Guard g(g_reg);
        st = g_status;
    }
    w.begin_object();
    w.key("init");
    init_status(w);
    for (const auto& [key, fn] : st) {
        w.key(key);
        fn(w);
    }
    w.end_object();
}

size_t count() {
    Guard g(g_reg);
    return g_cmds.size();
}

const Command& at(size_t i) {
    Guard g(g_reg);
    return g_cmds.at(i);
}

Result exec(const char* line, Sink& out, uint32_t busy_wait_ms) {
    char buf[kMaxLine];
    strlcpy(buf, line ? line : "", sizeof buf);
    char* argv[kMaxArgs];
    int argc = static_cast<int>(esp_console_split_argv(buf, argv, kMaxArgs));
    if (argc == 0) return Result::Info;

    if (strcmp(argv[0], "help") == 0 || strcmp(argv[0], "?") == 0) {
        print_help(out);
        return Result::Info;
    }
    if (strcmp(argv[0], "status") == 0) {  // no command lock: providers are thread-safe
        std::string s;
        JsonWriter w(s);
        write_status(w);
        s += '\n';
        out.write(s.data(), s.size());
        print_result(out, "status", Result::Info);
        return Result::Info;
    }

    const Command* c = nullptr;
    bool all = strcmp(argv[0], "all") == 0;
    if (!all && !(c = find(argv[0]))) {
        print(out, "unknown command '%s' (try help)\n", argv[0]);
        print_result(out, argv[0], Result::Fail);
        return Result::Fail;
    }
    if (xSemaphoreTake(g_cmd.h, pdMS_TO_TICKS(busy_wait_ms)) != pdTRUE) {
        print(out, "busy: another command is running\n");
        print_result(out, argv[0], Result::Fail);
        return Result::Fail;
    }
    Result r = all ? run_all(out) : run_locked(*c, out, argc, argv);
    xSemaphoreGive(g_cmd.h);
    return r;
}

// ---- UART0 console ----

namespace {

int console_cmd(void* context, int argc, char** argv) {
    const auto* c = static_cast<const Command*>(context);
    StdoutSink out;
    xSemaphoreTake(g_cmd.h, portMAX_DELAY);
    Result r = run_locked(*c, out, argc, argv);
    xSemaphoreGive(g_cmd.h);
    return r == Result::Fail ? 1 : 0;
}

int console_line(void* context, int argc, char** argv) {
    // "help", "status" and "all": rebuild the line and go through exec()
    std::string line;
    for (int i = 0; i < argc; ++i) {
        if (i) line += ' ';
        line += argv[i];
    }
    StdoutSink out;
    return exec(line.c_str(), out, portMAX_DELAY) == Result::Fail ? 1 : 0;
}

}  // namespace

esp_err_t start_uart_console() {
    esp_console_repl_t* repl = nullptr;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "nerf>";
    repl_cfg.max_cmdline_length = kMaxLine;
    repl_cfg.task_stack_size = 8192;
    esp_console_dev_uart_config_t uart_cfg = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_console_new_repl_uart(&uart_cfg, &repl_cfg, &repl), TAG, "repl");
    static const char* kLineCmds[][2] = {
        {"help", "List every test command with its flags (A auto, I needs a person, D destructive)"},
        {"status", "Print every module's status as JSON"},
        {"all", "Run every unattended test and print a summary"},
    };
    for (auto& lc : kLineCmds) {
        esp_console_cmd_t c = {};
        c.command = lc[0];
        c.help = lc[1];
        c.func_w_context = console_line;
        esp_console_cmd_register(&c);
    }
    // The registry does not change after start-up, so pointers into it stay valid.
    for (size_t i = 0, n = count(); i < n; ++i) {
        const Command& cmd = at(i);
        esp_console_cmd_t c = {};
        c.command = cmd.name;
        c.help = cmd.help;
        c.hint = (cmd.args && *cmd.args) ? cmd.args : nullptr;
        c.func_w_context = console_cmd;
        c.context = const_cast<Command*>(&cmd);
        esp_console_cmd_register(&c);
    }
    return esp_console_start_repl(repl);
}

}  // namespace hwtest
