/* POSIX entry points for the platform-neutral File Manager in file.c. Host file-system
 * operations live in the plat_fs_* functions in plat_host_posix.inc. */

void host_mac_path_vref(int16_t vref, const char *name, char *out, int max) {
    file_mac_path_vref(vref, name, out, max);
}

void host_mac_path(const char *name, char *out, int max) {
    file_mac_path_vref(-1, name, out, max);
}
