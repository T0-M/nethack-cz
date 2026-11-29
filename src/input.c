/* SPDX-License-Identifier: MIT
 *
 * Keyboard input straight from evdev.
 *
 * The CardputerZero's TCA8418 keypad driver reports the "Sym" layer as
 * extra kernel key codes (e.g. Sym+Q arrives as code 26). The launcher keeps
 * that table in /usr/share/keymaps/tca8418_keypad_m5stack_keymap.map; we read
 * the same file and fall back to the built-in copy below.
 */
#define _DEFAULT_SOURCE
#include "input.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef KEY_FN
#define KEY_FN 0x1d0
#endif

#define KEYMAP_PATH "/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map"

typedef struct { int code; uint32_t ch; } custom_t;

static custom_t custom[64] = {
    {26, '!'}, {27, '@'}, {39, '#'}, {40, '$'}, {41, '%'}, {43, '^'},
    {51, '&'}, {52, '*'}, {53, '('}, {94, ')'}, {55, '~'}, {69, '`'},
    {70, '_'}, {71, '-'}, {72, '+'}, {73, '='}, {74, '['}, {75, ']'},
    {76, '{'}, {77, '}'}, {79, ';'}, {80, ':'}, {81, '\''}, {82, '"'},
    {83, '<'}, {85, '>'}, {86, '\\'}, {89, '|'}, {90, ','}, {91, '.'},
    {92, '/'}, {93, '?'},
};
static int ncustom = 32;

static const struct { const char *name; char ch; } symnames[] = {
    {"exclam", '!'}, {"at", '@'}, {"numbersign", '#'}, {"dollar", '$'},
    {"percent", '%'}, {"asciicircum", '^'}, {"ampersand", '&'},
    {"asterisk", '*'}, {"parenleft", '('}, {"parenright", ')'},
    {"asciitilde", '~'}, {"grave", '`'}, {"underscore", '_'}, {"minus", '-'},
    {"plus", '+'}, {"equal", '='}, {"bracketleft", '['}, {"bracketright", ']'},
    {"braceleft", '{'}, {"braceright", '}'}, {"semicolon", ';'}, {"colon", ':'},
    {"apostrophe", '\''}, {"quotedbl", '"'}, {"less", '<'}, {"greater", '>'},
    {"backslash", '\\'}, {"bar", '|'}, {"comma", ','}, {"period", '.'},
    {"slash", '/'}, {"question", '?'}, {"space", ' '},
};

static void load_keymap_file(void)
{
    FILE *f = fopen(KEYMAP_PATH, "r");
    if (!f) return;
    custom_t tmp[64];
    int n = 0;
    char line[256];
    while (n < 64 && fgets(line, sizeof line, f)) {
        unsigned code;
        char name[64];
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        if (sscanf(line, " keycode %u = %63s", &code, name) != 2) continue;
        uint32_t ch = 0;
        if (strlen(name) == 1) ch = (unsigned char)name[0];
        for (size_t i = 0; !ch && i < sizeof symnames / sizeof symnames[0]; i++)
            if (!strcmp(symnames[i].name, name)) ch = (unsigned char)symnames[i].ch;
        if (ch) tmp[n++] = (custom_t){(int)code, ch};
    }
    fclose(f);
    if (n > 0) {
        memcpy(custom, tmp, sizeof(custom_t) * n);
        ncustom = n;
    }
}

static int has_bit(const unsigned long *bits, int bit)
{
    return (bits[bit / (8 * sizeof(long))] >> (bit % (8 * sizeof(long)))) & 1;
}

void input_open(input_t *in)
{
    memset(in, 0, sizeof *in);
    load_keymap_file();

    const char *env = getenv("NHCZ_INPUT");
    DIR *d = opendir("/dev/input");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && in->nfds < INPUT_MAX_FDS) {
        char path[300];
        if (strncmp(e->d_name, "event", 5)) continue;
        snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
        if (env && *env && strcmp(env, path)) continue;
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1] = {0};
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 || !has_bit(keys, KEY_A)) {
            close(fd);
            continue;
        }
        struct input_id id = {0};
        ioctl(fd, EVIOCGID, &id);
        /* Keep keys away from the launcher while we own the screen. */
        ioctl(fd, EVIOCGRAB, 1);
        in->custom_ok[in->nfds] = id.bustype != BUS_USB && id.bustype != BUS_BLUETOOTH;
        in->fds[in->nfds++] = fd;
    }
    closedir(d);
}

void input_close(input_t *in)
{
    for (int i = 0; i < in->nfds; i++) {
        ioctl(in->fds[i], EVIOCGRAB, 0);
        close(in->fds[i]);
    }
    in->nfds = 0;
}

