/* Unit test application entry point for esp_peer

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_console.h"
#include "esp_log.h"
#include "peer_ut.h"

static int wifi_cli(int argc, char **argv)
{
    if (argc < 2) {
        printf("Usage: wifi <ssid> [password]\n");
        return -1;
    }
    const char *ssid = argv[1];
    const char *psw = argc > 2 ? argv[2] : "";
    return wifi_connect_sta(ssid, psw);
}

static int ut_local_cli(int argc, char **argv)
{
    if (argc > 1 && argv[1] && argv[1][0] != '\0') {
        return peer_ut_run_local_case(argv[1]);
    }
    return peer_ut_run_local();
}

static int ut_steady_cli(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return peer_ut_run_steady();
}

static int ut_pc_cli(int argc, char **argv)
{
    if (argc < 2) {
        printf("Usage: ut_pc <http://pc_ip:port> [answer|offer] [recv_timeout_ms]\n");
        return -1;
    }
    const char *role = (argc > 2 && strcmp(argv[2], "auto") != 0) ? argv[2] : NULL;
    int recv_timeout_ms = (argc > 3) ? atoi(argv[3]) : 100;
    return peer_ut_run_pc(argv[1], role, recv_timeout_ms);
}

static int stop_cli(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

static void init_console(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = "esp>";
    repl_config.task_stack_size = 10 * 1024;
    repl_config.task_priority = 22;
    repl_config.max_cmdline_length = 512;
#if CONFIG_ESP_CONSOLE_UART
    esp_console_dev_uart_config_t uart_config = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&uart_config, &repl_config, &repl));
#elif CONFIG_ESP_CONSOLE_USB_CDC
    esp_console_dev_usb_cdc_config_t cdc_config = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_cdc(&cdc_config, &repl_config, &repl));
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t usbjtag_config = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&usbjtag_config, &repl_config, &repl));
#endif
    esp_console_cmd_t cmds[] = {
        { .command = "wifi",     .help = "wifi <ssid> [password]",                         .func = wifi_cli },
        { .command = "ut_local", .help = "ut_local [all|sctp|codecs|transformer|dc|twcc|remb|sdp|renego|reuse]", .func = ut_local_cli },
        { .command = "ut_steady", .help = "ut_steady  open, settle, close x8; each steady heap vs previous", .func = ut_steady_cli },
        { .command = "ut_pc",    .help = "ut_pc <http://ip:port> [answer|offer] [tmo_ms]", .func = ut_pc_cli },
        { .command = "stop",     .help = "No-op (compatibility with UT runner)",           .func = stop_cli },
    };
    for (int i = 0; i < (int)(sizeof(cmds) / sizeof(cmds[0])); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

void app_main(void)
{
    wifi_init_softap();
    init_console();
}
