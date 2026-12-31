/*
 * job.c — وضعیت زنده‌ی عملیات موتور (build/unpack/convert/dlc)
 *
 * عملیات موتور همگام (در نخ درخواست HTTP) اجرا می‌شوند — قرارداد پاسخ
 * POSTها مثل قبل است — اما پیشرفت واقعی، مرحله، لاگ، نتیجه و زمان از
 * طریق کالبک پیشرفت موتورها در وضعیت سراسری job ثبت می‌شود و
 * /api/status (نخ‌های موازی) آن را می‌خواند. /api/cancel و hold/unhold
 * با پرچم‌های اشتراکی روی همین کالبک اثر واقعی دارند:
 *   - cancel: کالبک 0 برمی‌گرداند و موتور با خطای "cancelled" متوقف می‌شود
 *   - hold:   کالبک تا unhold روی condition-variable می‌خوابد (مکث واقعی)؛
 *             اگر منبع در مدت مکث تغییر کرده باشد، ادامه با خطای
 *             src_changed متوقف می‌شود (قرارداد GUI: «3 -> 1»)
 *
 * ژورنال resume: هنگام شروع job یک فایل JSON در <datadir>/cache نوشته
 * می‌شود (بدنه‌ی خام فرم + نام + زمان) و در موفقیت حذف می‌گردد؛ در
 * خطا/لغو باقی می‌ماند تا GUI کار نیمه‌تمام را پیشنهاد دهد.
 */
#include "onix.h"
#include "engine/engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <pthread.h>
#include <sys/stat.h>
#include <errno.h>

/* ---------------- کمکی‌های مسیر/درخت ---------------- */

static uint64_t tree_bytes_walk(const char *path, int depth)
{
    struct stat st;
    if (depth > 32 || stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (uint64_t)st.st_size;
    uint64_t total = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[2048];
        snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
        total += tree_bytes_walk(sub, depth + 1);
    }
    closedir(d);
    return total;
}

static int remove_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                char sub[2048];
                snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
                remove_tree(sub);
            }
            closedir(d);
        }
        return rmdir(path);
    }
    return unlink(path);
}

/* اثرانگشت منبع برای تشخیص تغییر در مدت hold: (بایت کل، بیشینه‌ی mtime، تعداد فایل) */
typedef struct { uint64_t bytes, mtime_max, files; } fp_t;

static void fp_walk(const char *path, fp_t *fp, int depth)
{
    struct stat st;
    if (depth > 32 || stat(path, &st) != 0) return;
    if (st.st_mtime > 0 && (uint64_t)st.st_mtime > fp->mtime_max)
        fp->mtime_max = (uint64_t)st.st_mtime;
    if (!S_ISDIR(st.st_mode)) { fp->bytes += (uint64_t)st.st_size; fp->files++; return; }
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[2048];
        snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
        fp_walk(sub, fp, depth + 1);
    }
    closedir(d);
}

static fp_t fingerprint(const char *path)
{
    fp_t fp = { 0, 0, 0 };
    if (path && path[0]) fp_walk(path, &fp, 0);
    return fp;
}

static int fp_equal(const fp_t *a, const fp_t *b)
{
    return a->bytes == b->bytes && a->mtime_max == b->mtime_max && a->files == b->files;
}

/* ---------------- وضعیت job ---------------- */

#define JOB_LOG_MAX 64
#define JOB_LOG_LEN 256

typedef struct {
    pthread_mutex_t mx;
    pthread_cond_t cv;
    int running;
    char state[16];            /* idle|running|done|error */
    char kind[16];             /* build|pack|unpack|convert|dlc */
    char reskind[16];          /* کلید ژورنال resume: build|unpack|lz4|xconv */
    int percent;
    char stage[160];
    char result[1200];
    char pkg[2100];
    char src[2100], dst[2100];
    long started_ms, finished_ms;
    long t0_sec;
    int error_code;
    char error_arg[600];
    int held, cancel_req, held_waiting, src_changed_abort;
    int fp_valid;
    fp_t hold_fp;
    char hold_src[2100];
    int is_convert;            /* برای lastconv */
    int journal_written;
    char j_name[512];
    char log_lines[JOB_LOG_MAX][JOB_LOG_LEN];
    int nlog;
    long log_ts;
    /* آخرین تبدیل (برای cvResume در GUI پس از بارگذاری دوباره‌ی صفحه) */
    int lc_seq, lc_ok;
    long lc_ms;
    char lc_src[2100], lc_dst[2100], lc_result[1200];
} job_t;

