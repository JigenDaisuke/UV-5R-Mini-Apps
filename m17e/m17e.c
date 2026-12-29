// M17-E: the M17 app with keys: an encrypted call plays when its key has been put in, and stays silent when it has not. M17 read from the receive-audio wire and decoded here; the voice (Codec 2, LGPL 2.1: CODEC2-LICENSE) on the
// speaker. Receive only. m17rx.c has the frames, dvapp.h the app (shared with DPMR-E).
#define APP_VERSION "0.1"
#define APP_MODES "M17-E"                                  // MODULATION offers it (system 1.0.28)
#define APP_NEEDS "SYS_Feature"
#include "app/userapp.h"
#include "dvapp.h"

USER_APP_RX("M17-E", enter, key, tick, leave, "MENU  LISTEN/STOP\nUP/DN  TUNE\n1  SCAN CHANNELS\n0  KEYS\n7/8  WIRE LEVEL\n*  FLIP LEVELS\nEXIT  STOP/LEAVE");
