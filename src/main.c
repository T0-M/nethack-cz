/* SPDX-License-Identifier: MIT
 *
 * nethack-cz: NetHack for the M5Stack CardputerZero.
 *
 * A full-screen launcher + 80x24 terminal that runs the distro's
 * nethack-console package (/usr/games/nethack) or connects to
 * nethack.alt.org, drawn directly on the 320x170 framebuffer.
 *
 *   Fit    4x7 px cells  -> the whole 80x24 screen (320x168)
 *   Medium 5x8 px cells  -> 64x21 window that follows the cursor
 *   Large  6x10 px cells -> 53x17 window that follows the cursor
 *   XL     8x13 px cells -> 40x13 window that follows the cursor
 *
 * In the zoomed views the top message line and the two status lines stay
 * pinned; the map rows in between scroll to keep the cursor (your @) visible.
 */
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vterm.h>

#include "fb.h"
#include "fonts.h"
#include "input.h"

#ifndef NHCZ_VERSION
#define NHCZ_VERSION "dev"
#endif

#define TERM_COLS 80
#define TERM_ROWS 24
#define NETHACK_BIN "/usr/games/nethack"
#define NETHACK_LIBDIR "/usr/lib/games/nethack"
#define NETHACK_GAME NETHACK_LIBDIR "/nethack-console"
#define NETHACK_VARDIR "/var/games/nethack"
#define NAO_HOST "alt.org"
#define ESC_HOLD_MS 1200

/* ---------- colours ---------- */
#define C_BG      0x000000
#define C_FG      0xc8c8c8
#define C_ACCENT  0xffb000
#define C_DIM     0x707070
#define C_PANEL   0x1c1c24
#define C_SEL     0x3a2a00

static const uint32_t palette16[16] = {
    0x000000, 0xcc3333, 0x33bb33, 0xc8a000, 0x3b6eff, 0xbb44cc, 0x22b5c8, 0xc8c8c8,
    0x666666, 0xff6655, 0x66ff66, 0xffee55, 0x77aaff, 0xff77ff, 0x66ffff, 0xffffff,
};

/* ---------- state ---------- */
typedef enum { V_FIT, V_MEDIUM, V_LARGE, V_XL, V_COUNT } view_t;
typedef enum { S_MENU, S_HELP, S_TERM, S_OVERLAY } screen_t;

static fb_t g_fb;
static input_t g_in;
static int g_headless;
static volatile sig_atomic_t g_quit;

static VTerm *g_vt;
static VTermScreen *g_vs;
static int g_pty = -1;
static pid_t g_child = -1;
static VTermPos g_cursor;
static int g_cursor_visible = 1;
static int g_dirty = 1;
static view_t g_view = V_FIT;
static int g_vx, g_vy;                 /* top-left of the zoomed map window */
static screen_t g_screen = S_MENU;
static int g_menu_sel;
static int g_overlay_sel;
static char g_toast[64];
static long g_toast_until;
static long g_esc_down_at = -1;
static int g_esc_hold_fired;
static char g_status_msg[96];
static int g_ended;                    /* session over, waiting for a key */

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_toast, sizeof g_toast, fmt, ap);
    va_end(ap);
    g_toast_until = now_ms() + 1400;
    g_dirty = 1;
}

