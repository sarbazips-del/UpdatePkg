/*
 * platform_ps5.c — بخش مخصوص PS5 (اعلان کرنل + نصب/حذف PKG با AppInstUtil +
 * سرویس‌های سیستمی SystemService/UserService — مطابق importهای باینری اصلی)
 *
 * باینری اصلی این‌ها را مستقیماً import کرده است (اثبات‌شده با readelf روی ELF اصلی):
 *   sceSystemServiceHideSplashScreen / sceSystemServiceLaunchWebBrowser /
 *   sceSystemServicePowerTick / sceSystemServiceParamGetInt /
 *   sceShellCoreUtil{SignalUserInput,ResetAutoPowerDownTimer,IsScreenSaverOn,TurnOffScreenSaver} /
 *   sceUserService{Initialize,GetInitialUser} /
 *   sceAppInstUtil{Initialize,InstallByPackage,AppInstallAll,AppUnInstall}
 *
 * به‌روزرسانی ۲۰۲۶-۱۲-۳۱ (دور سوم): دنباله‌ی نصب از روی خودِ ابزار کمکی مرجع
 * «pkg-installer.elf» (داخل PPSA01959، unstripped) پین شد و این فایل با آن
 * هم‌تراز شد — دیس‌اسمبلی first-person:
 *   - load@0x8e0: sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx")
 *     سپس سه dlsym: sceAppInstUtilInitialize / sceAppInstUtilInstallByPackage /
 *     sceAppInstUtilGetInstallStatus (نام‌ها عیناً در رشته‌ها).
 *   - main: پروتکل خطی stdin (مَجیک PKI1)؛ اعتبارسنجی مسیر (پسوند ‎.pkg/.fpkg،
 *     رد «//» و «/../»، طول < 0x400)؛ خواندن ۱۰۰ بایت اول فایل و آزمون مَجیک
 *     0x7F434E54 («\x7fCNT»)؛ content_id از آفست 0x40 هدر (۳۶ بایت + NUL).
 *   - ترتیب فراخوانی: sceUserServiceInitialize → AppInstUtilInitialize →
 *     InstallByPackage(meta, info, playgo) → حلقه‌ی GetInstallStatus.
 *   - arg سوم InstallByPackage بافر bss به نام playgo به اندازه‌ی 0x2700 است
 *     (قبلاً NULL می‌دادیم — اصلاح شد).
 *   - uri = مسیر خام (بدون file://)؛ اگر مسیر با «/data/» شروع شود به «/user…»
 *     نگاشت می‌شود (فرمت‌های «%s» و «/user%s» در رشته‌های ابزار).
 *   - ساختار وضعیت 0x358 بایتی: تگ رشته‌ای در +0x00 («playable»/«completed»
 *     موفق، «error» شکست)، done در +0x20، total در +0x30؛ حداکثر ۹ خطای
 *     متوالی خواندن؛ فاصله‌ی نظرسنجی ۱ ثانیه. (فیلد u32 در +0x3C در ابزار
 *     بررسی می‌شود ولی معنایش پین نشده — اینجا نادیده گرفته می‌شود.)
 * انحراف صادقانه‌ی ما: حلقه‌ی مرجع بی‌سقف است؛ ما سقف ۱ ساعته گذاشتیم تا
 * کارگر صف برای همیشه قفل نشود.
 */
#include "onix.h"
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

/* ---- اعتبارسنجی مسیر نصب — قواعد عین pkg-installer.elf مرجع ----
 * هر دو بیلد (host و PS5) از همین تابع استفاده می‌کنند تا روی host هم
 * قابل تست واحد باشد. پیام‌های خطا عین ابزار مرجع‌اند.
 * خروجی content_id: ۳۶ کاراکتر از آفست 0x40 هدر PKG + NUL. */
