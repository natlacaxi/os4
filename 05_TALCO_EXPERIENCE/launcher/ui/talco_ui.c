/* TALCO UI : affiche le launcher (telephone/tablette) sur /dev/fb0 et gere le tactile (/dev/input).
 * Mode hote : talco_ui --render fichier.ppm LARGEUR HAUTEUR [index_app]  (rendu sans ecran, pour tests) */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <stdint.h>
#include "launcher.h"
#include "host_linux.h"

static int dpi_for(int w, int h)
{
    if (h > w) return 320;                               /* portrait : telephone */
    int d = h * 2 / 9; return d < 140 ? 140 : d > 400 ? 400 : d;   /* paysage : tablette / PC, ~720 dp de haut */
}
/* densite imposee par la ligne de commande du noyau : talco.dpi=420 (utile pour un vrai telephone) */
static int cmdline_dpi(void)
{
    char b[2048] = {0}; FILE *f = fopen("/proc/cmdline", "r");
    if (!f) return 0;
    size_t n = fread(b, 1, sizeof b - 1, f); (void)n; fclose(f);
    char *p = strstr(b, "talco.dpi=");
    return p ? atoi(p + 10) : 0;
}

static void compose(fb_t *f, int dpi, int app)
{
    time_t t = time(0); struct tm *tm = localtime(&t);
    if (tm) launcher_set_date(tm->tm_wday, tm->tm_mday, tm->tm_mon);
    launcher_render(f, dpi, tm ? tm->tm_hour : 9, tm ? tm->tm_min : 41, 78, app);
}

static int render_file(const char *path, int w, int h, int app, const char *keys)
{
    fb_t f = { .px = calloc((size_t)w * h, 4), .w = w, .h = h };
    for (; keys && *keys; keys++) calc_press(*keys);
    const char *e = getenv("TALCO_DPI");
    compose(&f, e ? atoi(e) : dpi_for(w, h), app);
    FILE *o = fopen(path, "wb");
    if (!o) return 1;
    fprintf(o, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) { unsigned c = f.px[i]; fputc(c >> 16, o); fputc(c >> 8, o); fputc(c, o); }
    fclose(o);
    return 0;
}

/* ===== Rendu 1 : DRM/KMS, 2 tampons + page flip synchronise sur le vblank (methode recommandee) ===== */
#define P64(p) ((unsigned long long)(uintptr_t)(p))
static struct { int fd; unsigned crtc, conn, W, H, fb[2], pitch[2]; unsigned char *map[2]; size_t size[2]; int cur, pending;
                struct drm_mode_modeinfo mode; } drm;