/* ---------- drawing ---------- */
static const glyph_t *find_glyph(const font_t *f, uint32_t cp)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->glyphs[mid].cp == cp) return &f->glyphs[mid];
        if (f->glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

/* Box drawing is drawn to the full cell so lines join across line spacing.
 * Returns arms as bits: 1 left, 2 right, 4 up, 8 down; 0 if not a box char. */
static int box_arms(uint32_t cp)
{
    switch (cp) {
    case 0x2500: case 0x2501: case 0x2550: return 1 | 2;
    case 0x2502: case 0x2503: case 0x2551: return 4 | 8;
    case 0x250C: case 0x250F: case 0x2554: case 0x256D: return 2 | 8;
    case 0x2510: case 0x2513: case 0x2557: case 0x256E: return 1 | 8;
    case 0x2514: case 0x2517: case 0x255A: case 0x2570: return 2 | 4;
    case 0x2518: case 0x251B: case 0x255D: case 0x256F: return 1 | 4;
    case 0x251C: case 0x2523: case 0x2560: return 2 | 4 | 8;
    case 0x2524: case 0x252B: case 0x2563: return 1 | 4 | 8;
    case 0x252C: case 0x2533: case 0x2566: return 1 | 2 | 8;
    case 0x2534: case 0x253B: case 0x2569: return 1 | 2 | 4;
    case 0x253C: case 0x254B: case 0x256C: return 1 | 2 | 4 | 8;
    }
    return 0;
}

static int draw_special(int x, int y, int cw, int chh, uint32_t cp, uint32_t fg)
{
    int arms = box_arms(cp);
    int cx = x + (cw - 1) / 2, cy = y + (chh - 1) / 2;
    if (arms) {
        if (arms & 1) fb_rect(&g_fb, x, cy, cx - x + 1, 1, fg);
        if (arms & 2) fb_rect(&g_fb, cx, cy, x + cw - cx, 1, fg);
        if (arms & 4) fb_rect(&g_fb, cx, y, 1, cy - y + 1, fg);
        if (arms & 8) fb_rect(&g_fb, cx, cy, 1, y + chh - cy, fg);
        return 1;
    }
    if (cp == 0x2588) { fb_rect(&g_fb, x, y, cw, chh, fg); return 1; }
    if (cp >= 0x2591 && cp <= 0x2593) {
        for (int yy = 0; yy < chh; yy++)
            for (int xx = 0; xx < cw; xx++) {
                int on = cp == 0x2592 ? ((xx + yy) & 1)
                       : cp == 0x2591 ? ((xx & 1) && !(yy & 1)) : !((xx & 1) && !(yy & 1));
                if (on && x + xx >= 0 && x + xx < SCREEN_W && y + yy >= 0 && y + yy < SCREEN_H)
                    g_fb.px[(y + yy) * SCREEN_W + x + xx] = fg;
            }
        return 1;
    }
    return 0;
}

/* Draw one cell of size cw x ch; the glyph sits at the top-left. */
static void draw_cell(const font_t *f, int x, int y, int cw, int chh, uint32_t cp,
                      uint32_t fg, uint32_t bg, int underline)
{
    fb_rect(&g_fb, x, y, cw, chh, bg);
    if (cp > ' ' && !draw_special(x, y, cw, chh, cp, fg)) {
        const glyph_t *g = find_glyph(f, cp);
        if (!g) g = find_glyph(f, '?');
        if (g) {
            for (int r = 0; r < f->h && r < chh; r++) {
                uint8_t bits = g->rows[r];
                if (!bits) continue;
                int py = y + r;
                if (py < 0 || py >= SCREEN_H) continue;
                for (int c = 0; c < f->w; c++)
                    if (bits & (0x80 >> c)) {
                        int px = x + c;
                        if (px >= 0 && px < SCREEN_W) g_fb.px[py * SCREEN_W + px] = fg;
                    }
            }
        }
    }
    if (underline) fb_rect(&g_fb, x, y + chh - 1, cw, 1, fg);
}

static int draw_text(const font_t *f, int x, int y, const char *s, uint32_t fg, uint32_t bg)
{
    for (; *s; s++, x += f->w) draw_cell(f, x, y, f->w, f->h, (unsigned char)*s, fg, bg, 0);
    return x;
}

static void draw_text_center(const font_t *f, int y, const char *s, uint32_t fg, uint32_t bg)
{
    int w = (int)strlen(s) * f->w;
    draw_text(f, (SCREEN_W - w) / 2, y, s, fg, bg);
}

/* ---------- terminal ---------- */
static uint32_t vcolor_rgb(VTermColor c, int fg)
{
    if (fg ? VTERM_COLOR_IS_DEFAULT_FG(&c) : VTERM_COLOR_IS_DEFAULT_BG(&c))
        return fg ? C_FG : C_BG;
    if (VTERM_COLOR_IS_INDEXED(&c) && c.indexed.idx < 16) return palette16[c.indexed.idx];
    vterm_screen_convert_color_to_rgb(g_vs, &c);
    return ((uint32_t)c.rgb.red << 16) | ((uint32_t)c.rgb.green << 8) | c.rgb.blue;
}

static int cb_damage(VTermRect r, void *u) { (void)r; (void)u; g_dirty = 1; return 1; }
static int cb_movecursor(VTermPos pos, VTermPos old, int visible, void *u)
{
    (void)old; (void)u;
    g_cursor = pos;
    g_cursor_visible = visible;
    g_dirty = 1;
    return 1;
}
static int cb_settermprop(VTermProp p, VTermValue *v, void *u)
{
    (void)u;
    if (p == VTERM_PROP_CURSORVISIBLE) { g_cursor_visible = v->boolean; g_dirty = 1; }
    return 1;
}
static int cb_bell(void *u) { (void)u; return 1; }

static VTermScreenCallbacks screen_cbs = {
    .damage = cb_damage,
    .movecursor = cb_movecursor,
    .settermprop = cb_settermprop,
    .bell = cb_bell,
};

static void vt_output(const char *s, size_t len, void *u)
{
    (void)u;
    while (len > 0 && g_pty >= 0) {
        ssize_t w = write(g_pty, s, len);
        if (w < 0) { if (errno == EINTR || errno == EAGAIN) continue; break; }
        s += w; len -= (size_t)w;
    }
}

static void term_init(void)
{
    g_vt = vterm_new(TERM_ROWS, TERM_COLS);
    vterm_set_utf8(g_vt, 1);
    vterm_output_set_callback(g_vt, vt_output, NULL);
    g_vs = vterm_obtain_screen(g_vt);
    vterm_screen_set_callbacks(g_vs, &screen_cbs, NULL);
    VTermState *st = vterm_obtain_state(g_vt);
    vterm_state_set_bold_highbright(st, 1);
    for (int i = 0; i < 16; i++) {
        VTermColor c;
        vterm_color_rgb(&c, (palette16[i] >> 16) & 0xff, (palette16[i] >> 8) & 0xff, palette16[i] & 0xff);
        vterm_state_set_palette_color(st, i, &c);
    }
    vterm_screen_reset(g_vs, 1);
}

static void term_reset(void)
{
    vterm_screen_reset(g_vs, 1);
    g_cursor.row = g_cursor.col = 0;
    g_cursor_visible = 1;
    g_vx = g_vy = 0;
}

static void term_send(const char *s, size_t n) { vt_output(s, n, NULL); }

static const char *home_dir(void)
{
    const char *h = getenv("HOME");
    if (h && *h) return h;
    struct passwd *pw = getpwuid(getuid());
    return pw ? pw->pw_dir : "/tmp";
}

static int start_session(char *const argv[], int local_nethack)
{
    struct winsize ws = {.ws_row = TERM_ROWS, .ws_col = TERM_COLS,
                         .ws_xpixel = TERM_COLS * 4, .ws_ypixel = TERM_ROWS * 7};
    int master;
    term_reset();
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) {
        snprintf(g_status_msg, sizeof g_status_msg, "Could not open a terminal (%s)", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        unsetenv("COLUMNS");
        unsetenv("LINES");
        if (local_nethack) {
            char rc[512];
            snprintf(rc, sizeof rc, "%s/.nethackrc", home_dir());
            /* Sensible defaults for a tiny screen, only if the player has no rc. */
            if (access(rc, F_OK) != 0 && !getenv("NETHACKOPTIONS"))
                setenv("NETHACKOPTIONS",
                       "color,hilite_pet,lit_corridor,showexp,time,menucolors,"
                       "!number_pad,windowtype:tty", 1);
        }
        if (chdir(home_dir()) != 0) { /* not fatal */ }
        execvp(argv[0], argv);
        fprintf(stderr, "\r\nnethack-cz: cannot run %s: %s\r\n", argv[0], strerror(errno));
        sleep(3);
        _exit(127);
    }
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    fcntl(master, F_SETFD, FD_CLOEXEC);
    g_pty = master;
    g_child = pid;
    g_ended = 0;
    g_screen = S_TERM;
    g_dirty = 1;
    return 0;
}

static void end_session(int kill_child)
{
    if (g_child > 0) {
        if (kill_child) {
            kill(g_child, SIGHUP);
            for (int i = 0; i < 20; i++) {
                if (waitpid(g_child, NULL, WNOHANG) == g_child) { g_child = -1; break; }
                usleep(50000);
            }
            if (g_child > 0) { kill(g_child, SIGKILL); waitpid(g_child, NULL, 0); }
        } else {
            waitpid(g_child, NULL, 0);
        }
    }
    g_child = -1;
    if (g_pty >= 0) close(g_pty);
    g_pty = -1;
    g_screen = S_MENU;
    g_dirty = 1;
}

/* NoNewPrivs set on this process (inherited from whoever launched us)? */
static int no_new_privs(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[128];
    int nnp = 0;
    if (!f) return 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "NoNewPrivs: %d", &nnp) == 1) break;
    fclose(f);
    return nnp;
}

/* Is a playground path writable for us, directly or via the game's setgid group? */
static int pg_writable(const char *path, gid_t game_gid, int setgid_ok)
{
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (access(path, W_OK) == 0) return 1;
    return setgid_ok && st.st_gid == game_gid && (st.st_mode & S_IWGRP);
}

/* Debian's NetHack keeps its lock, save and score files in /var/games/nethack
 * and relies on the game binary being setgid games to write there. That breaks
 * if the files are missing (maintainer scripts didn't run, /var was reset) or
 * if setgid has no effect (launcher sets NoNewPrivs, nosuid mount) or /var is
 * read-only for us: NetHack
 * then stops with "Cannot open file .../perm. Is NetHack installed correctly?" */
