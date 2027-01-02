#include <sys/wait.h>

void plat_program_dir(char *out, size_t size) {
    ssize_t n = readlink("/proc/self/exe", out, size - 1);
    out[n > 0 ? n : 0] = 0;
    char *slash = strrchr(out, '/');
    if (slash) *slash = 0;
    else snprintf(out, size, ".");
}

int plat_run_importer(const char *path) {
    pid_t child = fork();
    if (child == 0) {
        execl(path, path, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void plat_report_fatal(const char *reason) { (void)reason; }

void plat_startup_error(const char *title, const char *text) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, text, NULL);
}

static void dress_window(SDL_Window *window) { (void)window; }

static int run_tool(char *const argv[], char *out, int outlen) {
    int fds[2];
    if (pipe(fds) != 0) return 127;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 127;
    }
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            dup2(dn, STDERR_FILENO);
            close(dn);
        }
        close(fds[0]);
        close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    char buf[RT_PATH_MAX];
    int n = 0;
    for (;;) {
        ssize_t r = read(fds[0], buf + n, sizeof buf - 1 - (size_t)n);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        n += (int)r;
        if (n >= (int)sizeof buf - 1) {
            char tmp[256];
            while (read(fds[0], tmp, sizeof tmp) > 0) {}
            break;
        }
    }
    buf[n] = 0;
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        return 1;
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = 0;
    if (len == 0) return 1;
    snprintf(out, outlen, "%s", buf);
    return 0;
}

static int native_file_dialog(int save, char *title, const char *initial, char *out, int outlen) {
    char filearg[RT_PATH_MAX + 64];
    snprintf(filearg, sizeof filearg, "--filename=%s", initial);
    char *za[] = {"zenity", "--file-selection", filearg, "--title", title, "--file-filter=All files | *", save ? "--save" : NULL, NULL};
    int status = run_tool(za, out, outlen);
    if (status != 126 && status != 127) return status == 0;
    char *ka[] = {"kdialog", "--title", title, save ? "--getsavefilename" : "--getopenfilename", (char *)initial, "All files (*)", NULL};
    status = run_tool(ka, out, outlen);
    return status == 126 || status == 127 ? -1 : status == 0;
}

static int run_alert_tool(char *const argv[], int *status, char *out, int outlen) {
    if (out && outlen > 0) out[0] = 0;
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            dup2(dn, STDERR_FILENO);
            close(dn);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    char buf[256];
    int n = 0;
    for (;;) {
        ssize_t r = read(fds[0], buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        if (out && outlen > 1 && n < outlen - 1) {
            int copy = (int)r;
            if (copy > outlen - 1 - n) copy = outlen - 1 - n;
            memcpy(out + n, buf, (size_t)copy);
            n += copy;
        }
    }
    close(fds[0]);
    if (out && outlen > 0) {
        out[n] = 0;
        while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' ||
                         out[n - 1] == ' ' || out[n - 1] == '\t'))
            out[--n] = 0;
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(st)) { *status = -1; return 1; }
    *status = WEXITSTATUS(st);
    return 1;
}

static int native_alert(int type, const char *title, const char *text, const char *const *buttons, int nbuttons, int default_button) {
    char *za[14];
    int zi = 0, status = 127;
    za[zi++] = "zenity";
    za[zi++] = nbuttons <= 1 ? (type == 0 ? "--error" : type == 2 ? "--warning" : "--info")
                             : "--question";
    za[zi++] = "--title";
    za[zi++] = (char *)title;
    za[zi++] = "--text";
    za[zi++] = (char *)text;
    if (nbuttons > 1 && buttons[0]) {
        za[zi++] = "--ok-label";
        za[zi++] = (char *)buttons[0];
    }
    if (nbuttons > 1 && buttons[1]) {
        za[zi++] = "--cancel-label";
        za[zi++] = (char *)buttons[1];
    }
    if (nbuttons > 2 && buttons[2]) {
        za[zi++] = "--extra-button";
        za[zi++] = (char *)buttons[2];
    }
    za[zi++] = NULL;
    char answer[128];
    if (run_alert_tool(za, &status, answer, sizeof answer) && status != 127 && status != 126) {
        if (nbuttons <= 1) return 1;
        if (status == 0) return 1;
        if (status == 1) {
            if (nbuttons > 2 && buttons[2] && strcmp(answer, buttons[2]) == 0)
                return 3;
            return 2;
        }
        if (status == 2 || status == 3) return 3;
        return default_button;
    }
    char *ka[10];
    int ki = 0;
    ka[ki++] = "kdialog";
    ka[ki++] = "--title";
    ka[ki++] = (char *)title;
    if (nbuttons <= 1) {
        ka[ki++] = type == 2 ? "--msgbox" : "--sorry";
        ka[ki++] = (char *)text;
    } else {
        ka[ki++] = "--yesnocancel";
        ka[ki++] = (char *)text;
    }
    ka[ki++] = NULL;
    if (run_alert_tool(ka, &status, NULL, 0) && status != 127 && status != 126) {
        if (nbuttons <= 1) return 1;
        if (status == 0) return 1;
        if (status == 1) return 2;
        if (status == 2) return 3;
        return default_button;
    }
    return default_button;
}
