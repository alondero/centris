#include "runtime.h"

#define ORIGINAL_FILE "original.dat"
#define EXIT_NO_ORIGINAL 4
#ifdef _WIN32
#define IMPORTER "import-original.exe"
#else
#define IMPORTER "import-original"
#endif

static uint32_t crc32_of(const uint8_t *data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static int read_original(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *image = (uint8_t *)rt_rsrc_fork;
    size_t size = rt_game.original_size;
    int whole = fread(image, 1, size, f) == size && fgetc(f) == EOF;
    fclose(f);
    return whole && crc32_of(image, size) == rt_game.original_crc;
}

void rt_load_original(int argc, char **argv) {
    if (!rt_game.original_size) return;
    int headless = 0;
    for (int i = 1; i < argc; i++) headless |= !strcmp(argv[i], "--headless");
    char dir[1024], original[1100], importer[1100];
    plat_program_dir(dir, sizeof dir);
    snprintf(original, sizeof original, "%s%c%s", dir, RT_PATH_SEP, ORIGINAL_FILE);
    snprintf(importer, sizeof importer, "%s%c%s", dir, RT_PATH_SEP, IMPORTER);
    if (read_original(original)) return;
    if (!headless && plat_run_importer(importer) && read_original(original)) return;
    char text[512];
    snprintf(text, sizeof text,
             "%s needs your own copy of the original, which is not included. Put %s in the same folder as this "
             "program and start it again.",
             rt_game.name, rt_game.original_name);
    plat_attach_console();
    fprintf(stderr, "%s\n", text);
    if (!headless) plat_startup_error(rt_game.name, text);
    exit(EXIT_NO_ORIGINAL);
}
