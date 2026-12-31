/*
 * api.c — روتر REST API (سازگار با GUI اصلی ONIX HUB v18)
 *
 * همه‌ی مسیرهایی که webui/index.html اصلی صدا می‌زند پوشش داده شده‌اند.
 * موتورهای واقعی (ZIP/RAR/exFAT/PKG/LZ4/ZSTD) در src/engine/ وصل‌اند (api_eng.c)؛
 * فقط /api/patch و نصب/حذف عنوان روی میزبان پاسخ صادقانه‌ی 501 می‌دهند —
 * نگاه کنید به بخش «مرزهای صادقانه» در README.
 */
#include "onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <errno.h>
#include <sys/socket.h>

const char *onix_data_dir(void);
int onix_api_engine(onix_req_t *req);
int onix_api_extra(onix_req_t *req);   /* api_extra.c — مسیرهای جامانده‌ی کشف‌شده در ممیزی دور دوم */

void onix_send_file(onix_req_t *req, const char *path);
const char *onix_pair_cookie_name(char *buf);

static int g_shutdown_req = 0;

static void settings_json(char *buf, size_t cap)
{
    /* audit دور۱۰: sdk/drm هم escape شوند — قبلاً کوتیشن داخلشان JSON را می‌شکست */
    char pe[80], le[300], se[128], de[128];
    onix_json_escape(g_settings.passcode, pe, sizeof(pe));
    onix_json_escape(g_settings.playgo_langs, le, sizeof(le));
    onix_json_escape(g_settings.sdk, se, sizeof(se));
    onix_json_escape(g_settings.drm, de, sizeof(de));
    snprintf(buf, cap,
        "{\"ok\":true,\"passcode\":\"%s\",\"chunks\":%d,\"playgo_langs\":\"%s\","
        "\"sdk\":\"%s\",\"drm\":\"%s\"}",
        pe, g_settings.chunks, le, se, de);
}

/* --- آپلود بدنه‌ی خام: POST /api/fs/upload?path=/full/dst --- */
static void handle_upload(onix_req_t *req)
{
    char path[2048] = "";
    onix_qparam(req->query, "path", path, sizeof(path));
    if (!path[0] || !onix_fs_path_writable(path)) {
        onix_send_error(req, 403, "Upload path is outside writable user storage");
        return;
    }
    if (req->body_len < 0) {
        onix_send_error(req, 413, "Upload body incomplete or too large");
        return;
    }
    /* audit ایمنی: نوشتن اتمیک — اول فایل موقت کنار مقصد، بعد rename.
     * قطع برق/پرشدن دیسک وسط آپلود هرگز فایل قبلی را خراب نمی‌کند. */
    char tmp[4200];
    {
        static volatile int up_counter = 0;
        int ctr = __sync_fetch_and_add(&up_counter, 1);
        if (snprintf(tmp, sizeof(tmp), "%s.onix-up-%ld-%d.tmp", path,
                     (long)getpid(), ctr) >= (int)sizeof(tmp)) {
            onix_send_error(req, 500, "Upload path too long");
            return;
        }
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        char err[256];
        snprintf(err, sizeof(err), "Write error: %s (errno %d)", strerror(errno), errno);
        onix_send_error(req, 500, err);
        return;
    }
    int bad = 0, be = 0;
    if (req->body && req->body_len &&
        fwrite(req->body, 1, req->body_len, f) != req->body_len) { bad = 1; be = errno; }
    if (!bad && fflush(f) != 0) { bad = 1; be = errno; }
    if (!bad && fsync(fileno(f)) != 0) { bad = 1; be = errno; }
    if (fclose(f) != 0 && !bad) { bad = 1; be = errno; }
    if (bad) {
        remove(tmp);
        char err[256];
        snprintf(err, sizeof(err), "Upload write failed: %s (errno %d)", strerror(be), be);
        onix_send_error(req, 500, err);
        return;
    }
    if (rename(tmp, path) != 0) {
        char err[256];
        snprintf(err, sizeof(err), "Upload publish failed: %s (errno %d)", strerror(errno), errno);
        remove(tmp);
        onix_send_error(req, 500, err);
        return;
    }
    onix_send_json(req, 200, "{\"ok\":true}");
}

