/* Unit test module for esp_peer (Issues #213/#214 & comprehensive peer_connection suite)

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_peer_default.h"
#include "peer_ut.h"

typedef struct {
    bool    valid;
    uint8_t local_candidate_type;
    uint8_t local_transport;
    uint8_t pair_candidate_type;
    bool    uses_tcp_transport;
} esp_peer_ice_summary_t;

extern int esp_peer_get_ice_summary(esp_peer_handle_t peer, esp_peer_ice_summary_t *out);

#define TAG "PEER_UT"

#define UT_SDP_BUF_SIZE  8192
#define UT_ECHO_BUF_SIZE 256
#define UT_LOCAL_BULK_SZ 4096

static int64_t ut_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* Minimal valid 16x16 yuvj420p JPEG (default Annex K Huffman tables for RFC 2435) */
static const uint8_t ut_tiny16_jpg[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x02, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 0xff, 0xfe, 0x00, 0x10, 0x4c, 0x61, 0x76, 0x63, 0x35, 0x39, 0x2e, 0x31,
    0x32, 0x2e, 0x31, 0x30, 0x30, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x08, 0x0a, 0x0a, 0x0b, 0x0a,
    0x0b, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x10, 0x0f, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
    0x10, 0x10, 0x10, 0x10, 0x12, 0x12, 0x12, 0x15, 0x15, 0x15, 0x12, 0x12, 0x12, 0x10, 0x10, 0x12,
    0x12, 0x14, 0x14, 0x15, 0x15, 0x17, 0x17, 0x17, 0x15, 0x15, 0x15, 0x15, 0x17, 0x17, 0x19, 0x19,
    0x19, 0x1e, 0x1e, 0x1c, 0x1c, 0x23, 0x23, 0x24, 0x2b, 0x2b, 0x33, 0xff, 0xc4, 0x01, 0xa2, 0x00,
    0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x01, 0x00, 0x03, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02,
    0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02,
    0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11,
    0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91,
    0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09,
    0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
    0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57,
    0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77,
    0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96,
    0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
    0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2,
    0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8,
    0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0x11, 0x00, 0x02, 0x01,
    0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00, 0x01, 0x02,
    0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32,
    0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72,
    0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29,
    0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53,
    0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73,
    0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a,
    0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8,
    0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6,
    0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4,
    0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff,
    0xc0, 0x00, 0x11, 0x08, 0x00, 0x10, 0x00, 0x10, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x00, 0x03,
    0x11, 0x00, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00,
    0xe6, 0x4d, 0xb4, 0xfa, 0x2e, 0x83, 0x69, 0x24, 0x53, 0x3c, 0x53, 0x4f, 0x12, 0x5c, 0x19, 0x21,
    0x91, 0xd4, 0x85, 0x94, 0xa4, 0x91, 0xa8, 0x60, 0x10, 0x82, 0x23, 0x97, 0x0e, 0x07, 0xf1, 0x12,
    0x32, 0x46, 0x2b, 0xb6, 0xd5, 0xf5, 0x34, 0xf0, 0xbe, 0xa1, 0x14, 0xf6, 0xf0, 0xc5, 0x1c, 0x0b,
    0x22, 0x79, 0xd0, 0xc5, 0x12, 0x00, 0xd1, 0x9f, 0x2d, 0x5f, 0x62, 0x83, 0x18, 0x0e, 0x15, 0xdd,
    0x93, 0xe6, 0x03, 0x7e, 0x37, 0x64, 0x56, 0x55, 0xcc, 0x76, 0x7a, 0x9e, 0x89, 0x62, 0xbf, 0x6e,
    0xb7, 0x88, 0x45, 0x05, 0xbd, 0xbb, 0x36, 0xe4, 0x70, 0x3c, 0xa4, 0x8d, 0x37, 0x37, 0xef, 0x17,
    0x6e, 0xe3, 0x19, 0xe0, 0xf4, 0xce, 0x32, 0x71, 0x50, 0xf8, 0x92, 0xde, 0xf7, 0x5c, 0xbb, 0x9e,
    0xd9, 0x2d, 0x2e, 0x23, 0xdb, 0x8c, 0x32, 0xc7, 0x24, 0xbb, 0xbe, 0xe1, 0xe1, 0x42, 0x2f, 0x64,
    0xcf, 0x53, 0xc1, 0xa9, 0xad, 0x6c, 0x7a, 0xcb, 0x65, 0x97, 0x69, 0xec, 0x1e, 0x33, 0xeb, 0xbf,
    0xf3, 0x0e, 0xe4, 0xff, 0x00, 0x71, 0x6b, 0xaa, 0x9c, 0x8e, 0xbd, 0xbd, 0xff, 0x00, 0x87, 0x9f,
    0x96, 0xfd, 0x2e, 0x2a, 0x6d, 0x4f, 0x1b, 0x86, 0xc1, 0xe2, 0x6c, 0xeb, 0xc7, 0xeb, 0x3e, 0xd1,
    0x54, 0xb7, 0x23, 0xd3, 0x1a, 0xb0, 0x9f, 0xbc, 0x7f, 0xbb, 0x9b, 0x49, 0xe1, 0x7d, 0x97, 0xbc,
    0xf9, 0x79, 0x61, 0x6f, 0x83, 0x4f, 0xff, 0xd9,
};

static bool ut_verify_bulk(const uint8_t *data, int size, int *out_idx)
{
    /* Format: "BULK:<idx>:<len>:<pattern...>" where pattern[i] = (idx + i) & 0xff */
    if (!data || size < 16 || memcmp(data, "BULK:", 5) != 0) {
        return false;
    }
    char hdr[32];
    int hlen = size < 31 ? size : 31;
    memcpy(hdr, data, (size_t)hlen);
    hdr[hlen] = '\0';
    int idx = -1;
    int exp_len = -1;
    int off = -1;
    if (sscanf(hdr, "BULK:%d:%d:%n", &idx, &exp_len, &off) < 2 || off <= 0 || exp_len != size) {
        return false;
    }
    for (int i = off; i < size; i++) {
        if (data[i] != (uint8_t)((idx + i) & 0xff)) {
            return false;
        }
    }
    if (out_idx) {
        *out_idx = idx;
    }
    return true;
}

static uint8_t *ut_make_bulk(const char *prefix, int idx, int size)
{
    uint8_t *buf = malloc((size_t)size);
    if (!buf) {
        return NULL;
    }
    int off = snprintf((char *)buf, (size_t)size, "%s:%d:%d:", prefix, idx, size);
    for (int i = off; i < size; i++) {
        buf[i] = (uint8_t)((idx + i) & 0xff);
    }
    return buf;
}

/* ---------------- On-device local UT (no PC needed) ---------------- */

typedef struct {
    bool     used;
    bool     opened;
    bool     closed;
    uint16_t stream_id;
    char     label[32];
} ut_ch_rec_t;

typedef struct ut_local_peer {
    esp_peer_handle_t     peer;
    struct ut_local_peer *remote;
    volatile bool         running;
    volatile bool         stopped;
    volatile bool         connected;
    volatile bool         disconnected;
    volatile bool         dc_connected;
    volatile bool         dc_opened;
    volatile bool         got_warm_ack;
    volatile bool         got_quiet;
    volatile bool         got_quiet_ack;
    volatile int64_t      quiet_recv_ms;
    volatile int          bulk_ok_count;
    volatile int          bulk_bad_count;
    volatile int          audio_info_cnt;
    volatile int          video_info_cnt;
    esp_peer_audio_codec_t info_audio_codec;
    int                   info_audio_rate;
    int                   info_audio_ch;
    esp_peer_video_codec_t info_video_codec;
    volatile int          audio_rx_cnt;
    volatile int          audio_rx_ok;
    volatile int          audio_rx_bad;
    volatile int          video_rx_cnt;
    volatile int          video_rx_ok;
    volatile int          video_rx_bad;
    volatile int          jpeg_rx_ok;
    volatile int          pli_rx_cnt;
    volatile int          twcc_rx_cnt;
    volatile uint16_t     twcc_sent_pkts;
    volatile uint16_t     twcc_recv_pkts;
    volatile uint32_t     twcc_recved_size;
    volatile uint32_t     twcc_last_bitrate;
    volatile float        twcc_last_loss;
    volatile int          remb_rx_cnt;
    volatile uint32_t     remb_last_bps;
    volatile uint32_t     remb_last_ssrc;
    volatile int          failed_cnt;
    volatile int          new_conn_cnt;
    volatile int          track_aud_added;
    volatile int          track_aud_removed;
    volatile int          str_rx_cnt;
    volatile int          bin_rx_cnt;
    char                  last_str[128];
    uint8_t               last_bin[64];
    int                   last_bin_len;
    uint16_t              stream_id;
    ut_ch_rec_t           chs[4];
    char                  last_local_sdp[UT_SDP_BUF_SIZE];
    volatile bool         have_local_sdp;
    bool                  verify_audio_pattern;
    bool                  verify_h264_pattern;
    bool                  verify_jpeg;
    volatile bool         pause_sdp_forward;
    uint8_t               aud_tag;
    uint8_t               vid_tag;
} ut_local_peer_t;

