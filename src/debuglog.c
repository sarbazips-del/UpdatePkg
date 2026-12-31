/* debuglog.c — سیستم دیباگ Onix Hub: ثبت خطا روی دیسک + گزارش خودتشخیصی
 *
 * هدف (درخواست کاربر، «سیستم دیباگ»): هر خطا، ناکامی و وضعیت ناقص باید با
 * جزئیات در فایل متنی داخل پوشه‌ی داده (روی PS5: ‎/data/onixhub‎، روی هاست:
 * ‎$ONIX_DATA_DIR‎ یا ‎./onixhub_data‎) ذخیره شود تا بعد از اجرا روی کنسول
 * معلوم باشد چه چیز کار نکرده و برای تکمیل ۱۰۰٪ پروژه چه مانده است.
 *
 * فایل‌ها:
 *   onix-debug.txt          — لاگ جاری (خط‌به‌خط، timestamp‌دار، چرخش در ‎.1‎)
 *   onix-debug-report.txt   — گزارش خودتشخیصی (در استارت‌آپ و با درخواست)
 *
 * چه چیزی ثبت می‌شود:
 *   - همه‌ی ‎onix_log‎ها (tee خودکار در util.c) — استارت‌آپ، خطاهای bind،
 *     هشدار settings و...
 *   - همه‌ی خطاهای HTTP (‎onix_send_error‎ در httpd.c) با method/path/code
 *   - پاسخ‌های JSON با ‎"ok":false‎ (‎onix_send_json‎ در httpd.c)
 *   - فراخوانی‌های صریح ‎onix_debug_error/warn‎ در مسیرهای شکست کلیدی
 *   - کرش‌ها (SIGSEGV/SIGABRT/SIGBUS/SIGILL/SIGFPE) از طریق signal handler
 *
 * محدودیت صادقانه: فقط مسیرهایی که خطا را گزارش می‌کنند دیده می‌شوند؛
 * به همین دلیل سه لایه‌ی بالا (log tee + HTTP مرکزی + فراخوانی صریح) پوشش
 * عملی را کامل می‌کند. thread-safe (mutex) و پس از هر خط flush.
 */
#include "onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>

#define DBG_DEFAULT_MAX_BYTES (2L * 1024L * 1024L)   /* audit دور۸: سقف هر نسل — با DBG_GENS نسل چرخش، ماندگاری کل ≈ ۸MB: برای لاگ تشخیصی بسیار بزرگ اما همیشه محدود */   /* سقف onix-debug.txt پیش از چرخش */

static pthread_mutex_t g_dbg_mu = PTHREAD_MUTEX_INITIALIZER;
static FILE   *g_dbg_fp = NULL;
static char    g_dbg_dir[1024] = "";
static char    g_dbg_log_path[1200] = "";
static char    g_dbg_report_path[1200] = "";
static int     g_dbg_inited = 0;
static long    g_dbg_max_bytes = DBG_DEFAULT_MAX_BYTES;
static long    g_dbg_errors = 0;        /* ERRORهای این اجرا */
static long    g_dbg_lines = 0;         /* کل خط‌های این اجرا */
static long    g_dbg_dropped = 0;       /* خط‌های گم‌شده به‌علت خطای نوشتن */
static volatile sig_atomic_t g_dbg_crashes = 0;
static pthread_mutex_t g_dbg_report_mu = PTHREAD_MUTEX_INITIALIZER;  /* سریال‌سازی تولید گزارش */

/* httpd.c در unit-test لینک نمی‌شود؛ weak تا لینک تست نشکند. */
extern int onix_httpd_port(void) __attribute__((weak));

static void dbg_stamp_utc_unsafe(time_t t, long ms, char *out, size_t cap)
{
    ms = ((ms % 1000) + 1000) % 1000;   /* audit دور۶: دقت میلی‌ثانیه */
    long long days = (long long)(t / 86400);
    long long secs = (long long)(t % 86400);
    long long z, era, y;
    unsigned long long doe, yoe, doy, mp, d, m;
    if (secs < 0) { secs += 86400; days -= 1; }
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (unsigned long long)(z - era * 146097);
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = (long long)yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y += (m <= 2);
    snprintf(out, cap, "%04lld-%02u-%02u %02lld:%02lld:%02lld.%03ld",
             y, (unsigned)m, (unsigned)d, secs / 3600, (secs % 3600) / 60, secs % 60, ms);
}

static void dbg_stamp(char *out, size_t cap)
{
    /* audit دور۶ (دقت زمانی): میلی‌ثانیه هم ثبت می‌شود تا ترتیب و فاصله‌ی
     * خطاهای پی‌درپی دقیق دیده شود (درخواست اولیه: «با دقت بالا»). */
    struct timespec sp;
    time_t t;
    long ms = 0;
    struct tm tmv;
    if (clock_gettime(CLOCK_REALTIME, &sp) == 0) { t = sp.tv_sec; ms = (long)(sp.tv_nsec / 1000000); }
    else t = time(NULL);
    if (!localtime_r(&t, &tmv)) { dbg_stamp_utc_unsafe(t, ms, out, cap); return; }  /* audit دور۴: ساعت خراب — fallback UTC دستی، هرگز tm نامقداردار */
    snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d.%03ld",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec, ms);
}