static job_t J;
/* راه‌اندازی تنبل امن (TSan: پرچم int ساده race داشت و mutex زنده
 * دوباره-init می‌شد = UB) — pthread_once دقیقاً یک بار اجرا می‌شود. */
static void job_init_once(void)
{
    pthread_mutex_init(&J.mx, NULL);
    pthread_cond_init(&J.cv, NULL);
    snprintf(J.state, sizeof(J.state), "idle");
}
static pthread_once_t job_once = PTHREAD_ONCE_INIT;
#define JOB_INIT() pthread_once(&job_once, job_init_once)

/* ---------------- ژورنال resume ---------------- */

static void cache_dir(char *out, size_t cap)
{
    onix_data_path(out, cap, "cache");
    onix_mkdirs(out);
}

static void sha256_hex(const void *data, size_t len, char *out, size_t cap)
{
    static const char hx[] = "0123456789abcdef";
    uint8_t d[32];
    sha256_hash(data, len, d);
    size_t o = 0;
    for (int i = 0; i < 32 && o + 2 < cap; i++) {
        out[o++] = hx[d[i] >> 4];
        out[o++] = hx[d[i] & 15];
    }
    out[o] = 0;
}

static void journal_path(const char *reskind, const char *source, char *out, size_t cap)
{
    char cd[2100], key[512], hex[65];
    cache_dir(cd, sizeof(cd));
    snprintf(key, sizeof(key), "%s\n%s", reskind, source);
    sha256_hex(key, strlen(key), hex, sizeof(hex));
    snprintf(out, cap, "%s/journal-%s-%s.json", cd, reskind, hex);
}

static void journal_write(const char *reskind, const char *source, const char *dst,
                          const char *body_raw, const char *name)
{
    char path[2200];
    journal_path(reskind, source, path, sizeof(path));
    char se[9000], so[4300], sn[1100], ss[4300];
    onix_json_escape(body_raw ? body_raw : "", se, sizeof(se));
    onix_json_escape(dst ? dst : "", so, sizeof(so));
    onix_json_escape(name ? name : "", sn, sizeof(sn));
    onix_json_escape(source ? source : "", ss, sizeof(ss));
    FILE *f = fopen(path, "wb");
    if (!f) {
        onix_debug_write("WARN", "journal", "cannot write resume journal %s (errno %d)", path, errno);
        return;
    }
    fprintf(f,
        "{\"kind\":\"%s\",\"source\":\"%s\",\"out\":\"%s\",\"name\":\"%s\",\"t\":%ld,\"body\":\"%s\"}",
        reskind, ss, so, sn, (long)time(NULL), se);
    fclose(f);
}

static void journal_delete(const char *reskind, const char *source)
{
    char path[2200];
    journal_path(reskind, source, path, sizeof(path));
    /* audit دور۹: ژورنالِ جاافتاده یعنی پیشنهاد resume اشتباه — حذف ناموفق ثبت شود */
    if (unlink(path) != 0 && errno != ENOENT)
        onix_debug_write("WARN", "journal", "cannot delete resume journal %s (errno %d)", path, errno);
}

/* خواندن کل فایل (سقف 1MiB) — NULL در خطا */
static char *read_whole_capped(const char *path, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *b = (char *)malloc(cap + 1);
    if (!b) { fclose(f); return NULL; }
    size_t n = fread(b, 1, cap, f);
    fclose(f);
    b[n] = 0;
    return b;
}

/* ---------------- job: begin/progress/finish/control ---------------- */

int onix_job_running(void)
{
    JOB_INIT();
    pthread_mutex_lock(&J.mx);
    int r = J.running;
    pthread_mutex_unlock(&J.mx);
    return r;
}

