/* Captive DNS for the Wi-Fi setup AP. Ported unchanged from the kiln bridge
 * (esp32_c6/kiln_interface/main/captive_dns.c). */
#include <errno.h>
#include <unistd.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "captive_dns.h"
#include "wifi_manager.h"

static const char *TAG = "captive_dns";

#define DNS_PORT        53
#define DNS_MAX_PACKET  512
#define DNS_ANSWER_TTL  60

/* DNS header, network byte order on the wire. */
typedef struct __attribute__((packed)) {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} dns_header_t;

static TaskHandle_t s_task;
static int          s_sock = -1;

/* Walks the QNAME label chain and returns the offset just past QTYPE/QCLASS,
 * or 0 if the question is malformed or runs off the end of the packet. */
static size_t question_end(const uint8_t *pkt, size_t len)
{
    size_t i = sizeof(dns_header_t);

    while (i < len) {
        uint8_t label = pkt[i];
        if (label == 0) {
            i += 1;
            break;
        }
        /* Compression pointers are not legal in a question. */
        if ((label & 0xC0) != 0) {
            return 0;
        }
        i += 1 + label;
    }

    if (i + 4 > len) {
        return 0;
    }
    return i + 4;
}

static void dns_task(void *arg)
{
    uint8_t buf[DNS_MAX_PACKET];

    struct sockaddr_in bind_addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };

    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock < 0) {
        ESP_LOGE(TAG, "socket() failed: errno %d", errno);
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    if (bind(s_sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        ESP_LOGE(TAG, "bind() failed: errno %d", errno);
        close(s_sock);
        s_sock = -1;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "hijacking DNS on port %d -> %s", DNS_PORT, PORTAL_AP_IP);

    while (1) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);

        int n = recvfrom(s_sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (n < 0) {
            /* The socket was closed underneath us by captive_dns_stop(). */
            break;
        }
        if (n < (int)sizeof(dns_header_t)) {
            continue;
        }

        dns_header_t *hdr = (dns_header_t *)buf;

        /* Queries only, exactly one question. */
        if ((ntohs(hdr->flags) & 0x8000) != 0 || ntohs(hdr->qdcount) != 1) {
            continue;
        }

        size_t qend = question_end(buf, (size_t)n);
        if (qend == 0) {
            continue;
        }

        uint16_t qtype;
        memcpy(&qtype, buf + qend - 4, sizeof(qtype));

        /* Standard response, authoritative, no error. */
        hdr->flags   = htons(0x8180);
        hdr->ancount = htons(0);
        hdr->nscount = htons(0);
        hdr->arcount = htons(0);

        size_t reply_len = qend;

        /* Answer A queries with the portal address; everything else gets an
         * empty (but well-formed) response so the resolver moves on quickly. */
        if (ntohs(qtype) == 1 && qend + 16 <= sizeof(buf)) {
            uint8_t *a = buf + qend;
            a[0] = 0xC0; a[1] = 0x0C;                    /* name: pointer to the question */
            a[2] = 0x00; a[3] = 0x01;                    /* type  A     */
            a[4] = 0x00; a[5] = 0x01;                    /* class IN    */
            a[6] = 0x00; a[7] = 0x00;                    /* TTL (high)  */
            a[8] = (DNS_ANSWER_TTL >> 8) & 0xFF;
            a[9] = DNS_ANSWER_TTL & 0xFF;
            a[10] = 0x00; a[11] = 0x04;                  /* rdlength    */
            inet_pton(AF_INET, PORTAL_AP_IP, a + 12);    /* rdata       */

            hdr->ancount = htons(1);
            reply_len = qend + 16;
        }

        sendto(s_sock, buf, reply_len, 0, (struct sockaddr *)&from, from_len);
    }

    if (s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t captive_dns_start(void)
{
    if (s_task != NULL) {
        return ESP_OK;
    }
    if (xTaskCreate(dns_task, "captive_dns", 3072, NULL, 5, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void captive_dns_stop(void)
{
    /* Closing the socket unblocks recvfrom(); the task tears itself down. */
    if (s_sock >= 0) {
        shutdown(s_sock, 0);
        close(s_sock);
        s_sock = -1;
    }
}