/* US layout: unshifted / shifted */
static const char *const base_lo[KEY_SLASH + 1] = {
    [KEY_1] = "1", [KEY_2] = "2", [KEY_3] = "3", [KEY_4] = "4", [KEY_5] = "5",
    [KEY_6] = "6", [KEY_7] = "7", [KEY_8] = "8", [KEY_9] = "9", [KEY_0] = "0",
    [KEY_MINUS] = "-", [KEY_EQUAL] = "=", [KEY_Q] = "q", [KEY_W] = "w",
    [KEY_E] = "e", [KEY_R] = "r", [KEY_T] = "t", [KEY_Y] = "y", [KEY_U] = "u",
    [KEY_I] = "i", [KEY_O] = "o", [KEY_P] = "p", [KEY_LEFTBRACE] = "[",
    [KEY_RIGHTBRACE] = "]", [KEY_A] = "a", [KEY_S] = "s", [KEY_D] = "d",
    [KEY_F] = "f", [KEY_G] = "g", [KEY_H] = "h", [KEY_J] = "j", [KEY_K] = "k",
    [KEY_L] = "l", [KEY_SEMICOLON] = ";", [KEY_APOSTROPHE] = "'",
    [KEY_GRAVE] = "`", [KEY_BACKSLASH] = "\\", [KEY_Z] = "z", [KEY_X] = "x",
    [KEY_C] = "c", [KEY_V] = "v", [KEY_B] = "b", [KEY_N] = "n", [KEY_M] = "m",
    [KEY_COMMA] = ",", [KEY_DOT] = ".", [KEY_SLASH] = "/",
};
static const char *const base_hi[KEY_SLASH + 1] = {
    [KEY_1] = "!", [KEY_2] = "@", [KEY_3] = "#", [KEY_4] = "$", [KEY_5] = "%",
    [KEY_6] = "^", [KEY_7] = "&", [KEY_8] = "*", [KEY_9] = "(", [KEY_0] = ")",
    [KEY_MINUS] = "_", [KEY_EQUAL] = "+", [KEY_LEFTBRACE] = "{",
    [KEY_RIGHTBRACE] = "}", [KEY_SEMICOLON] = ":", [KEY_APOSTROPHE] = "\"",
    [KEY_GRAVE] = "~", [KEY_BACKSLASH] = "|", [KEY_COMMA] = "<",
    [KEY_DOT] = ">", [KEY_SLASH] = "?",
};

int input_read(input_t *in, int idx, key_event_t *out, int n)
{
    struct input_event ev[32];
    int count = 0;
    ssize_t r = read(in->fds[idx], ev, sizeof ev);
    if (r <= 0) return 0;
    int m = (int)(r / sizeof ev[0]);
    for (int i = 0; i < m && count < n; i++) {
        if (ev[i].type != EV_KEY) continue;
        int code = ev[i].code, val = ev[i].value; /* 0 up, 1 down, 2 repeat */
        int down = val != 0;
        switch (code) {
        case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: in->shift = down; continue;
        case KEY_LEFTCTRL:  case KEY_RIGHTCTRL:  in->ctrl = down;  continue;
        case KEY_LEFTALT:   case KEY_RIGHTALT:   in->alt = down;   continue;
        case KEY_FN:                             in->fn = down;    continue;
        case KEY_CAPSLOCK: if (val == 1) in->caps = !in->caps;     continue;
        }
        key_event_t k = {0};
        k.mods = (in->shift ? MOD_SHIFT : 0) | (in->ctrl ? MOD_CTRL : 0) |
                 (in->alt ? MOD_ALT : 0) | (in->fn ? MOD_FN : 0);
        k.pressed = down;
        k.repeat = val == 2;
        if (code == KEY_ESC) {           /* report release too, for hold detection */
            k.type = K_ESC;
            out[count++] = k;
            continue;
        }
        if (!down) continue;

        /* CardputerZero Fn layer (as printed on the keys and used by the
         * launcher): Fn+F/Z/X/C arrows, Fn+K/L page up/down, Fn+N/M home/end. */
        if (in->fn) {
            int nav = 0;
            switch (code) {
            case KEY_F: nav = K_UP; break;
            case KEY_X: nav = K_DOWN; break;
            case KEY_Z: nav = K_LEFT; break;
            case KEY_C: nav = K_RIGHT; break;
            case KEY_K: nav = K_PGUP; break;
            case KEY_L: nav = K_PGDN; break;
            case KEY_N: nav = K_HOME; break;
            case KEY_M: nav = K_END; break;
            }
            if (nav) {
                k.type = nav;
                k.mods &= ~MOD_FN;
                out[count++] = k;
                continue;
            }
        }

        if (in->custom_ok[idx]) {
            int hit = 0;
            for (int c = 0; c < ncustom; c++)
                if (custom[c].code == code) {
                    k.type = K_CHAR;
                    k.ch = custom[c].ch;
                    k.mods &= ~MOD_SHIFT;
                    hit = 1;
                    break;
                }
            if (hit) { out[count++] = k; continue; }
        }

        switch (code) {
        case KEY_ENTER: case KEY_KPENTER: k.type = K_ENTER; break;
        case KEY_BACKSPACE: k.type = K_BACKSPACE; break;
        case KEY_TAB: k.type = K_TAB; break;
        case KEY_UP: k.type = K_UP; break;
        case KEY_DOWN: k.type = K_DOWN; break;
        case KEY_LEFT: k.type = K_LEFT; break;
        case KEY_RIGHT: k.type = K_RIGHT; break;
        case KEY_HOME: k.type = K_HOME; break;
        case KEY_END: k.type = K_END; break;
        case KEY_PAGEUP: k.type = K_PGUP; break;
        case KEY_PAGEDOWN: k.type = K_PGDN; break;
        case KEY_DELETE: k.type = K_DEL; break;
        case KEY_SPACE: k.type = K_CHAR; k.ch = ' '; break;
        default:
            if (code <= KEY_SLASH && base_lo[code]) {
                const char *s = base_lo[code];
                int letter = isalpha((unsigned char)s[0]);
                int up = in->shift ^ (letter && in->caps);
                if (up && letter) k.ch = (uint32_t)toupper((unsigned char)s[0]);
                else if (in->shift && base_hi[code]) k.ch = (unsigned char)base_hi[code][0];
                else k.ch = (unsigned char)s[0];
                k.type = K_CHAR;
                k.mods &= ~MOD_SHIFT;
            }
        }
        if (k.type) out[count++] = k;
    }
    return count;
}