int onix_job_begin(const char *kind, const char *reskind, const char *src, const char *dst,
                   const char *body_raw, const char *name)
{
    JOB_INIT();
    pthread_mutex_lock(&J.mx);
    if (J.running) { pthread_mutex_unlock(&J.mx); return -1; }
    J.running = 1;
    snprintf(J.state, sizeof(J.state), "running");
    snprintf(J.kind, sizeof(J.kind), "%s", kind ? kind : "build");
    snprintf(J.reskind, sizeof(J.reskind), "%s", reskind ? reskind : "");
    J.percent = 0;
    J.stage[0] = 0;
    J.result[0] = 0;
    J.pkg[0] = 0;
    snprintf(J.src, sizeof(J.src), "%s", src ? src : "");
    snprintf(J.dst, sizeof(J.dst), "%s", dst ? dst : "");
    J.started_ms = onix_now_ms();
    J.finished_ms = 0;
    J.t0_sec = (long)time(NULL);
    J.error_code = 0;
    J.error_arg[0] = 0;
    J.held = J.cancel_req = J.held_waiting = J.src_changed_abort = 0;
    J.fp_valid = 0;
    J.is_convert = 0;   /* توسط فراخوان با onix_job_mark_convert تنظیم می‌شود */
    J.nlog = 0;
    J.log_ts = J.started_ms;
    snprintf(J.j_name, sizeof(J.j_name), "%s", name ? name : "");
    J.journal_written = 0;
    pthread_mutex_unlock(&J.mx);

    if (reskind && reskind[0] && src) {
        journal_write(reskind, src, dst, body_raw, name);
        pthread_mutex_lock(&J.mx);
        if (J.running && !strcmp(J.reskind, reskind) && !strcmp(J.src, src))
            J.journal_written = 1;
        pthread_mutex_unlock(&J.mx);
    }
    return 0;
}

void onix_job_mark_convert(void)
{
    JOB_INIT();
    pthread_mutex_lock(&J.mx);
    J.is_convert = 1;
    pthread_mutex_unlock(&J.mx);
}

static void job_log_add_locked(const char *line)
{
    if (!line || !line[0]) return;
    if (J.nlog > 0 && !strcmp(J.log_lines[J.nlog - 1], line)) return;
    if (J.nlog >= JOB_LOG_MAX) {
        memmove(&J.log_lines[0], &J.log_lines[1], sizeof(J.log_lines[0]) * (JOB_LOG_MAX - 1));
        J.nlog = JOB_LOG_MAX - 1;
    }
    snprintf(J.log_lines[J.nlog], JOB_LOG_LEN, "%s", line);
    J.nlog++;
    J.log_ts = onix_now_ms();
}

int onix_job_progress(uint64_t done, uint64_t total, const char *stage)
{
    JOB_INIT();
    pthread_mutex_lock(&J.mx);

    if (J.cancel_req) { pthread_mutex_unlock(&J.mx); return 0; }

    if (J.held) {
        /* مکث واقعی در نقطه‌ی امن کالبک */
        J.held_waiting = 1;
        while (J.held && !J.cancel_req) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 50 * 1000 * 1000;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_nsec -= 1000000000L; ts.tv_sec++; }
            pthread_cond_timedwait(&J.cv, &J.mx, &ts);
        }
        J.held_waiting = 0;
        if (J.cancel_req) { pthread_mutex_unlock(&J.mx); return 0; }
        if (J.fp_valid) {
            /* اثرانگشت فعلی بیرون از قفل محاسبه می‌شود */
            char src_copy[2100];
            fp_t before = J.hold_fp;
            snprintf(src_copy, sizeof(src_copy), "%s", J.hold_src);
            pthread_mutex_unlock(&J.mx);
            fp_t now = fingerprint(src_copy);
            pthread_mutex_lock(&J.mx);
            if (J.running && !fp_equal(&before, &now)) {
                J.src_changed_abort = 1;
                pthread_mutex_unlock(&J.mx);
                return 0;
            }
            if (J.cancel_req) { pthread_mutex_unlock(&J.mx); return 0; }
        }
    }

    if (total > 0) {
        long p = (long)(done * 100 / total);
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        /* مقیاس مصنوعی 0..100 (PKG): مستقیم؛ مقیاس بایتی: unitون‌به‌unitون افزایشی */
        if (total <= 100 || (int)p >= J.percent) J.percent = (int)p;
    }
    if (stage && J.running) {
        if (strcmp(J.stage, stage)) {
            snprintf(J.stage, sizeof(J.stage), "%s", stage);
            job_log_add_locked(stage);
        }
    }
    pthread_mutex_unlock(&J.mx);
    return 1;
}

