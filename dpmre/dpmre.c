// DPMR-E: the DPMR app with keys: a scrambled call plays when its number has been put in, and stays silent when it has not. dPMR read from the receive-audio wire and decoded here; the voice (AMBE+2, by mbelib, ISC: MBELIB-COPYRIGHT) on the
// speaker. Receive only. dpmrrx.c has the frames, dvapp.h the app (shared with M17-E).
#define APP_VERSION "0.1"
#define APP_MODES "DPMR-E"                                  // MODULATION offers it (system 1.0.28)
#define APP_NEEDS "SYS_Feature"
#include "app/userapp.h"
#include "dvapp.h"

USER_APP_RX("DPMR-E", enter, key, tick, leave, "MENU  LISTEN/STOP\nUP/DN  TUNE\n1  SCAN CHANNELS\n0  KEYS\n7/8  WIRE LEVEL\n*  FLIP LEVELS\nEXIT  STOP/LEAVE");