static int drm_open(int *W, int *H)
{
    int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
    struct drm_mode_card_res r; memset(&r, 0, sizeof r);
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r) || !r.count_connectors || !r.count_crtcs) { close(fd); return -1; }
    uint32_t nc = r.count_connectors, ncr = r.count_crtcs;
    uint32_t *cons = calloc(nc, 4), *crtcs = calloc(ncr, 4);
    memset(&r, 0, sizeof r);
    r.count_connectors = nc; r.connector_id_ptr = P64(cons); r.count_crtcs = ncr; r.crtc_id_ptr = P64(crtcs);
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r)) { close(fd); return -1; }
    int found = 0;
    for (uint32_t i = 0; i < nc && !found; i++) {
        struct drm_mode_get_connector c; memset(&c, 0, sizeof c); c.connector_id = cons[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.connection != 1 || !c.count_modes || !c.count_encoders) continue;
        uint32_t nm = c.count_modes, ne = c.count_encoders;
        struct drm_mode_modeinfo *modes = calloc(nm, sizeof *modes); uint32_t *encs = calloc(ne, 4);
        memset(&c, 0, sizeof c); c.connector_id = cons[i];
        c.count_modes = nm; c.modes_ptr = P64(modes); c.count_encoders = ne; c.encoders_ptr = P64(encs);
        if (!ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) {
            struct drm_mode_get_encoder e; memset(&e, 0, sizeof e); e.encoder_id = c.encoder_id ? c.encoder_id : encs[0];
            if (!ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e)) {
                unsigned crtc = e.crtc_id;
                for (uint32_t k = 0; !crtc && k < ncr; k++) if (e.possible_crtcs & (1u << k)) crtc = crtcs[k];
                if (crtc) { drm.mode = modes[0]; drm.conn = cons[i]; drm.crtc = crtc; found = 1; }
            }
        }
        free(modes); free(encs);
    }
    free(cons); free(crtcs);
    if (!found) { close(fd); return -1; }
    drm.fd = fd; drm.W = drm.mode.hdisplay; drm.H = drm.mode.vdisplay;
    for (int b = 0; b < 2; b++) {
        struct drm_mode_create_dumb cd; memset(&cd, 0, sizeof cd); cd.width = drm.W; cd.height = drm.H; cd.bpp = 32;
        if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { close(fd); return -1; }
        struct drm_mode_fb_cmd fb; memset(&fb, 0, sizeof fb);
        fb.width = drm.W; fb.height = drm.H; fb.pitch = cd.pitch; fb.bpp = 32; fb.depth = 24; fb.handle = cd.handle;
        if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb)) { close(fd); return -1; }
        struct drm_mode_map_dumb md; memset(&md, 0, sizeof md); md.handle = cd.handle;
        if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) { close(fd); return -1; }
        void *m = mmap(0, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
        if (m == MAP_FAILED) { close(fd); return -1; }
        memset(m, 0, cd.size);
        drm.fb[b] = fb.fb_id; drm.pitch[b] = cd.pitch; drm.map[b] = m; drm.size[b] = cd.size;
    }
    struct drm_mode_crtc sc; memset(&sc, 0, sizeof sc);
    uint32_t conn = drm.conn;
    sc.set_connectors_ptr = P64(&conn); sc.count_connectors = 1; sc.crtc_id = drm.crtc; sc.fb_id = drm.fb[0];
    sc.mode_valid = 1; sc.mode = drm.mode;
    if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc)) { close(fd); return -1; }
    *W = (int)drm.W; *H = (int)drm.H;
    return 0;
}
static void drm_present(const unsigned *px)
{
    if (drm.pending) {                                   /* attend la fin du flip precedent (vblank) */
        struct pollfd p = { drm.fd, POLLIN, 0 }; char ev[128];
        if (poll(&p, 1, 200) > 0) (void)!read(drm.fd, ev, sizeof ev);
        drm.pending = 0;
    }
    int b = 1 - drm.cur;
    for (unsigned y = 0; y < drm.H; y++) memcpy(drm.map[b] + (size_t)y * drm.pitch[b], &px[y * drm.W], (size_t)drm.W * 4);
    struct drm_mode_crtc_page_flip pf; memset(&pf, 0, sizeof pf);
    pf.crtc_id = drm.crtc; pf.fb_id = drm.fb[b]; pf.flags = DRM_MODE_PAGE_FLIP_EVENT;
    if (!ioctl(drm.fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf)) { drm.pending = 1; drm.cur = b; return; }
    struct drm_mode_crtc sc; memset(&sc, 0, sizeof sc);            /* repli : modeset direct */
    uint32_t conn = drm.conn;
    sc.set_connectors_ptr = P64(&conn); sc.count_connectors = 1; sc.crtc_id = drm.crtc; sc.fb_id = drm.fb[b];
    sc.mode_valid = 1; sc.mode = drm.mode;
    if (!ioctl(drm.fd, DRM_IOCTL_MODE_SETCRTC, &sc)) drm.cur = b;
}

