/* Open-UV5R-Mini: the serial port beside the sound: RFCOMM with one channel, for the remote control. Taken from the firmware's src/bt/spp.c,
 * on a channel of sink.c, which has the L2CAP and SDP part. */
#ifndef BT_RFCOMM_H
#define BT_RFCOMM_H
#include <stdint.h>
#include <stdbool.h>
#include "spp.h"

#define RFC_ROOM 100u                    /* bytes in one frame of ours */

void RFC_Reset(void);
void RFC_Frame(const uint8_t *d, uint16_t n);              /* what came on the channel */
bool RFC_Open(void);
int  RFC_Write(const uint8_t *data, uint16_t len, uint16_t mtu);   /* bytes taken: SPP_Write */
void RFC_Tick(void);                     /* credits that found no room in the controller */
void RFC_Close(void);                    /* hang up the serial channel; the sound goes on */

/* sink.c: where a frame of n bytes is put together, and its way out; the bytes that came */
uint8_t *SINK_Frame(void);
int      SINK_SendSerial(uint16_t n);
void     SINK_Serial(const uint8_t *data, uint16_t n);
#endif
