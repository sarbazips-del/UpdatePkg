/* notify.c — اعلان‌های سیستمی (PS5: sceKernelSendNotificationRequest) */
#include "onix.h"
#include <stdio.h>
#include <stdarg.h>

#ifdef PS5_PAYLOAD
/* ساختار شناخته‌شده‌ی اعلان کرنل PS5/PS4 */
typedef struct {
    char useless1[45];
    char message[3075];
} onix_notify_req_t;

int sceKernelSendNotificationRequest(int, onix_notify_req_t *, size_t, int);

void onix_notify(const char *fmt, ...)
{
    static onix_notify_req_t req;
    va_list ap;
    __builtin_memset(&req, 0, sizeof(req));
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof(req.message), fmt, ap);
    va_end(ap);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}
#else
void onix_notify(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[notify] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}
#endif
