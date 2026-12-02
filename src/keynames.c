#include "seekey.h"

#include <libevdev/libevdev.h>
#include <linux/input-event-codes.h>

typedef struct {
    guint code;
    const char *name;
} KeyName;

static const KeyName KEY_NAMES[] = {
    {KEY_ESC, "Esc"},
    {KEY_1, "1"}, {KEY_2, "2"}, {KEY_3, "3"}, {KEY_4, "4"}, {KEY_5, "5"},
    {KEY_6, "6"}, {KEY_7, "7"}, {KEY_8, "8"}, {KEY_9, "9"}, {KEY_0, "0"},
    {KEY_MINUS, "-"}, {KEY_EQUAL, "="}, {KEY_BACKSPACE, "Backspace"},
    {KEY_TAB, "Tab"},
    {KEY_Q, "Q"}, {KEY_W, "W"}, {KEY_E, "E"}, {KEY_R, "R"}, {KEY_T, "T"},
    {KEY_Y, "Y"}, {KEY_U, "U"}, {KEY_I, "I"}, {KEY_O, "O"}, {KEY_P, "P"},
    {KEY_LEFTBRACE, "["}, {KEY_RIGHTBRACE, "]"}, {KEY_ENTER, "Enter"},
    {KEY_LEFTCTRL, "Ctrl"}, {KEY_RIGHTCTRL, "Ctrl"},
    {KEY_A, "A"}, {KEY_S, "S"}, {KEY_D, "D"}, {KEY_F, "F"}, {KEY_G, "G"},
    {KEY_H, "H"}, {KEY_J, "J"}, {KEY_K, "K"}, {KEY_L, "L"},
    {KEY_SEMICOLON, ";"}, {KEY_APOSTROPHE, "'"}, {KEY_GRAVE, "`"},
    {KEY_LEFTSHIFT, "Shift"}, {KEY_RIGHTSHIFT, "Shift"},
    {KEY_BACKSLASH, "\\"},
    {KEY_Z, "Z"}, {KEY_X, "X"}, {KEY_C, "C"}, {KEY_V, "V"}, {KEY_B, "B"},
    {KEY_N, "N"}, {KEY_M, "M"}, {KEY_COMMA, ","}, {KEY_DOT, "."},
    {KEY_SLASH, "/"}, {KEY_KPASTERISK, "Num *"},
    {KEY_LEFTALT, "Alt"}, {KEY_RIGHTALT, "AltGr"},
    {KEY_SPACE, "Space"}, {KEY_CAPSLOCK, "Caps Lock"},
    {KEY_F1, "F1"}, {KEY_F2, "F2"}, {KEY_F3, "F3"}, {KEY_F4, "F4"},
    {KEY_F5, "F5"}, {KEY_F6, "F6"}, {KEY_F7, "F7"}, {KEY_F8, "F8"},
    {KEY_F9, "F9"}, {KEY_F10, "F10"}, {KEY_NUMLOCK, "Num Lock"},
    {KEY_SCROLLLOCK, "Scroll Lock"}, {KEY_KP7, "Num 7"}, {KEY_KP8, "Num 8"},
    {KEY_KP9, "Num 9"}, {KEY_KPMINUS, "Num -"}, {KEY_KP4, "Num 4"},
    {KEY_KP5, "Num 5"}, {KEY_KP6, "Num 6"}, {KEY_KPPLUS, "Num +"},
    {KEY_KP1, "Num 1"}, {KEY_KP2, "Num 2"}, {KEY_KP3, "Num 3"},
    {KEY_KP0, "Num 0"}, {KEY_KPDOT, "Num ."},
    {KEY_F11, "F11"}, {KEY_F12, "F12"}, {KEY_KPENTER, "Num Enter"},
    {KEY_F13, "F13"}, {KEY_F14, "F14"}, {KEY_F15, "F15"}, {KEY_F16, "F16"},
    {KEY_F17, "F17"}, {KEY_F18, "F18"}, {KEY_F19, "F19"}, {KEY_F20, "F20"},
    {KEY_F21, "F21"}, {KEY_F22, "F22"}, {KEY_F23, "F23"}, {KEY_F24, "F24"},
    {KEY_KPSLASH, "Num /"}, {KEY_HOME, "Home"},
    {KEY_UP, "Up"}, {KEY_PAGEUP, "Page Up"}, {KEY_LEFT, "Left"},
    {KEY_RIGHT, "Right"}, {KEY_END, "End"}, {KEY_DOWN, "Down"},
    {KEY_PAGEDOWN, "Page Down"}, {KEY_INSERT, "Insert"}, {KEY_DELETE, "Delete"},
    {KEY_PAUSE, "Pause"}, {KEY_LEFTMETA, "Super"}, {KEY_RIGHTMETA, "Super"},
    {KEY_COMPOSE, "Menu"}, {KEY_STOP, "Stop"}, {KEY_AGAIN, "Again"},
    {KEY_PROPS, "Props"}, {KEY_UNDO, "Undo"}, {KEY_FRONT, "Front"},
    {KEY_COPY, "Copy"}, {KEY_OPEN, "Open"}, {KEY_PASTE, "Paste"},
    {KEY_FIND, "Find"}, {KEY_CUT, "Cut"}, {KEY_HELP, "Help"},
    {KEY_CALC, "Calculator"}, {KEY_WWW, "Web"},
    {KEY_BACK, "Back"}, {KEY_FORWARD, "Forward"},
    {KEY_REFRESH, "Refresh"}, {KEY_EDIT, "Edit"},
    {KEY_SCROLLUP, "Scroll Up"}, {KEY_SCROLLDOWN, "Scroll Down"},
};