static int system_playground_ok(void)
{
    struct stat gs;
    struct statvfs vs;
    if (access(NETHACK_BIN, X_OK) != 0 || stat(NETHACK_GAME, &gs) != 0) return 0;
    int setgid_ok = (gs.st_mode & S_ISGID) && !no_new_privs() &&
                    !(statvfs(NETHACK_GAME, &vs) == 0 && (vs.f_flag & ST_NOSUID));
    /* A sandboxed launcher may mount /var read-only for us. */
    if (statvfs(NETHACK_VARDIR, &vs) == 0 && (vs.f_flag & ST_RDONLY)) return 0;
    return pg_writable(NETHACK_VARDIR, gs.st_gid, setgid_ok) &&
           pg_writable(NETHACK_VARDIR "/perm", gs.st_gid, setgid_ok) &&
           pg_writable(NETHACK_VARDIR "/save", gs.st_gid, setgid_ok);
}

static int mkdir_p(const char *path)
{
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    return (mkdir(tmp, 0755) != 0 && errno != EEXIST) ? -1 : 0;
}

/* A per-user playground, ~/.local/share/nethack-cz/playground, with the game
 * data linked from the system install. Run with -d<dir>, NetHack needs no
 * special permissions. Returns 0 and fills dir on success. */
static int private_playground(char *dir, size_t n)
{
    static const char *links[] = {"nhdat", "symbols", "license"};
    static const char *files[] = {"perm", "record", "logfile", "xlogfile"};
    static const char *subdirs[] = {"save", "dumps"};
    char p[700];
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg == '/') snprintf(dir, n, "%s/nethack-cz/playground", xdg);
    else snprintf(dir, n, "%s/.local/share/nethack-cz/playground", home_dir());
    if (mkdir_p(dir) != 0) return -1;
    for (size_t i = 0; i < sizeof subdirs / sizeof *subdirs; i++) {
        snprintf(p, sizeof p, "%s/%s", dir, subdirs[i]);
        if (mkdir(p, 0755) != 0 && errno != EEXIST) return -1;
    }
    for (size_t i = 0; i < sizeof links / sizeof *links; i++) {
        char src[256];
        snprintf(src, sizeof src, NETHACK_LIBDIR "/%s", links[i]);
        snprintf(p, sizeof p, "%s/%s", dir, links[i]);
        if (access(src, R_OK) != 0) continue;
        unlink(p);
        if (symlink(src, p) != 0) return -1;
    }
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        snprintf(p, sizeof p, "%s/%s", dir, files[i]);
        int fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (fd < 0) return -1;
        close(fd);
    }
    return 0;
}

static void launch_local(void)
{
    if (system_playground_ok()) {
        char *argv[] = {NETHACK_BIN, NULL};
        if (start_session(argv, 1) == 0) toast("Tab: zoom   hold Esc: menu");
        return;
    }
    if (access(NETHACK_GAME, X_OK) != 0) {
        snprintf(g_status_msg, sizeof g_status_msg, "NetHack not found. Run: sudo apt install nethack-console");
        g_dirty = 1;
        return;
    }
    /* Debian's install can't be used as is: play from a private folder. */
    static char dir[600], dflag[610];
    if (private_playground(dir, sizeof dir) != 0) {
        snprintf(g_status_msg, sizeof g_status_msg, "Cannot set up %.60s (%s)", dir, strerror(errno));
        g_dirty = 1;
        return;
    }
    snprintf(dflag, sizeof dflag, "-d%s", dir);
    char *argv[] = {NETHACK_GAME, dflag, NULL};
    if (start_session(argv, 1) == 0) toast("Tab: zoom   hold Esc: menu");
}

static void launch_nao(int telnet)
{
    char kh[600];
    char khopt[640];
    snprintf(kh, sizeof kh, "%s/.ssh", home_dir());
    mkdir(kh, 0700);
    snprintf(khopt, sizeof khopt, "UserKnownHostsFile=%s/.ssh/known_hosts", home_dir());
    if (telnet) {
        char *argv[] = {access("/usr/bin/telnet", X_OK) == 0 ? "/usr/bin/telnet" : "/usr/bin/telnet.netkit",
                        "nethack.alt.org", NULL};
        if (start_session(argv, 0) == 0) toast("Connecting to nethack.alt.org...");
    } else {
        char *argv[] = {"/usr/bin/ssh", "-o", "StrictHostKeyChecking=accept-new", "-o", khopt,
                        "-o", "ServerAliveInterval=30", "-o", "ConnectTimeout=15",
                        "-t", "nethack@" NAO_HOST, NULL};
        if (start_session(argv, 0) == 0) toast("Connecting to nethack.alt.org...");
    }
}

static int have_telnet(void)
{
    return access("/usr/bin/telnet", X_OK) == 0 || access("/usr/bin/telnet.netkit", X_OK) == 0;
}

/* ---------- key -> terminal bytes ---------- */
static void send_key_to_term(const key_event_t *k)
{
    char buf[16];
    int n = 0;
    VTermModifier vm = VTERM_MOD_NONE;
    if (k->mods & MOD_CTRL) vm |= VTERM_MOD_CTRL;
    if (k->mods & MOD_ALT) vm |= VTERM_MOD_ALT;
    if (k->mods & MOD_SHIFT) vm |= VTERM_MOD_SHIFT;

    switch (k->type) {
    case K_CHAR: {
        uint32_t c = k->ch;
        if (k->mods & MOD_ALT) buf[n++] = 0x1b;           /* Meta = ESC prefix */
        if ((k->mods & MOD_CTRL) && c < 128) {
            if (c >= 'a' && c <= 'z') c -= 'a' - 1;
            else if (c >= '@' && c <= '_') c -= '@';
            else if (c == ' ') c = 0;
            buf[n++] = (char)c;
        } else if (c < 0x80) {
            buf[n++] = (char)c;
        } else {                                          /* UTF-8 */
            if (c < 0x800) { buf[n++] = (char)(0xc0 | (c >> 6)); }
            else { buf[n++] = (char)(0xe0 | (c >> 12)); buf[n++] = (char)(0x80 | ((c >> 6) & 0x3f)); }
            buf[n++] = (char)(0x80 | (c & 0x3f));
        }
        term_send(buf, (size_t)n);
        return;
    }
    case K_ENTER: term_send("\r", 1); return;
    case K_BACKSPACE: term_send("\x7f", 1); return;
    case K_ESC: term_send("\x1b", 1); return;
    case K_TAB: term_send("\t", 1); return;
    /* NetHack's tty port ignores arrow escape codes, so arrows walk with
     * h/j/k/l (Shift: run with H/J/K/L). Alt+arrow sends real arrow keys
     * for nethack.alt.org's menus and editor. */
    case K_UP: case K_DOWN: case K_LEFT: case K_RIGHT: {
        static const char walk[] = "kjhl", run[] = "KJHL";
        static const VTermKey vk[] = {VTERM_KEY_UP, VTERM_KEY_DOWN, VTERM_KEY_LEFT, VTERM_KEY_RIGHT};
        int i = k->type - K_UP;
        if (k->mods & MOD_ALT) { vterm_keyboard_key(g_vt, vk[i], vm & ~(VTERM_MOD_ALT | VTERM_MOD_SHIFT)); return; }
        term_send((k->mods & MOD_SHIFT) ? &run[i] : &walk[i], 1);
        return;
    }
    case K_HOME: vterm_keyboard_key(g_vt, VTERM_KEY_HOME, vm); return;
    case K_END:  vterm_keyboard_key(g_vt, VTERM_KEY_END, vm); return;
    case K_PGUP: vterm_keyboard_key(g_vt, VTERM_KEY_PAGEUP, vm); return;
    case K_PGDN: vterm_keyboard_key(g_vt, VTERM_KEY_PAGEDOWN, vm); return;
    case K_DEL:  vterm_keyboard_key(g_vt, VTERM_KEY_DEL, vm); return;
    }
}