/* ===== Rendu 2 : fbdev (repli quand le noyau n'a pas de DRM) ===== */
static struct { int fd, swap; unsigned char *map; unsigned line; int W, H; } fbd;
static int fbdev_open(int *W, int *H)
{
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) return -1;
    struct fb_var_screeninfo v; struct fb_fix_screeninfo fx;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &fx) || v.bits_per_pixel != 32) { close(fd); return -1; }
    void *m = mmap(0, fx.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { close(fd); return -1; }
    fbd.fd = fd; fbd.map = m; fbd.line = fx.line_length; fbd.swap = v.red.offset != 16; fbd.W = (int)v.xres; fbd.H = (int)v.yres;
    *W = fbd.W; *H = fbd.H;
    return 0;
}
static void fbdev_present(const unsigned *px)
{
    for (int y = 0; y < fbd.H; y++) {
        unsigned char *dst = fbd.map + (size_t)y * fbd.line;
        if (!fbd.swap) memcpy(dst, &px[y * fbd.W], (size_t)fbd.W * 4);
        else for (int x = 0; x < fbd.W; x++) { unsigned c = px[y * fbd.W + x]; unsigned o = (c & 0xFF00FF00u) | ((c & 0xFF) << 16) | ((c >> 16) & 0xFF); memcpy(dst + x * 4, &o, 4); }
    }
}


/* ===== Entrees : ecran tactile, souris, pave tactile, clavier (evdev) ===== */
#define MAXDEV 24
enum { R_ABS = 1, R_REL = 2, R_PAD = 4, R_KBD = 8 };
static struct { int fd, num, roles, minx, maxx, miny, maxy, lx, ly, have_last, finger, dbl, tdown, tx, ty; long long tms; } dv[MAXDEV];
static int n_dv;
static int px, py, W_, H_, shift_down, azerty = 1, show_cursor;
static int app = -1, redraw, cursor_dirty;
static int pressed, moved, long_fired, press_y, last_y;
static long long press_ms;

static long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
#define LONGS(n) (((n) + 8 * sizeof(long) - 1) / (8 * sizeof(long)))
static int tbit(int b, const unsigned long *a) { return (int)((a[b / (8 * sizeof(long))] >> (b % (8 * sizeof(long)))) & 1UL); }

static void scan_inputs(void)
{
    char p[40];
    for (int i = 0; i < 32 && n_dv < MAXDEV; i++) {
        int have = 0; for (int k = 0; k < n_dv; k++) if (dv[k].num == i) have = 1;
        if (have) continue;
        snprintf(p, sizeof p, "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned long evb[LONGS(EV_MAX + 1)] = {0}, keyb[LONGS(KEY_MAX + 1)] = {0};
        ioctl(fd, EVIOCGBIT(0, sizeof evb), evb); ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keyb), keyb);
        int roles = 0; struct input_absinfo ax = {0}, ay = {0};
        if (tbit(EV_KEY, evb) && tbit(KEY_A, keyb) && tbit(KEY_ENTER, keyb)) roles |= R_KBD;
        if (tbit(EV_REL, evb) && tbit(BTN_LEFT, keyb)) roles |= R_REL;
        if (tbit(EV_ABS, evb) && ioctl(fd, EVIOCGABS(ABS_X), &ax) >= 0 && ioctl(fd, EVIOCGABS(ABS_Y), &ay) >= 0 && ax.maximum > ax.minimum)
            roles |= tbit(BTN_TOOL_FINGER, keyb) ? R_PAD : R_ABS;
        if (!roles) { close(fd); continue; }
        dv[n_dv].fd = fd; dv[n_dv].num = i; dv[n_dv].roles = roles;
        dv[n_dv].minx = ax.minimum; dv[n_dv].maxx = ax.maximum; dv[n_dv].miny = ay.minimum; dv[n_dv].maxy = ay.maximum;
        if (roles & (R_REL | R_PAD)) show_cursor = 1;
        n_dv++;
    }
}

