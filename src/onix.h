/*
 * onix.h — هدر مشترک ONIX HUB (نسخه‌ی بازسازی‌شده‌ی قابل ساخت)
 *
 * این پروژه، بازسازیِ قابل‌کامپایلِ ONIX HUB v18 است که با مهندسی معکوس
 * باینری اصلی (onix-hub.elf) به دست آمده است — گزارش کامل در مخزن
 * «onix-hub-v18-reconstructed».
 *
 * دو حالت ساخت:
 *   -DPS5_PAYLOAD  → با ps5-payload-sdk (prospero-clang) خروجی onix-hub.elf
 *   -DHOST_BUILD   → روی لینوکس برای تست دود (smoke test)
 */
#ifndef ONIX_H
#define ONIX_H

#include <stdint.h>
#include <stddef.h>
#include <time.h>

#define ONIX_VERSION      "18"
#define ONIX_BUILD_TAG    "rebuilt-1"
#define ONIX_TITLE        "Onix Hub"

#ifdef HOST_BUILD
#define ONIX_DATA_DIR_ENV "ONIX_DATA_DIR"
#define ONIX_DATA_DIR_DEF "./onixhub_data"
#define ONIX_BASE_PORT    19021
#else
#define ONIX_DATA_DIR_ENV "ONIX_DATA_DIR"
#define ONIX_DATA_DIR_DEF "/data/onixhub"
#define ONIX_BASE_PORT    9021
#endif

#define ONIX_MAX_PORT_TRIES 33          /* همان منطق باینری اصلی: ۳۳ تلاش پیاپی */
#define ONIX_PAIR_COOKIE    "onix_pair" /* نام کوکی اصلی */
#define ONIX_MAX_DEVICES    4

/* ---------- util.c ---------- */
void  onix_log(const char *fmt, ...);
char *onix_data_path(char *buf, size_t cap, const char *rel);
int   onix_mkdirs(const char *path);
int   onix_sync_tree(const char *path);   /* fsync بازگشتی — unpack sync */
void  onix_url_decode(char *s);
int   onix_qparam(const char *query, const char *key, char *out, size_t cap);
int   onix_form_param(const char *body, const char *key, char *out, size_t cap);
void  onix_json_escape(const char *in, char *out, size_t cap);
size_t onix_snfmt(char *buf, size_t cap, size_t off, const char *fmt, ...);   /* audit دور۱۰: الحاق امن — off هرگز از cap رد نمی‌شود */
void  onix_rand_hex(char *out, size_t nbytes);   /* 2*nbytes کاراکتر + NUL */
const char *onix_mime(const char *path);
long  onix_now_ms(void);
const char *onix_data_dir(void);
/* ---------- debuglog.c (سیستم دیباگ: خطا روی دیسک + گزارش خودتشخیصی) ---------- */
void onix_debug_init(void);
void onix_debug_write(const char *level, const char *tag, const char *fmt, ...);
void onix_debug_error(const char *tag, const char *fmt, ...);
void onix_debug_warn(const char *tag, const char *fmt, ...);
int  onix_debug_write_report(const char *path);   /* NULL = مسیر پیش‌فرض در data dir */
int  onix_debug_read_tail(char *buf, size_t cap);
long onix_debug_error_count(void);
long onix_debug_error_count_in_log(void);   /* audit دور۶: شمارش دقیق خطاهای روی دیسک (جاری + .1) */
long onix_debug_line_count(void);
long onix_debug_dropped_count(void);   /* خط‌های گم‌شده (خطای نوشتن) */
long onix_debug_crash_count(void);
const char *onix_debug_log_path(void);
const char *onix_debug_report_path(void);
void onix_debug_set_max_bytes(long n);
/* استخراج JSON (util.c) — برای update feed، ژورنال resume و param.json */
int    onix_json_get_str(const char *js, const char *key, char *out, size_t cap);
long   onix_json_get_num(const char *js, const char *key, long dflt);
double onix_json_get_dnum(const char *js, const char *key, double dflt);

/* ---------- crypto.c (الگوریتم‌های اصلی بازسازی‌شده) ---------- */
void onix_obf_decode(const uint8_t *src, uint8_t *dst, size_t n, uint32_t key);
const unsigned char *onix_gui_page(size_t *len);  /* رمزگشایی+کش بلاب GUI */

/* ---------- notify.c ---------- */
int  onix_notify(const char *fmt, ...);