static void ut_local_task(void *arg)
{
    ut_local_peer_t *p = (ut_local_peer_t *)arg;
    while (p->running) {
        esp_peer_main_loop(p->peer);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    p->stopped = true;
    vTaskDelete(NULL);
}

static int ut_local_on_state(esp_peer_state_t state, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (state == ESP_PEER_STATE_CONNECTED) {
        p->connected = true;
        p->disconnected = false;
    } else if (state == ESP_PEER_STATE_DATA_CHANNEL_CONNECTED) {
        p->dc_connected = true;
    } else if (state == ESP_PEER_STATE_DATA_CHANNEL_OPENED) {
        p->dc_opened = true;
    } else if (state == ESP_PEER_STATE_DISCONNECTED) {
        p->connected = false;
        p->disconnected = true;
    } else if (state == ESP_PEER_STATE_CONNECT_FAILED) {
        p->connected = false;
        p->disconnected = true;
        p->failed_cnt++;
    } else if (state == ESP_PEER_STATE_NEW_CONNECTION) {
        p->new_conn_cnt++;
    } else if (state == ESP_PEER_STATE_VIDEO_PLI_RECEIVED) {
        p->pli_rx_cnt++;
    } else if (state == ESP_PEER_STATE_REMOTE_AUDIO_TRACK_ADDED) {
        p->track_aud_added++;
    } else if (state == ESP_PEER_STATE_REMOTE_AUDIO_TRACK_REMOVED) {
        p->track_aud_removed++;
    }
    return 0;
}

static int ut_local_on_msg(esp_peer_msg_t *msg, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (msg->type == ESP_PEER_MSG_TYPE_SDP && msg->data && msg->size > 0) {
        int n = msg->size < UT_SDP_BUF_SIZE - 1 ? msg->size : UT_SDP_BUF_SIZE - 1;
        memcpy(p->last_local_sdp, msg->data, (size_t)n);
        p->last_local_sdp[n] = '\0';
        p->have_local_sdp = true;
        if (!p->pause_sdp_forward && p->remote && p->remote->peer) {
            return esp_peer_send_msg(p->remote->peer, msg);
        }
    }
    return 0;
}

static int ut_local_on_ch_open(esp_peer_data_channel_info_t *ch, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (ch) {
        p->stream_id = ch->stream_id;
        for (int i = 0; i < 4; i++) {
            if (!p->chs[i].used) {
                p->chs[i].used = true;
                p->chs[i].opened = true;
                p->chs[i].stream_id = ch->stream_id;
                if (ch->label) {
                    snprintf(p->chs[i].label, sizeof(p->chs[i].label), "%s", ch->label);
                }
                break;
            }
        }
    }
    p->dc_opened = true;
    return 0;
}

static int ut_local_on_ch_close(esp_peer_data_channel_info_t *ch, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (ch) {
        for (int i = 0; i < 4; i++) {
            if (p->chs[i].used &&
                (p->chs[i].stream_id == ch->stream_id ||
                 (ch->label && strcmp(p->chs[i].label, ch->label) == 0))) {
                p->chs[i].closed = true;
            }
        }
    }
    return 0;
}

static int ut_local_on_audio_info(esp_peer_audio_stream_info_t *info, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (info) {
        p->info_audio_codec = info->codec;
        p->info_audio_rate = info->sample_rate;
        p->info_audio_ch = info->channel;
    }
    p->audio_info_cnt++;
    return 0;
}

static int ut_local_on_video_info(esp_peer_video_stream_info_t *info, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (info) {
        p->info_video_codec = info->codec;
    }
    p->video_info_cnt++;
    return 0;
}

static int ut_local_on_audio(esp_peer_audio_frame_t *frame, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (!frame || !frame->data || frame->size <= 0) {
        return 0;
    }
    p->audio_rx_cnt++;
    if (p->verify_audio_pattern) {
        uint8_t exp = (uint8_t)(p->aud_tag ^ (uint8_t)(frame->pts & 0xff));
        bool ok = (frame->size >= 64);
        for (int i = 0; i < frame->size && ok; i++) {
            if (frame->data[i] != (uint8_t)(exp + (i & 0x0f))) {
                ok = false;
            }
        }
        if (ok) p->audio_rx_ok++;
        else p->audio_rx_bad++;
    }
    return 0;
}

static int ut_local_on_video(esp_peer_video_frame_t *frame, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (!frame || !frame->data || frame->size <= 0) {
        return 0;
    }
    p->video_rx_cnt++;
    if (p->verify_jpeg) {
        if (frame->size >= 600 && frame->data[0] == 0xff && frame->data[1] == 0xd8 &&
            frame->data[frame->size - 2] == 0xff && frame->data[frame->size - 1] == 0xd9) {
            p->jpeg_rx_ok++;
        } else {
            p->video_rx_bad++;
        }
    } else if (p->verify_h264_pattern) {
        bool ok = (frame->size >= 16 &&
                   frame->data[0] == 0x00 && frame->data[1] == 0x00 &&
                   frame->data[2] == 0x00 && frame->data[3] == 0x01 &&
                   (frame->data[4] == 0x65 || frame->data[4] == 0x41));
        for (int i = 5; i < frame->size && ok; i++) {
            if (frame->data[i] != (uint8_t)((p->vid_tag + i + (frame->pts & 0xff)) & 0xff)) {
                ok = false;
            }
        }
        if (ok) p->video_rx_ok++;
        else p->video_rx_bad++;
    }
    return 0;
}

static int ut_local_on_twcc(esp_peer_twcc_report_t *report, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    p->twcc_rx_cnt++;
    if (report) {
        p->twcc_sent_pkts += report->sent_packets;
        p->twcc_recv_pkts += report->recv_packets;
        p->twcc_recved_size += report->recved_size;
        p->twcc_last_bitrate = report->recv_bitrate;
        p->twcc_last_loss = report->lost_ratio;
    }
    return 0;
}

static int ut_local_on_remb(esp_peer_remb_report_t *report, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    p->remb_rx_cnt++;
    if (report) {
        p->remb_last_bps = report->bitrate;
        p->remb_last_ssrc = report->ssrc;
    }
    return 0;
}

static int ut_local_on_data(esp_peer_data_frame_t *frame, void *ctx)
{
    ut_local_peer_t *p = (ut_local_peer_t *)ctx;
    if (!frame || !frame->data || frame->size <= 0) {
        return 0;
    }
    if (frame->size >= 5 && memcmp(frame->data, "BULK:", 5) == 0) {
        int idx = -1;
        if (ut_verify_bulk(frame->data, frame->size, &idx)) {
            p->bulk_ok_count++;
        } else {
            p->bulk_bad_count++;
        }
        return 0;
    }
    if (frame->type == ESP_PEER_DATA_CHANNEL_DATA) {
        int n = frame->size < (int)sizeof(p->last_bin) ? frame->size : (int)sizeof(p->last_bin);
        memcpy(p->last_bin, frame->data, (size_t)n);
        p->last_bin_len = n;
        p->bin_rx_cnt++;
        return 0;
    }
    char msg[128];
    int copy = frame->size < (int)sizeof(msg) - 1 ? frame->size : (int)sizeof(msg) - 1;
    memcpy(msg, frame->data, (size_t)copy);
    msg[copy] = '\0';
    snprintf(p->last_str, sizeof(p->last_str), "%s", msg);
    p->str_rx_cnt++;

    if (strcmp(msg, "warm") == 0) {
        const char *ack = "ack:warm";
        esp_peer_data_frame_t f = {
            .type = ESP_PEER_DATA_CHANNEL_STRING,
            .stream_id = p->stream_id,
            .data = (uint8_t *)ack,
            .size = (int)strlen(ack),
        };
        esp_peer_send_data(p->peer, &f);
    } else if (strcmp(msg, "ack:warm") == 0) {
        p->got_warm_ack = true;
    } else if (strcmp(msg, "quiet-1500ms") == 0) {
        p->quiet_recv_ms = ut_now_ms();
        p->got_quiet = true;
        const char *ack = "ack:quiet-1500ms";
        esp_peer_data_frame_t f = {
            .type = ESP_PEER_DATA_CHANNEL_STRING,
            .stream_id = p->stream_id,
            .data = (uint8_t *)ack,
            .size = (int)strlen(ack),
        };
        esp_peer_send_data(p->peer, &f);
    } else if (strcmp(msg, "ack:quiet-1500ms") == 0) {
        p->got_quiet_ack = true;
    }
    return 0;
}

static void ut_close_peers(ut_local_peer_t *peers, int count)
{
    if (!peers) return;
    for (int i = 0; i < count; i++) {
        if (peers[i].running) {
            peers[i].running = false;
            while (!peers[i].stopped) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            peers[i].stopped = false;
        }
        if (peers[i].peer) {
            esp_peer_close(peers[i].peer);
            peers[i].peer = NULL;
        }
    }
    free(peers);
}

static int ut_start_two_peers(ut_local_peer_t **out_peers, esp_peer_cfg_t *cfgs,
                              esp_peer_default_cfg_t *dcfgs, bool wait_dc)
{
    ut_local_peer_t *peers = calloc(2, sizeof(ut_local_peer_t));
    if (!peers) return -1;
    peers[0].remote = &peers[1];
    peers[1].remote = &peers[0];

    for (int i = 0; i < 2; i++) {
        cfgs[i].role = (i == 0) ? ESP_PEER_ROLE_CONTROLLING : ESP_PEER_ROLE_CONTROLLED;
        cfgs[i].on_state = ut_local_on_state;
        cfgs[i].on_msg = ut_local_on_msg;
        cfgs[i].on_channel_open = ut_local_on_ch_open;
        cfgs[i].on_channel_close = ut_local_on_ch_close;
        cfgs[i].on_audio_info = ut_local_on_audio_info;
        cfgs[i].on_video_info = ut_local_on_video_info;
        cfgs[i].on_audio_data = ut_local_on_audio;
        cfgs[i].on_video_data = ut_local_on_video;
        cfgs[i].on_data = ut_local_on_data;
        cfgs[i].on_twcc = ut_local_on_twcc;
        cfgs[i].ctx = &peers[i];
        cfgs[i].extra_cfg = &dcfgs[i];
        cfgs[i].extra_size = sizeof(dcfgs[i]);
        if (esp_peer_open(&cfgs[i], esp_peer_get_default_impl(), &peers[i].peer) != ESP_PEER_ERR_NONE) {
            ut_close_peers(peers, 2);
            return -1;
        }
        peers[i].running = true;
        if (xTaskCreatePinnedToCore(ut_local_task, (i == 0) ? "ut_p0" : "ut_p1",
                                    12 * 1024, &peers[i], 5, NULL, i) != pdPASS) {
            peers[i].running = false;
            ut_close_peers(peers, 2);
            return -1;
        }
    }

    esp_peer_new_connection(peers[1].peer);
    esp_peer_new_connection(peers[0].peer);

    int64_t deadline = ut_now_ms() + 10000;
    while (ut_now_ms() < deadline) {
        bool ready = peers[0].connected && peers[1].connected;
        if (wait_dc) {
            ready = ready && peers[0].dc_opened && peers[1].dc_opened;
        }
        if (ready) {
            *out_peers = peers;
            return 0;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    ut_close_peers(peers, 2);
    return -1;
}

/* ---------------- Case 1: SCTP quiet (>1000ms) + bidirectional bulk ---------------- */
static int case_sctp_quiet_and_bulk(void)
{
    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 100, .data_ch_cfg = { .recv_cache_size = 16 * 1024, .send_cache_size = 16 * 1024 } },
        { .agent_recv_timeout = 100, .data_ch_cfg = { .recv_cache_size = 16 * 1024, .send_cache_size = 16 * 1024 } },
    };
    esp_peer_cfg_t cfgs[2] = {
        { .audio_dir = ESP_PEER_MEDIA_DIR_NONE, .video_dir = ESP_PEER_MEDIA_DIR_NONE, .enable_data_channel = true, .no_auto_reconnect = true },
        { .audio_dir = ESP_PEER_MEDIA_DIR_NONE, .video_dir = ESP_PEER_MEDIA_DIR_NONE, .enable_data_channel = true, .no_auto_reconnect = true },
    };
    if (ut_start_two_peers(&peers, cfgs, dcfgs, true) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_sctp_quiet_bulk connect timeout");
        return -1;
    }
    int ret = -1;
    const char *warm = "warm";
    esp_peer_data_frame_t wf = { .type = ESP_PEER_DATA_CHANNEL_STRING, .stream_id = peers[0].stream_id, .data = (uint8_t *)warm, .size = (int)strlen(warm) };
    esp_peer_send_data(peers[0].peer, &wf);
    int64_t deadline = ut_now_ms() + 3000;
    while (ut_now_ms() < deadline && !peers[0].got_warm_ack) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!peers[0].got_warm_ack) {
        ESP_LOGE(TAG, "[UT] FAIL case_sctp_quiet_bulk warm-up timeout");
        goto cleanup;
    }

    /* Issue #213: quiet > 1000 ms (old read_timeout), then send one message. */
    vTaskDelay(pdMS_TO_TICKS(1500));
    const char *qmsg = "quiet-1500ms";
    int64_t send_ms = ut_now_ms();
    esp_peer_data_frame_t qf = { .type = ESP_PEER_DATA_CHANNEL_STRING, .stream_id = peers[0].stream_id, .data = (uint8_t *)qmsg, .size = (int)strlen(qmsg) };
    esp_peer_send_data(peers[0].peer, &qf);

    deadline = ut_now_ms() + 3000;
    while (ut_now_ms() < deadline && !peers[0].got_quiet_ack) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    int64_t one_way_ms = peers[1].got_quiet ? (peers[1].quiet_recv_ms - send_ms) : -1;
    if (!peers[0].got_quiet_ack || one_way_ms < 0 || one_way_ms >= 250) {
        ESP_LOGE(TAG, "[UT] FAIL case_sctp_quiet_bulk ack=%d one_way_ms=%lld", peers[0].got_quiet_ack, (long long)one_way_ms);
        goto cleanup;
    }

    for (int k = 0; k < 4; k++) {
        uint8_t *b0 = ut_make_bulk("BULK", k, UT_LOCAL_BULK_SZ);
        uint8_t *b1 = ut_make_bulk("BULK", 10 + k, UT_LOCAL_BULK_SZ);
        if (!b0 || !b1) {
            free(b0);
            free(b1);
            goto cleanup;
        }
        esp_peer_data_frame_t f0 = { .type = ESP_PEER_DATA_CHANNEL_DATA, .stream_id = peers[0].stream_id, .data = b0, .size = UT_LOCAL_BULK_SZ };
        esp_peer_data_frame_t f1 = { .type = ESP_PEER_DATA_CHANNEL_DATA, .stream_id = peers[1].stream_id, .data = b1, .size = UT_LOCAL_BULK_SZ };
        esp_peer_send_data(peers[0].peer, &f0);
        esp_peer_send_data(peers[1].peer, &f1);
        free(b0);
        free(b1);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    deadline = ut_now_ms() + 5000;
    while (ut_now_ms() < deadline && (peers[0].bulk_ok_count < 4 || peers[1].bulk_ok_count < 4)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (peers[0].bulk_ok_count != 4 || peers[1].bulk_ok_count != 4 ||
        peers[0].bulk_bad_count || peers[1].bulk_bad_count) {
        ESP_LOGE(TAG, "[UT] FAIL case_sctp_quiet_bulk ok=%d/%d bad=%d/%d",
                 peers[0].bulk_ok_count, peers[1].bulk_ok_count,
                 peers[0].bulk_bad_count, peers[1].bulk_bad_count);
        goto cleanup;
    }
    ESP_LOGI(TAG, "[UT] PASS case_sctp_quiet_bulk one_way_ms=%lld bulk=4x4KB", (long long)one_way_ms);
    ret = 0;

cleanup:
    ut_close_peers(peers, 2);
    return ret;
}

static void fill_audio_pattern(uint8_t *buf, int len, uint8_t tag, uint32_t pts)
{
    uint8_t base = (uint8_t)(tag ^ (uint8_t)(pts & 0xff));
    for (int i = 0; i < len; i++) {
        buf[i] = (uint8_t)(base + (i & 0x0f));
    }
}

static void fill_h264_pattern(uint8_t *buf, int len, uint8_t nalu_hdr, uint8_t tag, uint32_t pts)
{
    buf[0] = 0x00; buf[1] = 0x00; buf[2] = 0x00; buf[3] = 0x01;
    buf[4] = nalu_hdr;
    for (int i = 5; i < len; i++) {
        buf[i] = (uint8_t)((tag + i + (pts & 0xff)) & 0xff);
    }
}

/* ---------------- Case 2: Audio/Video Codecs (G711A/U, H264 FU-A, MJPEG, codec_caps) ---------------- */
static int case_audio_video_codecs_and_caps(void)
{
    /* Part A: Bidirectional G.711A + H.264 (single NAL + >1500B FU-A) + codec_caps */
    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50, .rtp_cfg = { .send_pool_size = 32 * 1024, .send_queue_num = 32 } },
        { .agent_recv_timeout = 50, .rtp_cfg = { .send_pool_size = 32 * 1024, .send_queue_num = 32 } },
    };
    esp_peer_cfg_t cfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .codec_caps = ESP_PEER_CAPS_AUD_G711A | ESP_PEER_CAPS_AUD_G711U | ESP_PEER_CAPS_VID_H264 | ESP_PEER_CAPS_VID_MJPEG,
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .codec_caps = ESP_PEER_CAPS_AUD_G711A | ESP_PEER_CAPS_AUD_G711U | ESP_PEER_CAPS_VID_H264 | ESP_PEER_CAPS_VID_MJPEG,
            .no_auto_reconnect = true,
        },
    };
    if (ut_start_two_peers(&peers, cfgs, dcfgs, false) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_codecs_caps partA connect");
        return -1;
    }
    int ret = -1;
    peers[0].verify_audio_pattern = peers[1].verify_audio_pattern = true;
    peers[0].verify_h264_pattern = peers[1].verify_h264_pattern = true;
    peers[0].aud_tag = 0x22; peers[1].aud_tag = 0x11; /* peer0 expects peer1's tag, vice versa */
    peers[0].vid_tag = 0x44; peers[1].vid_tag = 0x33;

    uint8_t pcm[160];
    uint8_t *h264 = malloc(2200);
    if (!h264) goto cleanup_a;

    for (int i = 0; i < 5; i++) {
        fill_audio_pattern(pcm, sizeof(pcm), 0x11, (uint32_t)i);
        esp_peer_audio_frame_t af0 = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[0].peer, &af0);

        fill_audio_pattern(pcm, sizeof(pcm), 0x22, (uint32_t)i);
        esp_peer_audio_frame_t af1 = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[1].peer, &af1);

        int vlen = (i == 2) ? 2200 : 256; /* frame 2 exercises H.264 FU-A multi-packet fragmentation */
        uint8_t nalu = (i % 2 == 0) ? 0x65 : 0x41;
        fill_h264_pattern(h264, vlen, nalu, 0x33, (uint32_t)i);
        esp_peer_video_frame_t vf0 = { .pts = (uint32_t)i, .data = h264, .size = vlen };
        esp_peer_send_video(peers[0].peer, &vf0);

        fill_h264_pattern(h264, vlen, nalu, 0x44, (uint32_t)i);
        esp_peer_video_frame_t vf1 = { .pts = (uint32_t)i, .data = h264, .size = vlen };
        esp_peer_send_video(peers[1].peer, &vf1);
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    free(h264);

    int64_t dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl &&
           (peers[0].audio_rx_ok < 3 || peers[1].audio_rx_ok < 3 ||
            peers[0].video_rx_ok < 2 || peers[1].video_rx_ok < 2)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (peers[0].audio_rx_ok < 3 || peers[1].audio_rx_ok < 3 ||
        peers[0].video_rx_ok < 2 || peers[1].video_rx_ok < 2 ||
        peers[0].audio_rx_bad || peers[1].audio_rx_bad ||
        peers[0].video_rx_bad || peers[1].video_rx_bad ||
        peers[0].audio_info_cnt == 0 || peers[1].audio_info_cnt == 0 ||
        peers[0].video_info_cnt == 0 || peers[1].video_info_cnt == 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_codecs_caps partA aok=%d/%d vok=%d/%d bad=%d/%d/%d/%d info=%d/%d/%d/%d",
                 peers[0].audio_rx_ok, peers[1].audio_rx_ok,
                 peers[0].video_rx_ok, peers[1].video_rx_ok,
                 peers[0].audio_rx_bad, peers[1].audio_rx_bad,
                 peers[0].video_rx_bad, peers[1].video_rx_bad,
                 peers[0].audio_info_cnt, peers[1].audio_info_cnt,
                 peers[0].video_info_cnt, peers[1].video_info_cnt);
        goto cleanup_a;
    }
    ut_close_peers(peers, 2);
    peers = NULL;

    /* Part B: Asymmetric codecs via codec_caps (Peer 0 sends G711U+MJPEG, Peer 1 sends G711A+H264) */
    esp_peer_cfg_t acfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711U, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_MJPEG, .width = 16, .height = 16, .fps = 10 },
            .codec_caps = ESP_PEER_CAPS_AUD_G711A | ESP_PEER_CAPS_AUD_G711U | ESP_PEER_CAPS_VID_H264 | ESP_PEER_CAPS_VID_MJPEG,
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .codec_caps = ESP_PEER_CAPS_AUD_G711A | ESP_PEER_CAPS_AUD_G711U | ESP_PEER_CAPS_VID_H264 | ESP_PEER_CAPS_VID_MJPEG,
            .no_auto_reconnect = true,
        },
    };
    if (ut_start_two_peers(&peers, acfgs, dcfgs, false) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_codecs_caps partB connect");
        return -1;
    }
    peers[0].verify_audio_pattern = peers[1].verify_audio_pattern = true;
    peers[0].verify_h264_pattern = true;  peers[0].vid_tag = 0x66;
    peers[1].verify_jpeg = true;
    peers[0].aud_tag = 0x55; peers[1].aud_tag = 0x77;

    uint8_t h264_small[200];
    for (int i = 0; i < 4; i++) {
        fill_audio_pattern(pcm, sizeof(pcm), 0x77, (uint32_t)i);
        esp_peer_audio_frame_t af0 = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[0].peer, &af0);

        fill_audio_pattern(pcm, sizeof(pcm), 0x55, (uint32_t)i);
        esp_peer_audio_frame_t af1 = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[1].peer, &af1);

        esp_peer_video_frame_t vf0 = { .pts = (uint32_t)i, .data = (uint8_t *)ut_tiny16_jpg, .size = (int)sizeof(ut_tiny16_jpg) };
        esp_peer_send_video(peers[0].peer, &vf0);

        fill_h264_pattern(h264_small, sizeof(h264_small), 0x65, 0x66, (uint32_t)i);
        esp_peer_video_frame_t vf1 = { .pts = (uint32_t)i, .data = h264_small, .size = sizeof(h264_small) };
        esp_peer_send_video(peers[1].peer, &vf1);
        vTaskDelay(pdMS_TO_TICKS(25));
    }

    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl &&
           (peers[0].audio_rx_ok < 2 || peers[1].audio_rx_ok < 2 ||
            peers[0].video_rx_ok < 2 || peers[1].jpeg_rx_ok < 2)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (peers[0].audio_rx_ok < 2 || peers[1].audio_rx_ok < 2 ||
        peers[0].video_rx_ok < 2 || peers[1].jpeg_rx_ok < 2 ||
        peers[0].info_audio_codec != ESP_PEER_AUDIO_CODEC_G711A ||
        peers[1].info_audio_codec != ESP_PEER_AUDIO_CODEC_G711U ||
        peers[0].info_video_codec != ESP_PEER_VIDEO_CODEC_H264 ||
        peers[1].info_video_codec != ESP_PEER_VIDEO_CODEC_MJPEG) {
        ESP_LOGE(TAG, "[UT] FAIL case_codecs_caps partB aok=%d/%d h264=%d jpeg=%d info=(%d,%d)/(%d,%d)",
                 peers[0].audio_rx_ok, peers[1].audio_rx_ok,
                 peers[0].video_rx_ok, peers[1].jpeg_rx_ok,
                 (int)peers[0].info_audio_codec, (int)peers[0].info_video_codec,
                 (int)peers[1].info_audio_codec, (int)peers[1].info_video_codec);
        goto cleanup_a;
    }
    ut_close_peers(peers, 2);
    peers = NULL;

    /* Part C: Bidirectional Opus opaque RTP (PT 111) + on_audio_info 48000/2 */
    esp_peer_cfg_t ocfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_NONE,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_OPUS, .sample_rate = 48000, .channel = 2 },
            .codec_caps = ESP_PEER_CAPS_AUD_OPUS,
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_NONE,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_OPUS, .sample_rate = 48000, .channel = 2 },
            .codec_caps = ESP_PEER_CAPS_AUD_OPUS,
            .no_auto_reconnect = true,
        },
    };
    if (ut_start_two_peers(&peers, ocfgs, dcfgs, false) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_codecs_caps partC opus connect");
        return -1;
    }
    peers[0].verify_audio_pattern = peers[1].verify_audio_pattern = true;
    peers[0].aud_tag = 0xA1;
    peers[1].aud_tag = 0xB2;

    uint8_t opus_frame[96];
    for (int i = 0; i < 8; i++) {
        uint32_t pts = (uint32_t)(i * 20);
        fill_audio_pattern(opus_frame, sizeof(opus_frame), 0xB2, pts);
        esp_peer_audio_frame_t af0 = { .pts = pts, .data = opus_frame, .size = (int)sizeof(opus_frame) };
        esp_peer_send_audio(peers[0].peer, &af0);

        fill_audio_pattern(opus_frame, sizeof(opus_frame), 0xA1, pts);
        esp_peer_audio_frame_t af1 = { .pts = pts, .data = opus_frame, .size = (int)sizeof(opus_frame) };
        esp_peer_send_audio(peers[1].peer, &af1);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (peers[0].audio_rx_ok < 5 || peers[1].audio_rx_ok < 5)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (peers[0].audio_rx_ok < 5 || peers[1].audio_rx_ok < 5 ||
        peers[0].audio_rx_bad || peers[1].audio_rx_bad ||
        peers[0].info_audio_codec != ESP_PEER_AUDIO_CODEC_OPUS ||
        peers[1].info_audio_codec != ESP_PEER_AUDIO_CODEC_OPUS ||
        peers[0].info_audio_rate != 48000 || peers[1].info_audio_rate != 48000 ||
        peers[0].info_audio_ch != 2 || peers[1].info_audio_ch != 2) {
        ESP_LOGE(TAG, "[UT] FAIL case_codecs_caps partC opus aok=%d/%d bad=%d/%d codec=%d/%d rate=%d/%d ch=%d/%d",
                 peers[0].audio_rx_ok, peers[1].audio_rx_ok,
                 peers[0].audio_rx_bad, peers[1].audio_rx_bad,
                 (int)peers[0].info_audio_codec, (int)peers[1].info_audio_codec,
                 peers[0].info_audio_rate, peers[1].info_audio_rate,
                 peers[0].info_audio_ch, peers[1].info_audio_ch);
        goto cleanup_a;
    }

    /* Near-MTU Opus payload must round-trip without corruption */
    peers[0].audio_rx_ok = peers[1].audio_rx_ok = 0;
    peers[0].audio_rx_bad = peers[1].audio_rx_bad = 0;
    uint8_t *large = malloc(1100);
    if (!large) {
        goto cleanup_a;
    }
    for (int i = 0; i < 3; i++) {
        uint32_t pts = (uint32_t)(200 + i * 20);
        fill_audio_pattern(large, 1100, 0xB2, pts);
        esp_peer_audio_frame_t af = { .pts = pts, .data = large, .size = 1100 };
        esp_peer_send_audio(peers[0].peer, &af);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    free(large);
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && peers[1].audio_rx_ok < 2) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (peers[1].audio_rx_ok < 2 || peers[1].audio_rx_bad) {
        ESP_LOGE(TAG, "[UT] FAIL case_codecs_caps partC large opus aok=%d bad=%d",
                 peers[1].audio_rx_ok, peers[1].audio_rx_bad);
        goto cleanup_a;
    }

    ESP_LOGI(TAG, "[UT] PASS case_audio_video_codecs G711A/U + H264(FUA) + MJPEG + Opus + codec_caps");
    ret = 0;

cleanup_a:
    ut_close_peers(peers, 2);
    return ret;
}

