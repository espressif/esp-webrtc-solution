#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int wifi_init_softap(void);
int wifi_connect_sta(const char *ssid, const char *password);

/* On-device local UT suite covering SCTP, codecs, RTP transformer, data channels,
 * TWCC/PLI/directions/disconnect, and renegotiation/API guards (no PC required). */
int peer_ut_run_local(void);

/* Run a single named local UT case (or "all" for full local suite). */
int peer_ut_run_local_case(const char *case_name);

/* Open, run until used memory stops growing, close, and repeat.
 * Each settled point is compared with the previous one. */
int peer_ut_run_steady(void);

/* End-to-end ESP32 <-> PC Chromium UT (Issues #213/#214, STUN/TURN/TCP/NACK/SCTP drop). */
int peer_ut_run_pc(const char *base_url, const char *role_override, int recv_timeout_ms);

#ifdef __cplusplus
}
#endif