/* ---------- settings.c ---------- */
typedef struct {
    char lang[8];        /* زبان UI — پیش‌فرض en */
    int  lang_chosen;    /* آیا کاربر زبان را انتخاب کرده */
    char sdk[8];         /* auto یا 1..11 */
    char drm[16];        /* standard / free */
    int  chunks;         /* chunks بازی */
    char passcode[32];
    char playgo_langs[128];
} onix_settings_t;
extern onix_settings_t g_settings;
void onix_settings_load(void);
int  onix_settings_save(void);
/* cli.c — parse کننده‌ی argv مرجع: -1=ادامه‌ی راه‌اندازی، >=0=کد خروج */
int  onix_cli_try(int argc, char **argv);
/* وضعیت زنده‌ی batch آرشیو (api_eng.c) — برای /api/fs/job */
int  onix_batch_job_json(char *out, size_t cap);
int  onix_batch_running(void);
long onix_batch_last_ms(void);
void onix_batch_cancel(void);

/* ---------- job.c: وضعیت زنده‌ی کار موتور + ژورنال resume + کش تصویر ---------- */
int  onix_job_begin(const char *kind, const char *reskind, const char *src, const char *dst,
                    const char *body_raw, const char *name);
void onix_job_finish(int ok, const char *result, const char *pkg, int error_code);
void onix_job_mark_convert(void);   /* این job تبدیل است → در lastconv ثبت می‌شود */
/* هسته‌ی پیشرفت: وضعیت/لاگ/مکث(hold)/لغو را مدیریت می‌کند؛ 1=ادامه 0=توقف */
int  onix_job_progress(uint64_t done, uint64_t total, const char *stage);
int  onix_job_running(void);
int  onix_job_status_json(char *out, size_t cap);
/* what: "cancel"|"hold"|"unhold"|"logclear" — 0 ok, -1 خطا (پیام در err) */
int  onix_job_control(const char *what, char *err, size_t errcap);
int  onix_resume_info_json(const char *source, const char *kind, char *out, size_t cap);
int  onix_resume_latest_json(const char *kind, char *out, size_t cap);
int  onix_resume_drop(const char *source, const char *kind);   /* 1=حذف شد 0=نبود */
int  onix_resume_cache_stats(uint64_t *bytes, int *jobs);
int  onix_resume_cache_clear(uint64_t *freed);                  /* -1 یعنی job در حال اجرا (409) */
/* فهرست DLCهای شناسایی‌شده در پوشه‌ی بازی (job.c) — خروجی: مسیرها/شناسه‌ها/وجود داده */
int  onix_dlc_list(const char *src_dir, char (*paths)[2048], char (*ids)[160], int *datas, int max);
/* کش آیکون (imgcache) */
int  onix_imgcache_store(const char *pkg_path, const char *icon_file);
int  onix_imgcache_find(const char *pkg_path, char *out, size_t cap); /* 1=یافت شد */
void onix_imgcache_stats(uint64_t *files, uint64_t *bytes);
uint64_t onix_imgcache_clear(void);
int  onix_imgcache_drop(const char *pkg_path);

/* ---------- installq.c: صف واقعی نصب PKG ---------- */
int  onix_install_enqueue(const char *path);       /* id یا -1 */
int  onix_installs_json(char *out, size_t cap);
int  onix_install_latest(char *state, size_t scap, char *detail, size_t dcap); /* 1 اگر چیزی هست */

/* ---------- update.c: سرویس آپدیت (feed ارسالی مرورگر + مسیر محلی) + autoload ---------- */
int  onix_autoload_status(int *targets, int *installed, int *missing);
int  onix_autoload_install(int target, int *code, char *msg, size_t msgcap);

/* ---------- fmget/dlstatus (httpd.c) ---------- */
int  onix_dl_status_json(char *out, size_t cap);
void onix_dl_request_cancel(void);

/* پیشرفت عملیات فایل‌منیجر (fm.c) — برای کالبک موتورهای zip */
int onix_fsjob_progress_cb(uint64_t done, uint64_t total, const char *stage, void *u);

/* ---------- fmgetstatus (api_eng.c) ---------- */
int  onix_fmget_status_json(char *out, size_t cap);
void onix_fmget_request_cancel(void);
void onix_fmget_set_progress(uint64_t done, uint64_t total);
int  onix_fmget_progress_cb(uint64_t done, uint64_t total, const char *stage, void *u);

/* ---------- patch (api_eng.c) ---------- */
int  onix_patch_status_json(char *out, size_t cap);
void onix_patch_request_cancel(void);

/* ---------- fs/job برای عملیات فایل‌منیجر (fm.c) ---------- */
int  onix_fsjob_json(char *out, size_t cap);
int  onix_fsjob_running(void);
long onix_fsjob_last_ms(void);
void onix_fsjob_cancel(void);