/* These are actions reported by Linux, not guesses about a laptop's F-row.
 * The same table bounds what a non-keyboard hotkey reader can publish.
 * Prefer Unicode text presentation, not font-private icon codes. */
static const struct { const char *name, *icon; } LAPTOP_ACTIONS[] = {
    [KEY_MUTE]             = {"Mute", "♪×"},
    [KEY_VOLUMEDOWN]       = {"Volume Down", "♪−"},
    [KEY_VOLUMEUP]         = {"Volume Up", "♪+"},
    [KEY_MICMUTE]          = {"Mic Mute", "🎙︎×"},
    [KEY_PREVIOUSSONG]     = {"Previous", "|◂"},
    [KEY_NEXTSONG]         = {"Next", "▸|"},
    [KEY_PLAYPAUSE]        = {"Play/Pause", "▸Ⅱ"},
    [KEY_PLAY]             = {"Play", "▸"},
    [KEY_PLAYCD]           = {"Play", "▸"},
    [KEY_PAUSECD]          = {"Pause Media", "Ⅱ"},
    [KEY_STOPCD]           = {"Stop", "■"},
    [KEY_REWIND]           = {"Rewind", "◂◂"},
    [KEY_FASTFORWARD]      = {"Fast Forward", "▸▸"},
    [KEY_RECORD]           = {"Record", "●"},
    [KEY_EJECTCD]          = {"Eject", "⏏︎"},
    [KEY_BRIGHTNESSDOWN]   = {"Brightness Down", "☀︎−"},
    [KEY_BRIGHTNESSUP]     = {"Brightness Up", "☀︎+"},
    [KEY_BRIGHTNESS_CYCLE] = {"Brightness Cycle", "☀︎↻"},
    [KEY_BRIGHTNESS_AUTO]  = {"Auto Brightness", "☀︎A"},
    [KEY_BRIGHTNESS_MIN]   = {"Minimum Brightness", "☀︎↓"},
    [KEY_BRIGHTNESS_MAX]   = {"Maximum Brightness", "☀︎↑"},
    [KEY_KBDILLUMTOGGLE]   = {"Keyboard Backlight", "⌨︎☼"},
    [KEY_KBDILLUMDOWN]     = {"Keyboard Backlight Down", "⌨︎−"},
    [KEY_KBDILLUMUP]       = {"Keyboard Backlight Up", "⌨︎+"},
    [KEY_SWITCHVIDEOMODE]  = {"Switch Display", "▣⇄"},
    [KEY_DISPLAYTOGGLE]    = {"Display Toggle", "▣↻"},
    [KEY_DISPLAY_OFF]      = {"Display Off", "▣×"},
    [KEY_VIDEO_NEXT]       = {"Next Display", "▣→"},
    [KEY_VIDEO_PREV]       = {"Previous Display", "▣←"},
    [KEY_ROTATE_DISPLAY]   = {"Rotate Display", "▣⤾"},
#ifdef KEY_REFRESH_RATE_TOGGLE
    [KEY_REFRESH_RATE_TOGGLE] = {"Refresh Rate", "Hz↻"},
#endif
    [KEY_WLAN]             = {"Wi-Fi", "((•))"},
    [KEY_WWAN]             = {"Mobile Broadband", "▂▄▆"},
    [KEY_BLUETOOTH]        = {"Bluetooth", "BT"},
    [KEY_RFKILL]           = {"Airplane Mode", "✈︎"},
    [KEY_TOUCHPAD_TOGGLE]  = {"Touchpad Toggle", "▱↻"},
    [KEY_TOUCHPAD_ON]      = {"Touchpad On", "▱✓"},
    [KEY_TOUCHPAD_OFF]     = {"Touchpad Off", "▱×"},
    [KEY_SYSRQ]            = {"Print", "▣◎"},
#ifdef KEY_SELECTIVE_SCREENSHOT
    [KEY_SELECTIVE_SCREENSHOT] = {"Screenshot Region", "⌗◎"},
#endif
    [KEY_CAMERA]           = {"Camera", "📷︎"},
#ifdef KEY_CAMERA_ACCESS_TOGGLE
    [KEY_CAMERA_ACCESS_TOGGLE]  = {"Camera Toggle", "📷︎↻"},
    [KEY_CAMERA_ACCESS_ENABLE]  = {"Camera On", "📷︎✓"},
    [KEY_CAMERA_ACCESS_DISABLE] = {"Camera Off", "📷︎×"},
#endif
#ifdef KEY_PRIVACY_SCREEN_TOGGLE
    [KEY_PRIVACY_SCREEN_TOGGLE] = {"Privacy Screen", "▣◐"},
#endif
    [KEY_SCREENLOCK]       = {"Screen Lock", "🔒︎"},
    [KEY_SLEEP]            = {"Sleep", "☾"},
    [KEY_SUSPEND]          = {"Suspend", "☾↓"},
    [KEY_POWER]            = {"Power", "⏻"},
    [KEY_BATTERY]          = {"Battery", "🔋︎"},
#ifdef KEY_NOTIFICATION_CENTER
    [KEY_NOTIFICATION_CENTER] = {"Notifications", "ⓘ"},
#endif
#ifdef KEY_DO_NOT_DISTURB
    [KEY_DO_NOT_DISTURB]   = {"Do Not Disturb", "⊖"},
#endif
    [KEY_FN]               = {"Fn", "Fn"},
    /* Encoded Fn chords identify the key, not its firmware-specific action. */
#define FN_CHORD(key, legend) [key] = {"Fn+" legend, "Fn + " legend}
    FN_CHORD(KEY_FN_ESC, "Esc"),
    FN_CHORD(KEY_FN_F1, "F1"), FN_CHORD(KEY_FN_F2, "F2"),
    FN_CHORD(KEY_FN_F3, "F3"), FN_CHORD(KEY_FN_F4, "F4"),
    FN_CHORD(KEY_FN_F5, "F5"), FN_CHORD(KEY_FN_F6, "F6"),
    FN_CHORD(KEY_FN_F7, "F7"), FN_CHORD(KEY_FN_F8, "F8"),
    FN_CHORD(KEY_FN_F9, "F9"), FN_CHORD(KEY_FN_F10, "F10"),
    FN_CHORD(KEY_FN_F11, "F11"), FN_CHORD(KEY_FN_F12, "F12"),
    FN_CHORD(KEY_FN_1, "1"), FN_CHORD(KEY_FN_2, "2"),
    FN_CHORD(KEY_FN_D, "D"), FN_CHORD(KEY_FN_E, "E"), FN_CHORD(KEY_FN_F, "F"),
    FN_CHORD(KEY_FN_S, "S"), FN_CHORD(KEY_FN_B, "B"),
#ifdef KEY_FN_RIGHT_SHIFT
    FN_CHORD(KEY_FN_RIGHT_SHIFT, "Right Shift"),
#endif
#undef FN_CHORD
};