void onix_job_finish(int ok, const char *result, const char *pkg, int error_code)
{
    JOB_INIT();
    char reskind[16] = "", src_copy[2100] = "";
    pthread_mutex_lock(&J.mx);
    int was_cancel = J.cancel_req;
    int src_changed = J.src_changed_abort;
    J.running = 0;
    J.held = 0;
    J.held_waiting = 0;
    J.cancel_req = 0;
    snprintf(J.state, sizeof(J.state), "%s", ok ? "done" : "error");
    J.finished_ms = onix_now_ms();
    if (ok) J.percent = 100;
    snprintf(J.result, sizeof(J.result), "%s", result ? result : "");
    if (pkg) snprintf(J.pkg, sizeof(J.pkg), "%s", pkg);
    if (!ok) {
        /* لغو توسط کاربر یا تغییر منبع در hold → کلاس 60 (CANCELLED) در GUI */
        J.error_code = (was_cancel || src_changed) ? 60
                       : error_code ? error_code : 90;
        if (was_cancel || src_changed) J.src_changed_abort = src_changed;
        else J.src_changed_abort = 0;
    } else {
        J.error_code = 0;
        J.src_changed_abort = 0;
    }
    if (J.is_convert) {
        J.lc_seq++;
        J.lc_ok = ok;
        J.lc_ms = J.finished_ms - J.started_ms;
        snprintf(J.lc_src, sizeof(J.lc_src), "%s", J.src);
        snprintf(J.lc_dst, sizeof(J.lc_dst), "%s", J.dst);
        snprintf(J.lc_result, sizeof(J.lc_result), "%s", result ? result : "");
    }
    snprintf(reskind, sizeof(reskind), "%s", J.reskind);
    snprintf(src_copy, sizeof(src_copy), "%s", J.src);
    int had_journal = J.journal_written;
    pthread_cond_broadcast(&J.cv);
    pthread_mutex_unlock(&J.mx);

    /* audit دور۶ (دقت پوشش): شکست jobهای async (build/extract/convert)
     * قبلاً فقط در وضعیت حافظه‌ای job بود — روی دیسک هم ثبت شود. */
    if (!ok)
        onix_debug_error("job", "job failed (src=%s): %s", src_copy, result ? result : "failed");

    if (ok && had_journal && reskind[0])
        journal_delete(reskind, src_copy);
}

int onix_job_control(const char *what, char *err, size_t errcap)
{
    JOB_INIT();
    if (!strcmp(what, "cancel")) {
        pthread_mutex_lock(&J.mx);
        if (J.running) J.cancel_req = 1;
        pthread_cond_broadcast(&J.cv);
        pthread_mutex_unlock(&J.mx);
        return 0;
    }
    if (!strcmp(what, "logclear")) {
        pthread_mutex_lock(&J.mx);
        J.nlog = 0;
        J.log_ts = onix_now_ms();
        pthread_mutex_unlock(&J.mx);
        return 0;
    }
    if (!strcmp(what, "hold")) {
        char src_copy[2100];
        pthread_mutex_lock(&J.mx);
        if (!J.running) {
            pthread_mutex_unlock(&J.mx);
            snprintf(err, errcap, "no running job");
            return -1;
        }
        snprintf(src_copy, sizeof(src_copy), "%s", J.src);
        pthread_mutex_unlock(&J.mx);
        fp_t fp = fingerprint(src_copy);
        pthread_mutex_lock(&J.mx);
        if (!J.running) {
            pthread_mutex_unlock(&J.mx);
            snprintf(err, errcap, "no running job");
            return -1;
        }
        J.hold_fp = fp;
        J.fp_valid = 1;
        snprintf(J.hold_src, sizeof(J.hold_src), "%s", src_copy);
        J.held = 1;
        pthread_mutex_unlock(&J.mx);
        return 0;
    }
    if (!strcmp(what, "unhold")) {
        pthread_mutex_lock(&J.mx);
        if (!J.running) {
            pthread_mutex_unlock(&J.mx);
            snprintf(err, errcap, "no running job");
            return -1;
        }
        J.held = 0;
        pthread_cond_broadcast(&J.cv);
        pthread_mutex_unlock(&J.mx);
        return 0;
    }
    snprintf(err, errcap, "unknown control");
    return -1;
}

