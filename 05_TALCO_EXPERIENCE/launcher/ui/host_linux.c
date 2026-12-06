#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/mount.h>
#include <sys/utsname.h>
#include "launcher.h"
#include "host_linux.h"

#define MAXV 4
static struct { char label[168]; char root[128]; } hv[MAXV];
static int hv_n, hv_sel, scr_w, scr_h;
static char sys_root[128] = "/", cur[1200] = "/";
static struct { char name[256]; int dir; } *items; static int n_items;

void host_init(int w, int h) { scr_w = w; scr_h = h; launcher_set_host_apps(1); launcher_set_android(0); }
void host_set_root(const char *dir) { snprintf(sys_root, sizeof sys_root, "%s", dir); }

static void size_str(long long b, char *o, size_t n)
{
    const char *u = "o"; double v = (double)b;
    if (b >= 1000000000LL) { v /= 1e9; u = "Go"; } else if (b >= 1000000LL) { v /= 1e6; u = "Mo"; } else if (b >= 1000LL) { v /= 1e3; u = "Ko"; }
    long long t = (long long)(v * 10 + 0.5);
    if (t % 10) snprintf(o, n, "%lld,%lld %s", t / 10, t % 10, u); else snprintf(o, n, "%lld %s", t / 10, u);
}
static int is_mounted(const char *mp)
{
    FILE *f = fopen("/proc/mounts", "r"); char dev[128], pt[128], ty[32], rest[256]; int found = 0;
    if (!f) return 0;
    while (fscanf(f, "%127s %127s %31s %255[^\n]\n", dev, pt, ty, rest) == 4) if (!strcmp(pt, mp)) { found = 1; break; }
    fclose(f);
    return found;
}
void host_automount(void)
{
    FILE *f = fopen("/proc/partitions", "r"); char line[160];
    if (!f) return;
    mkdir("/mnt", 0755);
    while (fgets(line, sizeof line, f)) {
        int maj, min; long long blocks; char name[64];
        if (sscanf(line, "%d %d %lld %63s", &maj, &min, &blocks, name) != 4) continue;
        if (!strncmp(name, "loop", 4) || !strncmp(name, "ram", 3) || !strncmp(name, "zram", 4) || blocks < 64) continue;
        char mp[96], dev[96]; snprintf(mp, sizeof mp, "/mnt/%s", name); snprintf(dev, sizeof dev, "/dev/%s", name);
        if (is_mounted(mp)) continue;
        mkdir(mp, 0755);
        static const char *types[] = {"vfat", "ntfs3", "exfat", "ext4", "iso9660"};
        int ok = 0;
        for (unsigned i = 0; i < sizeof types / sizeof *types && !ok; i++)
            ok = mount(dev, mp, types[i], MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, !strcmp(types[i], "ext4") ? "noload" : "") == 0;
        if (!ok) rmdir(mp);
    }
    fclose(f);
}
static void build_volumes(char *out, size_t n)
{
    hv_n = 0;
    snprintf(hv[0].label, sizeof hv[0].label, "Système"); snprintf(hv[0].root, sizeof hv[0].root, "%s", sys_root); hv_n = 1;
    FILE *f = fopen("/proc/mounts", "r"); char dev[128], pt[128], ty[32], rest[256];
    if (f) {
        while (hv_n < MAXV && fscanf(f, "%127s %127s %31s %255[^\n]\n", dev, pt, ty, rest) == 4)
            if (!strncmp(pt, "/mnt/", 5)) { snprintf(hv[hv_n].label, sizeof hv[hv_n].label, "%s · %s", pt + 5, ty); snprintf(hv[hv_n].root, sizeof hv[hv_n].root, "%s", pt); hv_n++; }
        fclose(f);
    }
    out[0] = 0;
    for (int i = 0; i < hv_n; i++) {
        struct statvfs sv; long long tot = 0, fr = 0;
        if (!statvfs(hv[i].root, &sv)) { tot = (long long)sv.f_blocks * (long long)sv.f_frsize; fr = (long long)sv.f_bavail * (long long)sv.f_frsize; }
        size_t l = strlen(out); snprintf(out + l, n - l, "%s\t%lld\t%lld\n", hv[i].label, tot, fr);
    }
    if (hv_sel >= hv_n) hv_sel = 0;
}
static void push(void)
{
    char vols[512]; build_volumes(vols, sizeof vols);
    launcher_fm_set_volumes(vols, hv_sel);
    launcher_set_clipboard(0);
    const char *root = hv[hv_sel].root; size_t rl = strcmp(root, "/") ? strlen(root) : 0;
    const char *rel = strncmp(cur, root, rl) == 0 ? cur + rl : cur;
    char label[1300]; snprintf(label, sizeof label, "%s", *rel ? rel : "/");
    free(items); items = 0; n_items = 0;
    DIR *d = opendir(cur);
    if (!d) { char e[160]; snprintf(e, sizeof e, "!Impossible de lire ce dossier (%s)", strerror(errno)); launcher_fm_set_dir(label, e); return; }
    size_t cap = 65536, len = 0; char *buf = malloc(cap); buf[0] = 0;
    items = calloc(2048, sizeof *items);
    struct dirent *e;
    while ((e = readdir(d)) && n_items < 2048) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char path[1500]; snprintf(path, sizeof path, "%s/%s", strcmp(cur, "/") ? cur : "", e->d_name);
        struct stat st; if (stat(path, &st) && lstat(path, &st)) continue;
        snprintf(items[n_items].name, sizeof items[n_items].name, "%s", e->d_name); items[n_items].dir = S_ISDIR(st.st_mode);
        char nm[256]; snprintf(nm, sizeof nm, "%s", e->d_name);
        for (char *c = nm; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
        char ln[400]; int l = snprintf(ln, sizeof ln, "%s\t%lld\t%lld\t%d\n", nm, S_ISDIR(st.st_mode) ? 0LL : (long long)st.st_size, (long long)st.st_mtime, S_ISDIR(st.st_mode));
        if (len + (size_t)l + 1 > cap) { cap *= 2; buf = realloc(buf, cap); }
        memcpy(buf + len, ln, (size_t)l + 1); len += (size_t)l; n_items++;
    }
    closedir(d);
    launcher_fm_set_dir(label, buf);
    free(buf);
}
static long long meminfo_kb(const char *key)
{
    FILE *f = fopen("/proc/meminfo", "r"); char line[160]; long long v = 0; size_t kl = strlen(key);
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) if (!strncmp(line, key, kl) && line[kl] == ':') { v = atoll(line + kl + 1); break; }
    fclose(f);
    return v;
}
static void push_info(void)
{
    char out[4096] = "", t[200], a[40], b[40]; struct utsname u; size_t l;
#define ADD(...) do { l = strlen(out); snprintf(out + l, sizeof out - l, __VA_ARGS__); } while (0)
    ADD("Système\tTALCO-OS3 %s\t\n", "0.5");
    if (!uname(&u)) ADD("Noyau\tLinux %s (%s)\t\n", u.release, u.machine);
    FILE *f = fopen("/proc/cpuinfo", "r"); char line[256], model[120] = "inconnu"; int cores = 0;
    if (f) { while (fgets(line, sizeof line, f)) { if (!strncmp(line, "model name", 10)) { char *c = strchr(line, ':'); if (c && cores == 0) { snprintf(model, sizeof model, "%s", c + 2); model[strcspn(model, "\n")] = 0; } } if (!strncmp(line, "processor", 9)) cores++; } fclose(f); }
    ADD("Processeur\t%s · %d cœur%s\t\n", model, cores, cores > 1 ? "s" : "");
    long long tot = meminfo_kb("MemTotal") * 1024, av = meminfo_kb("MemAvailable") * 1024;
    if (tot > 0) { size_str(av, a, sizeof a); size_str(tot, b, sizeof b); ADD("Mémoire (RAM)\t%s libres sur %s\t%d\n", a, b, (int)((tot - av) * 100 / tot)); }
    if (scr_w) ADD("Écran\t%d × %d\t\n", scr_w, scr_h);
    f = fopen("/proc/uptime", "r");
    if (f) { double up = 0; if (fscanf(f, "%lf", &up) == 1) ADD("En marche depuis\t%d h %02d min\t\n", (int)(up / 3600), (int)(up / 60) % 60); fclose(f); }
    for (int i = 0; i < 2; i++) {
        snprintf(t, sizeof t, "/sys/class/power_supply/BAT%d/capacity", i); f = fopen(t, "r");
        if (f) { int cap = -1; if (fscanf(f, "%d", &cap) == 1) { char st[40] = ""; fclose(f); snprintf(t, sizeof t, "/sys/class/power_supply/BAT%d/status", i); f = fopen(t, "r"); if (f) { if (fgets(st, sizeof st, f)) st[strcspn(st, "\n")] = 0; fclose(f); }
            ADD("Batterie\t%d %%%s\t%d\n", cap, !strcmp(st, "Charging") ? " · en charge" : "", cap); break; } else fclose(f); }
    }
    char vols[512]; build_volumes(vols, sizeof vols);
    ADD("Disques lisibles\t%d volume%s (lecture seule)\t\n", hv_n, hv_n > 1 ? "s" : "");
    launcher_info_set(out);
#undef ADD
}
void host_event(int code, int arg)
{
    switch (code) {
    case EV_FM_ENTER: host_automount(); hv_sel = 0; { char v[512]; build_volumes(v, sizeof v); } snprintf(cur, sizeof cur, "%s", hv[0].root); push(); break;
    case EV_FM_OPEN:
        if (arg >= 0 && arg < n_items && items && items[arg].dir) {
            size_t l = strlen(cur); char nx[1500]; snprintf(nx, sizeof nx, "%s%s%s", cur, (l && cur[l - 1] == '/') ? "" : "/", items[arg].name);
            snprintf(cur, sizeof cur, "%s", nx); push();
        }
        break;
    case EV_FM_UP:
        if (strcmp(cur, hv[hv_sel].root)) { char *s = strrchr(cur, '/'); if (s && s != cur) *s = 0; else snprintf(cur, sizeof cur, "/"); if (strlen(cur) < strlen(hv[hv_sel].root)) snprintf(cur, sizeof cur, "%s", hv[hv_sel].root); push(); }
        break;
    case EV_FM_VOLUME: if (arg >= 0 && arg < hv_n) { hv_sel = arg; snprintf(cur, sizeof cur, "%s", hv[arg].root); push(); } break;
    case EV_SET_ENTER: push_info(); break;
    default: break;                                   /* creer/renommer/supprimer : desactive (lecture seule) */
    }
}