/* ---------- pair.c ---------- */
typedef struct {
    char token[65];
    char ip[64];
    char name[64];
    long since;
} onix_device_t;

typedef struct {
    onix_device_t dev[ONIX_MAX_DEVICES];
    int  count;
    char code[8];            /* کد شش‌رقمی فعال */
    long code_expires_ms;
    int  fails;              /* تلاش‌های غلط */
    long lock_until_ms;
    long last_show_ms;
} onix_pair_state_t;
extern onix_pair_state_t g_pair;

void onix_pair_init(void);
int  onix_pair_code_start(char *code_out);          /* ساخت کد جدید */
int  onix_pair_code_show(long *retry_after);          /* اعلان مجدد کد فعال */
void onix_pair_code_status(char *out, size_t cap, int allow_code);
int  onix_pair_check_code(const char *code, const char *ip,
                          char *token_out, size_t cap, char *err, size_t errcap);
int  onix_pair_device_count(void);
int  onix_pair_token_valid(const char *token, const char *ip);
void onix_pair_devices_json(char *buf, size_t cap, const char *me_token);
int  onix_pair_kick(const char *id);

/* ---------- fm.c ---------- */
int  onix_fs_path_allowed(const char *path);
int  onix_fs_path_writable(const char *path);
int  onix_fs_ls_json(const char *path, int fast, char *buf, size_t cap);
int  onix_fs_mkdir(const char *path, const char *name, char *newpath, size_t cap,
                   char *err, size_t errcap);
int  onix_fs_op(const char *body, char *err, size_t errcap);  /* mkdir/rename/delete/chmod/copy/move */
int  onix_fs_mounts_json(char *buf, size_t cap);
int  onix_fs_roots_json(char *buf, size_t cap);
int  onix_fs_diagnostics_json(char *buf, size_t cap);

/* ---------- httpd.c ---------- */
typedef struct {
    int    fd;
    char   method[8];
    char   path[2048];
    char   query[2048];
    char  *body;
    long   body_len;   /* -1 = بدنه ناقص/بزرگ‌تر از سقف (httpd) */
    char   client_ip[64];
    int    is_local;          /* از 127.0.0.1 — همیشه مجاز */
    int    paired;            /* توکن/کوکی معتبر دارد */
    char   token[80];
} onix_req_t;

int  onix_httpd_serve(int port);                  /* حلقه‌ی اصلی — برنمی‌گردد مگر خطا */
int  onix_httpd_port(void);                       /* پورت واقعی پس از bind موفق */
void onix_api_dispatch(onix_req_t *req);          /* api.c */
int  onix_send_json(onix_req_t *req, int code, const char *json);
int  onix_send_bytes(onix_req_t *req, int code, const char *ctype,
                     const void *body, size_t len);
int  onix_send_error(onix_req_t *req, int code, const char *error);
/* خطا با قرارداد اصلی: error_code (کلاس ERR NN) + error_arg (جایگزین $1) —
 * GUI اصلی beText(error_code, error_arg) || error را می‌خواند */
int  onix_send_errc(onix_req_t *req, int http, int ecode, const char *earg, const char *error);
void onix_send_file(onix_req_t *req, const char *path);   /* سرو فایل با attachment */

/* ---------- platform (ps5 / host) ---------- */
/* اعتبارسنجی مسیر PKG برای نصب — قواعد عین pkg-installer.elf مرجع
 * (پسوند ‎.pkg/.fpkg، رد «//» و «/../»، طول < 0x400، مَجیک \x7fCNT،
 * content_id از آفست 0x40 هدر). قابل تست روی host. */
int  onix_install_path_ok(const char *path, char content_id[37],
                          char *err, size_t errcap);
void onix_platform_init(void);
int  onix_platform_install_pkg(const char *path, char *err, size_t errcap);
int  onix_platform_install_home_tile(int port);
int  onix_platform_uninstall_title(const char *content_id, char *err, size_t errcap);
int  onix_platform_open_browser(const char *url, char *err, size_t errcap);
int  onix_platform_user_id(void);
void onix_platform_ui_keepalive(void);
void onix_platform_shutdown(void);

/* ---------- native UI (src/ui/native_ui.c) ---------- */
void onix_ui_start(int port);
void onix_ui_stop(void);

/* ---------- api_eng.c ---------- */
int  onix_api_engine(onix_req_t *req);
int  onix_api_update(onix_req_t *req);              /* update.c: 1 یعنی پاسخ داده شد */

#endif /* ONIX_H */