int onix_job_status_json(char *out, size_t cap)
{
    JOB_INIT();
    char stage_e[400], result_e[2600], pkg_e[4300], kind_e[64];
    char lc_rs[2600], lc_src[4300], lc_dst[4300];
    char logs[20000];
    char inst_state[32] = "", inst_detail[600] = "";
    int has_inst = onix_install_latest(inst_state, sizeof(inst_state), inst_detail, sizeof(inst_detail));
    const char *inst_map = "";
    if (has_inst) {
        if (!strcmp(inst_state, "queued") || !strcmp(inst_state, "running")) inst_map = "running";
        else if (!strcmp(inst_state, "done")) inst_map = "done";
        else if (!strcmp(inst_state, "error")) inst_map = "error";
    }
    char inst_e[1300];
    onix_json_escape(inst_detail, inst_e, sizeof(inst_e));

    pthread_mutex_lock(&J.mx);
    long now = onix_now_ms();
    long elapsed = J.running ? (now - J.started_ms)
                             : (J.finished_ms ? J.finished_ms - J.started_ms : 0);
    onix_json_escape(J.stage, stage_e, sizeof(stage_e));
    onix_json_escape(J.result, result_e, sizeof(result_e));
    onix_json_escape(J.pkg, pkg_e, sizeof(pkg_e));
    onix_json_escape(J.kind, kind_e, sizeof(kind_e));
    onix_json_escape(J.lc_result, lc_rs, sizeof(lc_rs));
    onix_json_escape(J.lc_src, lc_src, sizeof(lc_src));
    onix_json_escape(J.lc_dst, lc_dst, sizeof(lc_dst));
    size_t o = 0;
    logs[0] = 0;
    o += (size_t)snprintf(logs + o, sizeof(logs) - o, "[");
    for (int i = 0; i < J.nlog; i++) {
        char le[JOB_LOG_LEN * 2 + 16];
        onix_json_escape(J.log_lines[i], le, sizeof(le));
        o += (size_t)snprintf(logs + o, sizeof(logs) - o, "%s\"%s\"", i ? "," : "", le);
        if (o >= sizeof(logs) - 32) break;
    }
    o += (size_t)snprintf(logs + o, sizeof(logs) - o, "]");
    char lc[16000] = "null";
    if (J.lc_seq)
        snprintf(lc, sizeof(lc),
            "{\"seq\":%d,\"src\":\"%s\",\"dst\":\"%s\",\"ok\":%s,\"ms\":%ld,\"result\":\"%s\"}",
            J.lc_seq, lc_src, lc_dst, J.lc_ok ? "true" : "false", J.lc_ms, lc_rs);
    int n = snprintf(out, cap,
        "{\"ok\":true,\"state\":\"%s\",\"percent\":%d,\"stage\":\"%s\","
        "\"kind\":\"%s\",\"result\":\"%s\",\"pkg\":\"%s\",\"elapsed_ms\":%ld,"
        "\"log\":%s,\"log_ts\":%ld,"
        "\"held\":%s,\"held_idle\":%s,\"held_safe\":%s,\"src_changed\":%s,"
        "\"error_code\":%d,\"error_arg\":\"\","
        "\"install\":\"%s\",\"install_result\":\"%s\","
        "\"lastconv\":%s}",
        J.state, J.percent, stage_e, kind_e, result_e, pkg_e, elapsed,
        logs, J.log_ts,
        J.held ? "true" : "false",
        (J.held && J.held_waiting) ? "true" : "false",
        J.held_waiting ? "true" : "false",
        (!J.running && J.state[0] == 'e' && J.src_changed_abort) ? "true" : "false",
        J.error_code,
        inst_map, inst_e, lc);
    pthread_mutex_unlock(&J.mx);
    return n > 0 ? 1 : 0;
}

