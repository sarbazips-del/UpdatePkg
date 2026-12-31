/* notify.c — اعلان‌های سیستمی (PS5: sceKernelSendNotificationRequest) */
#include "onix.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#ifdef PS5_PAYLOAD
/* ساختار شناخته‌شده‌ی اعلان کرنل PS5/PS4 */
typedef struct {
    char useless1[45];
    char message[3075];
} onix_notify_req_t;

_Static_assert(sizeof(onix_notify_req_t) == 3120,
               "PS5 notification request must be exactly 3120 bytes");
_Static_assert(offsetof(onix_notify_req_t, message) == 45,
               "PS5 notification message offset must be 45");

int sceKernelSendNotificationRequest(int, onix_notify_req_t *, size_t, int);

int onix_notify(const char *fmt, ...)
{
    onix_notify_req_t req;
    va_list ap;
    __builtin_memset(&req, 0, sizeof(req));
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof(req.message), fmt, ap);
    va_end(ap);
    int rc = sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
    if (rc < 0) {
        onix_log("notification syscall failed (%d)", rc);
        onix_debug_write("WARN", "notify", "notification syscall failed (%d)", rc);
    }
    return rc < 0 ? rc : 0;
}
#else
int onix_notify(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
#ifdef HOST_BUILD
    const char *forced_failure = getenv("ONIX_TEST_NOTIFY_FAIL");
    if (forced_failure && *forced_failure && strcmp(forced_failure, "0") != 0) {
        va_end(ap);
        fprintf(stderr, "[notify] simulated notification failure\n");
        onix_debug_write("WARN", "notify", "notification syscall failed (simulated)");
        return -1;
    }
#endif
    fprintf(stderr, "[notify] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    return 0;
}
#endif
