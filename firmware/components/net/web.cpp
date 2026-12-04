// The hardware test web page: a front end for nerf_core/hwtest. See web.h for the routes.
//
// A command can block for a long time (an interactive test waits for a person). It therefore runs on its own
// worker task through an async request, so the server task keeps answering /api/status while it waits. One
// command from the web at a time; a second gets "busy" at once.

#include "web.h"

#include <atomic>
#include <cstring>
#include <new>
#include <string>

#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"

// www/test.html, baked into the binary by EMBED_TXTFILES (which adds a NUL).
extern const char test_html_start[] asm("_binary_test_html_start");
extern const char test_html_end[] asm("_binary_test_html_end");

namespace net::web {
namespace {

const char* TAG = "net_web";

constexpr size_t kMaxLine = 256;             // the same limit as hwtest::exec
constexpr uint32_t kBusyWaitMs = 1000;       // wait this long for a console command to finish
constexpr size_t kChunk = 512;               // streamed output is sent at line ends or every kChunk bytes
constexpr size_t kJsonTextCap = 64 * 1024;   // ?format=json keeps at most this much text
constexpr uint32_t kWorkerStack = 8192;      // the same as the UART console: commands run on this stack
constexpr uint32_t kServerStack = 8192;

httpd_handle_t g_server = nullptr;
QueueHandle_t g_jobs = nullptr;
std::atomic<int> g_in_flight{0};

struct Job {
    httpd_req_t* req;
    bool json;
    char line[kMaxLine + 1];
};

// Sends a command's text to the browser as it is printed.
class HttpSink : public hwtest::Sink {
public:
    HttpSink(httpd_req_t* req, bool json) : req_(req), json_(json) {}

    void write(const char* data, size_t len) override {
        if (json_) {
            size_t room = kJsonTextCap - buf_.size();
            if (len > room) {
                truncated_ = true;
                len = room;
            }
            buf_.append(data, len);
            return;
        }
        if (dead_) return;  // the browser went away; the command still runs to its end
        buf_.append(data, len);
        if (buf_.size() >= kChunk || (len > 0 && data[len - 1] == '\n')) flush();
    }

    void flush() {
        if (!dead_ && !buf_.empty() && httpd_resp_send_chunk(req_, buf_.data(), buf_.size()) != ESP_OK) dead_ = true;
        buf_.clear();
    }