static void drain_events(void)
{
    for (int ev; (ev = 0, 1);) { int arg; ev = launcher_event(&arg); if (!ev) break; host_event(ev, arg); redraw = 1; }
}
static void do_tap(int x, int y)
{
    if (app >= 0) { if (!launcher_app_tap(x, y, app)) app = -1; }
    else { int i = launcher_hit(x, y); if (i >= 0) { app = i; if (launcher_app_internal(i)) launcher_app_opened(i); } }
    drain_events(); redraw = 1;
}
static void ptr_press(void) { pressed = 1; moved = 0; long_fired = 0; press_y = last_y = py; press_ms = now_ms(); }
static void ptr_move(void)
{
    cursor_dirty = 1;
    if (!pressed) return;
    if (!moved && abs(py - press_y) > H_ / 70 + 6) moved = 1;
    if (moved && app >= 0) { launcher_scroll(app, last_y - py); redraw = 1; }
    last_y = py;
}
static void ptr_release(void)
{
    if (pressed && !moved && !long_fired) do_tap(px, py);
    pressed = 0;
}
static void clampp(void) { if (px < 0) px = 0; if (py < 0) py = 0; if (px >= W_) px = W_ - 1; if (py >= H_) py = H_ - 1; }

/* touches -> caracteres (disposition AZERTY par defaut ; talco.kbd=qwerty pour QWERTY) */
static char key_char(int code, int shift)
{
    static const char qw[] = "\0\0" "1234567890-=\b\t" "qwertyuiop[]\n\0" "asdfghjkl;'`\0\\" "zxcvbnm,./\0*\0 ";
    if (code < 0 || code >= (int)sizeof qw - 1) return 0;
    char c = qw[code];
    if (!c) return 0;
    if (azerty) { switch (c) { case 'a': c = 'q'; break; case 'q': c = 'a'; break; case 'z': c = 'w'; break; case 'w': c = 'z'; break; case ';': c = 'm'; break; case 'm': c = ','; break; case ',': c = ';'; break; case '.': c = ':'; shift = 0; break; } }
    if (shift && c >= 'a' && c <= 'z') c = (char)(c - 32);
    return c;
}
static void key_event(int code, int value)
{
    if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) { shift_down = value != 0; return; }
    if (value == 0) return;
    if (code == KEY_ESC) { if (app >= 0) { app = -1; redraw = 1; } return; }
    if (app < 0) return;
    const char *nm = launcher_app_name(app); char c = key_char(code, shift_down);
    if (!strcmp(nm, "Notes")) {
        if (code == KEY_BACKSPACE) { notes_press('<'); redraw = 1; }
        else if (code == KEY_ENTER || code == KEY_KPENTER) { notes_press('\n'); redraw = 1; }
        else if (c && c != '\t' && c != '\b') { notes_press(c); redraw = 1; }
    } else if (!strcmp(nm, "Calc")) {
        if (c >= '0' && c <= '9') calc_press(c);
        else if (code == KEY_DOT || code == KEY_KPDOT || c == ',' || c == ':') calc_press('.');
        else if (code == KEY_KPPLUS) calc_press('+'); else if (code == KEY_KPMINUS || code == KEY_MINUS) calc_press('-');
        else if (code == KEY_KPASTERISK) calc_press('*'); else if (code == KEY_KPSLASH || code == KEY_SLASH) calc_press('/');
        else if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_EQUAL) calc_press('=');
        else if (code == KEY_BACKSPACE || code == KEY_DELETE || c == 'c') calc_press('C');
        redraw = 1;
    }
}
static void handle_ev(int d, const struct input_event *e)
{
    int roles = dv[d].roles;
    if (e->type == EV_KEY) {
        if ((roles & R_KBD) && e->code < 0x100 && e->code != BTN_LEFT) key_event(e->code, e->value);
        if (e->code == BTN_LEFT && (roles & (R_ABS | R_REL | R_PAD))) { if (e->value == 1) ptr_press(); else if (e->value == 0) ptr_release(); }
        if (e->code == BTN_TOUCH && (roles & R_ABS)) { if (e->value == 1) ptr_press(); else ptr_release(); }
        if (roles & R_PAD) {
            if (e->code == BTN_TOUCH) { dv[d].finger = e->value; dv[d].have_last = 0; if (e->value) { dv[d].tms = now_ms(); dv[d].tdown = 1; dv[d].tx = px; dv[d].ty = py; }
                else if (dv[d].tdown && now_ms() - dv[d].tms < 260 && abs(px - dv[d].tx) < 12 && abs(py - dv[d].ty) < 12 && !dv[d].dbl) { ptr_press(); ptr_release(); } }
            if (e->code == BTN_TOOL_DOUBLETAP) dv[d].dbl = e->value;
        }
    } else if (e->type == EV_REL && (roles & R_REL)) {
        if (e->code == REL_X) { px += e->value * W_ / 1024; clampp(); ptr_move(); }
        else if (e->code == REL_Y) { py += e->value * W_ / 1024; clampp(); ptr_move(); }
        else if (e->code == REL_WHEEL && app >= 0) { launcher_scroll(app, -e->value * (H_ / 14)); redraw = 1; }
    } else if (e->type == EV_ABS && (roles & R_ABS)) {
        if (e->code == ABS_X) { px = (int)((long)(e->value - dv[d].minx) * W_ / (dv[d].maxx - dv[d].minx + 1)); ptr_move(); }
        else if (e->code == ABS_Y) { py = (int)((long)(e->value - dv[d].miny) * H_ / (dv[d].maxy - dv[d].miny + 1)); ptr_move(); }
    } else if (e->type == EV_ABS && (roles & R_PAD) && (e->code == ABS_X || e->code == ABS_Y)) {
        if (e->code == ABS_X) { if (dv[d].have_last == 2 || dv[d].have_last == 3) { int dx = (e->value - dv[d].lx) * W_ * 2 / (dv[d].maxx - dv[d].minx + 1); if (!dv[d].dbl) { px += dx; clampp(); ptr_move(); } } dv[d].lx = e->value; dv[d].have_last |= 1; }
        else { if (dv[d].have_last & 1) { int dy = (e->value - dv[d].ly) * H_ * 2 / (dv[d].maxy - dv[d].miny + 1);
                if (dv[d].dbl) { if (app >= 0) { launcher_scroll(app, -dy); redraw = 1; } } else if (dv[d].have_last & 2) { py += dy; clampp(); ptr_move(); } }
               dv[d].ly = e->value; dv[d].have_last |= 2; }
    }
}