/* ---------- terminal rendering ---------- */
static const font_t *view_font(view_t v)
{
    return v == V_FIT ? &font_small : v == V_MEDIUM ? &font_medium : v == V_LARGE ? &font_large : &font_xl;
}
static int view_cell_h(view_t v) { return v == V_FIT ? 7 : view_font(v)->h; }

static void render_term_cell(const font_t *f, int cw, int chh, int px, int py, int row, int col)
{
    VTermScreenCell cell;
    VTermPos pos = {.row = row, .col = col};
    vterm_screen_get_cell(g_vs, pos, &cell);
    uint32_t fg = vcolor_rgb(cell.fg, 1), bg = vcolor_rgb(cell.bg, 0);
    if (cell.attrs.reverse) { uint32_t t = fg; fg = bg; bg = t; }
    int is_cursor = g_cursor_visible && row == g_cursor.row && col == g_cursor.col;
    if (is_cursor) { bg = fg == C_BG ? C_FG : fg; fg = C_BG; if (bg == C_BG) bg = C_FG; }
    uint32_t cp = cell.chars[0] ? cell.chars[0] : ' ';
    draw_cell(f, px, py, cw, chh, cp, fg, bg, cell.attrs.underline && !is_cursor);
}

static void follow_cursor(int vis_cols, int map_rows, int map_top)
{
    const int mx = vis_cols / 4, my = map_rows / 3;
    int cx = g_cursor.col, cy = g_cursor.row;
    int last = TERM_ROWS - 3;              /* rows map_top..last scroll */
    if (cy < map_top || cy > last) {
        /* Cursor is on the message/status line (e.g. --More--): keep the
         * player's @ in view instead, if there is exactly one on the map. */
        int found = 0, fx = -1, fy = -1;
        for (int r = map_top; r <= last && found < 2; r++)
            for (int c = 0; c < TERM_COLS; c++) {
                VTermScreenCell cell;
                vterm_screen_get_cell(g_vs, (VTermPos){.row = r, .col = c}, &cell);
                if (cell.chars[0] == '@') { found++; fx = c; fy = r; }
            }
        if (found != 1) return;            /* nothing to follow: keep the view */
        cx = fx;
        cy = fy;
    }
    if (cx < g_vx + mx) g_vx = cx - mx;
    if (cx > g_vx + vis_cols - 1 - mx) g_vx = cx - vis_cols + 1 + mx;
    if (g_vx > TERM_COLS - vis_cols) g_vx = TERM_COLS - vis_cols;
    if (g_vx < 0) g_vx = 0;
    if (cy < g_vy + my) g_vy = cy - my;
    if (cy > g_vy + map_rows - 1 - my) g_vy = cy - map_rows + 1 + my;
    if (g_vy > last - map_rows + 1) g_vy = last - map_rows + 1;
    if (g_vy < map_top) g_vy = map_top;
}

/* Word-wrap terminal row `row` into lines of at most `width` columns.
 * Fills starts[]/lens[] and returns the number of lines (at least 1). */
static int wrap_row(int row, int width, int *starts, int *lens, int max_lines)
{
    uint32_t ch[TERM_COLS];
    int end = 0;
    for (int c = 0; c < TERM_COLS; c++) {
        VTermScreenCell cell;
        vterm_screen_get_cell(g_vs, (VTermPos){.row = row, .col = c}, &cell);
        ch[c] = cell.chars[0] ? cell.chars[0] : ' ';
        if (ch[c] != ' ') end = c + 1;
    }
    if (g_cursor.row == row && g_cursor.col + 1 > end) end = g_cursor.col + 1;
    if (end > TERM_COLS) end = TERM_COLS;
    int n = 0, pos = 0;
    while (n < max_lines) {
        int len = end - pos;
        if (len <= width || n == max_lines - 1) {
            starts[n] = pos;
            lens[n++] = len < width ? (len > 0 ? len : 0) : width;
            break;
        }
        len = width;
        for (int k = width; k > width / 2; k--)
            if (ch[pos + k] == ' ') { len = k; break; }
        starts[n] = pos;
        lens[n++] = len;
        pos += len;
        while (pos < end && ch[pos] == ' ' && !(g_cursor.row == row && g_cursor.col == pos)) pos++;
    }
    return n;
}

/* NetHack's tty menus and text windows (inventory, item lists, the intro)
 * are drawn from a left column offx down to a prompt on the cursor's row:
 * "(end)", "(1 of 3)" or "--More--", printed at offx. Detect that window so
 * the zoomed views can show it whole. */
static int row_text(int row, uint32_t *ch)
{
    int end = 0;
    for (int c = 0; c < TERM_COLS; c++) {
        VTermScreenCell cell;
        vterm_screen_get_cell(g_vs, (VTermPos){.row = row, .col = c}, &cell);
        ch[c] = cell.chars[0] ? cell.chars[0] : ' ';
        if (ch[c] != ' ') end = c + 1;
    }
    return end;
}