/* ---------------- resume: info/latest/drop/cache ---------------- */

static int job_is_running_for(const char *reskind, const char *source)
{
    pthread_mutex_lock(&J.mx);
    int r = J.running && (!reskind || !strcmp(J.reskind, reskind)) &&
            (!source || !strcmp(J.src, source)) ? 1 : 0;
    pthread_mutex_unlock(&J.mx);
    return r;
}

static void resume_reply(char *out, size_t cap, const char *raw, const char *kind,
                         int journal_exists)
{
    char k_e[64], src_e[4300], out_e[4300], raw_e[90000];
    char jkind[32] = "", jsrc[2100] = "", jout[2100] = "";
    long cachebytes = 0;
    int running = 0;
    if (journal_exists && raw) {
        onix_json_get_str(raw, "kind", jkind, sizeof(jkind));
        onix_json_get_str(raw, "source", jsrc, sizeof(jsrc));
        onix_json_get_str(raw, "out", jout, sizeof(jout));
        cachebytes = (long)tree_bytes_walk(jout, 0);
        running = job_is_running_for(jkind[0] ? jkind : kind, jsrc);
    }
    onix_json_escape(kind ? kind : "", k_e, sizeof(k_e));
    onix_json_escape(jsrc, src_e, sizeof(src_e));
    onix_json_escape(jout, out_e, sizeof(out_e));
    onix_json_escape(raw ? raw : "", raw_e, sizeof(raw_e));
    snprintf(out, cap,
        "{\"ok\":true,\"exists\":%s,\"has\":%s,\"running\":%s,"
        "\"kind\":\"%s\",\"source\":\"%s\",\"out\":\"%s\","
        "\"cachebytes\":%ld,\"job\":%s,\"jobraw\":\"%s\"}",
        journal_exists ? "true" : "false",
        journal_exists ? "true" : "false",
        running ? "true" : "false",
        k_e, src_e, out_e, cachebytes,
        journal_exists ? "{}" : "null", raw_e);
}

int onix_resume_info_json(const char *source, const char *kind, char *out, size_t cap)
{
    JOB_INIT();
    char path[2200];
    if (!source || !source[0] || !kind || !kind[0]) {
        snprintf(out, cap, "{\"ok\":true,\"exists\":false,\"has\":false,\"running\":false,"
                           "\"kind\":\"\",\"source\":\"\",\"out\":\"\",\"cachebytes\":0,"
                           "\"job\":null,\"jobraw\":\"\"}");
        return 1;
    }
    journal_path(kind, source, path, sizeof(path));
    char *raw = read_whole_capped(path, 65536);
    if (!raw) {
        resume_reply(out, cap, NULL, kind, 0);
        return 1;
    }
    resume_reply(out, cap, raw, kind, 1);
    free(raw);
    return 1;
}

int onix_resume_latest_json(const char *kind, char *out, size_t cap)
{
    JOB_INIT();
    char cd[2100];
    cache_dir(cd, sizeof(cd));
    char prefix[64];
    snprintf(prefix, sizeof(prefix), "journal-%s-", kind ? kind : "");
    size_t pl = strlen(prefix);
    long best_t = -1;
    char best_path[2400] = "";
    DIR *d = opendir(cd);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strncmp(e->d_name, prefix, pl)) continue;
            char p[2400];
            snprintf(p, sizeof(p), "%s/%s", cd, e->d_name);
            char *raw = read_whole_capped(p, 65536);
            if (!raw) continue;
            free(raw);
            struct stat st;
            if (stat(p, &st) == 0 && (long)st.st_mtime > best_t) {
                best_t = (long)st.st_mtime;
                snprintf(best_path, sizeof(best_path), "%s", p);
            }
        }
        closedir(d);
    }
    if (!best_path[0]) {
        resume_reply(out, cap, NULL, kind, 0);
        return 1;
    }
    char *raw = read_whole_capped(best_path, 65536);
    resume_reply(out, cap, raw, kind, raw != NULL);
    free(raw);
    return 1;
}

int onix_resume_drop(const char *source, const char *kind)
{
    JOB_INIT();
    if (!source || !kind) return 0;
    char path[2200];
    journal_path(kind, source, path, sizeof(path));
    return unlink(path) == 0 ? 1 : 0;
}