/* ---------------- Case 3: RTP Transformer (In-place XOR + Out-of-place trailer + Disable) ---------------- */
typedef struct {
    volatile int tx_inplace_cnt;
    volatile int rx_inplace_cnt;
    volatile int tx_oop_cnt;
    volatile int rx_oop_cnt;
    volatile int rx_bad_trailer;
} ut_xform_stats_t;

static int rtp_hdr_len(const uint8_t *pkt, uint32_t size)
{
    if (!pkt || size < 12) return -1;
    uint8_t cc = pkt[0] & 0x0f;
    bool ext = (pkt[0] & 0x10) != 0;
    uint32_t off = 12u + (uint32_t)cc * 4u;
    if (off > size) return -1;
    if (ext) {
        if (off + 4 > size) return -1;
        uint16_t ext_words = ((uint16_t)pkt[off + 2] << 8) | pkt[off + 3];
        off += 4u + (uint32_t)ext_words * 4u;
        if (off > size) return -1;
    }
    return (int)off;
}

static int xform_inplace_get_size(esp_peer_rtp_frame_t *frame, bool *in_place, void *ctx)
{
    (void)ctx;
    *in_place = true;
    frame->encoded_size = frame->orig_size;
    return 0;
}

static int xform_inplace_tx(esp_peer_rtp_frame_t *frame, void *ctx)
{
    ut_xform_stats_t *st = (ut_xform_stats_t *)ctx;
    int hlen = rtp_hdr_len(frame->orig_data, frame->orig_size);
    if (hlen < 0) return -1;
    for (uint32_t i = (uint32_t)hlen; i < frame->orig_size; i++) {
        frame->encoded_data[i] = frame->orig_data[i] ^ 0x5a;
    }
    frame->encoded_size = frame->orig_size;
    st->tx_inplace_cnt++;
    return 0;
}

static int xform_inplace_rx(esp_peer_rtp_frame_t *frame, void *ctx)
{
    ut_xform_stats_t *st = (ut_xform_stats_t *)ctx;
    int hlen = rtp_hdr_len(frame->orig_data, frame->orig_size);
    if (hlen < 0) return -1;
    for (uint32_t i = (uint32_t)hlen; i < frame->orig_size; i++) {
        frame->encoded_data[i] = frame->orig_data[i] ^ 0x5a;
    }
    frame->encoded_size = frame->orig_size;
    st->rx_inplace_cnt++;
    return 0;
}

static int xform_oop_tx_get_size(esp_peer_rtp_frame_t *frame, bool *in_place, void *ctx)
{
    (void)ctx;
    *in_place = false;
    frame->encoded_size = frame->orig_size + 4;
    return 0;
}

static int xform_oop_tx(esp_peer_rtp_frame_t *frame, void *ctx)
{
    ut_xform_stats_t *st = (ut_xform_stats_t *)ctx;
    int hlen = rtp_hdr_len(frame->orig_data, frame->orig_size);
    if (hlen < 0 || !frame->encoded_data) return -1;
    memcpy(frame->encoded_data, frame->orig_data, (size_t)hlen);
    for (uint32_t i = (uint32_t)hlen; i < frame->orig_size; i++) {
        frame->encoded_data[i] = frame->orig_data[i] ^ 0x3c;
    }
    frame->encoded_data[frame->orig_size + 0] = 0xa5;
    frame->encoded_data[frame->orig_size + 1] = 0x5a;
    frame->encoded_data[frame->orig_size + 2] = 0xbe;
    frame->encoded_data[frame->orig_size + 3] = 0xef;
    frame->encoded_size = frame->orig_size + 4;
    st->tx_oop_cnt++;
    return 0;
}

static int xform_oop_rx_get_size(esp_peer_rtp_frame_t *frame, bool *in_place, void *ctx)
{
    (void)ctx;
    if (frame->orig_size < 16) return -1;
    *in_place = false;
    frame->encoded_size = frame->orig_size - 4;
    return 0;
}

static int xform_oop_rx(esp_peer_rtp_frame_t *frame, void *ctx)
{
    ut_xform_stats_t *st = (ut_xform_stats_t *)ctx;
    if (frame->orig_size < 16 || !frame->encoded_data) return -1;
    uint32_t base_len = frame->orig_size - 4;
    if (frame->orig_data[base_len + 0] != 0xa5 || frame->orig_data[base_len + 1] != 0x5a ||
        frame->orig_data[base_len + 2] != 0xbe || frame->orig_data[base_len + 3] != 0xef) {
        st->rx_bad_trailer++;
        return -1;
    }
    int hlen = rtp_hdr_len(frame->orig_data, base_len);
    if (hlen < 0) return -1;
    memcpy(frame->encoded_data, frame->orig_data, (size_t)hlen);
    for (uint32_t i = (uint32_t)hlen; i < base_len; i++) {
        frame->encoded_data[i] = frame->orig_data[i] ^ 0x3c;
    }
    frame->encoded_size = base_len;
    st->rx_oop_cnt++;
    return 0;
}