static int detect_window(int *x0, int *w, int *h)
{
    int cy = g_cursor.row;
    if (cy < 1) return 0;            /* a tall menu can reach the last row */
    uint32_t ch[TERM_COLS];
    int end = row_text(cy, ch);
    int e = g_cursor.col < end ? end : g_cursor.col;
    while (e > 0 && ch[e - 1] == ' ') e--;          /* end of the prompt text */
    int start = -1;
    static const char *more = "--More--";
    if (e >= 8) {
        int ok = 1;
        for (int i = 0; i < 8; i++) if (ch[e - 8 + i] != (uint32_t)more[i]) ok = 0;
        if (ok) start = e - 8;
    }
    if (start < 0 && e >= 5 && ch[e - 1] == ')') {
        int o = e - 2;
        while (o >= 0 && ch[o] != '(') o--;
        if (o >= 0 && e - o <= 14) {
            int okend = e - o == 5 && ch[o + 1] == 'e' && ch[o + 2] == 'n' && ch[o + 3] == 'd';
            int ofs = 0;
            for (int i = o + 1; i < e - 1; i++) if (ch[i] == 'f' && ch[i - 1] == 'o') ofs = 1;
            if (okend || ofs) start = o;
        }
    }
    if (start < 0) return 0;
    /* the prompt must start its row segment (nothing but blanks between it
     * and whatever is to its left of the window, which tty clears) */
    int width = e - start + 1;
    for (int r = 0; r < cy; r++) {
        uint32_t rc[TERM_COLS];
        int re = row_text(r, rc);
        if (re - start > width) width = re - start;
    }
    if (width > TERM_COLS - start) width = TERM_COLS - start;
    *x0 = start;
    *w = width;
    *h = cy + 1;
    return 1;
}

/* Draw a detected window alone in the current zoom font. Long lines wrap
 * (item lines continue under the item name). If the wrapped window is
 * taller than the screen, its prompt stays pinned at the bottom and
 * Fn+K / Fn+L (PgUp / PgDn) scroll the rest. Returns 0 if no window. */
typedef struct { short row, start, len, indent; } wline_t;
static int g_win_scroll, g_win_max_scroll, g_win_shown, g_win_page = 4;
static uint32_t g_win_sig;

static int render_window_zoom(void)
{
    int x0, w, h;
    g_win_shown = 0;
    if (!detect_window(&x0, &w, &h)) return 0;
    const font_t *f = view_font(g_view);
    int cw = f->w, chh = view_cell_h(g_view);
    const int ox = 2;
    int cols = (SCREEN_W - ox) / cw, rows_avail = SCREEN_H / chh;
    static wline_t lines[TERM_ROWS * TERM_COLS / 4];
    int nl = 0, prompt_first = 0;
    uint32_t sig = 2166136261u ^ (uint32_t)(x0 * 31 + h);
    for (int r = 0; r < h; r++) {
        uint32_t ch[TERM_COLS];
        row_text(r, ch);
        int end = 0;
        for (int c = x0; c < x0 + w && c < TERM_COLS; c++) if (ch[c] != ' ') end = c + 1;
        if (r == g_cursor.row && g_cursor.col + 1 > end) end = g_cursor.col + 1;
        if (end > TERM_COLS) end = TERM_COLS;
        if (r == 0 || r == h - 1)
            for (int c = x0; c < end; c++) sig = (sig ^ ch[c]) * 16777619u;
        int indent = 2;
        if (end - x0 > 4 && ch[x0 + 1] == ' ' && ch[x0 + 2] == '-' && ch[x0 + 3] == ' ') indent = 4;
        if (r == h - 1) prompt_first = nl;
        int pos = x0, ind = 0;
        do {
            int width = cols - ind, len = end - pos;
            if (len > width) {
                len = width;
                for (int k = width; k > width / 2; k--)
                    if (ch[pos + k] == ' ') { len = k; break; }
            }
            if (len < 0) len = 0;
            if (nl >= (int)(sizeof lines / sizeof lines[0])) break;
            lines[nl++] = (wline_t){(short)r, (short)pos, (short)len, (short)ind};
            pos += len;
            while (pos < end && ch[pos] == ' ' && !(r == g_cursor.row && pos == g_cursor.col)) pos++;
            ind = indent;
        } while (pos < end && nl < (int)(sizeof lines / sizeof lines[0]));
    }
    if (sig != g_win_sig) { g_win_sig = sig; g_win_scroll = 0; }
    int body = prompt_first, prompt_n = nl - prompt_first;
    int area = rows_avail - prompt_n;
    if (area < 1) area = 1;
    g_win_page = area > 2 ? area - 1 : 1;
    g_win_max_scroll = body > area ? body - area : 0;
    if (g_win_scroll > g_win_max_scroll) g_win_scroll = g_win_max_scroll;
    if (g_win_scroll < 0) g_win_scroll = 0;
    g_win_shown = 1;
    int shown = body - g_win_scroll < area ? body - g_win_scroll : area;
    int total_h = (shown + prompt_n) * chh;
    int oy = g_win_max_scroll ? 0 : (SCREEN_H - total_h) / 2;
    int y = oy;
    for (int i = 0; i < shown; i++, y += chh) {
        wline_t *L = &lines[g_win_scroll + i];
        for (int c = 0; c < L->len; c++)
            render_term_cell(f, cw, chh, ox + (L->indent + c) * cw, y, L->row, L->start + c);
    }
    if (g_win_max_scroll) y = SCREEN_H - prompt_n * chh;
    for (int i = prompt_first; i < nl; i++, y += chh) {
        wline_t *L = &lines[i];
        for (int c = 0; c < L->len; c++)
            render_term_cell(f, cw, chh, ox + (L->indent + c) * cw, y, L->row, L->start + c);
    }
    if (g_win_max_scroll) {
        /* scroll bar on the right edge, and a hint after the prompt */
        int track = area * chh;
        int bh = track * area / body;
        if (bh < 6) bh = 6;
        int by = (track - bh) * g_win_scroll / g_win_max_scroll;
        fb_rect(&g_fb, SCREEN_W - 2, 0, 2, track, 0x202020);
        fb_rect(&g_fb, SCREEN_W - 2, by, 2, bh, C_ACCENT);
        const char *hint = g_win_scroll < g_win_max_scroll ? "Fn+L more" : "Fn+K back";
        wline_t *L = &lines[nl - 1];
        int hx = ox + (L->indent + L->len + 2) * cw;
        int hw = (int)strlen(hint) * font_small.w;
        if (hx + hw <= SCREEN_W - 4)
            draw_text(&font_small, SCREEN_W - 4 - hw, SCREEN_H - chh + (chh - font_small.h) / 2,
                      hint, C_ACCENT, C_BG);
    }
    return 1;
}

