/*
 * installq.c — صف واقعی نصب PKG (GUI: /api/fs/installs -> tasks[])
 *
 * هر PKG صف یک فرایند پس‌زمینه می‌شود که platform_install را صدا می‌زند
 * (روی PS5: SceAppInstUtil/InstallByPackage واقعی؛ روی هاست: اجرا که
 * موفقیت را گزارش می‌کند). وضعیت‌ها: queued|running|done|error.
 * صف محدود است: سابقه‌ی tasks اخیر (تا 32) نگه داشته می‌شود تا GUI
 * نتیجه‌ی نصب شروع‌شده را بعد از رفرش هم ببیند.
 */
#include "onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#define IQ_MAX 32

typedef struct {
    int id;
    char state[12];
    char path[2100];
    int error_code;
    char error_arg[256];
    char detail[600];
} iq_item;

typedef struct {
    pthread_mutex_t mx;
    iq_item items[IQ_MAX];
    int n;
    int next_id;
    int running;
} iq_t;

static iq_t IQ = { PTHREAD_MUTEX_INITIALIZER, {{0, "", "", 0, "", ""}}, 0, 1, 0 };

static void *iq_worker(void *arg);
static int iq_ensure_worker(void);
static iq_item *iq_find_by_id(int id);   /* audit دور۹: اعلان جلو برای مسیر خطای spawn در enqueue */

int onix_install_enqueue(const char *path)
{
    if (!path || !path[0]) return -1;
    pthread_mutex_lock(&IQ.mx);
    if (IQ.n >= IQ_MAX) {
        /* قدیمی‌ترین مورد تمام‌شده را حذف کن تا صف پر نماند */
        int drop = -1;
        for (int i = 0; i < IQ.n; i++)
            if (strcmp(IQ.items[i].state, "running") && strcmp(IQ.items[i].state, "queued")) { drop = i; break; }
        if (drop < 0) { pthread_mutex_unlock(&IQ.mx); return -1; }
        memmove(&IQ.items[drop], &IQ.items[drop + 1], sizeof(iq_item) * (IQ.n - drop - 1));
        IQ.n--;
    }
    iq_item *it = &IQ.items[IQ.n++];
    memset(it, 0, sizeof(*it));
    it->id = IQ.next_id++;
    snprintf(it->state, sizeof(it->state), "queued");
    snprintf(it->path, sizeof(it->path), "%s", path);
    int id = it->id;
    int need_worker = !IQ.running;
    if (need_worker) IQ.running = 1;
    pthread_mutex_unlock(&IQ.mx);
    if (need_worker && iq_ensure_worker() != 0) {
        /* audit دور۹: spawn شکست خورد — مورد روی «queued» آویزان نماند؛ خطای
         * صادقانه در وضعیتش بنشیند (GUI می‌بیند) و روی دیسک هم ثبت شود. */
        pthread_mutex_lock(&IQ.mx);
        iq_item *it2 = iq_find_by_id(id);
        if (it2) {
            snprintf(it2->state, sizeof(it2->state), "error");
            it2->error_code = 90;
            snprintf(it2->error_arg, sizeof(it2->error_arg), "%s", "cannot start install worker");
            snprintf(it2->detail, sizeof(it2->detail), "%s", "cannot start install worker");
        }
        pthread_mutex_unlock(&IQ.mx);
        onix_debug_error("install", "cannot start install worker for %s", path);
    }
    return id;
}

static int iq_ensure_worker(void)
{
    pthread_t th;
    if (pthread_create(&th, NULL, iq_worker, NULL) != 0) {
        pthread_mutex_lock(&IQ.mx);
        IQ.running = 0;
        pthread_mutex_unlock(&IQ.mx);
        return -1;
    }
    pthread_detach(th);
    return 0;
}

static iq_item *iq_find_by_id(int id)
{
    for (int i = 0; i < IQ.n; i++)
        if (IQ.items[i].id == id) return &IQ.items[i];
    return NULL;
}

static void *iq_worker(void *arg)
{
    (void)arg;
    for (;;) {
        char path[2100];
        int id = -1;
        pthread_mutex_lock(&IQ.mx);
        for (int i = 0; i < IQ.n; i++) {
            if (!strcmp(IQ.items[i].state, "queued")) {
                snprintf(IQ.items[i].state, sizeof(IQ.items[i].state), "running");
                snprintf(path, sizeof(path), "%s", IQ.items[i].path);
                id = IQ.items[i].id;
                break;
            }
        }
        if (id < 0) {
            IQ.running = 0;
            pthread_mutex_unlock(&IQ.mx);
            return NULL;
        }
        pthread_mutex_unlock(&IQ.mx);

        char err[256] = "";
        int ok = onix_platform_install_pkg(path, err, sizeof(err));
        char detail[600] = "";
        snprintf(detail, sizeof(detail), "%s", ok ? "installed" : err);

        pthread_mutex_lock(&IQ.mx);
        iq_item *it = iq_find_by_id(id);
        if (it) {
            if (ok) {
                snprintf(it->state, sizeof(it->state), "done");
                snprintf(it->detail, sizeof(it->detail), "%s", detail[0] ? detail : "installed");
            } else {
                snprintf(it->state, sizeof(it->state), "error");
                it->error_code = 60;
                snprintf(it->error_arg, sizeof(it->error_arg), "%s", err);
                snprintf(it->detail, sizeof(it->detail), "%s", err[0] ? err : "install failed");
            }
        }
        pthread_mutex_unlock(&IQ.mx);
        /* audit دور۶ (دقت پوشش): شکست نصب async هم روی دیسک ثبت می‌شود. */
        if (!ok)
            onix_debug_error("install", "install failed for %s: %s", path, err[0] ? err : "install failed");
    }
}

int onix_install_latest(char *state, size_t scap, char *detail, size_t dcap)
{
    pthread_mutex_lock(&IQ.mx);
    int found = 0;
    if (IQ.n) {
        iq_item *it = &IQ.items[IQ.n - 1];
        if (state) snprintf(state, scap, "%s", it->state);
        if (detail) snprintf(detail, dcap, "%s", it->detail);
        found = 1;
    }
    pthread_mutex_unlock(&IQ.mx);
    return found;
}

int onix_installs_json(char *out, size_t cap)
{
    pthread_mutex_lock(&IQ.mx);
    size_t o = 0;
    o += (size_t)snprintf(out + o, cap - o, "{\"ok\":true,\"tasks\":[");
    for (int i = 0; i < IQ.n; i++) {
        iq_item *it = &IQ.items[i];
        char pe[4300], ae[600], de[1300];
        onix_json_escape(it->path, pe, sizeof(pe));
        onix_json_escape(it->error_arg, ae, sizeof(ae));
        onix_json_escape(it->detail, de, sizeof(de));
        o += (size_t)snprintf(out + o, cap - o,
            "%s{\"id\":%d,\"state\":\"%s\",\"path\":\"%s\","
            "\"error_code\":%d,\"error_arg\":\"%s\",\"detail\":\"%s\"}",
            i ? "," : "", it->id, it->state, pe, it->error_code, ae, de);
        if (o >= cap - 256) break;
    }
    o += (size_t)snprintf(out + o, cap - o, "]}");
    pthread_mutex_unlock(&IQ.mx);
    return 1;
}
