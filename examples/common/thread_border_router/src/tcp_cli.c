#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <sys/socket.h>
#include <netinet/in.h>

#include "esp_log.h"
#include "esp_openthread_cli.h"

#define TCP_CLI_PORT 2323
#define TCP_CLI_BUFSIZE 256

static const char *TAG = "tcp_ot_cli";
static int s_client_fd = -1;

typedef int (*esp_ot_cli_secondary_output_cb_t)(
    void *context,
    const char *format,
    va_list args);

extern void esp_openthread_cli_set_secondary_output(
    esp_ot_cli_secondary_output_cb_t callback,
    void *context);

static int tcp_cli_output(void *context, const char *format, va_list args)
{
    if (s_client_fd < 0) {
        return 0;
    }

    char buffer[512];

    int len = vsnprintf(buffer, sizeof(buffer), format, args);

    if (len <= 0) {
        return len;
    }

    size_t send_len = (len < sizeof(buffer)) ?
                      (size_t)len :
                      sizeof(buffer) - 1;

    int sent = send(s_client_fd, buffer, send_len, 0);

    if (sent < 0) {
        return -1;
    }

    return sent;
}

static void tcp_cli_task(void *arg)
{
    int listen_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);

    if (listen_fd < 0) {
        ESP_LOGE(TAG, "Unable to create socket: errno %d", errno);
        vTaskDelete(NULL);
        return;
    }

    int yes = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(TCP_CLI_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "Unable to bind socket: errno %d", errno);
        close(listen_fd);
        vTaskDelete(NULL);
        return;
    }

    if (listen(listen_fd, 1) < 0) {
        ESP_LOGE(TAG, "Unable to listen: errno %d", errno);
        close(listen_fd);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "OpenThread TCP CLI listening on port %d", TCP_CLI_PORT);

    while (1) {
        struct sockaddr_in source_addr;
        socklen_t addr_len = sizeof(source_addr);

        int client = accept(
            listen_fd,
            (struct sockaddr *)&source_addr,
            &addr_len);

        if (client < 0) {
            ESP_LOGW(TAG, "accept() failed: errno %d", errno);
            continue;
        }

        ESP_LOGI(TAG, "TCP CLI client connected");

        s_client_fd = client;

        const char *banner =
            "\r\nDongle-M OpenThread TCP CLI\r\n"
            "Commands are native OT CLI commands (no 'ot ' prefix)\r\n"
            "> ";

        send(client, banner, strlen(banner), 0);

        char rx[TCP_CLI_BUFSIZE];
        size_t used = 0;

        while (1) {
            char ch;
            int len = recv(client, &ch, 1, 0);

            if (len <= 0) {
                break;
            }

            if (ch == '\r' || ch == '\n') {
                if (used == 0) {
                    continue;
                }

                rx[used] = '\0';

                ESP_LOGI(TAG, "CLI: %s", rx);

                if (esp_openthread_cli_input(rx) != ESP_OK) {
                    const char *busy =
                        "OpenThread task busy\r\n";
                    send(client, busy, strlen(busy), 0);
                }

                used = 0;

            } else if (ch == 0x08 || ch == 0x7f) {
                if (used > 0) {
                    used--;
                }

            } else if (used < sizeof(rx) - 1) {
                rx[used++] = ch;
            }
        }

        ESP_LOGI(TAG, "TCP CLI client disconnected");

        s_client_fd = -1;
        close(client);
    }
}

void tcp_cli_start(void)
{
    esp_openthread_cli_set_secondary_output(
        tcp_cli_output,
        NULL);

    xTaskCreate(
        tcp_cli_task,
        "tcp_ot_cli",
        4096,
        NULL,
        4,
        NULL);
}