gboolean seekey_key_is_laptop_action(guint code)
{
    return code < G_N_ELEMENTS(LAPTOP_ACTIONS) && LAPTOP_ACTIONS[code].name != NULL;
}

const char *seekey_key_name(guint code)
{
    if (seekey_key_is_laptop_action(code)) return LAPTOP_ACTIONS[code].name;
    for (gsize i = 0; i < G_N_ELEMENTS(KEY_NAMES); i++) {
        if (KEY_NAMES[i].code == code) {
            return KEY_NAMES[i].name;
        }
    }

    static GPrivate unknown_key = G_PRIVATE_INIT(g_free);
    char *buffer = g_private_get(&unknown_key);
    if (buffer == NULL) {
        buffer = g_malloc0(32);
        g_private_set(&unknown_key, buffer);
    }
    g_snprintf(buffer, 32, "Key %u", code);
    return buffer;
}

const char *seekey_key_text(guint code, gboolean shifted, gboolean caps_lock)
{
    /* Caps Lock affects letters only. Holding Shift while Caps Lock is on
     * temporarily returns letters to lowercase, matching normal keyboard
     * behaviour. Symbols and digits continue to depend on Shift alone. */
    gboolean uppercase = shifted != caps_lock;

    switch (code) {
    case KEY_A: return uppercase ? "A" : "a";
    case KEY_B: return uppercase ? "B" : "b";
    case KEY_C: return uppercase ? "C" : "c";
    case KEY_D: return uppercase ? "D" : "d";
    case KEY_E: return uppercase ? "E" : "e";
    case KEY_F: return uppercase ? "F" : "f";
    case KEY_G: return uppercase ? "G" : "g";
    case KEY_H: return uppercase ? "H" : "h";
    case KEY_I: return uppercase ? "I" : "i";
    case KEY_J: return uppercase ? "J" : "j";
    case KEY_K: return uppercase ? "K" : "k";
    case KEY_L: return uppercase ? "L" : "l";
    case KEY_M: return uppercase ? "M" : "m";
    case KEY_N: return uppercase ? "N" : "n";
    case KEY_O: return uppercase ? "O" : "o";
    case KEY_P: return uppercase ? "P" : "p";
    case KEY_Q: return uppercase ? "Q" : "q";
    case KEY_R: return uppercase ? "R" : "r";
    case KEY_S: return uppercase ? "S" : "s";
    case KEY_T: return uppercase ? "T" : "t";
    case KEY_U: return uppercase ? "U" : "u";
    case KEY_V: return uppercase ? "V" : "v";
    case KEY_W: return uppercase ? "W" : "w";
    case KEY_X: return uppercase ? "X" : "x";
    case KEY_Y: return uppercase ? "Y" : "y";
    case KEY_Z: return uppercase ? "Z" : "z";
    case KEY_1: return shifted ? "!" : "1";
    case KEY_2: return shifted ? "@" : "2";
    case KEY_3: return shifted ? "#" : "3";
    case KEY_4: return shifted ? "$" : "4";
    case KEY_5: return shifted ? "%" : "5";
    case KEY_6: return shifted ? "^" : "6";
    case KEY_7: return shifted ? "&" : "7";
    case KEY_8: return shifted ? "*" : "8";
    case KEY_9: return shifted ? "(" : "9";
    case KEY_0: return shifted ? ")" : "0";
    case KEY_MINUS: return shifted ? "_" : "-";
    case KEY_EQUAL: return shifted ? "+" : "=";
    case KEY_LEFTBRACE: return shifted ? "{" : "[";
    case KEY_RIGHTBRACE: return shifted ? "}" : "]";
    case KEY_BACKSLASH: return shifted ? "|" : "\\";
    case KEY_SEMICOLON: return shifted ? ":" : ";";
    case KEY_APOSTROPHE: return shifted ? "\"" : "'";
    case KEY_GRAVE: return shifted ? "~" : "`";
    case KEY_COMMA: return shifted ? "<" : ",";
    case KEY_DOT: return shifted ? ">" : ".";
    case KEY_SLASH: return shifted ? "?" : "/";
    case KEY_SPACE: return " ";
    default: return NULL;
    }
}

