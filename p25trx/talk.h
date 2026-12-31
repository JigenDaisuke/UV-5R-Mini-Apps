// talk.c: P25 voice from the app's web page
#pragma once
#include <stdbool.h>
void TALK_Open(void *room);              // room for the ring, 1.5 KB
void TALK_Close(void);
bool TALK_Line(const char *s);           // "d <base64>" -> taken
bool TALK_Ready(void);                   // enough has come to start sending
const char *TALK_Send(void);             // sends until the page stops; 0, or why the radio refused
