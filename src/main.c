/*
 * main.c — نقطه‌ی ورود ONIX HUB (نسخه‌ی بازسازی‌شده‌ی قابل ساخت)
 *
 * زنجیره‌ی راه‌اندازی (مطابق بازسازی باینری اصلی):
 *   1) ساخت پوشه‌ی داده (/data/onixhub — مثل اصلی)
 *   2) بارگذاری تنظیمات و زبان
 *   3) بارگذاری نشست‌های pairing (pair_sessions.txt)
 *   4) مقداردهی سرویس‌های PS5 (AppInstUtil) — فقط در ساخت PS5
 *   5) انتخاب پورت پایه 9021 با تا ۳۳ تلاش پیاپی (منطق 0x1c9cd0 اصلی)
 *   6) اعلان «Onix Hub: http://127.0.0.1:PORT/» + اجرای وب‌سرور
 *
 * جاسازی وب‌GUI: بلاب رمز‌شده با AES-128-CBC + XOR (همان طرح و کلیدهای
 * باینری اصلی) توسط tools/embed_gui.py تولید و در اجرا رمزگشایی می‌شود.
 */
#include "onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static void repair_app_data_permissions(const char *data_dir)
{
#ifdef PS5_PAYLOAD
    struct stat st;
    char app_mode[1200];
    size_t n;

    if (!data_dir || !*data_dir ||
        (strcmp(data_dir, "/data/onixhub") != 0 &&
         strcmp(data_dir, "/data/onixhub/") != 0)) {
        onix_log("permission repair: refusing to change a non-default data directory");
        return;
    }
    if (lstat(data_dir, &st) == 0 && S_ISDIR(st.st_mode)) {
        if ((st.st_mode & 0777) != 0777 && chmod(data_dir, 0777) != 0) {
            int e = errno;
            onix_log("permission repair: chmod 0777 %s failed: %s (errno %d)",
                     data_dir, strerror(e), e);
            onix_debug_write("WARN", "main", "permission repair: chmod 0777 %s failed: %s (errno %d)",
                             data_dir, strerror(e), e);
        }
        else
            onix_log("permission repair: app data directory is accessible (mode %03o)",
                     (unsigned)(st.st_mode & 0777));
    } else {
        int e = errno;
        onix_log("permission repair: app data directory is not available: %s (errno %d)",
                 data_dir, e);
        onix_debug_write("WARN", "main", "permission repair: app data directory is not available: %s (errno %d)",
                         data_dir, e);
        return;
    }

    /* The original GUI's permission hint names this exact marker file.
     * Change it only when it already exists as a regular file; never create
     * an unknown marker or follow a symlink outside the app-owned directory. */
    n = strlen(data_dir);
    while (n > 1 && data_dir[n - 1] == '/') n--;
    if (n + sizeof("/app_mode") > sizeof(app_mode)) {
        onix_log("permission repair: app_mode path is too long");
        onix_debug_write("WARN", "main", "permission repair: app_mode path is too long");
        return;
    }
    memcpy(app_mode, data_dir, n);
    app_mode[n] = '\0';
    memcpy(app_mode + n, "/app_mode", sizeof("/app_mode"));
    if (lstat(app_mode, &st) == 0) {
        if (S_ISREG(st.st_mode) && (st.st_mode & 0777) != 0777 &&
            chmod(app_mode, 0777) != 0) {
            int e = errno;
            onix_log("permission repair: chmod 0777 %s failed: %s (errno %d)",
                     app_mode, strerror(e), e);
            onix_debug_write("WARN", "main", "permission repair: chmod 0777 %s failed: %s (errno %d)",
                             app_mode, strerror(e), e);
        }
        else if (S_ISREG(st.st_mode))
            onix_log("permission repair: app_mode file is accessible (mode %03o)",
                     (unsigned)(st.st_mode & 0777));
        else {
            onix_log("permission repair: app_mode exists but is not a regular file; skipped");
            onix_debug_write("WARN", "main", "permission repair: app_mode exists but is not a regular file; skipped");
        }
    } else if (errno != ENOENT) {
        int e = errno;
        onix_log("permission repair: cannot inspect %s: %s (errno %d)",
                 app_mode, strerror(e), e);
        onix_debug_write("WARN", "main", "permission repair: cannot inspect %s: %s (errno %d)",
                         app_mode, strerror(e), e);
    } else {
        onix_log("permission repair: app_mode marker is absent; nothing to change");
    }
#else
    (void)data_dir;
#endif
}

int main(int argc, char **argv)
{
    srand((unsigned)time(NULL) ^ (unsigned)getpid());

    /* سیستم دیباگ: از همین اول راه‌اندازی شود تا حتی خطای GUI/settings هم
     * در <data>/onix-debug.txt ثبت شود؛ گزارش خودتشخیصی هم هر اجرا تازه شود. */
    onix_debug_init();
    onix_debug_write_report(NULL);

    onix_log("%s v%s (%s) — reconstructed build", ONIX_TITLE, ONIX_VERSION, ONIX_BUILD_TAG);

    char ddir[1024];
    onix_data_path(ddir, sizeof(ddir), "");
    if (onix_mkdirs(ddir) != 0) {
        int e = errno;
        onix_log("warning: cannot create data dir %s: %s (errno %d)",
                 ddir, strerror(e), e);
        onix_debug_write("WARN", "main", "cannot create data dir %s: %s (errno %d)",
                         ddir, strerror(e), e);
    }
    else
        repair_app_data_permissions(ddir);

    onix_settings_load();

    /* CLI مرجع: آرگومان هست → parse (اعتبارسنجی عین اصلی). با src → build+خروج؛
     * فقط settings → اعمال شد و ادامه‌ی راه‌اندازی سرور. */
    {
        int rc = onix_cli_try(argc, argv);
        if (rc >= 0) return rc;
    }

    onix_pair_init();
    onix_platform_init();

    /* پیش‌رمزگشایی GUI برای اینکه خطای احتمالی همان اول گزارش شود */
    size_t glen = 0;
    const unsigned char *gui = onix_gui_page(&glen);
    if (!gui || glen < 1000 || strncmp((const char *)gui, "<!doctype", 8) != 0) {
        onix_log("FATAL: embedded GUI blob failed to decrypt");
        onix_debug_error("main", "FATAL: embedded GUI blob failed to decrypt");
        return 1;
    }
    onix_log("web GUI decrypted: %zu bytes", glen);

    int port = ONIX_BASE_PORT;
    const char *envp = getenv("ONIX_PORT");
    if (envp && *envp) {
        char *end = NULL;
        errno = 0;
        long requested = strtol(envp, &end, 10);
        if (errno == 0 && end != envp && *end == '\0' &&
            requested >= 1 &&
            requested <= 65535 - (ONIX_MAX_PORT_TRIES - 1)) {
            port = (int)requested;
        } else {
            onix_log("warning: invalid ONIX_PORT '%s'; using default %d",
                     envp, ONIX_BASE_PORT);
            onix_debug_write("WARN", "main", "invalid ONIX_PORT '%s'; using default %d",
                             envp, ONIX_BASE_PORT);
        }
    }

    /* UI بعد از bind و با پورت واقعی توسط وب‌سرور راه‌اندازی می‌شود. */
    if (onix_httpd_serve(port) != 0) {
        onix_log("FATAL: cannot bind any port in range %d..%d",
                 port, port + ONIX_MAX_PORT_TRIES - 1);
        onix_debug_error("main", "FATAL: cannot bind any port in range %d..%d",
                         port, port + ONIX_MAX_PORT_TRIES - 1);
        return 1;
    }
    return 0;
}
