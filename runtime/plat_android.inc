#include <android/log.h>
#include <jni.h>
#include <pthread.h>

enum { LOG_DRAIN_MS = 50 };

static void dress_window(SDL_Window *window) { (void)window; }

static void *log_reader(void *arg) {
    int from = (int)(intptr_t)arg;
    char text[1024];
    size_t used = 0;
    for (ssize_t got; (got = read(from, text + used, sizeof text - 1 - used)) > 0;) {
        used += (size_t)got;
        char *line = text, *end;
        while ((end = memchr(line, '\n', used)) != NULL || used == sizeof text - 1) {
            size_t length = end ? (size_t)(end - line) : used;
            line[length] = 0;
            __android_log_write(ANDROID_LOG_INFO, "centris", line);
            length += end != NULL;
            line += length;
            used -= length;
        }
        memmove(text, line, used);
    }
    return NULL;
}

static void send_output_to_system_log(void) {
    int fds[2];
    pthread_t thread;
    if (pipe(fds) != 0) return;
    dup2(fds[1], STDOUT_FILENO);
    dup2(fds[1], STDERR_FILENO);
    close(fds[1]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    if (pthread_create(&thread, NULL, log_reader, (void *)(intptr_t)fds[0]) == 0) pthread_detach(thread);
}

static int activity_method(JNIEnv **env, jobject *activity, jmethodID *method, const char *name, const char *signature) {
    *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    *activity = *env ? (jobject)SDL_AndroidGetActivity() : NULL;
    if (!*activity) return 0;
    jclass type = (**env)->GetObjectClass(*env, *activity);
    *method = (**env)->GetMethodID(*env, type, name, signature);
    (**env)->DeleteLocalRef(*env, type);
    if (*method) return 1;
    (**env)->ExceptionClear(*env);
    (**env)->DeleteLocalRef(*env, *activity);
    return 0;
}

static void close_app(void) {
    JNIEnv *env;
    jobject activity;
    jmethodID close_method;
    if (activity_method(&env, &activity, &close_method, "closeApp", "()V")) {
        (*env)->CallVoidMethod(env, activity, close_method);
        (*env)->ExceptionClear(env);
    }
    fflush(NULL);
    SDL_Delay(LOG_DRAIN_MS);
    _exit(rt_exit_status);
}

void plat_start_app(void) {
    send_output_to_system_log();
    atexit(close_app);
    plat_use_touch_screen(STAGE_DEFAULT_W, STAGE_DEFAULT_H);
}

void plat_program_dir(char *out, size_t size) {
    const char *dir = SDL_AndroidGetInternalStoragePath();
    snprintf(out, size, "%s", dir ? dir : ".");
}

int plat_run_importer(const char *path) {
    (void)path;
    JNIEnv *env;
    jobject activity;
    jmethodID import;
    if (!activity_method(&env, &activity, &import, "importOriginal", "(Ljava/lang/String;Ljava/lang/String;)Z")) return 0;
    jstring name = (*env)->NewStringUTF(env, rt_game.name), original = (*env)->NewStringUTF(env, rt_game.original_name);
    int imported = (*env)->CallBooleanMethod(env, activity, import, name, original);
    (*env)->DeleteLocalRef(env, name);
    (*env)->DeleteLocalRef(env, original);
    (*env)->DeleteLocalRef(env, activity);
    if (!imported) rt_exit(EXIT_NO_ORIGINAL);
    return 1;
}

void plat_startup_error(const char *title, const char *text) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, text, NULL);
}

void plat_report_fatal(const char *reason) {
    char text[1024];
    mac_to_utf8(reason, text, sizeof text);
    if (!plat_headless) plat_startup_error("Error", text);
}

static int native_file_dialog(int save, const char *title, const char *initial, char *out, int outlen) {
    JNIEnv *env;
    jobject activity;
    jmethodID choose;
    if (!activity_method(&env, &activity, &choose, "chooseFile", "(ZLjava/lang/String;Ljava/lang/String;)Ljava/lang/String;")) return -1;
    jstring jtitle = (*env)->NewStringUTF(env, title), jinitial = (*env)->NewStringUTF(env, initial);
    jstring chosen = (jstring)(*env)->CallObjectMethod(env, activity, choose, (jboolean)save, jtitle, jinitial);
    int answer = 0;
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
        answer = -1;
    } else if (chosen) {
        const char *path = (*env)->GetStringUTFChars(env, chosen, NULL);
        if (path) {
            snprintf(out, (size_t)outlen, "%s", path);
            (*env)->ReleaseStringUTFChars(env, chosen, path);
            answer = 1;
        }
        (*env)->DeleteLocalRef(env, chosen);
    }
    (*env)->DeleteLocalRef(env, jtitle);
    (*env)->DeleteLocalRef(env, jinitial);
    (*env)->DeleteLocalRef(env, activity);
    return answer;
}

static int native_alert(int type, const char *title, const char *text, const char *const *buttons, int nbuttons, int default_button) {
    SDL_MessageBoxButtonData choices[ALERT_BUTTONS];
    for (int i = 0; i < nbuttons; i++) {
        choices[i].flags = i + 1 == default_button ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0;
        choices[i].buttonid = i + 1;
        choices[i].text = buttons[i];
    }
    SDL_MessageBoxData box = {
        .flags = type == 0 ? SDL_MESSAGEBOX_ERROR : type == 2 ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION,
        .title = title,
        .message = text,
        .numbuttons = nbuttons,
        .buttons = choices,
    };
    int answer = 0;
    if (SDL_ShowMessageBox(&box, &answer) != 0 || answer < 1) return default_button;
    return answer;
}