#define DBG_GENS 3   /* audit دور۸: نسل‌های چرخش .1 (جدیدترین بک‌آپ) تا .3 — سقف دیسک ≈ (DBG_GENS+1)×سقف هر نسل */

static void dbg_gen_path(char *out, size_t cap, int gen)
{
    if (gen <= 0) snprintf(out, cap, "%s", g_dbg_log_path);
    else snprintf(out, cap, "%s.%d", g_dbg_log_path, gen);
}

/* audit دور۸ (لاگ هرقدر بزرگ شود بی‌مشکل): چرخش هرگز نباید به رشد بی‌نهایت
 * ختم شود — اگر rename شکست خورد (مثلاً .1 دایرکتوریِ پر باشد یا دیسک مانع
 * شود)، فایل جاری truncate و از نو ساخته می‌شود (با خط نشان) تا مصرف دیسک
 * همیشه محدود بماند. */
static void dbg_rotate_locked(void)
{
    char bak[1300], curp[1300];
    struct stat st;
    int gen, truncated = 0;
    if (!g_dbg_fp) return;
    if (stat(g_dbg_log_path, &st) != 0 || st.st_size <= g_dbg_max_bytes) return;
    fclose(g_dbg_fp);
    g_dbg_fp = NULL;
    dbg_gen_path(bak, sizeof(bak), DBG_GENS);
    remove(bak);                       /* قدیمی‌ترین نسل دور ریخته می‌شود */
    for (gen = DBG_GENS - 1; gen >= 1; gen--) {   /* .2->.3 ، .1->.2 (دور۸: جاافتادگی .1->.2 در تست زنده پیدا شد) */
        char srcp[1300], dstp[1300];
        dbg_gen_path(srcp, sizeof(srcp), gen);
        dbg_gen_path(dstp, sizeof(dstp), gen + 1);
        rename(srcp, dstp);            /* شکست جابه‌جایی میانی کشنده نیست */
    }
    dbg_gen_path(bak, sizeof(bak), 1);
    dbg_gen_path(curp, sizeof(curp), 0);
    remove(bak);
    if (rename(curp, bak) != 0) {
        truncated = 1;
        g_dbg_fp = fopen(g_dbg_log_path, "wb");   /* fallback سخت: سقف حفظ شود */
    } else {
        g_dbg_fp = fopen(g_dbg_log_path, "ab");
    }
    if (g_dbg_fp && truncated) {
        char ts[32];
        dbg_stamp(ts, sizeof(ts));
        if (fprintf(g_dbg_fp, "%s [WARN] [debuglog] log truncated: rotation failed (rename error)\n", ts) >= 0) {
            fflush(g_dbg_fp);
            g_dbg_lines++;
        }
    }
}

static void dbg_open_locked(void)
{
    if (g_dbg_fp) return;
    g_dbg_fp = fopen(g_dbg_log_path, "ab");
}

/* audit دور۶: تشخیص ERROR بدون تابع وابسته به locale/strings.h */
static int level_is_error(const char *l)
{
    return l && (l[0] == 'E' || l[0] == 'e') && (l[1] == 'R' || l[1] == 'r') &&
           (l[2] == 'R' || l[2] == 'r') && (l[3] == 'O' || l[3] == 'o') &&
           (l[4] == 'R' || l[4] == 'r') && l[5] == 0;
}

/* نوشتن داخلی — بدون فراخوانی onix_log (ضد بازگشت). mutex باید... گرفته می‌شود. */
static void dbg_write_locked(const char *level, const char *tag, const char *msg)
{
    char ts[32];
    int wr;
    if (!g_dbg_inited) return;
    dbg_open_locked();
    if (!g_dbg_fp) { g_dbg_dropped++; return; }
    {
        /* audit دور۵: اگر فایل لاگ بیرون از برنامه حذف شده باشد، fp روی inode
         * بی‌نام می‌نویسد و خطوط برای همیشه گم می‌شوند — تشخیص و بازگشایی. */
        struct stat fst;
        if (fstat(fileno(g_dbg_fp), &fst) == 0 && fst.st_nlink == 0) {
            fclose(g_dbg_fp);
            g_dbg_fp = NULL;
            dbg_open_locked();
            if (!g_dbg_fp) { g_dbg_dropped++; return; }
        }
    }
    dbg_rotate_locked();
    if (!g_dbg_fp) { g_dbg_dropped++; return; }
    dbg_stamp(ts, sizeof(ts));
    {
        /* audit دور۶ (دقت/یکپارچگی گزارش): newline داخل پیام یا تگ، یک رکورد
         * را به چند خط فیزیکی می‌شکست (و خط جعلی می‌ساخت) — خنثی‌سازی در
         * تنها نقطه‌ی نوشتن؛ هر رکورد دقیقاً یک خط می‌ماند. */
        char clean[3300], cleantag[128];
        size_t i;
        for (i = 0; msg && msg[i] && i < sizeof(clean) - 1; i++)
            clean[i] = (msg[i] == '\n' || msg[i] == '\r') ? '?' : msg[i];
        clean[i] = 0;
        cleantag[0] = 0;
        if (tag && *tag) {
            size_t j;
            for (j = 0; tag[j] && j < sizeof(cleantag) - 1; j++)
                cleantag[j] = (tag[j] == '\n' || tag[j] == '\r') ? '?' : tag[j];
            cleantag[j] = 0;
        }
        if (cleantag[0])
            wr = fprintf(g_dbg_fp, "%s [%s] [%s] %s\n", ts, level, cleantag, clean);
        else
            wr = fprintf(g_dbg_fp, "%s [%s] %s\n", ts, level, clean);
    }
    /* audit دور۴: خطایی که روی دیسک ننشست گم‌شده شمرده می‌شود (در گزارش دیده شود) */
    /* audit دور۶: شمارنده‌ی خطا فقط روی نوشتن موفق — قبلاً خطای گم‌شده هم
     * «ثبت‌شده» شمرده می‌شد و شمارنده با محتوای واقعی فایل نمی‌خواند. */
    if (wr < 0 || fflush(g_dbg_fp) != 0) g_dbg_dropped++;
    else { g_dbg_lines++; if (level_is_error(level)) g_dbg_errors++; }
}