/* fleche de souris dessinee par-dessus l'image (jamais dans le cache du launcher) */
static void draw_cursor(fb_t *t, int x, int y, int s)
{
    float k = (float)s;
    fb_tri(t, (float)x - 1.5f, (float)y - 1.5f, (float)x - 1.5f, (float)y + 1.30f * k, (float)x + 0.95f * k, (float)y + 0.88f * k, ARGB(230, 0, 0, 0));
    fb_tri(t, (float)x, (float)y, (float)x, (float)y + 1.15f * k, (float)x + 0.78f * k, (float)y + 0.80f * k, ARGB(255, 255, 255, 255));
    fb_tri(t, (float)x + 0.3f * k, (float)y + 0.85f * k, (float)x + 0.62f * k, (float)y + 0.70f * k, (float)x + 0.92f * k, (float)y + 1.45f * k, ARGB(230, 0, 0, 0));
}

int main(int argc, char **argv)
{
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);     /* heure de Paris, sans base de fuseaux */
    tzset();
    if (argc >= 5 && !strcmp(argv[1], "--render"))
        return render_file(argv[2], atoi(argv[3]), atoi(argv[4]), argc > 5 ? atoi(argv[5]) : -1, argc > 6 ? argv[6] : 0);
    if (argc >= 6 && !strcmp(argv[1], "--render-host")) {      /* test hote : Fichiers / Reglages alimentes par le vrai systeme */
        int w = atoi(argv[3]), h = atoi(argv[4]), a = atoi(argv[5]);
        host_init(w, h); if (argc > 6) host_set_root(argv[6]);
        launcher_app_opened(a);
        for (int ev, arg; (ev = launcher_event(&arg));) host_event(ev, arg);
        return render_file(argv[2], w, h, a, 0);
    }
    char kb[16] = ""; { char b[2048] = {0}; FILE *f = fopen("/proc/cmdline", "r"); if (f) { size_t n = fread(b, 1, sizeof b - 1, f); (void)n; fclose(f); } char *p = strstr(b, "talco.kbd="); if (p) { sscanf(p + 10, "%15s", kb); azerty = strcmp(kb, "qwerty") != 0; } }

    int mode = 0, W = 0, H = 0;                          /* 1 = DRM/KMS, 2 = fbdev */
    for (int i = 0; i < 30 && !mode; i++) {
        if (drm_open(&W, &H) == 0) mode = 1;
        else if (fbdev_open(&W, &H) == 0) mode = 2;
        else sleep(1);
    }
    if (!mode) { fprintf(stderr, "talco-ui: pas d'ecran (ni DRM ni fbdev)\n"); return 0; }
    int dpi = cmdline_dpi();
    if (dpi < 100 || dpi > 800) dpi = dpi_for(W, H);
    fprintf(stderr, "talco-ui: ecran %dx%d, %s (dpi %d, rendu %s)\n", W, H,
            ui_form_factor(W, H, dpi) == FF_TABLET ? "tablette" : "telephone", dpi, mode == 1 ? "drm" : "fbdev");
    int tty = open("/dev/tty0", O_WRONLY);                 /* cache le curseur texte de la console */
    if (tty >= 0) { (void)!write(tty, "\033[?25l", 6); close(tty); }
    W_ = W; H_ = H; px = W / 2; py = H / 2;
    host_init(W, H);
    fb_t f = { .px = calloc((size_t)W * H, 4), .w = W, .h = H };
    u32 *tmp = calloc((size_t)W * H, 4);
    int lastmin = -1, first = 1; long long scan_ms = 0;

    for (;;) {
        time_t t = time(0); struct tm *tm = localtime(&t);
        redraw = redraw || first || (tm && tm->tm_min != lastmin);
        if (tm) lastmin = tm->tm_min;
        if (now_ms() - scan_ms > 2000) { scan_inputs(); scan_ms = now_ms(); }
        struct pollfd pf[MAXDEV];
        for (int i = 0; i < n_dv; i++) { pf[i].fd = dv[i].fd; pf[i].events = POLLIN; }
        if (n_dv) poll(pf, (nfds_t)n_dv, 250); else usleep(250000);
        for (int i = 0; i < n_dv; i++) {
            struct input_event e;
            while (read(dv[i].fd, &e, sizeof e) == (ssize_t)sizeof e) handle_ev(i, &e);
        }
        if (pressed && !moved && !long_fired && now_ms() - press_ms > 450 && app >= 0) {       /* appui long */
            if (launcher_long_press(px, py, app)) { long_fired = 1; drain_events(); }
        }
        if (redraw) {
            first = 0; redraw = 0;
            time_t t2 = time(0); struct tm *m = localtime(&t2);
            launcher_render(&f, dpi, m ? m->tm_hour : 9, m ? m->tm_min : 41, 78, app);
            cursor_dirty = 1;
        }
        if (cursor_dirty) {
            cursor_dirty = 0;
            const u32 *src = f.px;
            if (show_cursor) { memcpy(tmp, f.px, (size_t)W * H * 4); fb_t o = { .px = tmp, .w = W, .h = H }; draw_cursor(&o, px, py, H / 40 < 14 ? 14 : H / 40); src = tmp; }
            if (mode == 1) drm_present(src); else fbdev_present(src);
        }
    }
}