int onix_resume_cache_stats(uint64_t *bytes, int *jobs)
{
    JOB_INIT();
    char cd[2100];
    cache_dir(cd, sizeof(cd));
    uint64_t total = 0;
    int n = 0;
    DIR *d = opendir(cd);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strncmp(e->d_name, "journal-", 8)) continue;
            char p[2400];
            snprintf(p, sizeof(p), "%s/%s", cd, e->d_name);
            struct stat st;
            if (stat(p, &st) != 0) continue;
            n++;
            total += (uint64_t)st.st_size;
            char *raw = read_whole_capped(p, 8192);
            if (raw) {
                char jout[2100] = "";
                onix_json_get_str(raw, "out", jout, sizeof(jout));
                if (jout[0]) total += tree_bytes_walk(jout, 0);
                free(raw);
            }
        }
        closedir(d);
    }
    if (bytes) *bytes = total;
    if (jobs) *jobs = n;
    return 1;
}

int onix_resume_cache_clear(uint64_t *freed)
{
    JOB_INIT();
    if (onix_job_running()) return -1;
    char cd[2100];
    cache_dir(cd, sizeof(cd));
    uint64_t gone = 0;
    DIR *d = opendir(cd);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strncmp(e->d_name, "journal-", 8)) continue;
            char p[2400];
            snprintf(p, sizeof(p), "%s/%s", cd, e->d_name);
            struct stat st;
            char jout[2100] = "";
            if (stat(p, &st) == 0) {
                char *raw = read_whole_capped(p, 8192);
                if (raw) {
                    onix_json_get_str(raw, "out", jout, sizeof(jout));
                    free(raw);
                }
                gone += (uint64_t)st.st_size;
            }
            /* خروجی نیمه‌تمام فقط وقتی داخل پوشه‌ی داده‌ی خودمان است حذف می‌شود */
            if (jout[0]) {
                const char *dd = onix_data_dir();
                if (!strncmp(jout, dd, strlen(dd))) {
                    gone += tree_bytes_walk(jout, 0);
                    remove_tree(jout);
                }
            }
            if (unlink(p) == 0) { /* شمارش در gone */ }
        }
        closedir(d);
    }
    if (freed) *freed = gone;
    return 0;
}

/* ---------------- imgcache ---------------- */

static void imgcache_dir(char *out, size_t cap)
{
    onix_data_path(out, cap, "imgcache");
    onix_mkdirs(out);
}

static int imgcache_key(const char *pkg_path, char *out, size_t cap)
{
    struct stat st;
    if (!pkg_path || stat(pkg_path, &st) != 0) return 0;
    char key[2600], hex[65];
    snprintf(key, sizeof(key), "%s|%lld|%lld", pkg_path,
             (long long)st.st_size, (long long)st.st_mtime);
    sha256_hex(key, strlen(key), hex, sizeof(hex));
    const char *dot = strrchr(pkg_path, '.');
    const char *ext = ".img";
    char extbuf[8] = ".img";
    if (dot && dot[1]) {
        size_t l = strlen(dot);
        if (l < sizeof(extbuf)) {
            int ok = 1;
            for (size_t i = 1; dot[i]; i++)
                if (!((dot[i] >= 'a' && dot[i] <= 'z') || (dot[i] >= 'A' && dot[i] <= 'Z') ||
                      (dot[i] >= '0' && dot[i] <= '9'))) ok = 0;
            if (ok) { snprintf(extbuf, sizeof(extbuf), "%s", dot); ext = extbuf; }
        }
    }
    snprintf(out, cap, "%s%s", hex, ext);
    return 1;
}

static int copy_file_bytes(const char *src, const char *dst)
{
    FILE *a = fopen(src, "rb");
    if (!a) return 0;
    FILE *b = fopen(dst, "wb");
    if (!b) { fclose(a); return 0; }
    char buf[65536];
    size_t n;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), a)) > 0)
        if (fwrite(buf, 1, n, b) != n) { ok = 0; break; }
    fclose(a);
    fclose(b);
    return ok;
}