const char *seekey_typing_display_text(const SeekeyConfig *config,
                                       const char *typed)
{
    if (config == NULL || typed == NULL) return NULL;
    if (g_strcmp0(config->typing_display, "off") == 0) return NULL;
    if (g_strcmp0(config->typing_display, "masked") == 0)
        return _("<Some Characters>");
    return typed;
}

gboolean seekey_key_is_private_typing(const SeekeyConfig *config,
                                      guint code, guint modifier_mask)
{
    if (config == NULL || g_str_equal(config->typing_display, "full"))
        return FALSE;

    /* evdev cannot distinguish Ctrl+Alt text entry from a shortcut. Right
     * Alt (including a synthesized Ctrl alongside it) also selects text.
     * Super and unambiguous Ctrl/left-Alt shortcuts are still public. */
    guint ctrl_alt = modifier_mask & (SEEKEY_MOD_CTRL | SEEKEY_MOD_ALT);
    if ((modifier_mask & SEEKEY_MOD_SUPER) ||
        (!(modifier_mask & SEEKEY_MOD_ALTGR) &&
         (ctrl_alt == SEEKEY_MOD_CTRL || ctrl_alt == SEEKEY_MOD_ALT)))
        return FALSE;

    /* These keys can type characters even when the US text mapper cannot
     * resolve them. Keep their physical locations private regardless of
     * Num Lock or the active layout; shortcuts remain visible above. */
    if ((code >= KEY_BRL_DOT1 && code <= KEY_BRL_DOT10) ||
        (code >= KEY_NUMERIC_0 && code <= KEY_NUMERIC_D))
        return TRUE;
    switch (code) {
    case KEY_102ND: case KEY_RO: case KEY_YEN: case KEY_ZENKAKUHANKAKU:
    case KEY_DOLLAR: case KEY_EURO:
    case KEY_NUMERIC_11: case KEY_NUMERIC_12:
    case KEY_KP0: case KEY_KP1: case KEY_KP2: case KEY_KP3: case KEY_KP4:
    case KEY_KP5: case KEY_KP6: case KEY_KP7: case KEY_KP8: case KEY_KP9:
    case KEY_KPDOT: case KEY_KPPLUS: case KEY_KPMINUS:
    case KEY_KPASTERISK: case KEY_KPSLASH:
    case KEY_KPEQUAL: case KEY_KPPLUSMINUS: case KEY_KPCOMMA: case KEY_KPJPCOMMA:
    case KEY_KPLEFTPAREN: case KEY_KPRIGHTPAREN:
        return TRUE;
    default:
        return seekey_key_text(code, FALSE, FALSE) != NULL;
    }
}