/* تبدیل time_t به تاریخ UTC بدون هیچ فراخوانی libc حساس به قفل (tzset) —
 * در signal handler ممنوع است به localtime دست بزنیم چون همان نخ ممکن است
 * وسط localtime_r کرش کرده باشد و قفل tz دوباره گرفته شود (deadlock).
 * الگوریتم civil_from_days (Hinnant)، فقط حساب صحیح. */

/* ---------- signal handler کرش (async-signal-safe-ish: open/write/close) ---------- */
static void dbg_crash_handler(int sig, siginfo_t *info, void *uctx)
{
    (void)uctx;
    char buf[512];
    char ts[32];
    {
        /* clock_gettime در glibc و FreeBSD در فهرست توابع async-signal-safe
         * است (پیاده‌سازی vDSO) — برای دقت میلی‌ثانیه در خط کرش. */
        struct timespec sp;
        long ms = 0;
        time_t now;
        if (clock_gettime(CLOCK_REALTIME, &sp) == 0) { now = sp.tv_sec; ms = (long)(sp.tv_nsec / 1000000); }
        else now = time(NULL);
        dbg_stamp_utc_unsafe(now, ms, ts, sizeof(ts));
    }
    g_dbg_crashes++;
    int n = snprintf(buf, sizeof(buf),
                     "%s [CRASH] signal %d (%s) fault_addr=%p pid=%ld\n",
                     ts, sig,
                     sig == SIGSEGV ? "SIGSEGV" : sig == SIGABRT ? "SIGABRT" :
                     sig == SIGBUS  ? "SIGBUS"  : sig == SIGILL ? "SIGILL" :
                     sig == SIGFPE  ? "SIGFPE"  : "?",
                     (info && info->si_addr) ? info->si_addr : (void *)0,
                     (long)getpid());
    if (n > 0 && g_dbg_log_path[0]) {
        int fd = open(g_dbg_log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            ssize_t w = write(fd, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1));
            (void)w;
            close(fd);
        }
    }
    signal(sig, SIG_DFL);
    raise(sig);
    _exit(128 + sig);
}

/* audit دور۷: نصب handler کرش بی‌صدا شکست نمی‌خورد — اولین errno برمی‌گردد
 * تا در init به‌صورت WARN در لاگ بیاید (قبلاً return valueها دور ریخته می‌شد). */
static int dbg_install_signals(void)
{
    struct sigaction sa;
    int fails = 0, first_err = 0;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = dbg_crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&sa.sa_mask);
#define DBG_SIG(s_) do { if (sigaction(s_, &sa, NULL) != 0) { if (!fails) first_err = errno; fails++; } } while (0)
    DBG_SIG(SIGSEGV);
    DBG_SIG(SIGABRT);
    DBG_SIG(SIGBUS);
    DBG_SIG(SIGILL);
    DBG_SIG(SIGFPE);
#undef DBG_SIG
    return fails ? first_err : 0;
}

void onix_debug_init(void);   /* fwd */
/* audit همزمانی: خواندن g_dbg_inited بدون قفل race بود (TSan)؛ همه‌ی
 * مسیرهای lazy-init از اینجا رد می‌شوند — خود init دوباره زیر قفل چک می‌کند. */
static void dbg_ensure_init(void)
{
    int inited;
    pthread_mutex_lock(&g_dbg_mu);
    inited = g_dbg_inited;
    pthread_mutex_unlock(&g_dbg_mu);
    if (!inited) onix_debug_init();
}

void onix_debug_init(void)
{
    const char *dir;
    pthread_mutex_lock(&g_dbg_mu);
    if (g_dbg_inited) { pthread_mutex_unlock(&g_dbg_mu); return; }
    dir = onix_data_dir();
    snprintf(g_dbg_dir, sizeof(g_dbg_dir), "%s", dir);
    onix_mkdirs(g_dbg_dir);
    snprintf(g_dbg_log_path, sizeof(g_dbg_log_path), "%s/onix-debug.txt", g_dbg_dir);
    snprintf(g_dbg_report_path, sizeof(g_dbg_report_path),
             "%s/onix-debug-report.txt", g_dbg_dir);
    g_dbg_inited = 1;
    dbg_open_locked();
    if (g_dbg_fp) {
        char ts[32];
        dbg_stamp(ts, sizeof(ts));
        if (fprintf(g_dbg_fp,
                "===== session start %s pid=%ld build=v%s (%s) data=%s =====\n",
                ts, (long)getpid(), ONIX_VERSION, ONIX_BUILD_TAG, g_dbg_dir) >= 0)
            g_dbg_lines++;   /* audit دور۶: خط نشست هم در شمارش کل خط‌های این اجرا هست */
        fflush(g_dbg_fp);
    }
    {
        int fp_ok = (g_dbg_fp != NULL);
        int e = errno;
        pthread_mutex_unlock(&g_dbg_mu);
        if (!fp_ok)
            fprintf(stderr, "[onix] debug log not writable at %s (%s)\n",
                    g_dbg_log_path, strerror(e));
    }
    {
        int se = dbg_install_signals();
        if (se)
            onix_debug_write("WARN", "debuglog", "crash handler install failed (errno %d)", se);
    }
}