static int ut_wait_connected(ut_local_peer_t *peers, bool wait_dc, int timeout_ms)
{
    int64_t deadline = ut_now_ms() + timeout_ms;
    while (ut_now_ms() < deadline) {
        bool ready = peers[0].connected && peers[1].connected;
        if (wait_dc) {
            ready = ready && peers[0].dc_opened && peers[1].dc_opened;
        }
        if (ready) {
            return 0;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return -1;
}

static int ut_reconnect_peers(ut_local_peer_t *peers, bool wait_dc)
{
    esp_peer_disconnect(peers[0].peer);
    esp_peer_disconnect(peers[1].peer);
    int64_t dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (!peers[0].disconnected || !peers[1].disconnected)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    peers[0].connected = peers[1].connected = false;
    peers[0].dc_opened = peers[1].dc_opened = false;
    esp_peer_new_connection(peers[1].peer);
    esp_peer_new_connection(peers[0].peer);
    return ut_wait_connected(peers, wait_dc, 8000);
}

static int case_rtp_transformer(void)
{
    ut_local_peer_t *peers = calloc(2, sizeof(ut_local_peer_t));
    if (!peers) return -1;
    peers[0].remote = &peers[1];
    peers[1].remote = &peers[0];

    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50, .keep_role = true, .rtp_cfg = { .send_pool_size = 32 * 1024, .send_queue_num = 32 } },
        { .agent_recv_timeout = 50, .keep_role = true, .rtp_cfg = { .send_pool_size = 32 * 1024, .send_queue_num = 32 } },
    };
    esp_peer_cfg_t cfgs[2] = {
        {
            .role = ESP_PEER_ROLE_CONTROLLING,
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .no_auto_reconnect = true,
        },
        {
            .role = ESP_PEER_ROLE_CONTROLLED,
            .audio_dir = ESP_PEER_MEDIA_DIR_RECV_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_RECV_ONLY,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .no_auto_reconnect = true,
        },
    };
    for (int i = 0; i < 2; i++) {
        cfgs[i].on_state = ut_local_on_state;
        cfgs[i].on_msg = ut_local_on_msg;
        cfgs[i].on_audio_data = ut_local_on_audio;
        cfgs[i].on_video_data = ut_local_on_video;
        cfgs[i].ctx = &peers[i];
        cfgs[i].extra_cfg = &dcfgs[i];
        cfgs[i].extra_size = sizeof(dcfgs[i]);
        if (esp_peer_open(&cfgs[i], esp_peer_get_default_impl(), &peers[i].peer) != ESP_PEER_ERR_NONE) {
            ut_close_peers(peers, 2);
            return -1;
        }
        peers[i].running = true;
        if (xTaskCreatePinnedToCore(ut_local_task, (i == 0) ? "ut_p0" : "ut_p1",
                                    12 * 1024, &peers[i], 5, NULL, i) != pdPASS) {
            peers[i].running = false;
            ut_close_peers(peers, 2);
            return -1;
        }
    }

    int ret = -1;
    ut_xform_stats_t st = {0};
    peers[1].verify_audio_pattern = true;
    peers[1].verify_h264_pattern = true;
    peers[1].aud_tag = 0x81;
    peers[1].vid_tag = 0x91;

    uint8_t pcm[128];
    uint8_t h264[240];

    /* Sub-case A: In-place XOR transform (must be set before connecting) */
    esp_peer_rtp_transform_cb_t cb_in_tx = { .get_encoded_size = xform_inplace_get_size, .transform = xform_inplace_tx };
    esp_peer_rtp_transform_cb_t cb_in_rx = { .get_encoded_size = xform_inplace_get_size, .transform = xform_inplace_rx };
    if (esp_peer_set_rtp_transformer(peers[0].peer, ESP_PEER_RTP_TRANSFORM_ROLE_SENDER, &cb_in_tx, &st) != ESP_PEER_ERR_NONE ||
        esp_peer_set_rtp_transformer(peers[1].peer, ESP_PEER_RTP_TRANSFORM_ROLE_RECEIVER, &cb_in_rx, &st) != ESP_PEER_ERR_NONE) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer set in-place");
        goto cleanup;
    }
    esp_peer_new_connection(peers[1].peer);
    esp_peer_new_connection(peers[0].peer);
    if (ut_wait_connected(peers, false, 10000) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer connect A");
        goto cleanup;
    }
    /* Calling set_rtp_transformer while CONNECTED must return ESP_PEER_ERR_WRONG_STATE */
    if (esp_peer_set_rtp_transformer(peers[0].peer, ESP_PEER_RTP_TRANSFORM_ROLE_SENDER, &cb_in_tx, &st) != ESP_PEER_ERR_WRONG_STATE) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer connected guard");
        goto cleanup;
    }

    for (int i = 0; i < 5; i++) {
        fill_audio_pattern(pcm, sizeof(pcm), 0x81, (uint32_t)i);
        esp_peer_audio_frame_t af = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[0].peer, &af);
        fill_h264_pattern(h264, sizeof(h264), (i == 0) ? 0x65 : 0x41, 0x91, (uint32_t)i);
        esp_peer_video_frame_t vf = { .pts = (uint32_t)i, .data = h264, .size = sizeof(h264) };
        esp_peer_send_video(peers[0].peer, &vf);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    int64_t dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (st.tx_inplace_cnt < 8 || st.rx_inplace_cnt < 8 ||
        peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3 ||
        peers[1].audio_rx_bad || peers[1].video_rx_bad) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer in-place tx=%d rx=%d aok=%d vok=%d bad=%d/%d",
                 st.tx_inplace_cnt, st.rx_inplace_cnt, peers[1].audio_rx_ok, peers[1].video_rx_ok,
                 peers[1].audio_rx_bad, peers[1].video_rx_bad);
        goto cleanup;
    }

    /* Sub-case B: Disconnect, set out-of-place (+4 byte trailer) transform, reconnect */
    esp_peer_disconnect(peers[0].peer);
    esp_peer_disconnect(peers[1].peer);
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (!peers[0].disconnected || !peers[1].disconnected)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    peers[0].connected = peers[1].connected = false;
    peers[1].audio_rx_ok = 0;
    peers[1].video_rx_ok = 0;
    esp_peer_rtp_transform_cb_t cb_oop_tx = { .get_encoded_size = xform_oop_tx_get_size, .transform = xform_oop_tx };
    esp_peer_rtp_transform_cb_t cb_oop_rx = { .get_encoded_size = xform_oop_rx_get_size, .transform = xform_oop_rx };
    if (esp_peer_set_rtp_transformer(peers[0].peer, ESP_PEER_RTP_TRANSFORM_ROLE_SENDER, &cb_oop_tx, &st) != ESP_PEER_ERR_NONE ||
        esp_peer_set_rtp_transformer(peers[1].peer, ESP_PEER_RTP_TRANSFORM_ROLE_RECEIVER, &cb_oop_rx, &st) != ESP_PEER_ERR_NONE) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer set out-of-place");
        goto cleanup;
    }
    esp_peer_new_connection(peers[1].peer);
    esp_peer_new_connection(peers[0].peer);
    if (ut_wait_connected(peers, false, 8000) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer reconnect B");
        goto cleanup;
    }
    for (int i = 10; i < 15; i++) {
        fill_audio_pattern(pcm, sizeof(pcm), 0x81, (uint32_t)i);
        esp_peer_audio_frame_t af = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[0].peer, &af);
        fill_h264_pattern(h264, sizeof(h264), (i == 10) ? 0x65 : 0x41, 0x91, (uint32_t)i);
        esp_peer_video_frame_t vf = { .pts = (uint32_t)i, .data = h264, .size = sizeof(h264) };
        esp_peer_send_video(peers[0].peer, &vf);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (st.tx_oop_cnt < 8 || st.rx_oop_cnt < 8 || st.rx_bad_trailer ||
        peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3 ||
        peers[1].audio_rx_bad || peers[1].video_rx_bad) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer oop tx=%d rx=%d bad_trl=%d aok=%d vok=%d",
                 st.tx_oop_cnt, st.rx_oop_cnt, st.rx_bad_trailer,
                 peers[1].audio_rx_ok, peers[1].video_rx_ok);
        goto cleanup;
    }

    /* Sub-case C: Disconnect, disable transformer (NULL), reconnect -> pass-through */
    int prev_tx = st.tx_oop_cnt;
    int prev_rx = st.rx_oop_cnt;
    esp_peer_disconnect(peers[0].peer);
    esp_peer_disconnect(peers[1].peer);
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (!peers[0].disconnected || !peers[1].disconnected)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    peers[0].connected = peers[1].connected = false;
    peers[1].audio_rx_ok = 0;
    peers[1].video_rx_ok = 0;
    esp_peer_set_rtp_transformer(peers[0].peer, ESP_PEER_RTP_TRANSFORM_ROLE_SENDER, NULL, NULL);
    esp_peer_set_rtp_transformer(peers[1].peer, ESP_PEER_RTP_TRANSFORM_ROLE_RECEIVER, NULL, NULL);
    esp_peer_new_connection(peers[1].peer);
    esp_peer_new_connection(peers[0].peer);
    if (ut_wait_connected(peers, false, 8000) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer reconnect C");
        goto cleanup;
    }
    for (int i = 20; i < 25; i++) {
        fill_audio_pattern(pcm, sizeof(pcm), 0x81, (uint32_t)i);
        esp_peer_audio_frame_t af = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[0].peer, &af);
        fill_h264_pattern(h264, sizeof(h264), (i == 20) ? 0x65 : 0x41, 0x91, (uint32_t)i);
        esp_peer_video_frame_t vf = { .pts = (uint32_t)i, .data = h264, .size = sizeof(h264) };
        esp_peer_send_video(peers[0].peer, &vf);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (st.tx_oop_cnt != prev_tx || st.rx_oop_cnt != prev_rx ||
        peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3) {
        ESP_LOGE(TAG, "[UT] FAIL case_rtp_transformer disable aok=%d vok=%d", peers[1].audio_rx_ok, peers[1].video_rx_ok);
        goto cleanup;
    }

    ESP_LOGI(TAG, "[UT] PASS case_rtp_transformer in_place=%d/%d oop=%d/%d",
             st.tx_inplace_cnt, st.rx_inplace_cnt, st.tx_oop_cnt, st.rx_oop_cnt);
    ret = 0;

cleanup:
    ut_close_peers(peers, 2);
    return ret;
}

static uint16_t find_ch_sid(ut_local_peer_t *p, const char *label)
{
    for (int i = 0; i < 4; i++) {
        if (p->chs[i].used && strcmp(p->chs[i].label, label) == 0) {
            return p->chs[i].stream_id;
        }
    }
    return 0;
}

static bool is_ch_closed(ut_local_peer_t *p, const char *label)
{
    for (int i = 0; i < 4; i++) {
        if (p->chs[i].used && strcmp(p->chs[i].label, label) == 0 && p->chs[i].closed) {
            return true;
        }
    }
    return false;
}

/* ---------------- Case 4: Manual DataChannels, Reliable vs Partial-Reliable, Binary & String, Close ---------------- */
static int case_data_channels_api(void)
{
    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50, .data_ch_cfg = { .recv_cache_size = 16 * 1024, .send_cache_size = 16 * 1024 } },
        { .agent_recv_timeout = 50, .data_ch_cfg = { .recv_cache_size = 16 * 1024, .send_cache_size = 16 * 1024 } },
    };
    esp_peer_cfg_t cfgs[2] = {
        { .audio_dir = ESP_PEER_MEDIA_DIR_NONE, .video_dir = ESP_PEER_MEDIA_DIR_NONE, .enable_data_channel = true, .manual_ch_create = true, .no_auto_reconnect = true },
        { .audio_dir = ESP_PEER_MEDIA_DIR_NONE, .video_dir = ESP_PEER_MEDIA_DIR_NONE, .enable_data_channel = true, .manual_ch_create = true, .no_auto_reconnect = true },
    };
    if (ut_start_two_peers(&peers, cfgs, dcfgs, false) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels connect");
        return -1;
    }
    int ret = -1;
    int64_t dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (!peers[0].dc_connected || !peers[1].dc_connected)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!peers[0].dc_connected || !peers[1].dc_connected || peers[0].dc_opened || peers[1].dc_opened) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels manual_ch_create pre-open dc_conn=%d/%d opened=%d/%d",
                 peers[0].dc_connected, peers[1].dc_connected, peers[0].dc_opened, peers[1].dc_opened);
        goto cleanup;
    }

    esp_peer_data_channel_cfg_t ch1 = { .type = ESP_PEER_DATA_CHANNEL_RELIABLE, .ordered = true, .label = "rel-ctrl" };
    esp_peer_data_channel_cfg_t ch2 = { .type = ESP_PEER_DATA_CHANNEL_PARTIAL_RELIABLE_RETX, .ordered = false, .label = "unrel-retx", .max_retransmit_count = 2 };
    if (esp_peer_create_data_channel(peers[0].peer, &ch1) != ESP_PEER_ERR_NONE ||
        esp_peer_create_data_channel(peers[0].peer, &ch2) != ESP_PEER_ERR_NONE) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels create");
        goto cleanup;
    }
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl &&
           (!find_ch_sid(&peers[0], "rel-ctrl") || !find_ch_sid(&peers[1], "rel-ctrl") ||
            !find_ch_sid(&peers[0], "unrel-retx") || !find_ch_sid(&peers[1], "unrel-retx"))) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    uint16_t sid_rel0 = find_ch_sid(&peers[0], "rel-ctrl");
    uint16_t sid_rel1 = find_ch_sid(&peers[1], "rel-ctrl");
    uint16_t sid_unr0 = find_ch_sid(&peers[0], "unrel-retx");
    uint16_t sid_unr1 = find_ch_sid(&peers[1], "unrel-retx");
    if (!sid_rel0 || !sid_rel1 || !sid_unr0 || !sid_unr1 || sid_rel0 == sid_unr0) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels open sids=(%u,%u)/(%u,%u)", sid_rel0, sid_rel1, sid_unr0, sid_unr1);
        goto cleanup;
    }

    const char *smsg = "hello-rel";
    uint8_t bmsg[16] = { 0x10, 0x20, 0x30, 0x40, 0xaa, 0xbb, 0xcc, 0xdd, 1, 2, 3, 4, 5, 6, 7, 8 };
    esp_peer_data_frame_t sf = { .type = ESP_PEER_DATA_CHANNEL_STRING, .stream_id = sid_rel0, .data = (uint8_t *)smsg, .size = (int)strlen(smsg) };
    esp_peer_data_frame_t bf = { .type = ESP_PEER_DATA_CHANNEL_DATA, .stream_id = sid_unr1, .data = bmsg, .size = sizeof(bmsg) };
    esp_peer_send_data(peers[0].peer, &sf);
    esp_peer_send_data(peers[1].peer, &bf);

    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (peers[1].str_rx_cnt == 0 || peers[0].bin_rx_cnt == 0)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (peers[1].str_rx_cnt == 0 || strcmp(peers[1].last_str, smsg) != 0 ||
        peers[0].bin_rx_cnt == 0 || peers[0].last_bin_len != sizeof(bmsg) ||
        memcmp(peers[0].last_bin, bmsg, sizeof(bmsg)) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels payload str=%s bin=%d", peers[1].last_str, peers[0].bin_rx_cnt);
        goto cleanup;
    }

    if (esp_peer_close_data_channel(peers[0].peer, "rel-ctrl") < 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels close_data_channel p0");
        goto cleanup;
    }
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && !is_ch_closed(&peers[0], "rel-ctrl")) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (esp_peer_close_data_channel(peers[1].peer, "rel-ctrl") < 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels close_data_channel p1");
        goto cleanup;
    }
    dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl && (!is_ch_closed(&peers[0], "rel-ctrl") || !is_ch_closed(&peers[1], "rel-ctrl"))) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!is_ch_closed(&peers[0], "rel-ctrl") || !is_ch_closed(&peers[1], "rel-ctrl")) {
        ESP_LOGE(TAG, "[UT] FAIL case_data_channels close event timeout");
        goto cleanup;
    }

    ESP_LOGI(TAG, "[UT] PASS case_data_channels_api manual+rel+unrel+bin+close");
    ret = 0;

