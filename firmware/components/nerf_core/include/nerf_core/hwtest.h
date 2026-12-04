// Hardware test registry: the one mechanism every driver uses to expose commands and status.
//
// A module registers its commands in its init(). The same commands then run from:
//   - the UART0 console (test pads), typed directly: `led.fill 255 0 0`
//   - the USB serial port (TinyUSB CDC), through exec()
//   - the web test page, through exec() over HTTP
//   - tools/fw_test.py, which runs `all` and the interactive tests and reports pass or fail
//
// Command names are "group.action" (led.fill, snd.tone, pwr.off). Each prints what it did and returns a Result.
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>

#include "esp_err.h"

namespace hwtest {

class JsonWriter;

// Where a command's text goes: the UART console, the USB serial port or an HTTP response.
class Sink {
public:
    virtual ~Sink() = default;
    virtual void write(const char* data, size_t len) = 0;
};

// Writes to stdout (the UART console).
class StdoutSink : public Sink {
public:
    void write(const char* data, size_t len) override;
};

enum class Result : uint8_t { Pass, Fail, Skip, Info };
const char* to_string(Result r);

enum Flags : uint8_t {
    kNone = 0,
    kAuto = 1 << 0,         // safe to run unattended with no arguments: included in `all`
    kInteractive = 1 << 1,  // needs a person: press a button, listen, look
    kDestructive = 1 << 2,  // changes stored data, or turns the board off; never run by `all`
};

class Context {
public:
    Context(Sink& out, int argc, char** argv) : out_(out), argc_(argc), argv_(argv) {}

    // Number of arguments after the command name.
    int nargs() const { return argc_ > 0 ? argc_ - 1 : 0; }
    // Argument i, counted from 1 (argv[0] is the command name). def if absent.
    const char* arg(int i, const char* def = nullptr) const;
    long arg_int(int i, long def) const;
    float arg_float(int i, float def) const;

    void printf(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
    void vprintf(const char* fmt, va_list ap);
    void write(const char* s, size_t n) { out_.write(s, n); }
    Sink& sink() { return out_; }

private:
    Sink& out_;
    int argc_;
    char** argv_;
};

using Fn = Result (*)(Context&);

struct Command {
    const char* name;  // "group.action"
    const char* args;  // usage of the arguments, e.g. "<r> <g> <b>", or ""
    const char* help;  // one line
    Fn fn;
    uint8_t flags;
};

// Register a command. Call from a module's init(). The strings must live forever (literals).
void add(const Command& cmd);

// Status: each module adds a provider that writes one JSON value (normally an object) under its key. Providers are
// called from the HTTP and console tasks, without the command lock, so they must be quick and thread-safe.
using StatusFn = void (*)(JsonWriter& w);
void add_status(const char* key, StatusFn fn);
// Writes {"key": value, ...} for every provider.
void write_status(JsonWriter& w);

// Run one line: "help", "status", "all", or "<name> [args...]". One command runs at a time; if another is running
// (an interactive test on another console), this waits up to busy_wait_ms and then returns Fail with "busy".
Result exec(const char* line, Sink& out, uint32_t busy_wait_ms = 200);

// Record how a module's init() went, for the "init" status (shown on the web page and by `status`).
void note_init(const char* module, esp_err_t err);

// Calls the list of commands; for the web page's command list. Not thread-safe against add(); call after start-up.
template <typename F>
void for_each(F&& f);
size_t count();
const Command& at(size_t i);

// Start the UART0 REPL. Call last in app_main, after every module has registered its commands.
esp_err_t start_uart_console();

template <typename F>
void for_each(F&& f) {
    for (size_t i = 0, n = count(); i < n; ++i) f(at(i));
}

}  // namespace hwtest
