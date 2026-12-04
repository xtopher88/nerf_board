// The test console on the USB serial port: echo, backspace, one hwtest command per line.
//
// Plain text for now. When the config protocol (firmware-plan.md section 10) arrives on this port, frames start
// with 0x00-delimited COBS data and will need to be told apart from typed lines.
#include <cstring>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nerf_core/hwtest.h"
#include "usbdev_internal.h"

namespace usbdev::detail {
namespace {

const char* TAG = "usb_console";
constexpr size_t kMaxLine = 255;
constexpr uint32_t kBusyWaitMs = 2000;

ConsoleIo g_io;

void out(const char* s) { g_io.write(s, strlen(s)); }

// Terminals want "\r\n"; the commands print "\n".
class IoSink : public hwtest::Sink {
public:
    void write(const char* data, size_t len) override {
        const char* p = data;
        const char* end = data + len;
        while (p < end) {
            const char* nl = static_cast<const char*>(memchr(p, '\n', static_cast<size_t>(end - p)));
            if (!nl) {
                g_io.write(p, static_cast<size_t>(end - p));
                return;
            }
            if (nl > p) g_io.write(p, static_cast<size_t>(nl - p));
            g_io.write("\r\n", 2);
            p = nl + 1;
        }
    }
};

void prompt() { out("nerf> "); }

void console_task(void*) {
    IoSink sink;
    char line[kMaxLine + 1];
    size_t len = 0;
    bool last_cr = false;
    int esc = 0;  // 1 after ESC, 2 inside a CSI sequence (arrow keys and the like are ignored)
    bool was_open = false;
    for (;;) {
        bool open = g_io.connected();
        if (open && !was_open) {
            vTaskDelay(pdMS_TO_TICKS(50));  // let the terminal finish opening
            out("\r\nNerf board USB console. Type help.\r\n");
            prompt();
            len = 0;
        }
        was_open = open;

        uint8_t buf[64];
        int n = g_io.read(buf, sizeof buf, 100);
        for (int i = 0; i < n; ++i) {
            const char ch = static_cast<char>(buf[i]);
            if (esc == 1) {
                esc = ch == '[' ? 2 : 0;
                continue;
            }
            if (esc == 2) {
                if (ch >= 0x40 && ch <= 0x7e) esc = 0;
                continue;
            }
            if (ch == 0x1b) {
                esc = 1;
                continue;
            }
            if (ch == '\r' || ch == '\n') {
                if (ch == '\n' && last_cr) {  // CR LF: one line end
                    last_cr = false;
                    continue;
                }
                last_cr = ch == '\r';
                out("\r\n");
                line[len] = '\0';
                if (len > 0) hwtest::exec(line, sink, kBusyWaitMs);
                len = 0;
                prompt();
                continue;
            }
            last_cr = false;
            if (ch == 0x08 || ch == 0x7f) {  // backspace or delete
                if (len > 0) {
                    --len;
                    out("\b \b");
                }
            } else if (ch == 0x03) {  // Ctrl-C: drop the line
                out("^C\r\n");
                len = 0;
                prompt();
            } else if (ch >= 0x20 && ch < 0x7f && len < kMaxLine) {
                line[len++] = ch;
                g_io.write(&ch, 1);
            }
        }
    }
}

}  // namespace

esp_err_t start_console(const ConsoleIo& io) {
    g_io = io;
    // Core 0 with USB (firmware-plan.md section 3). Commands run in this task, so give it room.
    BaseType_t ok = xTaskCreatePinnedToCore(console_task, "usb_console", 8192, nullptr, 3, nullptr, 0);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "console task");
    return ESP_OK;
}

}  // namespace usbdev::detail