/* audit دور۶: برش پیام بی‌نشان بود (معلوم نبود چه چیزی گم شده) — نشان صریح
 * «[truncated]» انتهای رکورد بریده‌شده را مشخص می‌کند. */
static void dbg_vfmt(char *buf, size_t cap, const char *fmt, va_list ap)
{
    int r = vsnprintf(buf, cap, fmt ? fmt : "", ap);
    if (r >= (int)cap && cap > 16) {
        const char *m = " [truncated]";
        size_t ml = strlen(m);
        memcpy(buf + cap - 1 - ml, m, ml);
        buf[cap - 1] = 0;
    }
}

void onix_debug_write(const char *level, const char *tag, const char *fmt, ...)
{
    char msg[3300];
    va_list ap;
    if (!level) level = "INFO";
    va_start(ap, fmt);
    dbg_vfmt(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_dbg_mu);
    if (!g_dbg_inited) {
        /* lazy init بدون onix_log تا بازگشت رخ ندهد */
        pthread_mutex_unlock(&g_dbg_mu);
        onix_debug_init();
        pthread_mutex_lock(&g_dbg_mu);
    }
    /* audit دور۶: g_dbg_errors داخل dbg_write_locked و فقط روی نوشتن موفق
     * زیاد می‌شود تا شمارنده دقیقاً با خط‌های واقعی فایل بخواند. */
    dbg_write_locked(level, tag, msg);
    pthread_mutex_unlock(&g_dbg_mu);
}

void onix_debug_error(const char *tag, const char *fmt, ...)
{
    char msg[3300];
    va_list ap;
    va_start(ap, fmt);
    dbg_vfmt(msg, sizeof(msg), fmt ? fmt : "(error)", ap);
    va_end(ap);
    onix_debug_write("ERROR", tag, "%s", msg);
}

void onix_debug_warn(const char *tag, const char *fmt, ...)
{
    char msg[3300];
    va_list ap;
    va_start(ap, fmt);
    dbg_vfmt(msg, sizeof(msg), fmt ? fmt : "(warning)", ap);
    va_end(ap);
    onix_debug_write("WARN", tag, "%s", msg);
}

long onix_debug_error_count(void)
{
    long n;
    pthread_mutex_lock(&g_dbg_mu);
    n = g_dbg_errors;
    pthread_mutex_unlock(&g_dbg_mu);
    return n;
}

long onix_debug_line_count(void)
{
    long n;
    pthread_mutex_lock(&g_dbg_mu);
    n = g_dbg_lines;
    pthread_mutex_unlock(&g_dbg_mu);
    return n;
}

long onix_debug_dropped_count(void)
{
    long n;
    pthread_mutex_lock(&g_dbg_mu);
    n = g_dbg_dropped;
    pthread_mutex_unlock(&g_dbg_mu);
    return n;
}

/* ---------- audit دور۶: شمارش دقیق از روی فایل (مرجع واحد دقت گزارش) ----------
 * شمارنده‌های حافظه فقط «این اجرا» را می‌دانند و در پروسس CLI همیشه صفرند؛
 * گزارش خودتشخیصی باید با محتوای واقعی دیسک بخواند — به همین دلیل خطاها،
 * کرش‌ها و نشست‌ها از خود فایل (جاری + .1) شمرده می‌شوند. خط فقط وقتی
 * شمرده می‌شود که با قالب خودمان شروع شود (timestamp + سطح)؛ خنثی‌سازی
 * newline در dbg_write_locked جلوی جعل خط با متن پیام را می‌گیرد.
 * اسکن زیر g_dbg_mu انجام می‌شود تا چرخش وسط اسکن عددها را جابه‌جا نکند. */
/* audit دور۶: چک رقم دستی — isdigit روی تارگت FreeBSD به _ThreadRuneLocale
 * ارجاع می‌داد و لینک PS5 می‌شکست (undefined symbol در ld.lld). */
static int dbg_isdig(char c) { return c >= '0' && c <= '9'; }

static int dbg_ts_space_idx(const char *s, int len)
{
    static const int digpos[] = {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18};
    size_t i;
    int n;
    if (len < 20) return -1;
    if (s[4] != '-' || s[7] != '-' || s[10] != ' ' || s[13] != ':' || s[16] != ':') return -1;
    for (i = 0; i < sizeof(digpos) / sizeof(digpos[0]); i++)
        if (!dbg_isdig(s[digpos[i]])) return -1;
    n = 19;
    if (len > 22 && s[19] == '.' && dbg_isdig(s[20]) && dbg_isdig(s[21]) && dbg_isdig(s[22]))
        n = 23;   /* قالب جدید با میلی‌ثانیه؛ قالب قدیمی ۱۹ کاراکتری هم معتبر است */
    if (len <= n || s[n] != ' ') return -1;
    return n;
}