static void render_term(void)
{
    const font_t *f = view_font(g_view);
    int cw = f->w, chh = view_cell_h(g_view);
    fb_clear(&g_fb, C_BG);
    if (g_view == V_FIT) {
        int oy = (SCREEN_H - TERM_ROWS * chh) / 2;
        for (int r = 0; r < TERM_ROWS; r++)
            for (int c = 0; c < TERM_COLS; c++)
                render_term_cell(f, cw, chh, c * cw, oy + r * chh, r, c);
        return;
    }
    if (render_window_zoom()) return;
    int vis_cols = SCREEN_W / cw;
    int total_rows = SCREEN_H / chh;
    /* Pinned: the message line at the top (word-wrapped so the whole message
     * shows), the two status lines at the bottom; the map scrolls between. */
    int starts[4], lens[4];
    int msg_lines = wrap_row(0, vis_cols, starts, lens, 3);
    VTermScreenCell first;
    vterm_screen_get_cell(g_vs, (VTermPos){.row = 0, .col = 0}, &first);
    if (msg_lines > 1 && (!first.chars[0] || first.chars[0] == ' ')) {
        /* Row 0 is part of a text window (indented), not a message: show it
         * scrolled along with the map instead of wrapping it. */
        msg_lines = 1;
        starts[0] = -1;
    }
    int map_rows = total_rows - msg_lines - 2;
    if (map_rows > TERM_ROWS - 3) map_rows = TERM_ROWS - 3;
    if (map_rows < 3) map_rows = 3;
    follow_cursor(vis_cols, map_rows, 1);
    int y = 0;
    for (int l = 0; l < msg_lines; l++, y += chh) {
        if (l > 0) fb_rect(&g_fb, 0, y, SCREEN_W, chh, 0x101418);
        if (starts[0] < 0) {
            for (int c = 0; c < vis_cols; c++) render_term_cell(f, cw, chh, c * cw, y, 0, g_vx + c);
            continue;
        }
        for (int c = 0; c < lens[l]; c++)
            render_term_cell(f, cw, chh, c * cw, y, 0, starts[l] + c);
    }
    fb_rect(&g_fb, 0, y, SCREEN_W, 1, 0x202020);
    int used = chh * (map_rows + msg_lines + 2);
    int spare = SCREEN_H - used;
    int gap = spare >= 2 ? 1 : 0;
    y += gap;
    for (int r = 0; r < map_rows; r++, y += chh)
        for (int c = 0; c < vis_cols; c++)
            render_term_cell(f, cw, chh, c * cw, y, g_vy + r, g_vx + c);
    /* Status lines start at column 0 unless the cursor is on them. */
    int stat_x = g_cursor.row >= TERM_ROWS - 2 ? g_vx : 0;
    y = SCREEN_H - 2 * chh;
    fb_rect(&g_fb, 0, y - 1, SCREEN_W, 1, 0x202020);
    for (int r = 0; r < 2; r++, y += chh)
        for (int c = 0; c < vis_cols; c++)
            render_term_cell(f, cw, chh, c * cw, y, TERM_ROWS - 2 + r, stat_x + c);
    /* horizontal position indicator */
    int bar_w = SCREEN_W * vis_cols / TERM_COLS;
    int bar_x = SCREEN_W * g_vx / TERM_COLS;
    fb_rect(&g_fb, bar_x, SCREEN_H - 1, bar_w, 1, C_ACCENT);
}

/* ---------- menu / help / overlay ---------- */
typedef struct { const char *label; const char *hint; int id; } item_t;
enum { M_LOCAL, M_NAO_SSH, M_NAO_TELNET, M_HELP, M_QUIT };

static int menu_items(item_t *items)
{
    int n = 0;
    items[n++] = (item_t){"Play NetHack", "on this device", M_LOCAL};
    items[n++] = (item_t){"nethack.alt.org", "online, via SSH", M_NAO_SSH};
    if (have_telnet()) items[n++] = (item_t){"nethack.alt.org", "online, via telnet", M_NAO_TELNET};
    items[n++] = (item_t){"Keys & help", "", M_HELP};
    items[n++] = (item_t){"Exit", "back to launcher", M_QUIT};
    return n;
}

static const char *logo[] = {
    " _   _      _   _   _            _    ",
    "| \\ | | ___| |_| | | | __ _  ___| | __",
    "|  \\| |/ _ \\ __| |_| |/ _` |/ __| |/ /",
    "| |\\  |  __/ |_|  _  | (_| | (__|   < ",
    "|_| \\_|\\___|\\__|_| |_|\\__,_|\\___|_|\\_\\",
};

static void render_menu(void)
{
    fb_clear(&g_fb, C_BG);
    for (int i = 0; i < 5; i++)
        draw_text_center(&font_small, 4 + i * 7, logo[i], C_ACCENT, C_BG);
    draw_text_center(&font_small, 42, "for CardputerZero  v" NHCZ_VERSION, C_DIM, C_BG);

    item_t items[8];
    int n = menu_items(items);
    if (g_menu_sel >= n) g_menu_sel = n - 1;
    const font_t *f = &font_large;
    int y = 54;
    for (int i = 0; i < n; i++) {
        int sel = i == g_menu_sel;
        uint32_t bg = sel ? C_SEL : C_BG;
        fb_rect(&g_fb, 8, y - 1, SCREEN_W - 16, f->h + 2, bg);
        if (sel) fb_rect(&g_fb, 8, y - 1, 2, f->h + 2, C_ACCENT);
        char num[4] = {(char)('1' + i), ' ', 0};
        int x = draw_text(f, 14, y, num, sel ? C_ACCENT : C_DIM, bg);
        x = draw_text(f, x, y, items[i].label, sel ? 0xffffff : C_FG, bg);
        if (items[i].hint[0]) draw_text(&font_medium, x + 6, y + 1, items[i].hint, C_DIM, bg);
        y += f->h + 4;
    }
    if (g_status_msg[0]) {
        fb_rect(&g_fb, 0, SCREEN_H - 10, SCREEN_W, 10, 0x401010);
        draw_text_center(&font_small, SCREEN_H - 8, g_status_msg, 0xffd0d0, 0x401010);
    } else {
        char hint[64];
        snprintf(hint, sizeof hint, "F/X (up/down) or 1-%d to choose, Enter to start", n);
        draw_text_center(&font_small, SCREEN_H - 8, hint, C_DIM, C_BG);
    }
}

static const char *help_lines[] = {
    "KEYS WHILE PLAYING",
    "Fn+F/Z/X/C    arrows: walk (h j k l)",
    "y u b n       walk diagonally",
    "Shift+arrow   run    Alt+arrow  real arrow key",
    "Tab           zoom: Fit / Medium / Large / XL",
    "Fn+K / Fn+L   scroll a long menu when zoomed",
    "Hold Esc      pause menu (zoom, quit session)",
    "Ctrl + key    control keys, e.g. Ctrl+X",
    "Alt + key     Meta (Esc prefix), e.g. Alt+F",
    "Sym + key     symbols printed on the keys",
    "",
    "Local saves live in /var/games/nethack.",
    "Options: ~/.nethackrc (defaults if missing).",
    "nethack.alt.org needs Wi-Fi; register there",
    "to keep your games and see them online.",
    "",
    "Press any key to go back.",
};

static void render_help(void)
{
    fb_clear(&g_fb, C_BG);
    const font_t *f = &font_medium;
    int n = (int)(sizeof help_lines / sizeof help_lines[0]);
    int y = 4;
    for (int i = 0; i < n; i++, y += f->h + 2)
        draw_text(f, 6, y, help_lines[i], i == 0 ? C_ACCENT : C_FG, C_BG);
}

static const char *view_names[V_COUNT] = {"Fit 80x24", "Medium", "Large", "Extra large"};
enum { O_RESUME, O_ZOOM, O_KILL, O_COUNT };