cleanup:
    ut_close_peers(peers, 2);
    return ret;
}

/* ---------------- Case 5: Directions, TWCC, PLI, ICE-lite, Query, Disconnect/Reconnect ---------------- */
static int case_directions_twcc_pli_lite_reconnect(void)
{
    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        {
            .agent_recv_timeout = 50,
            .keep_role = true,
            .rtp_cfg = { .send_pool_size = 32 * 1024, .send_queue_num = 32 },
            .twcc_cfg = { .enable = true, .send_period = 80, .history_size = 64 },
        },
        {
            .agent_recv_timeout = 50,
            .keep_role = true,
            .ice_use_lite_mode = true,
            .rtp_cfg = { .video_recv_jitter = { .cache_size = 32 * 1024, .pli_send_interval = 120 }, .send_pool_size = 16 * 1024 },
            .twcc_cfg = { .enable = true, .send_period = 80, .history_size = 64 },
        },
    };
    esp_peer_cfg_t cfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_RECV_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_RECV_ONLY,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
    };
    if (ut_start_two_peers(&peers, cfgs, dcfgs, true) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_twcc_pli_lite connect");
        return -1;
    }
    int ret = -1;

    uint8_t pcm[160];
    uint8_t h264[256];
    memset(pcm, 0x42, sizeof(pcm));
    esp_peer_audio_frame_t bad_af = { .pts = 0, .data = pcm, .size = sizeof(pcm) };
    if (esp_peer_send_audio(peers[1].peer, &bad_af) != ESP_PEER_ERR_WRONG_STATE) {
        ESP_LOGE(TAG, "[UT] FAIL case_twcc_pli_lite recvonly send_audio not rejected");
        goto cleanup;
    }

    peers[1].verify_audio_pattern = true;
    peers[1].verify_h264_pattern = true;
    peers[1].aud_tag = 0x31;
    peers[1].vid_tag = 0x41;
    for (int i = 0; i < 8; i++) {
        fill_audio_pattern(pcm, sizeof(pcm), 0x31, (uint32_t)i);
        esp_peer_audio_frame_t af = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[0].peer, &af);
        fill_h264_pattern(h264, sizeof(h264), (i == 0) ? 0x65 : 0x41, 0x41, (uint32_t)i);
        esp_peer_video_frame_t vf = { .pts = (uint32_t)i, .data = h264, .size = sizeof(h264) };
        esp_peer_send_video(peers[0].peer, &vf);
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    int64_t dl = ut_now_ms() + 3000;
    while (ut_now_ms() < dl &&
           (peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3 ||
            peers[0].pli_rx_cnt == 0 || peers[0].twcc_rx_cnt == 0)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (peers[1].audio_rx_ok < 3 || peers[1].video_rx_ok < 3 ||
        peers[0].pli_rx_cnt == 0 || peers[0].twcc_rx_cnt == 0 ||
        peers[0].twcc_sent_pkts == 0 || peers[0].twcc_recv_pkts == 0 ||
        peers[0].twcc_recved_size == 0 || peers[0].twcc_last_bitrate == 0 ||
        peers[0].twcc_last_loss < 0.0f || peers[0].twcc_last_loss > 1.0f) {
        ESP_LOGE(TAG, "[UT] FAIL case_twcc_pli_lite aok=%d vok=%d pli=%d twcc=%d pkts=%u/%u sz=%u bps=%u",
                 peers[1].audio_rx_ok, peers[1].video_rx_ok, peers[0].pli_rx_cnt,
                 peers[0].twcc_rx_cnt, (unsigned)peers[0].twcc_sent_pkts,
                 (unsigned)peers[0].twcc_recv_pkts, (unsigned)peers[0].twcc_recved_size,
                 (unsigned)peers[0].twcc_last_bitrate);
        goto cleanup;
    }

    esp_peer_query(peers[0].peer);
    esp_peer_query(peers[1].peer);

    /* Disconnect and reconnect on same handles */
    if (ut_reconnect_peers(peers, true) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_twcc_pli_lite reconnect failed");
        goto cleanup;
    }

    ESP_LOGI(TAG, "[UT] PASS case_dir_twcc_pli_lite_reconnect pli=%d twcc=%d(%u pkts, %u bps)",
             peers[0].pli_rx_cnt, peers[0].twcc_rx_cnt,
             (unsigned)peers[0].twcc_sent_pkts, (unsigned)peers[0].twcc_last_bitrate);
    ret = 0;

cleanup:
    ut_close_peers(peers, 2);
    if (ret != 0) {
        return ret;
    }

    /* Sub-case: Offerer enables TWCC, answerer disables TWCC -> offerer disables TWCC and fires 0 reports */
    esp_peer_default_cfg_t tdcfgs[2] = {
        { .agent_recv_timeout = 50, .twcc_cfg = { .enable = true, .send_period = 80, .history_size = 64 } },
        { .agent_recv_timeout = 50, .twcc_cfg = { .enable = false } },
    };
    esp_peer_cfg_t tcfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_NONE,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_RECV_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_NONE,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .no_auto_reconnect = true,
        },
    };
    if (ut_start_two_peers(&peers, tcfgs, tdcfgs, false) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_twcc_omit connect");
        return -1;
    }
    for (int i = 0; i < 6; i++) {
        fill_audio_pattern(pcm, sizeof(pcm), 0x21, (uint32_t)i);
        esp_peer_audio_frame_t af = { .pts = (uint32_t)i, .data = pcm, .size = sizeof(pcm) };
        esp_peer_send_audio(peers[0].peer, &af);
        vTaskDelay(pdMS_TO_TICKS(35));
    }
    vTaskDelay(pdMS_TO_TICKS(150));
    int twcc_omit_ret = (peers[0].twcc_rx_cnt == 0 && peers[1].audio_rx_cnt >= 3) ? 0 : -1;
    if (twcc_omit_ret != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_twcc_omit twcc=%d arx=%d", peers[0].twcc_rx_cnt, peers[1].audio_rx_cnt);
    } else {
        ESP_LOGI(TAG, "[UT] PASS case_twcc_omit_disabled (twcc=0 arx=%d)", peers[1].audio_rx_cnt);
    }
    ut_close_peers(peers, 2);
    return twcc_omit_ret;
}

static void ut_extract_sdp_val(const char *sdp, const char *prefix, char *out, size_t cap)
{
    out[0] = '\0';
    const char *p = strstr(sdp, prefix);
    if (!p) return;
    p += strlen(prefix);
    const char *e = strstr(p, "\r\n");
    size_t len = e ? (size_t)(e - p) : strlen(p);
    if (len >= cap) len = cap - 1;
    memcpy(out, p, len);
    out[len] = '\0';
}

/* ---------------- Case 6: REMB Send/Recv, on_remb==NULL Gate & TWCC Mutual Exclusion ---------------- */
static int run_remb_subcase(bool b_on_remb, bool enable_twcc)
{
    ut_local_peer_t *peers = calloc(2, sizeof(ut_local_peer_t));
    if (!peers) return -1;
    peers[0].remote = &peers[1];
    peers[1].remote = &peers[0];

    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50, .rtp_cfg = { .send_pool_size = 32 * 1024, .send_queue_num = 32 },
          .twcc_cfg = { .enable = enable_twcc, .send_period = 150, .history_size = 64 } },
        { .agent_recv_timeout = 50, .rtp_cfg = { .send_pool_size = 32 * 1024, .send_queue_num = 32 },
          .twcc_cfg = { .enable = enable_twcc, .send_period = 150, .history_size = 64 } },
    };
    esp_peer_cfg_t cfgs[2] = {
        {
            .role = ESP_PEER_ROLE_CONTROLLING,
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_ONLY,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .no_auto_reconnect = true,
            .on_state = ut_local_on_state,
            .on_msg = ut_local_on_msg,
            .on_remb = ut_local_on_remb,
            .on_twcc = enable_twcc ? ut_local_on_twcc : NULL,
            .ctx = &peers[0],
            .extra_cfg = &dcfgs[0],
            .extra_size = sizeof(dcfgs[0]),
        },
        {
            .role = ESP_PEER_ROLE_CONTROLLED,
            .audio_dir = ESP_PEER_MEDIA_DIR_RECV_ONLY,
            .video_dir = ESP_PEER_MEDIA_DIR_RECV_ONLY,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .no_auto_reconnect = true,
            .on_state = ut_local_on_state,
            .on_msg = ut_local_on_msg,
            .on_video_data = ut_local_on_video,
            .on_remb = b_on_remb ? ut_local_on_remb : NULL,
            .ctx = &peers[1],
            .extra_cfg = &dcfgs[1],
            .extra_size = sizeof(dcfgs[1]),
        },
    };
    for (int i = 0; i < 2; i++) {
        if (esp_peer_open(&cfgs[i], esp_peer_get_default_impl(), &peers[i].peer) != ESP_PEER_ERR_NONE) {
            ut_close_peers(peers, 2);
            return -1;
        }
        peers[i].running = true;
        if (xTaskCreatePinnedToCore(ut_local_task, (i == 0) ? "ut_p0" : "ut_p1",
                                    12 * 1024, &peers[i], 5, NULL, i) != pdPASS) {
            peers[i].running = false;
            ut_close_peers(peers, 2);
            return -1;
        }
    }
    esp_peer_new_connection(peers[1].peer);
    esp_peer_new_connection(peers[0].peer);
    if (ut_wait_connected(peers, false, 8000) != 0) {
        ut_close_peers(peers, 2);
        return -1;
    }

    uint8_t h264[600];
    fill_h264_pattern(h264, sizeof(h264), 0x65, 0x33, 0);
    for (int i = 0; i < 36; i++) {
        esp_peer_video_frame_t vf = { .pts = (uint32_t)(i * 3600), .data = h264, .size = sizeof(h264) };
        esp_peer_send_video(peers[0].peer, &vf);
        vTaskDelay(pdMS_TO_TICKS(25));
    }

    int rc = -1;
    if (enable_twcc) {
        if (peers[0].twcc_rx_cnt > 0 && peers[0].remb_rx_cnt == 0 && peers[1].video_rx_cnt > 10) {
            rc = 0;
        } else {
            ESP_LOGE(TAG, "[UT] FAIL remb twcc-excl twcc=%d remb=%d vrx=%d",
                     peers[0].twcc_rx_cnt, peers[0].remb_rx_cnt, peers[1].video_rx_cnt);
        }
    } else if (b_on_remb) {
        if (peers[0].remb_rx_cnt > 0 && peers[0].remb_last_bps >= 10000 &&
            peers[0].remb_last_ssrc != 0 && peers[1].video_rx_cnt > 10) {
            rc = 0;
        } else {
            ESP_LOGE(TAG, "[UT] FAIL remb send/recv cnt=%d bps=%u ssrc=0x%x vrx=%d",
                     peers[0].remb_rx_cnt, (unsigned)peers[0].remb_last_bps,
                     (unsigned)peers[0].remb_last_ssrc, peers[1].video_rx_cnt);
        }
    } else {
        if (peers[0].remb_rx_cnt == 0 && peers[1].video_rx_cnt > 10) {
            rc = 0;
        } else {
            ESP_LOGE(TAG, "[UT] FAIL remb null-gate cnt=%d vrx=%d",
                     peers[0].remb_rx_cnt, peers[1].video_rx_cnt);
        }
    }
    ut_close_peers(peers, 2);
    return rc;
}

static int case_remb_send_recv_and_gates(void)
{
    if (run_remb_subcase(true, false) != 0) return -1;
    if (run_remb_subcase(false, false) != 0) return -1;
    if (run_remb_subcase(true, true) != 0) return -1;
    ESP_LOGI(TAG, "[UT] PASS case_remb_send_recv_and_gates send+recv+null_gate+twcc_excl");
    return 0;
}

