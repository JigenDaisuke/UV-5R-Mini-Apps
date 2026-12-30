/* TORCH MORSE v1.2: Open UV-5R Mini optical Morse. */
/* Vibe coded by Rostislav Persion 2026, seeplusplus@gmail.com */

#include "app/userapp.h"
#include "app/light.h"
#include "module/feature.h"
#include <stdint.h>

#define APP_VERSION "1.2"
#define MAX_MESSAGE 48
#define DOT_MS 70u
#define DASH_MS 500u
#define ELEMENT_GAP_MS 120u
#define LETTER_GAP_MS 600u   /* v1.1: 360 ms */
#define WORD_GAP_MS 840u

static const char *const letters[26] = {
    ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---",
    "-.-", ".-..", "--", "-.", "---", ".--.", "--.-", ".-.", "...", "-",
    "..-", "...-", ".--", "-..-", "-.--", "--.."
};
static const char *const digits[10] = {
    "-----", ".----", "..---", "...--", "....-", ".....",
    "-....", "--...", "---..", "----."
};

static TextEntry_t editor;
static char message[MAX_MESSAGE + 1];
static const LightFeature_t *light;
static const char *code;
static unsigned position;
static uint32_t deadline;
static bool supported, sending, lit, redraw;

static const char *lookup(char c)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    switch (c) {
    case '.': return ".-.-.-";
    case ',': return "--..--";
    case '?': return "..--..";
    case '/': return "-..-.";
    case '-': return "-....-";
    case '+': return ".-.-.";
    case '=': return "-...-";
    case '(': return "-.--.";
    case ')': return "-.--.-";
    case '!': return "-.-.--";
    case '\'': return ".----.";
    default: return 0;
    }
}

static void torch(bool on)
{
    if (supported) light->flashlight(on);
    lit = on;
    redraw = true;
}

static void stop(void)
{
    torch(false);
    if (sending) TEXT_Start(&editor, message, MAX_MESSAGE, TEXT_FREE);
    sending = false;
    code = 0;
}

static void next_char(uint32_t now)
{
    bool word_break = false;
    while (message[position] == ' ') {
        word_break = true;
        ++position;
    }
    while (message[position] && !lookup(message[position])) ++position;
    if (!message[position]) { stop(); return; }
    code = lookup(message[position]);
    deadline = now + (word_break ? WORD_GAP_MS : LETTER_GAP_MS);
}

static void start(void)
{
    if (!supported || !message[0]) return;
    position = 0;
    code = 0;
    sending = true;
    torch(false);
    deadline = gAppsUptimeMs;
}

static void enter(void)
{
    light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, LIGHT_FEATURE_REV);
    supported = (light && light->flashlight);
    sending = false;
    lit = false;
    redraw = true;
    code = 0;
    position = 0;
    message[0] = '\0';
    TEXT_Start(&editor, message, MAX_MESSAGE, TEXT_FREE);
    if (supported) torch(false);
}

static void leave(void) { stop(); }

static AppsResult_t key(KEY_Code_t k)
{
    if (sending) {
        if (k == KEY_ACT_MENU || k == KEY_ACT_EXIT) stop();
        return APPS_STAY;
    }
    if (k == KEY_ACT_EXIT) return APPS_EXIT;
    if (!supported) return APPS_STAY;
    int r = TEXT_Key(&editor, k, gAppsUptimeMs);
    if (r == TEXT_DONE) start();
    else if (r == TEXT_CANCEL) return APPS_EXIT;
    redraw = true;
    return APPS_STAY;
}

static void step(uint32_t now)
{
    if (!sending || (int32_t)(now - deadline) < 0) return;
    if (lit) {
        torch(false);
        if (code && *code) {
            deadline = now + ELEMENT_GAP_MS;
        } else {
            ++position;
            next_char(now);
        }
    } else {
        if (!code) {
            while (message[position] == ' ') ++position;
            while (message[position] && !lookup(message[position])) ++position;
            if (!message[position]) { stop(); return; }
            code = lookup(message[position]);
        }
        char symbol = *code;
        if (!symbol) { stop(); return; }
        ++code;
        torch(true);
        deadline = now + (symbol == '-' ? DASH_MS : DOT_MS);
    }
}

static AppsResult_t tick(bool full)
{
    step(gAppsUptimeMs);
    if (!full && !redraw) return APPS_STAY;
    redraw = false;
    Clear("TORCH MORSE", sending ? "TX" : "T9");
    if (!supported) {
        Print(2, "NO LIGHT API", COLOR_WARN);
        Print(5, "UPDATE FIRMWARE", COLOR_TEXT);
    } else if (sending) {
        Print(1, "SENDING OPTICAL CW", COLOR_ACCENT);
        Print(3, lit ? "TORCH: ON" : "TORCH: OFF", lit ? COLOR_RX : COLOR_DIM);
        Print(6, "MENU/EXIT: STOP", COLOR_INFO);
    } else {
        char line[22];
        TEXT_Line(&editor, line, 21);
        Print(1, "ENTER MESSAGE", COLOR_ACCENT);
        Print(3, line, COLOR_TEXT);
        Print(5, "2-9 LETTERS 0 SPACE", COLOR_DIM);
        Print(6, "1 PUNCT # ABC/123", COLOR_DIM);
        Print(7, "* DELETE", COLOR_DIM);
        Print(8, "MENU: SEND TORCH", COLOR_INFO);
        Print(9, "EXIT: LEAVE", COLOR_DIM);
    }
    return APPS_STAY;
}

USER_APP("TORCH MORSE", enter, key, tick, leave,
         "2-9  TYPE LETTERS\n"
         "0    SPACE\n"
         "#    ABC/123\n"
         "*    DELETE\n"
         "MENU SEND/STOP\n"
         "EXIT STOP/LEAVE");