static void dbg_scan_eval(const char *pfx, int len, long *err, long *crash, long *sess)
{
    int sp;
    if (len >= 18 && !strncmp(pfx, "===== session start", 18)) { (*sess)++; return; }
    sp = dbg_ts_space_idx(pfx, len);
    if (sp < 0) return;
    if (len >= sp + 9 && !strncmp(pfx + sp + 1, "[ERROR]", 7) &&
        (pfx[sp + 8] == ' ' || pfx[sp + 8] == '[')) { (*err)++; return; }
    if (len >= sp + 9 && !strncmp(pfx + sp + 1, "[CRASH]", 7) &&
        pfx[sp + 8] == ' ') { (*crash)++; return; }
}

static int dbg_scan_file(const char *path, long *lines, long *err, long *crash, long *sess)
{
    /* audit دور۸: اسکن قطعه‌ای (64KB) به‌جای fgetc بایت‌به‌بایت — فایل ده‌ها
     * مگابایتی هم در چند میلی‌ثانیه/ده‌ها میلی‌ثانیه شمرده می‌شود و قفل لاگ
     * روی سرور طولانی نگه داشته نمی‌شود. معنای شمارش دقیقاً همان قبلی است. */
    FILE *f = fopen(path, "rb");
    unsigned char buf[65536];
    char pfx[48];
    int plen = 0, collecting = 1, any = 0;
    size_t r, i;
    *lines = *err = *crash = *sess = 0;
    if (!f) return 0;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (i = 0; i < r; i++) {
            unsigned char c = buf[i];
            any = 1;
            if (collecting && plen < 48) pfx[plen++] = (char)c;
            if (c == '\n') {
                dbg_scan_eval(pfx, plen, err, crash, sess);
                (*lines)++;
                plen = 0;
                collecting = 1;
            } else if (plen >= 48) collecting = 0;
        }
    }
    fclose(f);
    if (any && plen > 0) {   /* خط آخرِ بدون newline (قطع وسط نوشتن) هم یک خط است */
        dbg_scan_eval(pfx, plen, err, crash, sess);
        (*lines)++;
    }
    return 1;
}

static void dbg_scan_totals(long *cur_lines, long *errors, long *crashes, long *sessions)
{
    char bak[1300];
    long l1 = 0, e1 = 0, c1 = 0, s1 = 0;
    *cur_lines = *errors = *crashes = *sessions = 0;
    dbg_ensure_init();
    pthread_mutex_lock(&g_dbg_mu);
    if (g_dbg_fp) fflush(g_dbg_fp);
    if (dbg_scan_file(g_dbg_log_path, &l1, &e1, &c1, &s1)) {
        *cur_lines = l1; *errors = e1; *crashes = c1; *sessions = s1;
    }
    {
        int gen;
        for (gen = 1; gen <= DBG_GENS; gen++) {
            dbg_gen_path(bak, sizeof(bak), gen);
            if (dbg_scan_file(bak, &l1, &e1, &c1, &s1)) {
                *errors += e1; *crashes += c1; *sessions += s1;
            }
        }
    }
    pthread_mutex_unlock(&g_dbg_mu);
}

long onix_debug_error_count_in_log(void)
{
    long cl = 0, e = 0, c = 0, s = 0;
    dbg_scan_totals(&cl, &e, &c, &s);
    return e;
}

const char *onix_debug_log_path(void)
{
    dbg_ensure_init();
    return g_dbg_log_path;
}

const char *onix_debug_report_path(void)
{
    dbg_ensure_init();
    return g_dbg_report_path;
}

void onix_debug_set_max_bytes(long n)
{
    if (n < 1024) n = 1024;
    pthread_mutex_lock(&g_dbg_mu);
    g_dbg_max_bytes = n;
    pthread_mutex_unlock(&g_dbg_mu);
}

/* ---------- tail لاگ (برای API/UI) ---------- */
int onix_debug_read_tail(char *buf, size_t cap)
{
    FILE *f;
    struct stat st;
    size_t want, got;
    if (!buf || cap < 2) return -1;
    buf[0] = 0;
    dbg_ensure_init();
    pthread_mutex_lock(&g_dbg_mu);
    if (g_dbg_fp) fflush(g_dbg_fp);
    f = fopen(g_dbg_log_path, "rb");
    pthread_mutex_unlock(&g_dbg_mu);
    if (!f) return 0;
    if (fstat(fileno(f), &st) != 0) { fclose(f); return 0; }   /* audit: روی همان fd، نه مسیر (race با چرخش) */
    want = st.st_size < (off_t)(cap - 1) ? (size_t)st.st_size : cap - 1;
    if ((off_t)want < st.st_size) {
        /* از خط بعدِ نقطه‌ی برش شروع کن تا خط ناقص نشان ندهیم */
        off_t cut = st.st_size - (off_t)want;
        if (fseek(f, cut, SEEK_SET) != 0) { fclose(f); return 0; }
        int c = fgetc(f);
        while (c != EOF && c != '\n') c = fgetc(f);
        if (c == EOF) {
            /* audit دور۶ (دقت): بازه‌ی آخر یک خطِ تنها است (newline ندارد) —
             * دم خالی برنگردان؛ همان بازه‌ی انتهایی خوانده شود. */
            if (fseek(f, cut, SEEK_SET) != 0) { fclose(f); return 0; }
        } else {
            long pos = ftell(f);
            if (pos < 0) { fclose(f); return 0; }
            if ((off_t)pos >= st.st_size) {
                /* newline پیدا شد ولی آخرین بایت فایل است (برش داخل خط آخر):
                 * باز هم از نقطه برش بخوان، وگرنه دم خالی برمی‌گردد. */
                if (fseek(f, cut, SEEK_SET) != 0) { fclose(f); return 0; }
            } else {
                want = (size_t)(st.st_size - (off_t)pos);
            }
        }
    }
    got = fread(buf, 1, want, f);
    buf[got] = 0;
    fclose(f);
    return (int)got;
}