/* ---------------- Case 7: SDP, ICE, and data-channel compliance ---------------- */
static int case_sdp_compliance(void)
{
    ut_local_peer_t *p = calloc(1, sizeof(ut_local_peer_t));
    if (!p) return -1;
    esp_peer_cfg_t cfg = {
        .role = ESP_PEER_ROLE_CONTROLLING,
        .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
        .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 10 },
        .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
        .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
        .enable_data_channel = true,
        .on_state = ut_local_on_state,
        .on_msg = ut_local_on_msg,
        .ctx = p,
    };
    if (esp_peer_open(&cfg, esp_peer_get_default_impl(), &p->peer) != ESP_PEER_ERR_NONE) {
        free(p);
        return -1;
    }
    esp_peer_new_connection(p->peer);
    esp_peer_main_loop(p->peer);

    int ret = -1;
    char tls_id_1[64] = {0}, fp1[160] = {0};
    ut_extract_sdp_val(p->last_local_sdp, "a=tls-id:", tls_id_1, sizeof(tls_id_1));
    ut_extract_sdp_val(p->last_local_sdp, "a=fingerprint:sha-256 ", fp1, sizeof(fp1));
    if (strlen(tls_id_1) < 20 ||
        !strstr(p->last_local_sdp, "a=setup:actpass") ||
        !strstr(p->last_local_sdp, "a=ice-options:ice2") ||
        !strstr(p->last_local_sdp, "m=application 9 UDP/DTLS/SCTP webrtc-datachannel") ||
        !strstr(p->last_local_sdp, "a=sctp-port:5000") ||
        !strstr(p->last_local_sdp, "a=max-message-size:262144") ||
        !strstr(p->last_local_sdp, "urn:ietf:params:rtp-hdrext:sdes:mid")) {
        ESP_LOGE(TAG, "[UT] FAIL case_sdp offer SDP missing required attrs");
        goto cleanup_single;
    }

    /* a=ice-mismatch must abort ICE with ESP_PEER_ERR_NOT_SUPPORT */
    char *bad_sdp = malloc(1024);
    if (!bad_sdp) goto cleanup_single;
    snprintf(bad_sdp, 1024,
             "v=0\r\no=- 2 1 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 8\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\n"
             "a=ice-ufrag:u222\r\na=ice-pwd:pwd22222222222222222222\r\n"
             "a=ice-mismatch\r\na=fingerprint:sha-256 %s\r\na=setup:active\r\na=rtpmap:8 PCMA/8000\r\n",
             fp1);
    esp_peer_msg_t msg = { .type = ESP_PEER_MSG_TYPE_SDP, .data = (uint8_t *)bad_sdp, .size = (int)strlen(bad_sdp) };
    p->failed_cnt = 0;
    if (esp_peer_send_msg(p->peer, &msg) != ESP_PEER_ERR_NOT_SUPPORT || p->failed_cnt == 0) {
        free(bad_sdp);
        ESP_LOGE(TAG, "[UT] FAIL case_sdp a=ice-mismatch");
        goto cleanup_single;
    }
    free(bad_sdp);
    esp_peer_close(p->peer);
    p->peer = NULL;

    /* Answer validation: missing sctp-port, non-SAVPF video, omitted rtcp-mux/rtcp-fb, echoed sctp-port */
    memset(p, 0, sizeof(*p));
    cfg.role = ESP_PEER_ROLE_CONTROLLED;
    if (esp_peer_open(&cfg, esp_peer_get_default_impl(), &p->peer) != ESP_PEER_ERR_NONE) {
        goto cleanup_single;
    }
    esp_peer_new_connection(p->peer);
    char *offer_bad = malloc(1536);
    if (!offer_bad) goto cleanup_single;
    snprintf(offer_bad, 1536,
             "v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
             "a=ice-lite\r\na=group:BUNDLE 0 1 2\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 8\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\n"
             "a=ice-ufrag:u111\r\na=ice-pwd:pwd12345678901234567890\r\n"
             "a=fingerprint:sha-256 D4:9C:D3:87:61:5D:06:5B:79:26:96:05:15:22:80:83:B8:AD:8A:53:7E:48:14:C9:7F:15:FE:29:FD:4E:A3:1A\r\n"
             "a=setup:actpass\r\na=rtpmap:8 PCMA/8000\r\na=sendrecv\r\n"
             "m=video 9 UDP/TLS/RTP/SAVP 102\r\nc=IN IP4 0.0.0.0\r\na=mid:1\r\n"
             "a=rtpmap:102 H264/90000\r\na=sendrecv\r\n"
             "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\nc=IN IP4 0.0.0.0\r\na=mid:2\r\n"
             "a=candidate:1 1 udp 2130706431 127.0.0.1 50101 typ host\r\na=end-of-candidates\r\n");
    msg.data = (uint8_t *)offer_bad;
    msg.size = (int)strlen(offer_bad);
    esp_peer_send_msg(p->peer, &msg);
    esp_peer_main_loop(p->peer);
    free(offer_bad);
    if (strstr(p->last_local_sdp, "a=rtcp-mux") != NULL ||
        strstr(p->last_local_sdp, "a=rtcp-fb:") != NULL ||
        strstr(p->last_local_sdp, "m=video 0 UDP/TLS/RTP/SAVPF") == NULL ||
        strstr(p->last_local_sdp, "m=application 0 UDP/DTLS/SCTP webrtc-datachannel") == NULL) {
        ESP_LOGE(TAG, "[UT] FAIL case_sdp answer SDP validation");
        goto cleanup_single;
    }
    esp_peer_close(p->peer);
    p->peer = NULL;

    /* Connected E2E: max-message-size (>262144 rejected), port rotation, ice_summary */
    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50, .keep_role = true },
        { .agent_recv_timeout = 50, .keep_role = true },
    };
    esp_peer_cfg_t cfgs[2] = {
        { .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV, .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
          .enable_data_channel = true, .no_auto_reconnect = true },
        { .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV, .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
          .enable_data_channel = true, .no_auto_reconnect = true },
    };
    if (ut_start_two_peers(&peers, cfgs, dcfgs, true) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_sdp e2e connect");
        goto cleanup_single;
    }
    esp_peer_ice_summary_t sum = {0};
    if (esp_peer_get_ice_summary(peers[0].peer, &sum) != ESP_PEER_ERR_NONE || !sum.valid) {
        ut_close_peers(peers, 2);
        ESP_LOGE(TAG, "[UT] FAIL case_sdp ice_summary");
        goto cleanup_single;
    }
    uint8_t *big = calloc(1, 262145);
    if (big) {
        esp_peer_data_frame_t df = { .type = ESP_PEER_DATA_CHANNEL_DATA, .stream_id = peers[0].stream_id, .data = big, .size = 262145 };
        int oret = esp_peer_send_data(peers[0].peer, &df);
        free(big);
        if (oret != ESP_PEER_ERR_OVER_LIMITED) {
            ut_close_peers(peers, 2);
            ESP_LOGE(TAG, "[UT] FAIL case_sdp max-message-size ret=%d", oret);
            goto cleanup_single;
        }
    }
    char tls_id_a[64] = {0}, tls_id_b[64] = {0};
    ut_extract_sdp_val(peers[0].last_local_sdp, "a=tls-id:", tls_id_a, sizeof(tls_id_a));
    if (ut_reconnect_peers(peers, true) != 0) {
        ut_close_peers(peers, 2);
        ESP_LOGE(TAG, "[UT] FAIL case_sdp reconnect");
        goto cleanup_single;
    }
    ut_extract_sdp_val(peers[0].last_local_sdp, "a=tls-id:", tls_id_b, sizeof(tls_id_b));
    if (strlen(tls_id_b) < 20 || strcmp(tls_id_a, tls_id_b) == 0) {
        ut_close_peers(peers, 2);
        ESP_LOGE(TAG, "[UT] FAIL case_sdp tls-id did not rotate");
        goto cleanup_single;
    }
    ut_close_peers(peers, 2);

    ESP_LOGI(TAG, "[UT] PASS case_sdp_compliance tls_id+ice_mismatch+sctp_port+max_msg+savpf");
    ret = 0;

cleanup_single:
    if (p->peer) esp_peer_close(p->peer);
    free(p);
    return ret;
}

/* ---------------- Case 8: API Guards & SDP Renegotiation (Track Remove / Add) ---------------- */
static int case_renego_and_api_guards(void)
{
    esp_peer_handle_t bad = NULL;
    if (esp_peer_open(NULL, esp_peer_get_default_impl(), &bad) != ESP_PEER_ERR_INVALID_ARG) {
        ESP_LOGE(TAG, "[UT] FAIL case_renego open(NULL)");
        return -1;
    }
    if (esp_peer_set_rtp_transformer(NULL, ESP_PEER_RTP_TRANSFORM_ROLE_SENDER, NULL, NULL) != ESP_PEER_ERR_INVALID_ARG) {
        ESP_LOGE(TAG, "[UT] FAIL case_renego set_rtp_transformer(NULL)");
        return -1;
    }

    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50 },
        { .agent_recv_timeout = 50 },
    };
    esp_peer_cfg_t cfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_NONE,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_NONE,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
    };
    if (ut_start_two_peers(&peers, cfgs, dcfgs, true) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_renego connect");
        return -1;
    }
    int ret = -1;
    if (esp_peer_set_rtp_transformer(peers[0].peer, (esp_peer_rtp_transform_role_t)99, NULL, NULL) != ESP_PEER_ERR_INVALID_ARG ||
        esp_peer_send_msg(peers[0].peer, NULL) != ESP_PEER_ERR_INVALID_ARG) {
        ESP_LOGE(TAG, "[UT] FAIL case_renego invalid role/msg");
        goto cleanup;
    }

    /* Mutate peer[1]'s SDP a=sendrecv -> a=inactive to trigger track remove, then restore -> track add */
    peers[0].pause_sdp_forward = true;
    char *renego = malloc(UT_SDP_BUF_SIZE);
    if (!renego) goto cleanup;
    snprintf(renego, UT_SDP_BUF_SIZE, "%s", peers[1].last_local_sdp);
    char *sr = strstr(renego, "a=sendrecv");
    if (!sr) {
        free(renego);
        ESP_LOGE(TAG, "[UT] FAIL case_renego missing a=sendrecv");
        goto cleanup;
    }
    memcpy(sr, "a=inactive", 10);
    esp_peer_msg_t rmsg = { .type = ESP_PEER_MSG_TYPE_SDP, .data = (uint8_t *)renego, .size = (int)strlen(renego) };
    esp_peer_send_msg(peers[0].peer, &rmsg);

    int64_t dl = ut_now_ms() + 2000;
    while (ut_now_ms() < dl && peers[0].track_aud_removed == 0) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    memcpy(sr, "a=sendrecv", 10);
    esp_peer_send_msg(peers[0].peer, &rmsg);
    dl = ut_now_ms() + 2000;
    while (ut_now_ms() < dl && peers[0].track_aud_added == 0) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    free(renego);

    if (peers[0].track_aud_removed == 0 || peers[0].track_aud_added == 0 || !peers[0].connected) {
        ESP_LOGE(TAG, "[UT] FAIL case_renego track rem=%d add=%d conn=%d",
                 peers[0].track_aud_removed, peers[0].track_aud_added, peers[0].connected);
        goto cleanup;
    }

    ESP_LOGI(TAG, "[UT] PASS case_renego_and_api_guards rem=%d add=%d",
             peers[0].track_aud_removed, peers[0].track_aud_added);
    ret = 0;

cleanup:
    ut_close_peers(peers, 2);
    return ret;
}

typedef struct {
    const char *name;
    int (*fn)(void);
} ut_local_case_t;

static int case_reuse_conn(void)
{
    const int rounds = 3;
    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50, .keep_role = true },
        { .agent_recv_timeout = 50, .keep_role = true },
    };
    esp_peer_cfg_t cfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
    };
    if (ut_start_two_peers(&peers, cfgs, dcfgs, true) != 0) {
        ESP_LOGE(TAG, "[UT] FAIL case_reuse_conn connect");
        return -1;
    }
    uint8_t pcm[160];
    uint8_t h264[64] = { 0x00, 0x00, 0x00, 0x01, 0x65 };
    for (int round = 0; round < rounds; round++) {
        if (round > 0) {
            peers[0].disconnected = peers[1].disconnected = false;
            peers[0].connected = peers[1].connected = false;
            peers[0].dc_opened = peers[1].dc_opened = false;
            esp_peer_disconnect(peers[0].peer);
            esp_peer_disconnect(peers[1].peer);
            int64_t dl = ut_now_ms() + 3000;
            while (ut_now_ms() < dl && (!peers[0].disconnected || !peers[1].disconnected)) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            esp_peer_new_connection(peers[1].peer);
            esp_peer_new_connection(peers[0].peer);
            if (ut_wait_connected(peers, true, 10000) != 0) {
                ESP_LOGE(TAG, "[UT] FAIL case_reuse_conn reconnect %d", round);
                ut_close_peers(peers, 2);
                return -1;
            }
        }
        peers[0].audio_rx_cnt = peers[1].audio_rx_cnt = 0;
        peers[0].video_rx_cnt = peers[1].video_rx_cnt = 0;
        peers[0].str_rx_cnt = peers[1].str_rx_cnt = 0;
        for (int n = 0; n < 2; n++) {
            memset(pcm, (uint8_t)(round * 4 + n), sizeof(pcm));
            for (int i = 5; i < (int)sizeof(h264); i++) {
                h264[i] = (uint8_t)(i + round + n);
            }
            esp_peer_audio_frame_t af = { .pts = (uint32_t)(round * 4 + n), .data = pcm, .size = sizeof(pcm) };
            esp_peer_video_frame_t vf = { .pts = (uint32_t)(round * 4 + n), .data = h264, .size = sizeof(h264) };
            esp_peer_send_audio(peers[0].peer, &af);
            esp_peer_send_video(peers[0].peer, &vf);
            af.pts += 2;
            vf.pts += 2;
            esp_peer_send_audio(peers[1].peer, &af);
            esp_peer_send_video(peers[1].peer, &vf);
            char msg[16];
            snprintf(msg, sizeof(msg), "reuse %d", round);
            esp_peer_data_frame_t df = {
                .type = ESP_PEER_DATA_CHANNEL_STRING,
                .data = (uint8_t *)msg,
                .size = (int)strlen(msg),
            };
            esp_peer_send_data(peers[0].peer, &df);
            esp_peer_send_data(peers[1].peer, &df);
            vTaskDelay(pdMS_TO_TICKS(30));
        }
        int64_t dl = ut_now_ms() + 4000;
        while (ut_now_ms() < dl &&
               (peers[0].audio_rx_cnt < 1 || peers[1].audio_rx_cnt < 1 ||
                peers[0].video_rx_cnt < 1 || peers[1].video_rx_cnt < 1 ||
                peers[0].str_rx_cnt < 1 || peers[1].str_rx_cnt < 1)) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (peers[0].audio_rx_cnt < 1 || peers[1].audio_rx_cnt < 1 ||
            peers[0].video_rx_cnt < 1 || peers[1].video_rx_cnt < 1 ||
            peers[0].str_rx_cnt < 1 || peers[1].str_rx_cnt < 1) {
            ESP_LOGE(TAG, "[UT] FAIL case_reuse_conn round %d a=%d/%d v=%d/%d d=%d/%d",
                     round, peers[0].audio_rx_cnt, peers[1].audio_rx_cnt,
                     peers[0].video_rx_cnt, peers[1].video_rx_cnt,
                     peers[0].str_rx_cnt, peers[1].str_rx_cnt);
            ut_close_peers(peers, 2);
            return -1;
        }
    }
    ESP_LOGI(TAG, "[UT] PASS case_reuse_conn rounds=%d", rounds);
    ut_close_peers(peers, 2);
    return 0;
}

static const ut_local_case_t ut_local_cases[] = {
    { "sctp",        case_sctp_quiet_and_bulk },
    { "codecs",      case_audio_video_codecs_and_caps },
    { "transformer", case_rtp_transformer },
    { "dc",          case_data_channels_api },
    { "twcc",        case_directions_twcc_pli_lite_reconnect },
    { "remb",        case_remb_send_recv_and_gates },
    { "sdp",         case_sdp_compliance },
    { "renego",      case_renego_and_api_guards },
    { "reuse",       case_reuse_conn },
};

int peer_ut_run_local_case(const char *case_name)
{
    bool run_all = (!case_name || case_name[0] == '\0' || strcmp(case_name, "all") == 0);
    int passed = 0;
    int failed = 0;
    int matched = 0;
    int n = (int)(sizeof(ut_local_cases) / sizeof(ut_local_cases[0]));

    for (int i = 0; i < n; i++) {
        if (!run_all && strcmp(case_name, ut_local_cases[i].name) != 0) {
            continue;
        }
        matched++;
        ESP_LOGI(TAG, "[UT] Running local case: %s", ut_local_cases[i].name);
        if (ut_local_cases[i].fn() == 0) {
            passed++;
        } else {
            failed++;
        }
    }
    if (matched == 0) {
        ESP_LOGE(TAG, "[UT] FAIL ut_local unknown case: %s", case_name);
        return -1;
    }
    if (failed == 0) {
        ESP_LOGI(TAG, "[UT] PASS ut_local cases=%d", passed);
        return 0;
    }
    ESP_LOGE(TAG, "[UT] FAIL ut_local passed=%d failed=%d", passed, failed);
    return -1;
}