    const std::string& text() const { return buf_; }
    bool truncated() const { return truncated_; }
    bool dead() const { return dead_; }

private:
    httpd_req_t* req_;
    bool json_;
    bool dead_ = false;
    bool truncated_ = false;
    std::string buf_;
};

void no_cache(httpd_req_t* req) { httpd_resp_set_hdr(req, "Cache-Control", "no-store"); }

void run_job(Job& job) {
    httpd_req_t* req = job.req;
    HttpSink sink(req, job.json);
    if (!job.json) {
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        // Without nosniff some browsers hold back the first bytes, and a prompt would not show until the end.
        httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
        no_cache(req);
    }
    ESP_LOGI(TAG, "exec: %s", job.line);
    hwtest::Result r = hwtest::exec(job.line, sink, kBusyWaitMs);
    if (job.json) {
        std::string out;
        hwtest::JsonWriter w(out);
        w.begin_object()
            .kv("line", job.line)
            .kv("result", hwtest::to_string(r))
            .kv("text", sink.text().c_str())
            .kv("truncated", sink.truncated())
            .end_object();
        httpd_resp_set_type(req, "application/json");
        no_cache(req);
        httpd_resp_send(req, out.data(), out.size());
    } else {
        sink.flush();
        if (!sink.dead()) httpd_resp_send_chunk(req, nullptr, 0);
    }
}

void worker_task(void*) {
    for (;;) {
        Job* job = nullptr;
        if (xQueueReceive(g_jobs, &job, portMAX_DELAY) != pdTRUE || job == nullptr) continue;
        run_job(*job);
        httpd_req_async_handler_complete(job->req);
        delete job;
        g_in_flight.fetch_sub(1);
    }
}

esp_err_t send_json(httpd_req_t* req, const std::string& s) {
    httpd_resp_set_type(req, "application/json");
    no_cache(req);
    return httpd_resp_send(req, s.data(), s.size());
}

esp_err_t root_get(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    no_cache(req);
    return httpd_resp_send(req, test_html_start, test_html_end - test_html_start - 1);
}

esp_err_t favicon_get(httpd_req_t* req) {
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, nullptr, 0);
}

esp_err_t status_get(httpd_req_t* req) {
    std::string s;
    s.reserve(2048);
    hwtest::JsonWriter w(s);
    hwtest::write_status(w);
    return send_json(req, s);
}

esp_err_t commands_get(httpd_req_t* req) {
    std::string s;
    s.reserve(4096);
    hwtest::JsonWriter w(s);
    w.begin_array();
    hwtest::for_each([&w](const hwtest::Command& c) {
        w.begin_object().kv("name", c.name).kv("args", c.args ? c.args : "").kv("help", c.help ? c.help : "");
        w.key("flags").begin_array();
        if (c.flags & hwtest::kAuto) w.str("auto");
        if (c.flags & hwtest::kInteractive) w.str("interactive");
        if (c.flags & hwtest::kDestructive) w.str("destructive");
        w.end_array().end_object();
    });
    w.end_array();
    return send_json(req, s);
}

// Reply at once, without the worker: a short text in the same shape as a command's output.
esp_err_t reply_now(httpd_req_t* req, bool json, const char* name, const char* msg) {
    std::string text = msg;
    text += "\n@result ";
    text += name;
    text += " FAIL\n";
    if (json) {
        std::string out;
        hwtest::JsonWriter w(out);
        w.begin_object().kv("line", name).kv("result", "FAIL").kv("text", text.c_str()).kv("truncated", false);
        w.end_object();
        return send_json(req, out);
    }
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    no_cache(req);
    return httpd_resp_send(req, text.data(), text.size());
}

esp_err_t exec_post(httpd_req_t* req) {
    // A custom header forces a CORS preflight, which this server never grants: a page from another site cannot
    // make the browser post commands here. The test page and tools/fw_test.py send it.
    if (httpd_req_get_hdr_value_len(req, "X-Nerf") == 0) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "missing X-Nerf header");
        return ESP_OK;
    }
    if (req->content_len > kMaxLine) {
        httpd_resp_send_err(req, HTTPD_413_CONTENT_TOO_LARGE, "command line longer than 256 bytes");
        return ESP_OK;
    }

    bool json = false;
    char query[32];
    if (httpd_req_get_url_query_str(req, query, sizeof query) == ESP_OK) {
        char fmt[8];
        json = httpd_query_key_value(query, "format", fmt, sizeof fmt) == ESP_OK && strcmp(fmt, "json") == 0;
    }

    Job* job = new (std::nothrow) Job{};
    if (job == nullptr) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, job->line + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) {
            delete job;
            return ESP_FAIL;  // the socket is closed by the server
        }
        got += static_cast<size_t>(n);
    }
    job->line[got] = '\0';
    while (got > 0 && (job->line[got - 1] == '\n' || job->line[got - 1] == '\r')) job->line[--got] = '\0';
    job->json = json;

    char name[40];
    strlcpy(name, job->line, sizeof name);
    name[strcspn(name, " \t")] = '\0';

    if (g_in_flight.fetch_add(1) != 0) {
        g_in_flight.fetch_sub(1);
        delete job;
        return reply_now(req, json, name[0] ? name : "exec",
                         "busy: the web page is already running a command (wait for it, or reload the page)");
    }
    if (httpd_req_async_handler_begin(req, &job->req) != ESP_OK) {
        g_in_flight.fetch_sub(1);
        delete job;
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "async begin failed");
        return ESP_OK;
    }
    if (xQueueSend(g_jobs, &job, 0) != pdTRUE) {  // cannot happen: one job at a time and the queue holds one
        httpd_req_async_handler_complete(job->req);
        g_in_flight.fetch_sub(1);
        delete job;
        return ESP_FAIL;
    }
    return ESP_OK;
}

}  // namespace

bool started() { return g_server != nullptr; }

esp_err_t start() {
    if (g_server) return ESP_OK;

    if (!g_jobs) {
        g_jobs = xQueueCreate(1, sizeof(Job*));
        if (!g_jobs) return ESP_ERR_NO_MEM;
        // Core 0: core 1 is for sound and LEDs (firmware-plan.md section 3).
        if (xTaskCreatePinnedToCore(worker_task, "net_exec", kWorkerStack, nullptr, 4, nullptr, 0) != pdPASS) {
            vQueueDelete(g_jobs);
            g_jobs = nullptr;
            return ESP_ERR_NO_MEM;
        }
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = kServerStack;
    cfg.core_id = 0;
    cfg.max_uri_handlers = 8;
    cfg.max_open_sockets = 8;  // the page polls on one socket while a command streams on another
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 10;
    cfg.send_wait_timeout = 10;

    esp_err_t err = httpd_start(&g_server, &cfg);
    if (err != ESP_OK) {
        g_server = nullptr;
        return err;
    }

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_get, .user_ctx = nullptr},
        {.uri = "/favicon.ico", .method = HTTP_GET, .handler = favicon_get, .user_ctx = nullptr},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_get, .user_ctx = nullptr},
        {.uri = "/api/commands", .method = HTTP_GET, .handler = commands_get, .user_ctx = nullptr},
        {.uri = "/api/exec", .method = HTTP_POST, .handler = exec_post, .user_ctx = nullptr},
    };
    for (const auto& r : routes) httpd_register_uri_handler(g_server, &r);

    ESP_LOGI(TAG, "test page is up on port %d", cfg.server_port);
    return ESP_OK;
}

}  // namespace net::web