int onix_imgcache_store(const char *pkg_path, const char *icon_file)
{
    JOB_INIT();
    char key[128], cd[2100], dst[2400];
    if (!imgcache_key(pkg_path, key, sizeof(key))) return 0;
    imgcache_dir(cd, sizeof(cd));
    snprintf(dst, sizeof(dst), "%s/%s", cd, key);
    return copy_file_bytes(icon_file, dst);
}

int onix_imgcache_find(const char *pkg_path, char *out, size_t cap)
{
    JOB_INIT();
    char key[128], cd[2100], p[2400];
    if (!imgcache_key(pkg_path, key, sizeof(key))) return 0;
    imgcache_dir(cd, sizeof(cd));
    snprintf(p, sizeof(p), "%s/%s", cd, key);
    struct stat st;
    if (stat(p, &st) != 0) return 0;
    snprintf(out, cap, "%s", p);
    return 1;
}

void onix_imgcache_stats(uint64_t *files, uint64_t *bytes)
{
    JOB_INIT();
    char cd[2100];
    imgcache_dir(cd, sizeof(cd));
    uint64_t nf = 0, nb = 0;
    DIR *d = opendir(cd);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char p[2400];
            snprintf(p, sizeof(p), "%s/%s", cd, e->d_name);
            struct stat st;
            if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) { nf++; nb += (uint64_t)st.st_size; }
        }
        closedir(d);
    }
    if (files) *files = nf;
    if (bytes) *bytes = nb;
}

uint64_t onix_imgcache_clear(void)
{
    JOB_INIT();
    char cd[2100];
    imgcache_dir(cd, sizeof(cd));
    uint64_t freed = 0;
    DIR *d = opendir(cd);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char p[2400];
            snprintf(p, sizeof(p), "%s/%s", cd, e->d_name);
            struct stat st;
            if (stat(p, &st) == 0) freed += (uint64_t)st.st_size;
            unlink(p);
        }
        closedir(d);
    }
    return freed;
}

int onix_imgcache_drop(const char *pkg_path)
{
    JOB_INIT();
    char key[128], cd[2100], p[2400];
    if (!imgcache_key(pkg_path, key, sizeof(key))) return 0;
    imgcache_dir(cd, sizeof(cd));
    snprintf(p, sizeof(p), "%s/%s", cd, key);
    return unlink(p) == 0 ? 1 : 0;
}

/* ---------------- DLC scan ---------------- */

static int dir_has_data_beyond(const char *dir, const char *param_path)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int has = 0;
    while (!has && (e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[2200];
        snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(sub, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (dir_has_data_beyond(sub, param_path)) has = 1;
        } else if (strcmp(sub, param_path)) {
            has = 1;
        }
    }
    closedir(d);
    return has;
}

int onix_dlc_list(const char *src_dir, char (*paths)[2048], char (*ids)[160], int *datas, int max)
{
    JOB_INIT();
    if (!src_dir) return 0;
    char game_cid[64] = "";
    {
        char pj[2200];
        snprintf(pj, sizeof(pj), "%s/sce_sys/param.json", src_dir);
        char *raw = read_whole_capped(pj, 65536);
        if (raw) {
            onix_json_get_str(raw, "contentId", game_cid, sizeof(game_cid));
            free(raw);
        }
    }
    DIR *d = opendir(src_dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") ||
            !strcmp(e->d_name, "sce_sys")) continue;
        char sub[2100];
        snprintf(sub, sizeof(sub), "%s/%s", src_dir, e->d_name);
        struct stat st;
        if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        char pj[4096];
        snprintf(pj, sizeof(pj), "%s/sce_sys/param.json", sub);
        struct stat pst;
        if (stat(pj, &pst) != 0) continue;
        char cid[64] = "";
        char *raw = read_whole_capped(pj, 65536);
        if (raw) {
            onix_json_get_str(raw, "contentId", cid, sizeof(cid));
            free(raw);
        }
        if (game_cid[0] && cid[0] && !strcmp(cid, game_cid)) continue;
        snprintf(paths[n], 2048, "%s", sub);
        snprintf(ids[n], 160, "%s", cid[0] ? cid : e->d_name);
        datas[n] = dir_has_data_beyond(sub, pj) ? 1 : 0;
        n++;
    }
    closedir(d);
    return n;
}