static void api_pair(onix_req_t *req)
{
    char buf[1024];

    if (!strcmp(req->path, "/api/pair/status")) {
        char code_json[16];
        onix_pair_code_status(code_json, sizeof(code_json), req->is_local);
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"local\":%s,\"paired\":%s,\"need_pair\":%s,"
            "\"code\":%s,\"lang\":\"%s\"}",
            req->is_local ? "true" : "false",
            (req->paired || req->is_local) ? "true" : "false",
            (!req->is_local && !req->paired) ? "true" : "false",
            code_json, g_settings.lang);
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/pair/start")) {
        if (!req->is_local) { onix_send_json(req, 200, "{\"ok\":false,\"err\":\"local_only\"}"); return; }
        char code[8];
        if (onix_pair_code_start(code) < 0) {
            onix_send_json(req, 503, "{\"ok\":false,\"err\":\"notification_failed\"}");
            return;
        }
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"code\":\"%s\"}", code);
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/pair/show")) {
        /* Public trigger only: the pairing secret is delivered by local PS5 notification,
         * never in an HTTP response. Do not generate a new code from this endpoint. */
        long retry_after = 0;
        int shown = onix_pair_code_show(&retry_after);
        if (shown > 0) {
            onix_send_json(req, 200, "{\"ok\":true}");
        } else if (shown == -1) {
            snprintf(buf, sizeof(buf), "{\"ok\":false,\"err\":\"show_cd\",\"retryAfter\":%ld}", retry_after);
            onix_send_json(req, 200, buf);
        } else if (shown == -2) {
            onix_send_json(req, 503, "{\"ok\":false,\"err\":\"notification_failed\"}");
        } else {
            onix_send_json(req, 200, "{\"ok\":false,\"err\":\"no_active_code\"}");
        }
        return;
    }
    if (!strcmp(req->path, "/api/pair")) {
        if (strcmp(req->method, "POST")) { onix_send_error(req, 400, "POST required"); return; }
        char code[16] = "";
        onix_form_param(req->body, "code", code, sizeof(code));
        /* فقط رقم‌ها */
        char digits[8]; int d = 0;
        for (char *p = code; *p && d < 6; p++) if (*p >= '0' && *p <= '9') digits[d++] = *p;
        digits[d] = 0;
        if (d != 6) { onix_send_json(req, 200, "{\"ok\":false,\"err\":\"bad_code\"}"); return; }
        char token[65], err[32];
        if (onix_pair_check_code(digits, req->client_ip, token, sizeof(token), err, sizeof(err))) {
            /* کوکی هم تنظیم می‌شود (مثل کوکی onix_pair باینری اصلی) */
            char cname[32];
            onix_pair_cookie_name(cname);
            char resp[512];
            snprintf(resp, sizeof(resp),
                "{\"ok\":true,\"token\":\"%s\"}", token);
            char hdr[1024];
            snprintf(hdr, sizeof(hdr),
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: application/json; charset=utf-8\r\n"
                "Set-Cookie: %s=%s; Path=/; Max-Age=31536000; SameSite=Lax\r\n"
                "Content-Length: %zu\r\n"
                "Connection: close\r\n\r\n", cname, token, strlen(resp));
            if (send(req->fd, hdr, strlen(hdr), 0) >= 0)
                send(req->fd, resp, strlen(resp), 0);
            onix_log("pair success from %s", req->client_ip);
            return;
        }
        snprintf(buf, sizeof(buf), "{\"ok\":false,\"err\":\"%s\"}", err);
        onix_send_json(req, 200, buf);
        return;
    }
    onix_send_error(req, 404, "Not Found");
}

