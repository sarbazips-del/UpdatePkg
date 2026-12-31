/*
 * home_tile.c — install/update a lightweight PS5 Home Screen web shortcut.
 * The shortcut opens the active Onix Hub HTTP server; it does not load the ELF.
 */
#include "onix.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/stat.h>

#ifdef PS5_PAYLOAD
__asm__(".section .rodata\n"
        ".global onix_home_icon\n"
        ".global onix_home_icon_end\n"
        ".align 16\n"
        "onix_home_icon:\n"
        ".incbin \"assets/app_icon_512.png\"\n"
        "onix_home_icon_end:\n"
        ".previous\n");
extern const unsigned char onix_home_icon[];
extern const unsigned char onix_home_icon_end[];
extern int sceAppInstUtilInitialize(void);
extern int sceAppInstUtilAppInstallAll(void *reserved);

static int file_matches(const char *path, const void *data, size_t size)
{
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < 0 || (size_t)st.st_size != size) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char buf[4096];
    const unsigned char *expected = (const unsigned char *)data;
    size_t off = 0;
    while (off < size) {
        size_t n = size - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        if (fread(buf, 1, n, f) != n || memcmp(buf, expected + off, n) != 0) {
            fclose(f); return 0;
        }
        off += n;
    }
    fclose(f);
    return 1;
}

static int write_atomic(const char *path, const void *data, size_t size)
{
    char tmp[1024];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) return -1;
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = fwrite(data, 1, size, f) == size;
    if (ok && fflush(f) != 0) ok = 0;
    if (ok && fsync(fileno(f)) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

int onix_platform_install_home_tile(int port)
{
    const char *title_id = "ONIXH0001";
    char app_dir[256], sys_dir[320], param_path[384], icon_path[384], marker[384];
    char param[512];
    snprintf(app_dir, sizeof(app_dir), "/user/app/%s", title_id);
    snprintf(sys_dir, sizeof(sys_dir), "%s/sce_sys", app_dir);
    snprintf(param_path, sizeof(param_path), "%s/param.json", sys_dir);
    snprintf(icon_path, sizeof(icon_path), "%s/icon0.png", sys_dir);
    snprintf(marker, sizeof(marker), "%s/.onix-installed", sys_dir);

    int plen = snprintf(param, sizeof(param),
        "{\n  \"titleId\": \"%s\",\n  \"deeplinkUri\": \"http://127.0.0.1:%d/\",\n"
        "  \"localizedParameters\": {\n    \"defaultLanguage\": \"en-US\",\n"
        "    \"en-US\": { \"titleName\": \"Onix Hub\" }\n  }\n}\n",
        title_id, port);
    if (plen <= 0 || (size_t)plen >= sizeof(param)) return -1;

    if (onix_mkdirs(sys_dir) != 0) {
        onix_log("Home tile: cannot create %s", sys_dir);
        onix_debug_error("hometile", "Home tile: cannot create %s", sys_dir);
        return -1;
    }
    const size_t icon_size = (size_t)(onix_home_icon_end - onix_home_icon);
    int changed = !file_matches(param_path, param, (size_t)plen) ||
                  !file_matches(icon_path, onix_home_icon, icon_size);
    if (changed) {
        unlink(marker); /* retry Shell registration if a previous update failed */
        if (write_atomic(param_path, param, (size_t)plen) != 0 ||
            write_atomic(icon_path, onix_home_icon, icon_size) != 0) {
            onix_log("Home tile: failed to write app metadata or icon");
            onix_debug_error("hometile", "Home tile: failed to write app metadata or icon");
            return -1;
        }
    } else if (file_matches(marker, "ok", 2)) {
        onix_log("Home tile: already installed for port %d", port);
        return 0;
    }

    int rc = sceAppInstUtilInitialize();
    if (rc != 0) {
        onix_log("Home tile: AppInstUtil initialize failed (0x%08x)", (unsigned)rc);
        onix_debug_error("hometile", "Home tile: AppInstUtil initialize failed (0x%08x)", (unsigned)rc);
        return -1;
    }
    /* Same Shell refresh fallback used by PS5 Payload Manager's installer.
     * It registers title directories under /user/app; it does not install a PKG. */
    rc = sceAppInstUtilAppInstallAll(NULL);
    if (rc != 0) {
        onix_log("Home tile: AppInstallAll failed (0x%08x)", (unsigned)rc);
        onix_debug_error("hometile", "Home tile: AppInstallAll failed (0x%08x)", (unsigned)rc);
        return -1;
    }
    if (write_atomic(marker, "ok", 2) != 0) {
        onix_log("Home tile: registered, but could not write install marker");
        onix_debug_write("WARN", "hometile", "Home tile: registered, but could not write install marker");
    }
    onix_log("Home tile ready: http://127.0.0.1:%d/", port);
    onix_notify("Onix Hub: Home Screen shortcut ready");
    return 0;
}
#else
int onix_platform_install_home_tile(int port) { (void)port; return 0; }
#endif
