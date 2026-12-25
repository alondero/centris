void host_mac_path_vref(int16_t vref, const char *name, char *out, int max) {
    file_mac_path_vref(vref, name, out, max);
}

void host_mac_path(const char *name, char *out, int max) {
    file_mac_path_vref(-1, name, out, max);
}