void onix_api_dispatch(onix_req_t *req)
{
    /* Each HTTP worker owns its response buffer; a static buffer races across requests. */
    char buf[65536];

    /* ---------- pairing ---------- */
    if (!strncmp(req->path, "/api/pair", 9)) { api_pair(req); return; }

    /* ---------- وضعیت موتور ---------- */
    if (!strcmp(req->path, "/api/status")) {
        static _Thread_local char sbuf[65536];
        onix_job_status_json(sbuf, sizeof(sbuf));
        onix_send_json(req, 200, sbuf);
        return;
    }

    /* ---------- سیستم دیباگ: گزارش خودتشخیصی + دم لاگ خطا ---------- */
    if (!strcmp(req->path, "/api/debug/report")) {
        int n = onix_debug_write_report(NULL);
        char esc[1200];
        onix_json_escape(onix_debug_report_path(), esc, sizeof(esc));
        snprintf(buf, sizeof(buf),
                 "{\"ok\":%s,\"path\":\"%s\",\"bytes\":%d,\"errors\":%ld}",
                 n >= 0 ? "true" : "false", esc, n, onix_debug_error_count_in_log());
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/debug/log")) {
        /* audit دور۷ (صداقت دم لاگ): برش ساکت ممنوع — اگر فایل از سقف بزرگ‌تر
         * بود ابتدای پاسخ نشان صریح می‌آید تا خواننده بداند بخشی از لاگ را
         * نمی‌بیند (قبلاً کاربر تصور می‌کرد کل لاگ را دیده است). */
        char *lt = (char *)malloc(262144 + 160);
        if (!lt) { onix_send_error(req, 500, "debug log: out of memory"); return; }
        struct stat lst;
        long presz = (stat(onix_debug_log_path(), &lst) == 0) ? (long)lst.st_size : -1;
        int n = onix_debug_read_tail(lt + 160, 262144);
        if (n < 0) n = 0;
        if (presz > 262143) {
            char marker[128];
            int ml = snprintf(marker, sizeof(marker),
                              "[... truncated: last %d of %ld bytes ...]\n", n, presz);
            if (ml > 120) ml = 120;
            memcpy(lt + 160 - ml, marker, (size_t)ml);
            onix_send_bytes(req, 200, "text/plain; charset=utf-8", lt + 160 - ml, (size_t)(ml + n));
        } else {
            onix_send_bytes(req, 200, "text/plain; charset=utf-8", lt + 160, (size_t)n);
        }
        free(lt);
        return;
    }

    /* ---------- سیستم/نسخه ---------- */
    if (!strcmp(req->path, "/api/system")) {
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"app\":\"%s\",\"version\":\"%s\",\"build\":\"%s\","
            "\"edition\":\"reconstructed\",\"port\":%d,\"paired_devices\":%d}",
            ONIX_TITLE, ONIX_VERSION, ONIX_BUILD_TAG, onix_httpd_port(), onix_pair_device_count());
        onix_send_json(req, 200, buf);
        return;
    }

    /* ---------- تنظیمات ---------- */
    if (!strcmp(req->path, "/api/settings")) {
        if (!strcmp(req->method, "POST") && req->body) {
            char v[160];
            if (onix_form_param(req->body, "passcode", v, sizeof(v))) {
                /* مطابق باینری اصلی (رشته‌ی رمزگشایی‌شده call@0x11c0f):
                 * «passcode must be exactly 32 characters» — رشته‌ی خالی یعنی غیرفعال.
                 * error_code 23 = ERR 23 PASSCODE (جدول GUI p0359) */
                if (v[0] && strlen(v) != 32) {
                    onix_send_errc(req, 400, 23, v, "passcode must be exactly 32 characters");
                    return;
                }
                snprintf(g_settings.passcode, sizeof(g_settings.passcode), "%.32s", v);
            }
            if (onix_form_param(req->body, "chunks", v, sizeof(v))) {
                /* کلید GUI: «PlayGo chunks must be between 1 and 255» — ERR 24 CHUNKS */
                long cv = strtol(v, NULL, 10);
                if (cv < 1 || cv > 255) {
                    onix_send_errc(req, 400, 24, v, "PlayGo chunks must be between 1 and 255");
                    return;
                }
                g_settings.chunks = (int)cv;
            }
            if (onix_form_param(req->body, "playgo_langs", v, sizeof(v)))
                snprintf(g_settings.playgo_langs, sizeof(g_settings.playgo_langs), "%.127s", v);
            if (onix_form_param(req->body, "sdk", v, sizeof(v)))
                snprintf(g_settings.sdk, sizeof(g_settings.sdk), "%.7s", v);
            if (onix_form_param(req->body, "drm", v, sizeof(v)))
                snprintf(g_settings.drm, sizeof(g_settings.drm), "%.15s", v);
            if (onix_settings_save() != 0) {
                onix_send_errc(req, 500, 90, "", "cannot save settings");
                return;
            }
        }
        settings_json(buf, sizeof(buf));
        onix_send_json(req, 200, buf);
        return;
    }

    /* ---------- زبان ---------- */
    if (!strcmp(req->path, "/api/lang")) {
        if (!strcmp(req->method, "POST") && req->body) {
            char v[16] = "";
            if (onix_form_param(req->body, "lang", v, sizeof(v)) && v[0]) {
                snprintf(g_settings.lang, sizeof(g_settings.lang), "%.7s", v);
                g_settings.lang_chosen = 1;
                /* audit دور۹: قبلاً خطای ذخیره نادیده گرفته می‌شد و ok:true
                 * دروغین برمی‌گشت (تغییر در ریستارت گم می‌شد) */
                if (onix_settings_save() != 0) {
                    onix_send_errc(req, 500, 90, "", "cannot save settings");
                    return;
                }
            }
            onix_send_json(req, 200, "{\"ok\":true}");
            return;
        }
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"lang\":\"%s\",\"sys\":\"%s\",\"chosen\":%s}",
            g_settings.lang, g_settings.lang,
            g_settings.lang_chosen ? "true" : "false");
        onix_send_json(req, 200, buf);
        return;
    }

    /* ---------- ریشه‌ها و mountها ---------- */
    if (!strcmp(req->path, "/api/roots")) {
        onix_fs_roots_json(buf, sizeof(buf));
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/fs/mounts")) {
        onix_fs_mounts_json(buf, sizeof(buf));
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/fs/diagnostics")) {
        if (strcmp(req->method, "GET")) {
            onix_send_error(req, 405, "GET required");
            return;
        }
        onix_fs_diagnostics_json(buf, sizeof(buf));
        onix_send_json(req, 200, buf);
        return;
    }

    /* ---------- فایل‌منیجر ---------- */
    if (!strcmp(req->path, "/api/fs/ls")) {
        char path[2048] = "/", fv[8] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        onix_qparam(req->query, "fast", fv, sizeof(fv));   /* fast=1: بدون stat هر رکورد (GUI) */
        onix_fs_ls_json(path, fv[0] == '1', buf, sizeof(buf));
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/mkdir")) {
        char path[2048] = "", name[512] = "", newpath[2100], err[128];
        onix_form_param(req->body, "path", path, sizeof(path));
        onix_form_param(req->body, "name", name, sizeof(name));
        if (onix_fs_mkdir(path, name, newpath, sizeof(newpath), err, sizeof(err))) {
            char pe[2200];
            onix_json_escape(newpath, pe, sizeof(pe));
            snprintf(buf, sizeof(buf), "{\"ok\":true,\"path\":\"%s\"}", pe);
            onix_send_json(req, 200, buf);
        } else {
            onix_send_error(req, 400, err);
        }
        return;
    }
    if (!strcmp(req->path, "/api/fs/op")) {
        char err[128];
        if (onix_fs_op(req->body, err, sizeof(err)))
            onix_send_json(req, 200, "{\"ok\":true}");
        else
            onix_send_error(req, 400, err);
        return;
    }
    if (!strcmp(req->path, "/api/fs/job")) {
        /* وضعیت زنده: عملیات فایل‌منیجر اولویت دارد، بعد batch، بعد job موتور */
        static _Thread_local char jb[65536];
        if (onix_fsjob_running()) {
            if (onix_fsjob_json(jb, sizeof(jb))) { onix_send_json(req, 200, jb); return; }
        }
        if (onix_batch_running()) {
            onix_batch_job_json(jb, sizeof(jb));
            onix_send_json(req, 200, jb);
            return;
        }
        if (onix_job_running()) {
            static _Thread_local char sj[65536];
            onix_job_status_json(sj, sizeof(sj));
            onix_send_json(req, 200, sj);
            return;
        }
        /* جدیدترین فعالیت تمام‌شده برنده است (batch بعد از unzip نباید
         * توسط fsjob قدیمی سایه شود و برعکس) */
        {
            long f_fin = onix_fsjob_last_ms();
            long b_fin = onix_batch_last_ms();
            if (f_fin > 0 && f_fin >= b_fin) {
                if (onix_fsjob_json(jb, sizeof(jb))) { onix_send_json(req, 200, jb); return; }
            }
            if (b_fin > 0) {
                onix_batch_job_json(jb, sizeof(jb));
                onix_send_json(req, 200, jb);
                return;
            }
            if (f_fin > 0) {
                if (onix_fsjob_json(jb, sizeof(jb))) { onix_send_json(req, 200, jb); return; }
            }
        }
        onix_send_json(req, 200,
            "{\"ok\":true,\"state\":\"idle\",\"done\":0,\"total\":0,\"op\":\"\",\"error\":\"\"}");
        return;
    }
    if (!strcmp(req->path, "/api/fs/cancel")) {
        onix_batch_cancel();
        onix_job_control("cancel", buf, sizeof(buf));
        onix_fsjob_cancel();
        onix_send_json(req, 200, "{\"ok\":true}");
        return;
    }
    if (!strcmp(req->path, "/api/fs/upload")) {
        handle_upload(req);
        return;
    }
    if (!strcmp(req->path, "/api/fmget")) {
        /* دانلود مستقیم فایل از کنسول: GET ?path= یا POST path= */
        char path[2048] = "", image[2048] = "";
        onix_qparam(req->query, "path", path, sizeof(path));
        if (!path[0]) onix_form_param(req->body, "path", path, sizeof(path));
        onix_qparam(req->query, "image", image, sizeof(image));
        if (!image[0]) onix_form_param(req->body, "image", image, sizeof(image));
        if (image[0]) {
            if (onix_api_engine(req)) return;
            onix_send_error(req, 400, "image parameter could not be handled");
            return;
        }
        if (!path[0] || !onix_fs_path_allowed(path)) {
            onix_send_error(req, 400, "invalid or out-of-scope file path");
            return;
        }
        onix_send_file(req, path);
        return;
    }

    /* ---------- دستگاه‌ها ---------- */
    if (!strcmp(req->path, "/api/devices")) {
        char devs[2048];
        onix_pair_devices_json(devs, sizeof(devs), req->token);
        snprintf(buf, sizeof(buf), "{\"ok\":true,%s}", devs);
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/devices/kick")) {
        char id[64] = "";
        onix_form_param(req->body, "id", id, sizeof(id));
        if (onix_pair_kick(id)) onix_send_json(req, 200, "{\"ok\":true}");
        else onix_send_error(req, 404, "no such device");
        return;
    }

    /* ---------- نصب PKG ---------- */
    if (!strcmp(req->path, "/api/install") || !strcmp(req->path, "/api/fs/install-pkg")) {
        /* قرارداد GUI در fs/install-pkg: paths با \n جدا (چند PKG یک‌جا) */
        char paths[16384] = "";
        onix_form_param(req->body, "paths", paths, sizeof(paths));
        if (paths[0]) {
            int ids[64], nids = 0;
            char *save = NULL, *ln = strtok_r(paths, "\n\r", &save);
            while (ln && nids < 64) {
                while (*ln == ' ' || *ln == '\t') ln++;
                char *e = ln + strlen(ln);
                while (e > ln && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
                if (*ln) {
                    int id = onix_install_enqueue(ln);
                    if (id >= 0) ids[nids++] = id;
                }
                ln = strtok_r(NULL, "\n\r", &save);
            }
            if (nids > 0) {
                size_t o = 0;
                o = onix_snfmt(buf, sizeof(buf), o, "{\"ok\":true,\"queued\":%d,\"ids\":[", nids);
                for (int i = 0; i < nids; i++)
                    o = onix_snfmt(buf, sizeof(buf), o, "%s%d", i ? "," : "", ids[i]);
                snprintf(buf + o, sizeof(buf) - o, "]}");
                onix_send_json(req, 200, buf);
            } else onix_send_error(req, 500, "install queue full");
            return;
        }
        char path[2048] = "";
        onix_form_param(req->body, "path", path, sizeof(path));
        if (!path[0]) { onix_send_error(req, 400, "invalid path"); return; }
        int id = onix_install_enqueue(path);
        if (id >= 0) {
            snprintf(buf, sizeof(buf), "{\"ok\":true,\"id\":%d}", id);
            onix_send_json(req, 200, buf);
        } else {
            onix_send_error(req, 500, "install queue full");
        }
        return;
    }
    if (!strcmp(req->path, "/api/fs/installs")) {
        static _Thread_local char ibuf[65536];
        onix_installs_json(ibuf, sizeof(ibuf));
        onix_send_json(req, 200, ibuf);
        return;
    }

    /* ---------- حذف عنوان نصب‌شده (مطابق sceAppInstUtilAppUnUninstall اصلی) ---------- */
    if (!strcmp(req->path, "/api/uninstall") || !strcmp(req->path, "/api/fs/uninstall")) {
        char cid[128] = "";
        onix_form_param(req->body, "content_id", cid, sizeof(cid));
        if (!cid[0]) onix_form_param(req->body, "id", cid, sizeof(cid));
        if (!cid[0]) { onix_send_error(req, 400, "content_id required"); return; }
        char err[256];
        if (onix_platform_uninstall_title(cid, err, sizeof(err)))
            onix_send_json(req, 200, "{\"ok\":true}");
        else
            onix_send_error(req, 501, err);
        return;
    }

    /* ---------- به‌روزرسانی + autoload (update.c) ---------- */
    if (onix_api_update(req)) return;

    /* ---------- کش آیکون (imgcache) ---------- */
    if (!strcmp(req->path, "/api/imgcache")) {
        uint64_t nf = 0, nb = 0;
        onix_imgcache_stats(&nf, &nb);
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"files\":%llu,\"bytes\":%llu}",
                 (unsigned long long)nf, (unsigned long long)nb);
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/imgcache/clear")) {
        uint64_t freed = onix_imgcache_clear();
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"freed\":%llu}", (unsigned long long)freed);
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/imgcache/drop")) {
        char p[2048] = "";
        onix_qparam(req->query, "path", p, sizeof(p));
        if (!p[0]) onix_form_param(req->body, "path", p, sizeof(p));
        int dropped = onix_imgcache_drop(p);
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"dropped\":%d}", dropped);
        onix_send_json(req, 200, buf);
        return;
    }

    /* ---------- کش resume (ژورنال کارهای نیمه‌تمام) ---------- */
    if (!strcmp(req->path, "/api/resumecache")) {
        uint64_t nb = 0; int nj = 0;
        onix_resume_cache_stats(&nb, &nj);
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"bytes\":%llu,\"jobs\":%d}",
                 (unsigned long long)nb, nj);
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/resumecache/clear")) {
        uint64_t freed = 0;
        int rc = onix_resume_cache_clear(&freed);
        if (rc < 0) { onix_send_error(req, 409, "a job is running"); return; }
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"freed\":%llu}", (unsigned long long)freed);
        onix_send_json(req, 200, buf);
        return;
    }
    if (!strcmp(req->path, "/api/resumeinfo")) {
        static _Thread_local char rb[131072];
        char source[2048] = "", kind[32] = "";
        onix_qparam(req->query, "source", source, sizeof(source));
        if (!source[0]) onix_qparam(req->query, "path", source, sizeof(source));
        if (!source[0]) onix_form_param(req->body, "source", source, sizeof(source));
        onix_qparam(req->query, "kind", kind, sizeof(kind));
        if (!kind[0]) onix_form_param(req->body, "kind", kind, sizeof(kind));
        onix_resume_info_json(source, kind, rb, sizeof(rb));
        onix_send_json(req, 200, rb);
        return;
    }
    if (!strcmp(req->path, "/api/resumelatest")) {
        static _Thread_local char rb[131072];
        char kind[32] = "";
        onix_qparam(req->query, "kind", kind, sizeof(kind));
        if (!kind[0]) onix_form_param(req->body, "kind", kind, sizeof(kind));
        onix_resume_latest_json(kind, rb, sizeof(rb));
        onix_send_json(req, 200, rb);
        return;
    }
    if (!strcmp(req->path, "/api/resumedrop")) {
        char source[2048] = "", kind[32] = "";
        onix_qparam(req->query, "source", source, sizeof(source));
        if (!source[0]) onix_form_param(req->body, "source", source, sizeof(source));
        if (!source[0]) onix_qparam(req->query, "path", source, sizeof(source));
        onix_qparam(req->query, "kind", kind, sizeof(kind));
        if (!kind[0]) onix_form_param(req->body, "kind", kind, sizeof(kind));
        int dropped = onix_resume_drop(source, kind);
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"dropped\":%d}", dropped);
        onix_send_json(req, 200, buf);
        return;
    }

    /* ---------- کنترل job (لغو/مکث واقعی روی پیشرفت موتورها) ---------- */
    if (!strcmp(req->path, "/api/cancel") || !strcmp(req->path, "/api/hold") ||
        !strcmp(req->path, "/api/unhold") || !strcmp(req->path, "/api/logclear")) {
        char err[256] = "";
        const char *what = !strcmp(req->path, "/api/hold") ? "hold"
                         : !strcmp(req->path, "/api/unhold") ? "unhold"
                         : !strcmp(req->path, "/api/logclear") ? "logclear" : "cancel";
        if (onix_job_control(what, err, sizeof(err)) == 0)
            onix_send_json(req, 200, "{\"ok\":true}");
        else
            onix_send_error(req, 409, err);
        return;
    }
    /* ---------- کنترل‌های عمومی ---------- */
    if (!strcmp(req->path, "/api/shutdown") || !strcmp(req->path, "/api/control/quit")) {
        onix_send_json(req, 200, "{\"ok\":true}");
        g_shutdown_req = 1;
        onix_platform_shutdown();
        onix_log("shutdown requested via API — exiting");
        exit(0);
    }
    if (!strcmp(req->path, "/api/patchcancel")) {
        onix_patch_request_cancel();
        onix_send_json(req, 200, "{\"ok\":true}");
        return;
    }
    /* File-transfer cancellation endpoints are intentionally outside this change. */
    if (!strcmp(req->path, "/api/fmgetcancel")) {
        onix_dl_request_cancel();
        onix_fmget_request_cancel();
        onix_send_json(req, 200, "{\"ok\":true}");
        return;
    }
    if (!strcmp(req->path, "/api/fs/cancel")) {
        onix_send_json(req, 200, "{\"ok\":true}");
        return;
    }

    /* ---------- موتورهای واقعی (api_eng.c) ---------- */
    if (onix_api_engine(req)) return;
    if (onix_api_extra(req)) return;

    onix_send_error(req, 404, "Not Found");
}
