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
 * در این بازسازی، نصب/حذف با همان الگوی رسمی (بارگذاری SPRX + dlsym، مثل نمونه‌ی
 * install_app در ps5-payload-sdk) و سرویس‌های سیستمی با لینک مستقیم (مثل خود اصلی)
 * انجام می‌شود.
 */
#include "onix.h"
#include <stdio.h>
#include <string.h>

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

typedef int (*install_by_pkg_t)(const onix_pkg_meta_t *, const onix_pkg_info_t *, void *);
typedef int (*app_uninstall_t)(const char *content_id, void *reserved);

static int g_appinst_handle = -1;
static install_by_pkg_t g_install_by_pkg = NULL;
static app_uninstall_t  g_app_uninstall = NULL;
static int g_user_id = 0xFF;   /* تا پیش از GetInitialUser */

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
    }
    onix_log("platform: splash hidden, userId=0x%x", (unsigned)g_user_id);

    g_appinst_handle = sceKernelLoadStartModule(
        "/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
    if (g_appinst_handle >= 0) {
        void *addr = NULL;
        if (sceKernelDlsym(g_appinst_handle, "sceAppInstUtilInstallByPackage", &addr) == 0 && addr)
            g_install_by_pkg = (install_by_pkg_t)addr;
        addr = NULL;
        if (sceKernelDlsym(g_appinst_handle, "sceAppInstUtilAppUnInstall", &addr) == 0 && addr)
            g_app_uninstall = (app_uninstall_t)addr;
    }
    onix_log("AppInstUtil %s (install %s / uninstall %s)",
             g_appinst_handle >= 0 ? "loaded" : "not available",
             g_install_by_pkg ? "ok" : "no", g_app_uninstall ? "ok" : "no");
}

int onix_platform_user_id(void) { return g_user_id; }

int onix_platform_install_pkg(const char *path, char *err, size_t errcap)
{
    if (!g_install_by_pkg) {
        snprintf(err, errcap, "package installation is only available on PS5 (AppInstUtil not loaded)");
        return 0;
    }
    char uri[2100];
    snprintf(uri, sizeof(uri), "file://%s", path);
    static onix_pkg_meta_t meta;
    static onix_pkg_info_t info;
    memset(&meta, 0, sizeof(meta));
    memset(&info, 0, sizeof(info));
    meta.uri = uri;
    int rc = g_install_by_pkg(&meta, &info, NULL);
    if (rc != 0) {
        snprintf(err, errcap, "install: sceAppInstUtilInstallByPackage failed (0x%08x)", (unsigned)rc);
        return 0;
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
    (void)path;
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