static void render_overlay(void)
{
    render_term();
    /* dim background */
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) g_fb.px[i] = (g_fb.px[i] >> 2) & 0x3f3f3f;
    const font_t *f = &font_large;
    int w = 200, h = 16 + O_COUNT * (f->h + 6) + 6;
    int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    fb_rect(&g_fb, x, y, w, h, C_PANEL);
    fb_rect(&g_fb, x, y, w, 1, C_ACCENT);
    draw_text(&font_medium, x + 8, y + 4, "Paused", C_ACCENT, C_PANEL);
    char zoom[48];
    snprintf(zoom, sizeof zoom, "Zoom: %s", view_names[g_view]);
    const char *labels[O_COUNT] = {"Resume", zoom, "End session"};
    int yy = y + 16;
    for (int i = 0; i < O_COUNT; i++, yy += f->h + 6) {
        int sel = i == g_overlay_sel;
        uint32_t bg = sel ? C_SEL : C_PANEL;
        fb_rect(&g_fb, x + 6, yy - 2, w - 12, f->h + 4, bg);
        draw_text(f, x + 12, yy, labels[i], sel ? 0xffffff : C_FG, bg);
    }
}

static void render(void)
{
    switch (g_screen) {
    case S_MENU: render_menu(); break;
    case S_HELP: render_help(); break;
    case S_TERM:
        render_term();
        if (g_ended) {
            const char *msg = "Session ended - press any key";
            int w = (int)strlen(msg) * font_medium.w + 12;
            int x = (SCREEN_W - w) / 2, y = SCREEN_H - font_medium.h - 6;
            fb_rect(&g_fb, x, y - 2, w, font_medium.h + 4, C_ACCENT);
            draw_text(&font_medium, x + 6, y, msg, C_BG, C_ACCENT);
        }
        break;
    case S_OVERLAY: render_overlay(); break;
    }
    if (g_toast[0] && now_ms() < g_toast_until) {
        const font_t *f = &font_medium;
        int w = (int)strlen(g_toast) * f->w + 10;
        int x = (SCREEN_W - w) / 2, y = g_screen == S_TERM ? 12 : SCREEN_H - f->h - 8;
        fb_rect(&g_fb, x, y, w, f->h + 4, C_PANEL);
        fb_rect(&g_fb, x, y, 1, f->h + 4, C_ACCENT);
        draw_text(f, x + 5, y + 2, g_toast, 0xffffff, C_PANEL);
    }
    fb_flush(&g_fb);
}

/* ---------- input dispatch ---------- */
static void cycle_view(void)
{
    g_view = (view_t)((g_view + 1) % V_COUNT);
    toast("Zoom: %s", view_names[g_view]);
}

static void menu_activate(int id)
{
    g_status_msg[0] = 0;
    switch (id) {
    case M_LOCAL: launch_local(); break;
    case M_NAO_SSH: launch_nao(0); break;
    case M_NAO_TELNET: launch_nao(1); break;
    case M_HELP: g_screen = S_HELP; break;
    case M_QUIT: g_quit = 1; break;
    }
    g_dirty = 1;
}

static void handle_key(const key_event_t *k)
{
    g_dirty = 1;
    if (k->type == K_ESC) {
        if (!k->pressed) { g_esc_down_at = -1; if (g_esc_hold_fired) { g_esc_hold_fired = 0; return; } return; }
        if (!k->repeat) { g_esc_down_at = now_ms(); g_esc_hold_fired = 0; }
        if (g_esc_hold_fired) return;
    }
    switch (g_screen) {
    case S_MENU: {
        item_t items[8];
        int n = menu_items(items);
        /* The Cardputer's printed arrows are on F, X, Z and C (Fn layer);
         * accept them without Fn here. Left/right also move through the list. */
        if (k->type == K_UP || k->type == K_LEFT ||
            (k->type == K_CHAR && (k->ch == 'k' || k->ch == 'w' || k->ch == 'f' || k->ch == 'z')))
            g_menu_sel = (g_menu_sel + n - 1) % n;
        else if (k->type == K_DOWN || k->type == K_RIGHT ||
                 (k->type == K_CHAR && (k->ch == 'j' || k->ch == 's' || k->ch == 'x' || k->ch == 'c')))
            g_menu_sel = (g_menu_sel + 1) % n;
        else if (k->type == K_ENTER || (k->type == K_CHAR && k->ch == ' '))
            menu_activate(items[g_menu_sel].id);
        else if (k->type == K_CHAR && k->ch >= '1' && k->ch < (uint32_t)('1' + n)) {
            g_menu_sel = (int)(k->ch - '1');
            menu_activate(items[g_menu_sel].id);
        } else if (k->type == K_ESC && !k->repeat)
            g_quit = 1;
        break;
    }
    case S_HELP:
        if (!k->repeat) g_screen = S_MENU;
        break;
    case S_TERM:
        if (g_ended) {
            if (k->pressed && !k->repeat) { g_ended = 0; g_screen = S_MENU; g_esc_down_at = -1; }
            break;
        }
        if (k->type == K_TAB && !(k->mods & (MOD_CTRL | MOD_ALT | MOD_FN))) { cycle_view(); break; }
        if (k->type == K_ESC && k->repeat) break;   /* held Esc: wait for the hold timer */
        if (g_win_shown && g_win_max_scroll && g_view != V_FIT && (k->type == K_PGUP || k->type == K_PGDN)) {
            int step = g_win_page;
            g_win_scroll += k->type == K_PGDN ? step : -step;
            break;
        }
        send_key_to_term(k);
        break;
    case S_OVERLAY:
        if (k->type == K_UP || k->type == K_LEFT ||
            (k->type == K_CHAR && (k->ch == 'k' || k->ch == 'f' || k->ch == 'z')))
            g_overlay_sel = (g_overlay_sel + O_COUNT - 1) % O_COUNT;
        else if (k->type == K_DOWN || k->type == K_RIGHT ||
                 (k->type == K_CHAR && (k->ch == 'j' || k->ch == 'x' || k->ch == 'c')))
            g_overlay_sel = (g_overlay_sel + 1) % O_COUNT;
        else if (k->type == K_TAB) cycle_view();
        else if (k->type == K_ESC && !k->repeat) g_screen = S_TERM;
        else if (k->type == K_ENTER || (k->type == K_CHAR && k->ch == ' ')) {
            if (g_overlay_sel == O_RESUME) g_screen = S_TERM;
            else if (g_overlay_sel == O_ZOOM) cycle_view();
            else end_session(1);
        }
        break;
    }
}

static void check_esc_hold(void)
{
    if (g_esc_down_at < 0 || g_esc_hold_fired || g_ended) return;
    if (now_ms() - g_esc_down_at < ESC_HOLD_MS) return;
    g_esc_hold_fired = 1;
    if (g_screen == S_TERM) { g_screen = S_OVERLAY; g_overlay_sel = 0; g_dirty = 1; }
}