int peer_ut_run_local(void)
{
    return peer_ut_run_local_case("all");
}

typedef struct {
    size_t internal;
    size_t psram;
    size_t largest;
} ut_heap_t;

static ut_heap_t ut_heap_read(void)
{
    ut_heap_t h = {
        .internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        .psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
        .largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
    };
    return h;
}

static void ut_heap_log(const char *phase, int cycle, int sample, ut_heap_t h)
{
    ESP_LOGI(TAG, "[UT] HEAP phase=%s cycle=%d sample=%d internal=%u psram=%u largest=%u",
             phase, cycle, sample, (unsigned)h.internal, (unsigned)h.psram, (unsigned)h.largest);
}

static bool ut_heap_flat(const ut_heap_t *s, int n, int need, size_t band)
{
    if (n < need) {
        return false;
    }
    size_t i0 = s[n - need].internal;
    size_t p0 = s[n - need].psram;
    for (int i = n - need + 1; i < n; i++) {
        if (s[i].internal + band < i0 || s[i].psram + band < p0) {
            return false;
        }
    }
    return true;
}

static int ut_steady_exchange(ut_local_peer_t *peers, int round)
{
    peers[0].audio_rx_cnt = peers[1].audio_rx_cnt = 0;
    peers[0].video_rx_cnt = peers[1].video_rx_cnt = 0;
    peers[0].str_rx_cnt = peers[1].str_rx_cnt = 0;
    uint8_t pcm[160];
    uint8_t h264[64] = { 0x00, 0x00, 0x00, 0x01, 0x65 };
    for (int n = 0; n < 2; n++) {
        memset(pcm, (uint8_t)(round * 4 + n), sizeof(pcm));
        for (int i = 5; i < (int)sizeof(h264); i++) {
            h264[i] = (uint8_t)(i + round + n);
        }
        esp_peer_audio_frame_t af = { .pts = (uint32_t)(round * 4 + n), .data = pcm, .size = sizeof(pcm) };
        esp_peer_video_frame_t vf = { .pts = (uint32_t)(round * 4 + n), .data = h264, .size = sizeof(h264) };
        esp_peer_send_audio(peers[0].peer, &af);
        esp_peer_send_video(peers[0].peer, &vf);
        af.pts += 2;
        vf.pts += 2;
        esp_peer_send_audio(peers[1].peer, &af);
        esp_peer_send_video(peers[1].peer, &vf);
        char msg[16];
        snprintf(msg, sizeof(msg), "steady %d", round);
        esp_peer_data_frame_t df = {
            .type = ESP_PEER_DATA_CHANNEL_STRING,
            .data = (uint8_t *)msg,
            .size = (int)strlen(msg),
        };
        esp_peer_send_data(peers[0].peer, &df);
        esp_peer_send_data(peers[1].peer, &df);
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    int64_t dl = ut_now_ms() + 4000;
    while (ut_now_ms() < dl &&
           (peers[0].audio_rx_cnt < 1 || peers[1].audio_rx_cnt < 1 ||
            peers[0].video_rx_cnt < 1 || peers[1].video_rx_cnt < 1 ||
            peers[0].str_rx_cnt < 1 || peers[1].str_rx_cnt < 1)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return (peers[0].audio_rx_cnt < 1 || peers[1].audio_rx_cnt < 1 ||
            peers[0].video_rx_cnt < 1 || peers[1].video_rx_cnt < 1 ||
            peers[0].str_rx_cnt < 1 || peers[1].str_rx_cnt < 1) ? -1 : 0;
}

int peer_ut_run_steady(void)
{
    const int cycles = 8;
    const int need_flat = 4;
    const int max_samples = 12;
    const size_t flat_band = 1024;
    const int leak_limit = 4096;
    ut_heap_t steady[8];
    ut_local_peer_t *peers = NULL;
    esp_peer_default_cfg_t dcfgs[2] = {
        { .agent_recv_timeout = 50, .keep_role = true },
        { .agent_recv_timeout = 50, .keep_role = true },
    };
    esp_peer_cfg_t cfgs[2] = {
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
        {
            .audio_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .video_dir = ESP_PEER_MEDIA_DIR_SEND_RECV,
            .audio_info = { .codec = ESP_PEER_AUDIO_CODEC_G711A, .sample_rate = 8000, .channel = 1 },
            .video_info = { .codec = ESP_PEER_VIDEO_CODEC_H264, .width = 320, .height = 240, .fps = 15 },
            .enable_data_channel = true,
            .no_auto_reconnect = true,
        },
    };

    ut_heap_log("boot", -1, 0, ut_heap_read());
    for (int cycle = 0; cycle < cycles; cycle++) {
        ut_heap_t live[12];
        int n = 0;
        peers = NULL;
        if (ut_start_two_peers(&peers, cfgs, dcfgs, true) != 0) {
            ESP_LOGE(TAG, "[UT] FAIL ut_steady connect cycle=%d", cycle);
            return -1;
        }
        while (n < max_samples && !ut_heap_flat(live, n, need_flat, flat_band)) {
            if (ut_steady_exchange(peers, cycle * max_samples + n) != 0) {
                ESP_LOGE(TAG, "[UT] FAIL ut_steady media cycle=%d sample=%d", cycle, n);
                ut_close_peers(peers, 2);
                return -1;
            }
            vTaskDelay(pdMS_TO_TICKS(300));
            live[n] = ut_heap_read();
            ut_heap_log("live", cycle, n, live[n]);
            n++;
        }
        if (!ut_heap_flat(live, n, need_flat, flat_band)) {
            ESP_LOGE(TAG, "[UT] FAIL ut_steady not settled cycle=%d samples=%d", cycle, n);
            ut_close_peers(peers, 2);
            return -1;
        }
        steady[cycle] = live[n - 1];
        int vs_prev = 0;
        int psram_vs_prev = 0;
        if (cycle > 0) {
            vs_prev = (int)steady[cycle - 1].internal - (int)steady[cycle].internal;
            psram_vs_prev = (int)steady[cycle - 1].psram - (int)steady[cycle].psram;
        }
        ESP_LOGI(TAG, "[UT] HEAP phase=steady cycle=%d internal=%u psram=%u vs_prev=%d psram_vs_prev=%d",
                 cycle, (unsigned)steady[cycle].internal, (unsigned)steady[cycle].psram,
                 vs_prev, psram_vs_prev);
        ut_close_peers(peers, 2);
        peers = NULL;
        vTaskDelay(pdMS_TO_TICKS(300));
    }

    int net = (int)steady[0].internal - (int)steady[cycles - 1].internal;
    int net_psram = (int)steady[0].psram - (int)steady[cycles - 1].psram;
    ESP_LOGI(TAG, "[UT] HEAP trend cycles=%d net_drop=%d psram_drop=%d limit=%d",
             cycles, net, net_psram, leak_limit);
    if (net > leak_limit || net_psram > leak_limit) {
        ESP_LOGE(TAG, "[UT] FAIL ut_steady steady heap fell vs first settled cycle");
        return -1;
    }
    ESP_LOGI(TAG, "[UT] PASS ut_steady cycles=%d net_drop=%d psram_drop=%d",
             cycles, net, net_psram);
    return 0;
}

/* ---------------- ESP32 <-> PC Chromium UT ---------------- */

#define UT_CMD_QUEUE_LEN 16

typedef struct {
    esp_peer_handle_t peer;
    SemaphoreHandle_t lock;
    volatile bool     running;
    volatile bool     stopped;
    volatile bool     connected;
    volatile bool     dc_opened;
    volatile bool     done;
    volatile bool     failed;
    volatile bool     have_local_sdp;
    bool              audio_enabled;
    bool              video_enabled;
    bool              as_offer;
    bool              dc_created;
    int               audio_tx_count;
    int               audio_rx_count;
    int               video_tx_count;
    int               twcc_count;
    uint32_t          twcc_last_bps;
    int               remb_count;
    uint32_t          remb_last_bps;
    int               bulk_rx_ok;
    int               bulk_rx_bad;
    uint16_t          stream_id;
    int64_t           last_audio_ms;
    int64_t           last_video_ms;
    char              local_sdp[UT_SDP_BUF_SIZE];
    char              reply_q[UT_CMD_QUEUE_LEN][UT_ECHO_BUF_SIZE];
    int               reply_head;
    int               reply_tail;
    int               reply_count;
} ut_pc_ctx_t;

static void ut_pc_queue_reply(ut_pc_ctx_t *u, const char *text)
{
    xSemaphoreTake(u->lock, portMAX_DELAY);
    if (u->reply_count < UT_CMD_QUEUE_LEN) {
        snprintf(u->reply_q[u->reply_tail], UT_ECHO_BUF_SIZE, "%s", text);
        u->reply_tail = (u->reply_tail + 1) % UT_CMD_QUEUE_LEN;
        u->reply_count++;
    }
    xSemaphoreGive(u->lock);
}

static void ut_pc_send_bulk(ut_pc_ctx_t *u, int idx, int size)
{
    if (size <= 32 || size > 65536) {
        return;
    }
    uint8_t *buf = ut_make_bulk("ESPBULK", idx, size);
    if (!buf) {
        return;
    }
    for (int tries = 0; tries < 50; tries++) {
        esp_peer_data_frame_t f = {
            .type = ESP_PEER_DATA_CHANNEL_DATA,
            .stream_id = u->stream_id,
            .data = buf,
            .size = size,
        };
        if (esp_peer_send_data(u->peer, &f) == ESP_PEER_ERR_NONE) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    free(buf);
}

static void ut_pc_task(void *arg)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)arg;
    while (u->running) {
        esp_peer_main_loop(u->peer);

        while (u->reply_count > 0) {
            char copy[UT_ECHO_BUF_SIZE];
            xSemaphoreTake(u->lock, portMAX_DELAY);
            snprintf(copy, sizeof(copy), "%s", u->reply_q[u->reply_head]);
            u->reply_head = (u->reply_head + 1) % UT_CMD_QUEUE_LEN;
            u->reply_count--;
            xSemaphoreGive(u->lock);

            if (strcmp(copy, "__create_dc__") == 0) {
                esp_peer_data_channel_cfg_t ch = {
                    .type = ESP_PEER_DATA_CHANNEL_RELIABLE,
                    .ordered = true,
                    .label = "ut",
                };
                esp_peer_create_data_channel(u->peer, &ch);
                continue;
            }
            if (strncmp(copy, "__send_bulk__:", 14) == 0) {
                int idx = 0;
                int sz = 0;
                if (sscanf(copy + 14, "%d:%d", &idx, &sz) == 2) {
                    ut_pc_send_bulk(u, idx, sz);
                }
                continue;
            }
            esp_peer_data_frame_t f = {
                .type = ESP_PEER_DATA_CHANNEL_STRING,
                .stream_id = u->stream_id,
                .data = (uint8_t *)copy,
                .size = (int)strlen(copy),
            };
            esp_peer_send_data(u->peer, &f);
            if (strcmp(copy, "echo:__ut_done__") == 0) {
                vTaskDelay(pdMS_TO_TICKS(250));
                u->done = true;
            }
        }

        if (u->audio_enabled && u->connected && !u->done) {
            int64_t now = ut_now_ms();
            if (now - u->last_audio_ms >= 20) {
                uint8_t pcm[160];
                memset(pcm, (uint8_t)(u->audio_tx_count & 0xff), sizeof(pcm));
                esp_peer_audio_frame_t af = {
                    .pts = (uint32_t)(u->audio_tx_count * 160),
                    .data = pcm,
                    .size = sizeof(pcm),
                };
                if (esp_peer_send_audio(u->peer, &af) == ESP_PEER_ERR_NONE) {
                    u->audio_tx_count++;
                }
                u->last_audio_ms = now;
            }
        }
        if (u->video_enabled && u->connected && !u->done) {
            int64_t now = ut_now_ms();
            if (now - u->last_video_ms >= 40) {
                uint8_t h264[600];
                fill_h264_pattern(h264, sizeof(h264), (u->video_tx_count % 10 == 0) ? 0x65 : 0x41,
                                  0x55, (uint32_t)u->video_tx_count);
                esp_peer_video_frame_t vf = {
                    .pts = (uint32_t)(u->video_tx_count * 3600),
                    .data = h264,
                    .size = sizeof(h264),
                };
                if (esp_peer_send_video(u->peer, &vf) == ESP_PEER_ERR_NONE) {
                    u->video_tx_count++;
                }
                u->last_video_ms = now;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
    u->stopped = true;
    vTaskDelete(NULL);
}

static int ut_pc_on_state(esp_peer_state_t state, void *ctx)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)ctx;
    ESP_LOGI(TAG, "[UT] state=%d", (int)state);
    if (state == ESP_PEER_STATE_CONNECTED) {
        u->connected = true;
    } else if (state == ESP_PEER_STATE_DATA_CHANNEL_CONNECTED) {
        if (u->as_offer && !u->dc_created) {
            u->dc_created = true;
            ut_pc_queue_reply(u, "__create_dc__");
        }
    } else if (state == ESP_PEER_STATE_DATA_CHANNEL_OPENED) {
        u->dc_opened = true;
    } else if (state == ESP_PEER_STATE_CONNECT_FAILED) {
        u->failed = true;
    } else if (state == ESP_PEER_STATE_DISCONNECTED) {
        u->connected = false;
    }
    return 0;
}

static int ut_pc_on_ch_open(esp_peer_data_channel_info_t *ch, void *ctx)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)ctx;
    if (ch) {
        u->stream_id = ch->stream_id;
    }
    u->dc_opened = true;
    return 0;
}

static int ut_pc_on_msg(esp_peer_msg_t *msg, void *ctx)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)ctx;
    if (msg->type == ESP_PEER_MSG_TYPE_SDP && msg->data && msg->size > 0) {
        int copy = msg->size < (int)sizeof(u->local_sdp) - 1 ? msg->size : (int)sizeof(u->local_sdp) - 1;
        memcpy(u->local_sdp, msg->data, (size_t)copy);
        u->local_sdp[copy] = '\0';
        u->have_local_sdp = true;
    }
    return 0;
}

static int ut_pc_on_audio(esp_peer_audio_frame_t *frame, void *ctx)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)ctx;
    (void)frame;
    u->audio_rx_count++;
    return 0;
}

static int ut_pc_on_twcc(esp_peer_twcc_report_t *report, void *ctx)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)ctx;
    u->twcc_count++;
    if (report) {
        u->twcc_last_bps = report->recv_bitrate;
    }
    return 0;
}