int onix_install_path_ok(const char *path, char content_id[37],
                         char *err, size_t errcap)
{
    if (!path || !path[0] || strlen(path) >= 0x400) {
        snprintf(err, errcap, "The package path is not allowed.");
        return 0;
    }
    size_t n = strlen(path);
    int ok_sfx = (n > 4 && !strcmp(path + n - 4, ".pkg")) ||
                 (n > 5 && !strcmp(path + n - 5, ".fpkg"));
    if (!ok_sfx || strstr(path, "//") || strstr(path, "/../")) {
        snprintf(err, errcap, "The package path is not allowed.");
        return 0;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        snprintf(err, errcap, "The package could not be opened.");
        return 0;
    }
    unsigned char hdr[100];
    ssize_t got = read(fd, hdr, sizeof hdr);
    close(fd);
    if (got < 4 || hdr[0] != 0x7F || hdr[1] != 'C' || hdr[2] != 'N' || hdr[3] != 'T') {
        snprintf(err, errcap, "The file is not a PKG.");
        return 0;
    }
    if (content_id) {
        if (got >= 0x40 + 36) {
            memcpy(content_id, hdr + 0x40, 36);
            content_id[36] = 0;
        } else {
            content_id[0] = 0;
        }
    }
    return 1;
}

#ifdef PS5_PAYLOAD

/* --- اعلان کرنل --- */
typedef struct { char useless1[45]; char message[3075]; } onix_notify_req_t;
int sceKernelSendNotificationRequest(int, onix_notify_req_t *, size_t, int);

/* --- سرویس‌های سیستمی (لینک مستقیم — NEEDED: libSceSystemService.sprx) --- */
int sceSystemServiceHideSplashScreen(void);
int sceSystemServiceLaunchWebBrowser(const char *uri);
int sceSystemServicePowerTick(void);
int sceSystemServiceParamGetInt(int paramId, int *value);
int sceShellCoreUtilSignalUserInput(void);
int sceShellCoreUtilResetAutoPowerDownTimer(void);
int sceShellCoreUtilIsScreenSaverOn(void);
int sceShellCoreUtilTurnOffScreenSaver(void);

/* --- کاربر (لینک مستقیم — NEEDED: libSceUserService.sprx) --- */
typedef struct { int32_t priority; int32_t pad; uint64_t stackSize; uint64_t version; } onix_user_init_params_t;
int sceUserServiceInitialize(const onix_user_init_params_t *params);
int sceUserServiceGetInitialUser(int *userId);

/* --- بارگذاری ماژول و سمبل --- */
int sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                             unsigned int flags, void *opt, int *res);
int sceKernelDlsym(int handle, const char *symbol, void **addr);

typedef struct {
    const char *uri;
    const char *ex_uri;
    const char *playgo_scenario_id;
    const char *content_id;
    const char *content_name;
    const char *icon_url;
} onix_pkg_meta_t;

typedef struct {
    char *languages;
    char *playgo_scenario_ids;
    char *content_ids;
    long  unknown[12];   /* ساختار اصلی بزرگ‌تر است؛ بافر امن */
} onix_pkg_info_t;

/* پروتوتایپ‌ها مطابق ابزار مرجع: Initialize بدون آرگومان مؤثر (rdi در
 * دیس‌اسمبلی ست نمی‌شود)، InstallByPackage با arg سوم = بافر playgo،
 * GetInstallStatus با بافر خروجی 0x358 بایتی. */
typedef int (*appinst_initialize_t)(const void *);
typedef int (*install_by_pkg_t)(const onix_pkg_meta_t *, const onix_pkg_info_t *, void *);
typedef int (*install_status_t)(void *);
typedef int (*app_uninstall_t)(const char *content_id, void *reserved);

static int g_appinst_handle = -1;
static appinst_initialize_t g_appinst_initialize = NULL;
static install_by_pkg_t    g_install_by_pkg = NULL;
static install_status_t    g_install_status = NULL;
static app_uninstall_t     g_app_uninstall = NULL;
static int g_appinst_initialized = 0;
static int g_user_id = 0xFF;   /* تا پیش از GetInitialUser */

/* بافر playgo — اندازه و نقش arg سوم InstallByPackage در pkg-installer.elf
 * (سمبل bss «playgo» به اندازه‌ی 0x2700). */
static char g_playgo[0x2700];