/* ---------- گزارش خودتشخیصی ---------- */
static int dbg_file_size(const char *path, long *size_out)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;  /* audit دور۴: دایرکتوری «فایل» نیست */
    *size_out = (long)st.st_size;
    return 1;
}

/* audit دور۷: اندازه‌های فایل لاگ+چرخش با همان قفل چرخش خوانده می‌شوند تا
 * عدد «بایت» گزارش با شمارش‌های همان گزارش روی یک نسل از فایل باشد. */
static void dbg_log_sizes(long sizes[DBG_GENS + 1])
{
    struct stat st;
    char p[1300];
    int gen;
    for (gen = 0; gen <= DBG_GENS; gen++) sizes[gen] = -1;
    pthread_mutex_lock(&g_dbg_mu);
    for (gen = 0; gen <= DBG_GENS; gen++) {
        dbg_gen_path(p, sizeof(p), gen);
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) sizes[gen] = (long)st.st_size;
    }
    pthread_mutex_unlock(&g_dbg_mu);
}

/* تلاش واقعی نوشتن در data dir — نتیجه‌ی واقعی، نه ادعای فرضی */
static int dbg_probe_writable(char *errbuf, size_t cap)
{
    /* audit: فقط با O_EXCL — اگر مسیر probe از قبل symlink باشد هرگز دنبال
     * نمی‌شود (truncate هدف ممنوع)؛ نام بعدی امتحان می‌شود. */
    int i;
    for (i = 0; i < 4; i++) {
        char probe[1200];
        int fd;
        snprintf(probe, sizeof(probe), "%s/.debug_probe_%ld_%d",
                 g_dbg_dir, (long)getpid(), i);
        fd = open(probe, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0) {
            if (errno == EEXIST) continue;
            snprintf(errbuf, cap, "%s (errno %d)", strerror(errno), errno);
            return 0;
        }
        {
            const char *txt = "onix-debug-probe\n";
            ssize_t w = write(fd, txt, strlen(txt));
            (void)w;
        }
        if (close(fd) != 0) {
            int e = errno;
            remove(probe);
            snprintf(errbuf, cap, "%s (errno %d)", strerror(e), e);
            return 0;
        }
        remove(probe);
        return 1;
    }
    snprintf(errbuf, cap, "probe path occupied (errno %d)", EEXIST);
    return 0;
}

struct dbg_rp { FILE *f; };

static void rp(struct dbg_rp *r, const char *fmt, ...)
{
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fputs(buf, r->f);
    fputc('\n', r->f);
}

/* موتورهای کامپایل‌شده (مطابق ENG_SRCS در Makefile نگه داشته شود) */
static const char *const DBG_ENGINES[] = {
    "sha3", "aes_xts", "zip (miniz)", "rar (dmc_unrar)", "exfat",
    "pack", "pkg", "kraken (official decoder + Onix validators)"
    " + kraken_enc (encoder)", "ampr",
    "lz4/lz4hc", "zstd", "miniz",
};

