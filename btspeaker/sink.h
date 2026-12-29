/* Open-UV5R-Mini: a small A2DP sink. A phone or PC finds the radio as a Bluetooth speaker, connects and sends SBC sound. It sits where spp.c
 * sits: btc.c calls the same SPP_* functions. The sound itself (channel SINK_CID_MEDIA) does not go through here: the app takes those
 * frames from the ACL packets, SINK_Media finds the SBC in one. Tested on the PC with a pretend phone, tests/sink_host.py. */
#ifndef BT_SINK_H
#define BT_SINK_H
#include <stdint.h>
#include <stdbool.h>
#include "spp.h"

#define SINK_CID_MEDIA 0x41u
#define SINK_MTU       672u              /* the biggest frame of sound we take */
#define SINK_BITPOOL   35u               /* the best quality we ask for: 229 kbit/s in joint stereo at 44.1 kHz */

enum { SINK_IDLE, SINK_LINK, SINK_CONFIG, SINK_OPEN, SINK_STREAM };   /* nobody, a link, the format is chosen, paused, playing */
uint8_t  SINK_State(void);
uint16_t SINK_Media(const uint8_t *frame, uint16_t n, uint16_t *at);
#endif