static int ut_pc_on_remb(esp_peer_remb_report_t *report, void *ctx)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)ctx;
    u->remb_count++;
    if (report) {
        u->remb_last_bps = report->bitrate;
    }
    return 0;
}

static int ut_pc_on_data(esp_peer_data_frame_t *frame, void *ctx)
{
    ut_pc_ctx_t *u = (ut_pc_ctx_t *)ctx;
    if (!frame || !frame->data || frame->size <= 0) {
        return 0;
    }
    if (frame->size >= 5 && memcmp(frame->data, "BULK:", 5) == 0) {
        int idx = -1;
        char ack[64];
        if (ut_verify_bulk(frame->data, frame->size, &idx)) {
            u->bulk_rx_ok++;
            snprintf(ack, sizeof(ack), "bulk_ok:%d:%d", idx, frame->size);
        } else {
            u->bulk_rx_bad++;
            snprintf(ack, sizeof(ack), "bulk_bad:%d:%d", idx, frame->size);
        }
        ut_pc_queue_reply(u, ack);
        return 0;
    }

    char in[UT_ECHO_BUF_SIZE - 8];
    int copy = frame->size < (int)sizeof(in) - 1 ? frame->size : (int)sizeof(in) - 1;
    memcpy(in, frame->data, (size_t)copy);
    in[copy] = '\0';
    ESP_LOGI(TAG, "[UT] rx data: %s", in);

    if (strncmp(in, "__ut_send_bulk__:", 17) == 0) {
        char cmd[UT_ECHO_BUF_SIZE];
        snprintf(cmd, sizeof(cmd), "__send_bulk__:%s", in + 17);
        ut_pc_queue_reply(u, cmd);
        return 0;
    }
    if (strcmp(in, "__ut_stats__") == 0) {
        char stats[UT_ECHO_BUF_SIZE];
        snprintf(stats, sizeof(stats),
                 "stats:audio_tx=%d,audio_rx=%d,video_tx=%d,twcc_cnt=%d,twcc_bps=%u,remb_cnt=%d,remb_bps=%u,bulk_ok=%d,bulk_bad=%d",
                 u->audio_tx_count, u->audio_rx_count, u->video_tx_count,
                 u->twcc_count, (unsigned)u->twcc_last_bps,
                 u->remb_count, (unsigned)u->remb_last_bps,
                 u->bulk_rx_ok, u->bulk_rx_bad);
        ut_pc_queue_reply(u, stats);
        return 0;
    }

    char echo[UT_ECHO_BUF_SIZE];
    snprintf(echo, sizeof(echo), "echo:%s", in);
    ut_pc_queue_reply(u, echo);
    return 0;
}

static int http_req(const char *url, const char *post_body, const char *content_type, char *resp_buf, int resp_cap)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = post_body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = 10000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        return -1;
    }
    if (post_body) {
        esp_http_client_set_header(client, "Content-Type", content_type ? content_type : "application/sdp");
        esp_http_client_set_post_field(client, post_body, (int)strlen(post_body));
    }
    esp_err_t err = esp_http_client_open(client, post_body ? (int)strlen(post_body) : 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return -1;
    }
    if (post_body) {
        if (esp_http_client_write(client, post_body, (int)strlen(post_body)) < 0) {
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return -1;
        }
    }
    int clen = esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    int total = 0;
    while (total < resp_cap - 1) {
        int r = esp_http_client_read(client, resp_buf + total, resp_cap - 1 - total);
        if (r <= 0) {
            break;
        }
        total += r;
        if (clen > 0 && total >= clen) {
            break;
        }
    }
    resp_buf[total] = '\0';
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return (status == 200 && total > 0) ? total : -status;
}

static const char *ut_json_find(const char *json, const char *key)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *cur = json;
    while ((cur = strstr(cur, pat)) != NULL) {
        const char *p = cur + plen;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ':') {
            p++;
            while (*p == ' ' || *p == '\t') p++;
            return p;
        }
        cur += plen;
    }
    return NULL;
}

static bool ut_json_get_str(const char *json, const char *key, char *out, size_t cap)
{
    const char *p = ut_json_find(json, key);
    if (!p || *p != '"') return false;
    p++;
    const char *q = strchr(p, '"');
    if (!q) return false;
    size_t n = (size_t)(q - p);
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    return n > 0;
}

static bool ut_json_get_bool(const char *json, const char *key, bool fallback)
{
    const char *p = ut_json_find(json, key);
    if (!p) return fallback;
    if (strncmp(p, "true", 4) == 0) return true;
    if (strncmp(p, "false", 5) == 0) return false;
    return fallback;
}

static int ut_json_get_int(const char *json, const char *key, int fallback)
{
    const char *p = ut_json_find(json, key);
    if (!p || (*p != '-' && (*p < '0' || *p > '9'))) return fallback;
    return atoi(p);
}

int peer_ut_run_pc(const char *base_url, const char *role_override, int recv_timeout_ms)
{
    if (base_url == NULL || base_url[0] == '\0') {
        ESP_LOGE(TAG, "[UT] FAIL ut_pc missing url");
        return -1;
    }
    if (recv_timeout_ms <= 0) {
        recv_timeout_ms = 100;
    }

    ut_pc_ctx_t *u = calloc(1, sizeof(ut_pc_ctx_t));
    char *remote_sdp = calloc(1, UT_SDP_BUF_SIZE);
    char *cfg_json = calloc(1, 1024);
    char *url = calloc(1, 256);
    if (!u || !remote_sdp || !cfg_json || !url) {
        free(u);
        free(remote_sdp);
        free(cfg_json);
        free(url);
        ESP_LOGE(TAG, "[UT] FAIL ut_pc oom");
        return -1;
    }
    u->lock = xSemaphoreCreateMutex();
    int ret = -1;

    bool as_offer = (role_override && strcmp(role_override, "offer") == 0);
    bool relay_only = false;
    bool tcp_support = false;
    bool audio = false;
    bool video = false;
    bool twcc = false;
    bool remb = false;
    char *ice_url = NULL;
    char *ice_user = NULL;
    char *ice_pass = NULL;

    snprintf(url, 256, "%s/config", base_url);
    if (http_req(url, NULL, NULL, cfg_json, 1024) > 0) {
        char tmp[192];
        if (!role_override && ut_json_get_str(cfg_json, "role", tmp, sizeof(tmp))) {
            as_offer = (strcmp(tmp, "offer") == 0);
        }
        relay_only = ut_json_get_bool(cfg_json, "relay_only", false);
        tcp_support = ut_json_get_bool(cfg_json, "tcp_support", false);
        audio = ut_json_get_bool(cfg_json, "audio", false);
        video = ut_json_get_bool(cfg_json, "video", false);
        twcc = ut_json_get_bool(cfg_json, "twcc", false);
        remb = ut_json_get_bool(cfg_json, "remb", false);
        int tmo = ut_json_get_int(cfg_json, "recv_timeout_ms", 0);
        if (tmo > 0) {
            recv_timeout_ms = tmo;
        }
        if (ut_json_get_str(cfg_json, "ice_url", tmp, sizeof(tmp))) {
            ice_url = strdup(tmp);
        }
        if (ut_json_get_str(cfg_json, "ice_user", tmp, sizeof(tmp))) {
            ice_user = strdup(tmp);
        }
        if (ut_json_get_str(cfg_json, "ice_pass", tmp, sizeof(tmp))) {
            ice_pass = strdup(tmp);
        }
    }

    u->audio_enabled = audio;
    u->video_enabled = video;
    u->as_offer = as_offer;
    esp_peer_ice_server_cfg_t server = {
        .stun_url = ice_url,
        .user = ice_user,
        .psw = ice_pass,
    };

    esp_peer_default_cfg_t dcfg = {
        .agent_recv_timeout = recv_timeout_ms,
        .tcp_support = tcp_support,
        .insecure_skip_turn_cert_verify = true,
        .data_ch_cfg = {
            .recv_cache_size = 32 * 1024,
            .send_cache_size = 32 * 1024,
        },
        .rtp_cfg = {
            .audio_recv_jitter = {
                .cache_size = 16 * 1024,
                .resend_delay = 20,
            },
            .send_pool_size = 32 * 1024,
            .send_queue_num = 64,
            .max_resend_count = 3,
        },
        .twcc_cfg = {
            .enable = twcc,
            .send_period = 100,
            .history_size = 128,
        },
    };
    esp_peer_cfg_t cfg = {
        .server_lists = ice_url ? &server : NULL,
        .server_num = ice_url ? 1 : 0,
        .ice_trans_policy = relay_only ? ESP_PEER_ICE_TRANS_POLICY_RELAY : ESP_PEER_ICE_TRANS_POLICY_ALL,
        .audio_dir = audio ? ESP_PEER_MEDIA_DIR_SEND_RECV : ESP_PEER_MEDIA_DIR_NONE,
        .audio_info = {
            .codec = ESP_PEER_AUDIO_CODEC_G711A,
            .sample_rate = 8000,
            .channel = 1,
        },
        .video_dir = video ? ESP_PEER_MEDIA_DIR_SEND_ONLY : ESP_PEER_MEDIA_DIR_NONE,
        .video_info = {
            .codec = ESP_PEER_VIDEO_CODEC_H264,
            .width = 320,
            .height = 240,
            .fps = 15,
        },
        .enable_data_channel = true,
        .no_auto_reconnect = true,
        .role = as_offer ? ESP_PEER_ROLE_CONTROLLING : ESP_PEER_ROLE_CONTROLLED,
        .on_state = ut_pc_on_state,
        .on_msg = ut_pc_on_msg,
        .on_channel_open = ut_pc_on_ch_open,
        .on_audio_data = ut_pc_on_audio,
        .on_data = ut_pc_on_data,
        .on_twcc = twcc ? ut_pc_on_twcc : NULL,
        .on_remb = remb ? ut_pc_on_remb : NULL,
        .ctx = u,
        .extra_cfg = &dcfg,
        .extra_size = sizeof(dcfg),
    };

    ESP_LOGI(TAG, "[UT] start role=%s ice=%s relay=%d audio=%d video=%d twcc=%d remb=%d tmo=%d",
             as_offer ? "offer" : "answer", ice_url ? ice_url : "direct", relay_only, audio, video, twcc, remb, recv_timeout_ms);

    if (esp_peer_open(&cfg, esp_peer_get_default_impl(), &u->peer) != ESP_PEER_ERR_NONE) {
        ESP_LOGE(TAG, "[UT] FAIL ut_pc open");
        goto cleanup;
    }

    u->running = true;
    if (xTaskCreatePinnedToCore(ut_pc_task, "ut_pc", 12 * 1024, u, 5, NULL, 1) != pdPASS) {
        u->running = false;
        ESP_LOGE(TAG, "[UT] FAIL ut_pc task");
        goto cleanup;
    }

    if (as_offer) {
        esp_peer_new_connection(u->peer);
        int64_t dl = ut_now_ms() + 15000;
        while (ut_now_ms() < dl && !u->have_local_sdp) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (!u->have_local_sdp) {
            ESP_LOGE(TAG, "[UT] FAIL ut_pc offer gather timeout");
            goto cleanup;
        }
        snprintf(url, 256, "%s/offer", base_url);
        char ack[64];
        if (http_req(url, u->local_sdp, "application/sdp", ack, sizeof(ack)) <= 0) {
            ESP_LOGE(TAG, "[UT] FAIL ut_pc POST /offer failed");
            goto cleanup;
        }
        snprintf(url, 256, "%s/answer", base_url);
        int got = -1;
        dl = ut_now_ms() + 20000;
        while (ut_now_ms() < dl) {
            got = http_req(url, NULL, NULL, remote_sdp, UT_SDP_BUF_SIZE);
            if (got > 0) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        if (got <= 0) {
            ESP_LOGE(TAG, "[UT] FAIL ut_pc GET /answer failed (%d)", got);
            goto cleanup;
        }
        esp_peer_msg_t ans = {
            .type = ESP_PEER_MSG_TYPE_SDP,
            .data = (uint8_t *)remote_sdp,
            .size = (int)strlen(remote_sdp),
        };
        esp_peer_send_msg(u->peer, &ans);
    } else {
        snprintf(url, 256, "%s/offer", base_url);
        int got = -1;
        int64_t dl = ut_now_ms() + 20000;
        while (ut_now_ms() < dl) {
            got = http_req(url, NULL, NULL, remote_sdp, UT_SDP_BUF_SIZE);
            if (got > 0) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        if (got <= 0) {
            ESP_LOGE(TAG, "[UT] FAIL ut_pc GET /offer failed (%d)", got);
            goto cleanup;
        }
        esp_peer_new_connection(u->peer);
        esp_peer_msg_t off = {
            .type = ESP_PEER_MSG_TYPE_SDP,
            .data = (uint8_t *)remote_sdp,
            .size = (int)strlen(remote_sdp),
        };
        esp_peer_send_msg(u->peer, &off);

        dl = ut_now_ms() + 15000;
        while (ut_now_ms() < dl && !u->have_local_sdp) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (!u->have_local_sdp) {
            ESP_LOGE(TAG, "[UT] FAIL ut_pc answer gather timeout");
            goto cleanup;
        }
        snprintf(url, 256, "%s/answer", base_url);
        char ack[64];
        if (http_req(url, u->local_sdp, "application/sdp", ack, sizeof(ack)) <= 0) {
            ESP_LOGE(TAG, "[UT] FAIL ut_pc POST /answer failed");
            goto cleanup;
        }
    }

    int64_t dl = ut_now_ms() + 60000;
    while (ut_now_ms() < dl && !u->done && !u->failed) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!u->done || u->failed) {
        ESP_LOGE(TAG, "[UT] FAIL ut_pc done=%d failed=%d conn=%d dc=%d",
                 u->done, u->failed, u->connected, u->dc_opened);
        goto cleanup;
    }

    ESP_LOGI(TAG, "[UT] PASS ut_pc audio_tx=%d audio_rx=%d video_tx=%d twcc=%d remb=%d bulk_ok=%d bulk_bad=%d",
             u->audio_tx_count, u->audio_rx_count, u->video_tx_count,
             u->twcc_count, u->remb_count, u->bulk_rx_ok, u->bulk_rx_bad);
    ret = 0;

cleanup:
    if (u->running) {
        u->running = false;
        while (!u->stopped) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    if (u->peer) {
        esp_peer_close(u->peer);
        u->peer = NULL;
    }
    if (u->lock) {
        vSemaphoreDelete(u->lock);
    }
    free(ice_url);
    free(ice_user);
    free(ice_pass);
    free(url);
    free(cfg_json);
    free(remote_sdp);
    free(u);
    return ret;
}