/* Default key → icon table.  Config overrides checked first. */
typedef struct {
    guint code;
    const char *icon;
} IconEntry;

static const IconEntry DEFAULT_ICONS[] = {
    {KEY_BACKSPACE,   "⌫"},   /* U+232B */
    {KEY_ENTER,       "↵"},
    {KEY_SPACE,       "␣"},
    {KEY_TAB,         "↹"},
    {KEY_ESC,         "⎋"},
    {KEY_DELETE,      "⌦"},
    {KEY_UP,          "⬆"},
    {KEY_DOWN,        "⬇"},
    {KEY_LEFT,        "⬅"},
    {KEY_RIGHT,       "➡"},
    {KEY_PAGEUP,      "⇞"},
    {KEY_PAGEDOWN,    "⇟"},
    {KEY_HOME,        "⇱"},
    {KEY_END,         "⇲"},
    {KEY_KPENTER,     "⌤"},
};

const char *seekey_key_icon(guint code, const SeekeyConfig *config)
{
    const char *mouse_name = seekey_mouse_button_name(code);
    if (config->icon_override_count) {
        const char *name = mouse_name ? mouse_name : seekey_key_name(code);
        for (guint i = 0; i < config->icon_override_count; i++) {
            const IconOverride *entry = &config->icon_overrides[i];
            if (g_str_equal(entry->name, name)) return entry->icon;
            if (mouse_name) continue;
            if (code <= KEY_MAX && g_str_has_prefix(entry->name, "KEY_") &&
                libevdev_event_code_from_name(EV_KEY, entry->name) == (int)code)
                return entry->icon;
            /* Existing overrides for formerly unnamed keys still work. */
            if (g_str_has_prefix(entry->name, "Key ")) {
                char numeric[32];
                g_snprintf(numeric, sizeof(numeric), "Key %u", code);
                if (g_str_equal(entry->name, numeric)) return entry->icon;
            }
        }
    }

    /* Default mouse buttons and scrolling are graphics, not font glyphs. */
    if (mouse_name != NULL) return NULL;
    if (seekey_key_is_laptop_action(code)) return LAPTOP_ACTIONS[code].icon;
    for (gsize i = 0; i < G_N_ELEMENTS(DEFAULT_ICONS); i++) {
        if (DEFAULT_ICONS[i].code == code) {
            return DEFAULT_ICONS[i].icon;
        }
    }

    return NULL;
}

const char *seekey_mouse_button_name(guint code)
{
    switch (code) {
    case BTN_LEFT:    return "LMB";
    case BTN_RIGHT:   return "RMB";
    case BTN_MIDDLE:  return "MMB";
    case BTN_SIDE:    return "Btn4";
    case BTN_EXTRA:   return "Btn5";
    case BTN_FORWARD: return "Fwd";
    case BTN_BACK:    return "Back";
    case BTN_TASK:    return "Task";
    case SEEKEY_SCROLL_UP:    return "Scroll↑";
    case SEEKEY_SCROLL_DOWN:  return "Scroll↓";
    case SEEKEY_SCROLL_LEFT:  return "Scroll←";
    case SEEKEY_SCROLL_RIGHT: return "Scroll→";
    default:          return NULL;
    }
}

gboolean seekey_is_modifier(guint code)
{
    switch (code) {
    case KEY_FN:
    case KEY_LEFTCTRL:
    case KEY_RIGHTCTRL:
    case KEY_LEFTSHIFT:
    case KEY_RIGHTSHIFT:
    case KEY_LEFTALT:
    case KEY_RIGHTALT:
    case KEY_LEFTMETA:
    case KEY_RIGHTMETA:
        return TRUE;
    default:
        return FALSE;
    }
}