void onix_platform_init(void)
{
    /* مطابق اصلی: Splash را پنهان کن، کاربر اولیه را بگیر */
    sceSystemServiceHideSplashScreen();
    onix_user_init_params_t up;
    memset(&up, 0, sizeof(up));
    up.priority = 256;
    up.stackSize = 0x4000;
    if (sceUserServiceInitialize(&up) == 0) {
        int uid = -1;
        if (sceUserServiceGetInitialUser(&uid) == 0 && uid >= 0)
            g_user_id = uid;
    } else {
        onix_debug_write("WARN", "platform", "sceUserServiceInitialize failed; user id unknown");
    }
    onix_log("platform: splash hidden, userId=0x%x", (unsigned)g_user_id);

    g_appinst_handle = sceKernelLoadStartModule(
        "/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
    if (g_appinst_handle >= 0) {
        void *addr = NULL;
        if (sceKernelDlsym(g_appinst_handle, "sceAppInstUtilInitialize", &addr) == 0 && addr)
            g_appinst_initialize = (appinst_initialize_t)addr;
        addr = NULL;
        if (sceKernelDlsym(g_appinst_handle, "sceAppInstUtilInstallByPackage", &addr) == 0 && addr)
            g_install_by_pkg = (install_by_pkg_t)addr;
        addr = NULL;
        if (sceKernelDlsym(g_appinst_handle, "sceAppInstUtilGetInstallStatus", &addr) == 0 && addr)
            g_install_status = (install_status_t)addr;
        addr = NULL;
        if (sceKernelDlsym(g_appinst_handle, "sceAppInstUtilAppUnInstall", &addr) == 0 && addr)
            g_app_uninstall = (app_uninstall_t)addr;
    }
    onix_log("AppInstUtil %s (init %s / install %s / status %s / uninstall %s)",
             g_appinst_handle >= 0 ? "loaded" : "not available",
             g_appinst_initialize ? "ok" : "no",
             g_install_by_pkg ? "ok" : "no",
             g_install_status ? "ok" : "no",
             g_app_uninstall ? "ok" : "no");
    /* audit دور۹: نبود ماژول/نماد باید در لاگ دیسک WARN داشته باشد، نه فقط INFO — روی کنسول اولین سرنخ است */
    if (g_appinst_handle < 0)
        onix_debug_write("WARN", "platform", "libSceAppInstUtil module load failed");
    else if (!g_appinst_initialize || !g_install_by_pkg || !g_install_status || !g_app_uninstall)
        onix_debug_write("WARN", "platform", "AppInstUtil symbols incomplete (init=%d install=%d status=%d uninstall=%d)",
                         !!g_appinst_initialize, !!g_install_by_pkg, !!g_install_status, !!g_app_uninstall);
}

int onix_platform_user_id(void) { return g_user_id; }

int onix_platform_install_pkg(const char *path, char *err, size_t errcap)
{
    char content_id[37];
    if (!onix_install_path_ok(path, content_id, err, errcap))
        return 0;
    if (!g_install_by_pkg) {
        snprintf(err, errcap, "package installation is only available on PS5 (AppInstUtil not loaded)");
        return 0;
    }
    /* ترتیب مرجع: Initialize یک‌بار قبل از اولین نصب (ابزار مرجع در هر اجرا
     * یک‌بار صدا می‌زند؛ فرایند ما طولانی‌عمر است — یک‌بار کافی است). */
    if (g_appinst_initialize && !g_appinst_initialized) {
        if (g_appinst_initialize(NULL) != 0) {
            snprintf(err, errcap, "The install service did not start.");
            return 0;
        }
        g_appinst_initialized = 1;
    }
    /* uri مطابق مرجع: مسیر خام؛ «/data/…» به «/user/data/…» نگاشت می‌شود
     * (فرمت‌های «%s» و «/user%s» در pkg-installer.elf). بدون پیشوند file://. */
    char uri[2100];
    if (!strncmp(path, "/data/", 6))
        snprintf(uri, sizeof(uri), "/user%s", path);
    else
        snprintf(uri, sizeof(uri), "%s", path);
    static onix_pkg_meta_t meta;
    static onix_pkg_info_t info;
    static char cid[37];
    memset(&meta, 0, sizeof(meta));
    memset(&info, 0, sizeof(info));
    snprintf(cid, sizeof(cid), "%s", content_id);
    meta.uri = uri;
    meta.ex_uri = "";
    meta.playgo_scenario_id = "";
    meta.content_id = cid;
    meta.content_name = "";
    meta.icon_url = "";
    int rc = g_install_by_pkg(&meta, &info, g_playgo);
    if (rc != 0) {
        snprintf(err, errcap, "The console refused the package. (0x%08x)", (unsigned)rc);
        return 0;
    }
    /* حلقه‌ی وضعیت مطابق مرجع: هر ۱ ثانیه، تگ +0x00 («playable»/«completed»
     * موفق، «error» شکست)، done +0x20، total +0x30؛ تا ۹ خطای متوالی.
     * انحراف ما: سقف ۱ ساعت (مرجع بی‌سقف است). فیلد +0x3C پین نشده → نادیده. */
    if (g_install_status) {
        static unsigned char st[0x358];
        int bad = 0;
        int terminal = 0;
        for (int i = 0; i < 3600 && !terminal; i++) {
            sleep(1);
            memset(st, 0, sizeof(st));
            if (g_install_status(st) != 0) {
                if (++bad > 9) {
                    snprintf(err, errcap, "The install status could not be read.");
                    return 0;
                }
                continue;
            }
            bad = 0;
            const char *tag = (const char *)st;
            if (!strcmp(tag, "error")) {
                snprintf(err, errcap, "The install failed.");
                return 0;
            }
            if (!strcmp(tag, "playable") || !strcmp(tag, "completed"))
                terminal = 1;
        }
    }
    onix_notify("Onix Hub: install queued\n%s", path);
    return 1;
}

/* حذف عنوان نصب‌شده — مطابق sceAppInstUtilAppUnUninstall در باینری اصلی */
int onix_platform_uninstall_title(const char *content_id, char *err, size_t errcap)
{
    if (!g_app_uninstall) {
        snprintf(err, errcap, "title uninstall is only available on PS5 (AppInstUtil not loaded)");
        return 0;
    }
    int rc = g_app_uninstall(content_id, NULL);
    if (rc != 0) {
        snprintf(err, errcap, "uninstall: failed rc=0x%08x (%s)", (unsigned)rc, content_id);
        return 0;
    }
    onix_notify("Onix Hub: uninstall %s done", content_id);
    return 1;
}

/* باز کردن مرورگر کنسول روی آدرس GUI — مطابق sceSystemServiceLaunchWebBrowser
 * و رشته‌های اصلی «Opening the browser» / «The browser did not open» */
int onix_platform_open_browser(const char *url, char *err, size_t errcap)
{
    onix_notify("Onix Hub: Opening the browser");
    int rc = sceSystemServiceLaunchWebBrowser(url);
    if (rc != 0) {
        snprintf(err, errcap, "The browser did not open (0x%08x)", (unsigned)rc);
        return 0;
    }
    return 1;
}

/* روشن نگه داشتن صفحه هنگام نمایش UI نیتیو — مطابق importهای اصلی:
 * PowerTick + SignalUserInput + ResetAutoPowerDownTimer + TurnOffScreenSaver */
void onix_platform_ui_keepalive(void)
{
    sceSystemServicePowerTick();
    sceShellCoreUtilSignalUserInput();
    sceShellCoreUtilResetAutoPowerDownTimer();
    if (sceShellCoreUtilIsScreenSaverOn() == 1)
        sceShellCoreUtilTurnOffScreenSaver();
}

void onix_platform_shutdown(void)
{
    onix_notify("Onix Hub: GUI closed");
}

#else /* HOST_BUILD */

void onix_platform_init(void) {}
int  onix_platform_user_id(void) { return 0xFF; }

int onix_platform_install_pkg(const char *path, char *err, size_t errcap)
{
    /* اعتبارسنجی واقعی مسیر (قواعد ابزار مرجع) اجرا می‌شود؛ خودِ نصب فقط PS5. */
    char content_id[37];
    if (!onix_install_path_ok(path, content_id, err, errcap))
        return 0;
    snprintf(err, errcap, "package installation is only available on PS5");
    return 0;
}

int onix_platform_uninstall_title(const char *content_id, char *err, size_t errcap)
{
    (void)content_id;
    snprintf(err, errcap, "title uninstall is only available on PS5");
    return 0;
}

int onix_platform_open_browser(const char *url, char *err, size_t errcap)
{
    (void)url;
    snprintf(err, errcap, "launching the console browser is only available on PS5");
    return 0;
}

void onix_platform_ui_keepalive(void) {}
void onix_platform_shutdown(void) {}

#endif