static int write_report_locked(const char *path)
{
    char defpath[1200];
    const char *out = path;
    struct dbg_rp r;
    char ts[32], pbuf[1200], ebuf[256];
    long sz = 0;
    int wr_ok, port;
    FILE *tail;
    char *tbuf = NULL;   /* audit ایمنی: بافر 64KB روی استک بود — روی PS5 خطر استک نخ است؛ malloc می‌شود */
    size_t elast = 65535, tgot = 0;

    dbg_ensure_init();
    if (!out || !*out) {
        snprintf(defpath, sizeof(defpath), "%s", g_dbg_report_path);
        out = defpath;
    }
    /* audit: گزارش هرگز نباید روی خود فایل لاگ نوشته شود (truncate لاگ) */
    if (!strcmp(out, g_dbg_log_path)) {
        onix_debug_error("debuglog", "report path equals log path: %s", out);
        return -1;
    }
    r.f = fopen(out, "wb");
    if (!r.f) {
        onix_debug_error("debuglog", "cannot write report %s: %s (errno %d)",
                         out, strerror(errno), errno);
        return -1;
    }
    dbg_stamp(ts, sizeof(ts));
    port = onix_httpd_port ? onix_httpd_port() : 0;

    rp(&r, "======================================================================");
    rp(&r, "ONIX HUB — DEBUG REPORT  (سیستم دیباگ: خطاها و وضعیت ناقص)");
    rp(&r, "generated     : %s", ts);
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdate-time"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdate-time"
#endif
    rp(&r, "build         : v%s (%s)  compiled %s %s",
       ONIX_VERSION, ONIX_BUILD_TAG, __DATE__, __TIME__);
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#ifdef PS5_PAYLOAD
    rp(&r, "target        : PS5 payload (onix-hub.elf)");
#elif defined(HOST_BUILD)
    rp(&r, "target        : HOST build (Linux, تست دود)");
#else
    rp(&r, "target        : unknown build flavour");
#endif
    rp(&r, "pid           : %ld", (long)getpid());
    rp(&r, "data dir      : %s", g_dbg_dir);
    rp(&r, "debug log     : %s", g_dbg_log_path);
    rp(&r, "this report   : %s", out);
    rp(&r, "");

    /* --- پروب‌های واقعی روی دیسک --- */
    wr_ok = dbg_probe_writable(ebuf, sizeof(ebuf));
    rp(&r, "--- ذخیره‌سازی (probe واقعی) ---");
    rp(&r, "data dir writable : %s", wr_ok ? "OK" : ebuf);
    {
        long lsizes[DBG_GENS + 1];
        int gen;
        dbg_log_sizes(lsizes);
        if (lsizes[0] >= 0)
            rp(&r, "onix-debug.txt    : %ld bytes", lsizes[0]);
        else
            rp(&r, "onix-debug.txt    : MISSING (هنوز نوشته نشده)");
        for (gen = 1; gen <= DBG_GENS; gen++) {
            char glab[32];
            snprintf(glab, sizeof(glab), "onix-debug.txt.%d", gen);
            if (lsizes[gen] >= 0)
                rp(&r, "%-18s: %ld bytes", glab, lsizes[gen]);
            else
                rp(&r, "%-18s: none (وجود ندارد)", glab);
        }
    }
    snprintf(pbuf, sizeof(pbuf), "%s/settings.json", g_dbg_dir);
    if (dbg_file_size(pbuf, &sz)) rp(&r, "settings.json     : exists (%ld bytes)", sz);
    else                          rp(&r, "settings.json     : missing (تنظیمات ذخیره نشده)");
    snprintf(pbuf, sizeof(pbuf), "%s/onix-hub.elf.new", g_dbg_dir);
    if (dbg_file_size(pbuf, &sz)) rp(&r, "staged update     : exists (%ld bytes)", sz);
    else                          rp(&r, "staged update     : none (آپدیتی آماده نیست)");
    snprintf(pbuf, sizeof(pbuf), "%s/gui_port", g_dbg_dir);
    if (dbg_file_size(pbuf, &sz)) rp(&r, "gui_port file     : exists (%ld bytes)", sz);
    else                          rp(&r, "gui_port file     : missing");
    rp(&r, "");

    /* --- وضعیت سرور/GUI --- */
    rp(&r, "--- سرور و GUI ---");
    if (port > 0) rp(&r, "HTTP server     : RUNNING on port %d", port);
    else          rp(&r, "HTTP server     : not running (CLI/startup mode)");
    {
        size_t glen = 0;
        const unsigned char *gui = onix_gui_page(&glen);
        if (gui && glen >= 9 && !strncmp((const char *)gui, "<!doctype", 9))
            rp(&r, "GUI blob        : OK (%zu bytes decrypted)", glen);
        else
            rp(&r, "GUI blob        : BROKEN (decrypt failed, %zu bytes)", glen);
    }
    rp(&r, "");

    /* --- موتورها --- */
    rp(&r, "--- موتورهای فایل (در بیلد حاضر) ---");
    for (size_t i = 0; i < sizeof(DBG_ENGINES) / sizeof(DBG_ENGINES[0]); i++)
        rp(&r, "  %-52s compiled-in", DBG_ENGINES[i]);
    rp(&r, "  %-52s store-only writer (ساخت فشرده وجود ندارد)", "rar create");
    rp(&r, "");

    /* --- خطاها: شمارش دقیق از فایل لاگ (audit دور۶) --- */
    {
        long fl_lines = 0, fl_err = 0, fl_crash = 0, fl_sess = 0;
        dbg_scan_totals(&fl_lines, &fl_err, &fl_crash, &fl_sess);
        rp(&r, "--- خطاها (شمارش دقیق از فایل لاگ) ---");
        rp(&r, "error lines (log file)   : %ld", fl_err);
        rp(&r, "error lines (this run)   : %ld", onix_debug_error_count());
        rp(&r, "total log lines (this run): %ld", onix_debug_line_count());
        rp(&r, "log lines (current file) : %ld", fl_lines);
        rp(&r, "sessions in log file     : %ld", fl_sess);
        rp(&r, "crashes in log file      : %ld", fl_crash);
        rp(&r, "dropped log lines (write failures, this run): %ld", onix_debug_dropped_count());
        if (fl_err > 0)
            rp(&r, "[PROBLEM] %ld خطا در فایل لاگ ثبت شده است — دمِ لاگ در ادامه آمده است.", fl_err);
    }
    rp(&r, "");

    /* --- باقی‌مانده‌ی ۱۰۰٪ (از روی فلگ‌های واقعی بیلد) --- */
    rp(&r, "--- برای تکمیل ۱۰۰٪ پروژه چه مانده است (وضعیت واقعی بیلد حاضر) ---");
#ifdef PS5_PAYLOAD
    rp(&r, "[UNVERIFIED] اجرای واقعی روی کنسول PS5 لازم است: نصب PKG با");
    rp(&r, "               AppInstUtil، اعلان‌ها، کاشی Home Screen و درایورهای");
    rp(&r, "               شبکه — روی هاست/شبیه‌ساز قابل تأیید نیستند.");
    rp(&r, "[OK] HTTPS آپدیت از طریق SceHttp2/SceSsl در این بیلد لینک شده است.");
    rp(&r, "[OK] هر ۹ کتابخانه‌ی مرجع (Sce*) در ELF لینک شده‌اند؛ +۲ برای https.");
#else
    rp(&r, "[MISSING-ON-HOST] نصب PKG روی کنسول (AppInstUtil فقط در بیلد PS5؛");
    rp(&r, "               روی هاست خطای صادقانه برمی‌گردد و نصب انجام نمی‌شود).");
    rp(&r, "[MISSING-ON-HOST] دانلود آپدیت https از کنسول (TLS در بیلد هاست 501");
    rp(&r, "               صادقانه می‌دهد؛ مسیر مرورگر ‎/api/update/local‎ کار می‌کند).");
    rp(&r, "[MISSING-ON-HOST] اعلان کنسول/پد/ویدیو (فقط لاگ متنی روی هاست).");
    rp(&r, "[ACTION] برای پوشش کامل: ‎make ps5‎ و اجرا روی PS5 واقعی؛ لاگ همین");
    rp(&r, "               فایل مشخص می‌کند هر مسیر روی کنسول چه خطایی داده است.");
#endif
    rp(&r, "[NOTE] ساخت فشرده‌ی RAR وجود ندارد (فقط store) — عمدی و مستند.");
    if (!wr_ok)
        rp(&r, "[PROBLEM] پوشه‌ی داده قابل نوشتن نیست: %s — خطاها روی دیسک", ebuf);
    rp(&r, "");

    /* --- دمِ لاگ --- */
    rp(&r, "--- آخرین خطاهای ثبت‌شده (دم onix-debug.txt) ---");
    pthread_mutex_lock(&g_dbg_mu);
    if (g_dbg_fp) fflush(g_dbg_fp);
    pthread_mutex_unlock(&g_dbg_mu);
    tail = fopen(g_dbg_log_path, "rb");
    if (tail) {
        struct stat tst;
        if (fstat(fileno(tail), &tst) == 0 && tst.st_size > (off_t)elast) {   /* audit: روی همان fd بازشده */
            off_t cut = tst.st_size - (off_t)elast;
            fseek(tail, cut, SEEK_SET);
            int c = fgetc(tail);
            while (c != EOF && c != '\n') c = fgetc(tail);
            if (c == EOF || ftell(tail) >= tst.st_size) fseek(tail, cut, SEEK_SET);   /* audit دور۶: خطِ تنها/انتهای فایل — از نقطه برش بخوان، نه «لاگ خالی» */
        }
        tbuf = (char *)malloc(65536);
        if (tbuf) {
            tgot = fread(tbuf, 1, elast, tail);
            tbuf[tgot] = 0;
        }
        fclose(tail);
        if (tbuf && tgot) {
            fputs(tbuf, r.f);
            if (tbuf[tgot - 1] != '\n') fputc('\n', r.f);
        } else if (!tbuf) {
            rp(&r, "(حافظه کافی برای خواندن دم لاگ نیست)");
        } else {
            rp(&r, "(لاگ خالی است)");
        }
        free(tbuf);
    } else {
        rp(&r, "(لاگ خوانده نشد)");
    }
    rp(&r, "--- پایان گزارش ---");
    /* audit دور۴: flush/close ناموفق یعنی گزارش ناقص روی دیسک — موفقیت دروغین ممنوع */
    {
        int cok = (fflush(r.f) == 0 && !ferror(r.f));   /* audit دور۶: خطای میانی نوشتن هم دیده شود */
        if (cok && fsync(fileno(r.f)) != 0 && errno != EINVAL) cok = 0;   /* audit دور۷: ماندگاری گزارش روی دیسک (قطع برق/کرش سیستم گزارش را نبرد) */
        if (fclose(r.f) != 0) cok = 0;
        if (!cok) {
            onix_debug_error("debuglog", "report flush/close failed: %s", out);
            return -1;
        }
    }

    /* گزارش فقط در مسیر پیش‌فرض بود؟ خطای نوشتن خودش هم لاگ شود */
    {
        struct stat stf;
        if (stat(out, &stf) == 0) {
            sz = (long)stf.st_size;
            onix_debug_write("INFO", "debuglog", "report written: %s (%ld bytes)", out, sz);
            return (int)sz;
        }
    }
    return 0;
}

/* audit: تولید هم‌زمان دو گزارش روی یک فایل (API+CLI) اینترلیو می‌شد؛
 * سریال‌سازی با mutex جدا (ترتیب قفل همیشه report_mu ← dbg_mu). */
int onix_debug_write_report(const char *path)
{
    int rc;
    pthread_mutex_lock(&g_dbg_report_mu);
    rc = write_report_locked(path);
    pthread_mutex_unlock(&g_dbg_report_mu);
    return rc;
}

long onix_debug_crash_count(void)
{
    return (long)g_dbg_crashes;
}