/* ---------- scripted mode (testing & store screenshots) ----------
 * NHCZ_SCRIPT="wait 1500; type abc\r; key tab; snap /tmp/a.ppm; quit"
 * keys: enter esc tab up down left right bs; type supports \r \e \t \n.
 */
static char *g_script, *g_script_pos;
static long g_script_next;

static key_event_t key_named(const char *s)
{
    key_event_t k = {.pressed = 1};
    if (!strcmp(s, "enter")) k.type = K_ENTER;
    else if (!strcmp(s, "esc")) k.type = K_ESC;
    else if (!strcmp(s, "tab")) k.type = K_TAB;
    else if (!strcmp(s, "up")) k.type = K_UP;
    else if (!strcmp(s, "down")) k.type = K_DOWN;
    else if (!strcmp(s, "left")) k.type = K_LEFT;
    else if (!strcmp(s, "right")) k.type = K_RIGHT;
    else if (!strcmp(s, "bs")) k.type = K_BACKSPACE;
    else if (!strcmp(s, "pgup")) k.type = K_PGUP;
    else if (!strcmp(s, "pgdn")) k.type = K_PGDN;
    else if (!strcmp(s, "holdesc")) k.type = -1;
    return k;
}

static void script_step(void)
{
    if (!g_script_pos || now_ms() < g_script_next) return;
    while (*g_script_pos == ' ' || *g_script_pos == ';') g_script_pos++;
    if (!*g_script_pos) { g_script_pos = NULL; return; }
    char *end = strchr(g_script_pos, ';');
    char cmd[512];
    size_t len = end ? (size_t)(end - g_script_pos) : strlen(g_script_pos);
    if (len >= sizeof cmd) len = sizeof cmd - 1;
    memcpy(cmd, g_script_pos, len);
    cmd[len] = 0;
    g_script_pos = end ? end + 1 : g_script_pos + strlen(g_script_pos);
    g_script_next = now_ms() + 60;

    if (!strncmp(cmd, "wait ", 5)) g_script_next = now_ms() + atol(cmd + 5);
    else if (!strncmp(cmd, "snap ", 5)) { render(); fb_write_ppm(&g_fb, cmd + 5); }
    else if (!strcmp(cmd, "quit")) g_quit = 1;
    else if (!strncmp(cmd, "key ", 4)) {
        key_event_t k = key_named(cmd + 4);
        if (k.type == -1) { g_screen = g_screen == S_TERM ? S_OVERLAY : g_screen; g_overlay_sel = 0; g_dirty = 1; }
        else if (k.type) handle_key(&k);
    } else if (!strncmp(cmd, "type ", 5)) {
        for (const char *p = cmd + 5; *p; p++) {
            key_event_t k = {.type = K_CHAR, .pressed = 1, .ch = (unsigned char)*p};
            if (*p == '\\' && p[1]) {
                p++;
                if (*p == 'r' || *p == 'n') { k.type = K_ENTER; }
                else if (*p == 'e') { k.type = K_ESC; }
                else if (*p == 't') { k.type = K_TAB; }
                else k.ch = (unsigned char)*p;
            }
            handle_key(&k);
            if (k.type == K_ESC) { k.pressed = 0; handle_key(&k); }
        }
    }
}

/* ---------- main ---------- */
static void on_signal(int s) { (void)s; g_quit = 1; }

static void pump_pty(void)
{
    char buf[8192];
    for (;;) {
        ssize_t n = read(g_pty, buf, sizeof buf);
        if (n > 0) { vterm_input_write(g_vt, buf, (size_t)n); g_dirty = 1; continue; }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        /* EOF / EIO: the program exited */
        int status = 0;
        pid_t done = waitpid(g_child, &status, WNOHANG);
        if (done == g_child) g_child = -1;
        end_session(1);
        /* Keep the last screen (tombstone, ssh error...) until a key press. */
        g_screen = S_TERM;
        g_ended = 1;
        g_dirty = 1;
        return;
    }
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) { puts("nethack-cz " NHCZ_VERSION); return 0; }
        if (!strcmp(argv[i], "--local")) setenv("NHCZ_AUTOSTART", "local", 1);
        if (!strcmp(argv[i], "--nao")) setenv("NHCZ_AUTOSTART", "nao", 1);
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, SIG_IGN);

    const char *fbdev = getenv("NHCZ_FBDEV") ? getenv("NHCZ_FBDEV") : "/dev/fb0";
    g_headless = getenv("NHCZ_HEADLESS") != NULL;
    if (!g_headless && fb_open(&g_fb, fbdev) != 0) {
        fprintf(stderr, "nethack-cz: cannot open %s (%s); running headless\n", fbdev, strerror(errno));
        g_headless = 1;
    }
    if (!g_headless) input_open(&g_in);
    term_init();

    if ((g_script = getenv("NHCZ_SCRIPT"))) { g_script = strdup(g_script); g_script_pos = g_script; }
    const char *autostart = getenv("NHCZ_AUTOSTART");
    if (autostart && !strcmp(autostart, "local")) launch_local();
    if (autostart && !strcmp(autostart, "nao")) launch_nao(0);

    long last_render = 0;
    while (!g_quit) {
        struct pollfd pfd[INPUT_MAX_FDS + 1];
        int n = 0, pty_idx = -1;
        for (int i = 0; i < g_in.nfds; i++) pfd[n++] = (struct pollfd){.fd = g_in.fds[i], .events = POLLIN};
        if (g_pty >= 0) { pty_idx = n; pfd[n++] = (struct pollfd){.fd = g_pty, .events = POLLIN}; }
        int timeout = (g_esc_down_at >= 0 || g_toast_until > now_ms() || g_script_pos) ? 30 : 250;
        if (poll(pfd, (nfds_t)n, timeout) < 0 && errno != EINTR) break;

        for (int i = 0; i < g_in.nfds; i++) {
            if (!(pfd[i].revents & POLLIN)) continue;
            key_event_t evs[32];
            int m = input_read(&g_in, i, evs, 32);
            for (int j = 0; j < m; j++) handle_key(&evs[j]);
        }
        if (pty_idx >= 0 && (pfd[pty_idx].revents & (POLLIN | POLLHUP | POLLERR))) pump_pty();
        check_esc_hold();
        script_step();
        if (g_toast[0] && g_toast_until && now_ms() >= g_toast_until) { g_toast[0] = 0; g_toast_until = 0; g_dirty = 1; }

        long t = now_ms();
        if (g_dirty && t - last_render >= 33) {
            render();
            g_dirty = 0;
            last_render = t;
        }
    }

    if (g_child > 0) end_session(1);
    fb_clear(&g_fb, C_BG);
    fb_flush(&g_fb);
    input_close(&g_in);
    fb_close(&g_fb);
    vterm_free(g_vt);
    free(g_script);
    return 0;
}
