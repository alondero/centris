/* Entry point of a recompiled program. On POSIX the runtime runs on a thread with a large
 * stack, matching the 64 MB stack the Windows executable reserves at link time. */
#include "runtime.h"
#ifndef _WIN32
#include <pthread.h>
#endif

int rt_main(int argc, char **argv);

#ifndef _WIN32
typedef struct {
    int argc;
    char **argv;
    int status;
} MainCall;

static void *main_thread(void *arg) {
    MainCall *call = (MainCall *)arg;
    call->status = rt_main(call->argc, call->argv);
    return NULL;
}
#endif

int main(int argc, char **argv) {
#ifndef _WIN32
    MainCall call = {argc, argv, 0};
    pthread_attr_t attr;
    pthread_t thread;
    if (pthread_attr_init(&attr) == 0) {
        int ok = pthread_attr_setstacksize(&attr, 64u * 1024u * 1024u) == 0 &&
                 pthread_create(&thread, &attr, main_thread, &call) == 0;
        pthread_attr_destroy(&attr);
        if (ok) {
            pthread_join(thread, NULL);
            return call.status;
        }
    }
    return rt_main(argc, argv);
#else
    return rt_main(argc, argv);
#endif
}
