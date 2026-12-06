#ifndef HOST_LINUX_H
#define HOST_LINUX_H
/* Donnees « systeme » de TALCO sous Linux : fichiers (disques montes en lecture seule) et informations machine. */
void host_init(int screen_w, int screen_h);
void host_set_root(const char *dir);          /* tests : racine du volume « Systeme » */
void host_automount(void);                    /* monte en lecture seule les partitions trouvees dans /mnt/<nom> */
void host_event(int code, int arg);           /* traite un evenement EV_FM_* / EV_SET_* du launcher */
#endif
