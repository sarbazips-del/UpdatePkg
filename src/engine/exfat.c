/*
 * exfat.c — ساخت و خواندن ایمیج exFAT (پیاده‌سازی clean-room از روی مشخصات
 * عمومی exFAT — مایکروسافت ۲۰۱۹). بدون هیچ وابستگی خارجی.
 *
 * سازگار با GUI اصلی:
 *   eng_exfat_build   → /api/build (format=exfat) و /api/xconv
 *   eng_exfat_list    → /api/fmls روی ایمیج exFAT (ایمیج‌منیجر)
 *   eng_exfat_extract → /api/fmget از ایمیج exFAT
 *
 * چیدمان تولیدی:
 *   سکتور 0..11  Main Boot Region (boot + extended + checksum)
 *   سکتور 12..23 Backup Boot Region (رونوشت)
 *   سپس FAT، سپس Cluster Heap:
 *     کلاستر 2 = Allocation Bitmap، بعد Up-case Table، بعد ریشه و دایرکتوری‌ها،
 *     بعد فایل‌ها (هر زنجیره پیوسته، بدون پراکندگی)
 */
#include "engine.h"
#include "../onix.h"
#include "exfat_upcase.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <errno.h>

#define SECTOR 512u
#define MAX_CLUSTERS_GAP 64

/* ---------------- ابزارهای بایتی ---------------- */
static void w16(uint8_t *p, uint16_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); }
static void w32(uint8_t *p, uint32_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }
static void w64(uint8_t *p, uint64_t v) { w32(p,(uint32_t)v); w32(p+4,(uint32_t)(v>>32)); }
static uint16_t r16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1]<<8)); }
static uint32_t r32(const uint8_t *p) { return (uint32_t)(p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32_t)p[3]<<24)); }
static uint64_t r64(const uint8_t *p) { return (uint64_t)r32(p) | ((uint64_t)r32(p+4)<<32); }

/* ---------------- درخت فایل ورودی ---------------- */
typedef struct fnode {
    char name[256];          /* نام UTF-8 */
    int  is_dir;
    uint64_t size;
    time_t mtime;
    uint32_t first_cluster;  /* هنگام ساخت */
    struct fnode *child, *sibling;
} fnode;

static fnode *node_new(const char *name, int is_dir)
{
    fnode *n = (fnode *)calloc(1, sizeof(fnode));
    snprintf(n->name, sizeof(n->name), "%s", name);
    n->is_dir = is_dir;
    return n;
}

static void tree_free(fnode *n)
{
    if (!n) return;
    tree_free(n->child);
    tree_free(n->sibling);
    free(n);
}

static int tree_build(const char *path, fnode *parent)
{
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *de;
    fnode **tail = &parent->child;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[2048];
        snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        fnode *n = node_new(de->d_name, S_ISDIR(st.st_mode));
        n->size = S_ISDIR(st.st_mode) ? 0 : (uint64_t)st.st_size;
        n->mtime = st.st_mtime;
        if (S_ISDIR(st.st_mode)) {
            if (tree_build(full, n) != 0) { /* پوشه‌ی نخواندن = خالی */ }
        }
        *tail = n;
        tail = &n->sibling;
    }
    closedir(d);
    return 0;
}

/* شمارش: کلاسترهای لازم برای دایرکتوری (entry setها) */
static uint32_t dir_entry_count(fnode *dir)   /* تعداد رکوردهای 32 بایتی */
{
    uint32_t c = 0;
    for (fnode *f = dir->child; f; f = f->sibling) {
        size_t namelen = strlen(f->name);
        /* UTF-16: حداکثر namelen واحد؛ هر رکورد نام ۱۵ واحد */
        uint32_t name_entries = (uint32_t)((namelen + 14) / 15);
        if (name_entries == 0) name_entries = 1;
        c += 2 + name_entries;   /* file + stream + names */
    }
    return c;
}

/* ---------------- UTF-8 → UTF-16LE و hash نام ---------------- */
static int utf8_to_utf16(const char *s, uint16_t *out, int max)
{
    int o = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && o < max) {
        uint32_t cp;
        if (*p < 0x80) { cp = *p; p += 1; }
        else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
            cp = ((uint32_t)(*p & 0x1F) << 6) | (p[1] & 0x3F); p += 2;
        } else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            cp = ((uint32_t)(*p & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3;
        } else { cp = '?'; p += 1; }
        if (cp <= 0xFFFF) out[o++] = (uint16_t)cp;
        else {
            if (o + 1 >= max) break;
            cp -= 0x10000;
            out[o++] = (uint16_t)(0xD800 + (cp >> 10));
            out[o++] = (uint16_t)(0xDC00 + (cp & 0x3FF));
        }
    }
    return o;
}

/* جدول upcase بازشده (برای hash) */
static uint16_t *g_upcase = NULL;   /* 0x10000 */

static void upcase_init(void)
{
    if (g_upcase) return;
    g_upcase = (uint16_t *)malloc(0x10000 * 2);
    uint32_t i = 0, k = 0;
    while (i < 0x10000 && k < EXFAT_UPCASE_LEN / 2) {
        uint16_t v = (uint16_t)(exfat_upcase_blob[k*2] | (exfat_upcase_blob[k*2+1] << 8));
        k++;
        if (v == 0xFFFF && k < EXFAT_UPCASE_LEN / 2) {
            uint16_t n = (uint16_t)(exfat_upcase_blob[k*2] | (exfat_upcase_blob[k*2+1] << 8));
            k++;
            while (n-- && i < 0x10000) { g_upcase[i] = (uint16_t)i; i++; }
        } else {
            g_upcase[i++] = v;
        }
    }
    while (i < 0x10000) { g_upcase[i] = (uint16_t)i; i++; }
}

static uint16_t name_hash(const uint16_t *name, int len)
{
    uint16_t h = 0;
    for (int i = 0; i < len; i++) {
        uint16_t c = g_upcase[name[i]];
        h = (uint16_t)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (c & 0xFF));
        h = (uint16_t)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (c >> 8));
    }
    return h;
}

static uint16_t entry_set_checksum(const uint8_t *entries, int count32)
{
    uint16_t sum = 0;
    int total = count32 * 32;
    for (int i = 0; i < total; i++) {
        if (i == 2 || i == 3) continue;
        sum = (uint16_t)(((sum & 1) ? 0x8000 : 0) + (sum >> 1) + entries[i]);
    }
    return sum;
}

static uint32_t dos_time(time_t t)
{
    struct tm tmv;
    localtime_r(&t, &tmv);
    if (tmv.tm_year < 80) tmv.tm_year = 80;
    return ((uint32_t)(tmv.tm_year - 80) << 25) | ((uint32_t)(tmv.tm_mon + 1) << 21) |
           ((uint32_t)tmv.tm_mday << 16) | ((uint32_t)tmv.tm_hour << 11) |
           ((uint32_t)tmv.tm_min << 5) | ((uint32_t)(tmv.tm_sec / 2));
}

/* ---------------- نویسنده‌ی ایمیج ---------------- */
typedef struct {
    FILE *f;
    uint32_t spc;              /* سکتور بر کلاستر */
    uint32_t cluster_size;
    uint32_t fat_off, fat_len;
    uint32_t heap_off;
    uint32_t cluster_count;
    uint32_t next_free;        /* اولین کلاستر آزاد */
    uint8_t *bitmap;           /* یک بیت بر کلاستر */
    uint64_t written, total;
    eng_progress_cb cb; void *u;
    int aborted;
} exw;

static int cb_prog(exw *w, const char *stage)
{
    if (w->cb && !w->cb(w->written, w->total, stage, w->u)) { w->aborted = 1; return 0; }
    return 1;
}

static void exw_write_cluster(exw *w, uint32_t cl, const void *data, size_t len)
{
    uint64_t off = (uint64_t)(w->heap_off + (uint64_t)(cl - 2) * w->spc) * SECTOR;
    fseeko(w->f, (off_t)off, SEEK_SET);
    if (len) fwrite(data, 1, len, w->f);
    w->written += len;
}

static void bitmap_set(exw *w, uint32_t cl)
{
    uint32_t i = cl - 2;
    w->bitmap[i / 8] |= (uint8_t)(1 << (i % 8));
}

static uint32_t alloc_run(exw *w, uint32_t n)   /* زنجیره‌ی پیوسته */
{
    uint32_t start = w->next_free;
    if (start + n > w->cluster_count + 2) return 0;
    for (uint32_t i = 0; i < n; i++) bitmap_set(w, start + i);
    w->next_free += n;
    return start;
}

static void fat_set_chain(exw *w, uint32_t start, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = (i + 1 < n) ? start + i + 1 : 0xFFFFFFFFu;
        uint64_t off = (uint64_t)w->fat_off * SECTOR + (uint64_t)(start + i) * 4;
        uint8_t b[4]; w32(b, v);
        fseeko(w->f, (off_t)off, SEEK_SET);
        fwrite(b, 1, 4, w->f);
    }
}

/* نوشتن entry set یک فایل/پوشه در بافر دایرکتوری؛ تعداد رکورد مصرفی را برمی‌گرداند */
static int write_entry_set(uint8_t *dst, fnode *f)
{
    uint16_t name16[256];
    int nlen16 = utf8_to_utf16(f->name, name16, 255);
    int name_entries = (nlen16 + 14) / 15;
    if (name_entries < 1) name_entries = 1;
    int total = 2 + name_entries;
    uint8_t *e = dst;
    memset(e, 0, (size_t)total * 32);
    /* File entry */
    e[0] = 0x85;
    e[1] = (uint8_t)(1 + name_entries);      /* SecondaryCount */
    w16(e + 4, f->is_dir ? 0x0010 : 0x0020); /* attributes */
    uint32_t ts = dos_time(f->mtime);
    w32(e + 8, ts); w32(e + 12, ts); w32(e + 16, ts);
    /* Stream extension */
    uint8_t *s = e + 32;
    s[0] = 0xC0;
    s[1] = 0x01;                              /* AllocationPossible؛ زنجیره‌ی FAT */
    s[3] = (uint8_t)nlen16;
    w16(s + 4, name_hash(name16, nlen16));
    w64(s + 8, f->size);                      /* ValidDataLength */
    w32(s + 20, f->first_cluster);
    w64(s + 24, f->size);                     /* DataLength */
    /* File name entries */
    for (int i = 0; i < name_entries; i++) {
        uint8_t *ne = e + (2 + i) * 32;
        ne[0] = 0xC1;
        ne[1] = 0x00;
        for (int k = 0; k < 15; k++) {
            int idx = i * 15 + k;
            uint16_t ch = (idx < nlen16) ? name16[idx] : 0x0000;
            w16(ne + 4 + k * 2, ch);
        }
    }
    w16(e + 2, entry_set_checksum(e, total));
    return total;
}

int eng_exfat_build(const char *src_dir, const char *img_path, const char *label,
                    eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    upcase_init();
    fnode root;
    memset(&root, 0, sizeof(root));
    root.is_dir = 1;
    if (tree_build(src_dir, &root) != 0) {
        snprintf(err, errcap, "cannot read source folder");
        return 0;
    }

    /* حجم کل داده و تعداد کلاسترها */
    uint64_t data_bytes = 0;
    uint32_t dir_bytes_total = 0;
    struct { fnode *d; uint32_t bytes; } dirs[4096];
    int ndirs = 0;
    /* پیمایش برای اندازه‌گیری */
    fnode *stack[4096]; int sp = 0;
    stack[sp++] = &root;
    while (sp) {
        fnode *d = stack[--sp];
        uint32_t entries = dir_entry_count(d);
        uint32_t bytes = entries * 32;
        if (d == &root) bytes += 3 * 32;  /* bitmap + upcase + volume label */
        bytes = (bytes + 31) & ~31u;
        if (ndirs < 4096) { dirs[ndirs].d = d; dirs[ndirs].bytes = bytes; ndirs++; }
        dir_bytes_total += bytes;
        for (fnode *f = d->child; f; f = f->sibling) {
            if (f->is_dir && sp < 4096) stack[sp++] = f;
            else data_bytes += f->size;
        }
    }

    /* برآورد حجم: داده + دایرکتوری‌ها + upcase + bitmap + FAT + ٪۵ افزوده، حداقل 8MB */
    uint64_t minimum = 8ull * 1024 * 1024;
    uint64_t need = data_bytes + dir_bytes_total + EXFAT_UPCASE_LEN + 1024 * 1024;
    need = need + need / 5;
    if (need < minimum) need = minimum;

    uint32_t spc = 64;                     /* 32KB کلاستر */
    if (need < 64ull * 1024 * 1024) spc = 8;   /* 4KB برای کوچک‌ها */
    uint32_t cluster_size = spc * SECTOR;

    uint64_t volume_bytes = (need + cluster_size - 1) / cluster_size * cluster_size;
    volume_bytes += 24ull * SECTOR + 1024 * 1024;  /* ناحیه‌ی بوت + حاشیه‌ی FAT/heap */
    uint32_t volume_sectors = (uint32_t)(volume_bytes / SECTOR);

    uint32_t fat_off = 24;
    /* تخمین اولیه‌ی FATLength سپس پالایش */
    uint32_t cluster_count = (volume_sectors - fat_off) / spc;
    uint32_t fat_len = (uint32_t)(((uint64_t)(cluster_count + 2) * 4 + SECTOR - 1) / SECTOR);
    uint32_t heap_off = fat_off + fat_len;
    cluster_count = (volume_sectors - heap_off) / spc;

    exw w;
    memset(&w, 0, sizeof(w));
    w.spc = spc; w.cluster_size = cluster_size;
    w.fat_off = fat_off; w.fat_len = fat_len;
    w.heap_off = heap_off; w.cluster_count = cluster_count;
    w.next_free = 2;
    w.bitmap = (uint8_t *)calloc(1, (cluster_count + 7) / 8 + 1);
    w.total = data_bytes ? data_bytes : 1;
    w.cb = cb; w.u = u;

    remove(img_path);
    w.f = fopen(img_path, "wb");
    if (!w.f) { free(w.bitmap); tree_free(root.child); snprintf(err, errcap, "cannot create image file"); return 0; }
    /* حجم نهایی فایل */
    cluster_count = (volume_sectors - heap_off) / spc;   /* پالایش نهایی */
    volume_sectors = heap_off + cluster_count * spc;      /* VolumeLength == اندازه‌ی واقعی فایل */
    uint64_t final_bytes = (uint64_t)volume_sectors * SECTOR;
    if (fseeko(w.f, (off_t)(final_bytes - 1), SEEK_SET) != 0 || fputc(0, w.f) == EOF) {
        fclose(w.f); remove(img_path); free(w.bitmap); tree_free(root.child);
        snprintf(err, errcap, "cannot size image file (errno=%d)", (int)errno);
        return 0;
    }

    /* FAT[0]=media descriptor 0xFFFFFFF8، FAT[1]=end-of-chain 0xFFFFFFFF (exFAT spec 3.1/3.2) */
    {
        uint8_t b[8];
        w32(b, 0xFFFFFFF8u);
        w32(b + 4, 0xFFFFFFFFu);
        if (fseeko(w.f, (off_t)((uint64_t)fat_off * SECTOR), SEEK_SET) != 0 ||
            fwrite(b, 1, 8, w.f) != 8) {
            fclose(w.f); remove(img_path); free(w.bitmap); tree_free(root.child);
            snprintf(err, errcap, "cannot write FAT reserved entries");
            return 0;
        }
    }

    /* --- تخصیص کلاسترها --- */
    /* 1) bitmap */
    uint32_t bitmap_clusters = (uint32_t)(((uint64_t)cluster_count / 8 + 1 + cluster_size - 1) / cluster_size);
    if (bitmap_clusters == 0) bitmap_clusters = 1;
    uint32_t bitmap_start = alloc_run(&w, bitmap_clusters);
    /* 2) upcase */
    uint32_t upcase_clusters = (EXFAT_UPCASE_LEN + cluster_size - 1) / cluster_size;
    uint32_t upcase_start = alloc_run(&w, upcase_clusters);
    /* 3) دایرکتوری‌ها */
    for (int i = 0; i < ndirs; i++) {
        uint32_t ncl = (dirs[i].bytes + cluster_size - 1) / cluster_size;
        if (ncl == 0) ncl = 1;
        dirs[i].d->first_cluster = alloc_run(&w, ncl);
        if (!dirs[i].d->first_cluster) goto space_err;
        fat_set_chain(&w, dirs[i].d->first_cluster, ncl);
    }
    /* 4) فایل‌ها */
    for (int i = 0; i < ndirs; i++) {
        for (fnode *f = dirs[i].d->child; f; f = f->sibling) {
            if (f->is_dir || f->size == 0) continue;
            uint32_t ncl = (uint32_t)((f->size + cluster_size - 1) / cluster_size);
            f->first_cluster = alloc_run(&w, ncl);
            if (!f->first_cluster) goto space_err;
            fat_set_chain(&w, f->first_cluster, ncl);
        }
    }

    /* --- نوشتن upcase --- */
    {
        uint8_t *tmp = (uint8_t *)calloc(1, (size_t)upcase_clusters * cluster_size);
        memcpy(tmp, exfat_upcase_blob, EXFAT_UPCASE_LEN);
        exw_write_cluster(&w, upcase_start, tmp, (size_t)upcase_clusters * cluster_size);
        free(tmp);
        fat_set_chain(&w, upcase_start, upcase_clusters);
        fat_set_chain(&w, bitmap_start, bitmap_clusters);
    }

    /* --- نوشتن دایرکتوری‌ها --- */
    for (int i = 0; i < ndirs; i++) {
        fnode *d = dirs[i].d;
        uint32_t bufsz = (uint32_t)((dirs[i].bytes + cluster_size - 1) / cluster_size * cluster_size);
        uint8_t *buf = (uint8_t *)calloc(1, bufsz);
        uint32_t off = 0;
        if (d == &root) {
            /* Volume label */
            uint16_t lbl[11];
            int ll = label && *label ? utf8_to_utf16(label, lbl, 11) : 0;
            if (ll > 0) {
                buf[0] = 0x83; buf[1] = (uint8_t)ll;
                for (int k = 0; k < ll; k++) w16(buf + 2 + k * 2, lbl[k]);
                off += 32;
            }
            /* Bitmap entry */
            buf[off] = 0x81; buf[off+1] = 0x00;
            w32(buf + off + 20, bitmap_start);
            w64(buf + off + 24, (uint64_t)(cluster_count + 7) / 8);
            off += 32;
            /* Upcase entry */
            buf[off] = 0x82;
            w32(buf + off + 4, EXFAT_UPCASE_CHECKSUM);
            w32(buf + off + 20, upcase_start);
            w64(buf + off + 24, EXFAT_UPCASE_LEN);
            off += 32;
        }
        for (fnode *f = d->child; f; f = f->sibling) {
            off += (uint32_t)write_entry_set(buf + off, f) * 32;   /* رکورد → بایت */
        }
        exw_write_cluster(&w, d->first_cluster, buf, bufsz);
        free(buf);
    }

    /* --- نوشتن فایل‌ها --- */
    for (int i = 0; i < ndirs; i++) {
        for (fnode *f = dirs[i].d->child; f; f = f->sibling) {
            if (f->is_dir || f->size == 0) continue;
            /* مسیر کامل فایل را دوباره بسازیم: از درخت والدها؟ ساده: پیمایش مجدد لازم است */
            /* ما مسیر را در گره نگه نداشتیم — اصلاح: مسیر را اینجا از ریشه می‌سازیم */
            (void)f;
        }
    }
    /* نوشتن واقعی فایل‌ها با پیمایش جداگانه‌ی مسیرها */
    {
        /* مسیر هر فایل هنگام tree_build ذخیره نشده؛ دوباره پیمایش می‌کنیم */
        /* تابع بازگشتی محلی: */
        struct pathw { exw *w; const char *base; fnode *dir; };
        /* پیمایش با پشته‌ی مسیر */
        typedef struct { fnode *n; char path[2048]; } fr;
        fr *stk = (fr *)calloc(4096, sizeof(fr));
        int sph = 0;
        stk[sph].n = &root;
        snprintf(stk[sph].path, sizeof(stk[sph].path), "%s", src_dir);
        sph++;
        while (sph && !w.aborted) {
            fr cur = stk[--sph];
            for (fnode *f = cur.n->child; f; f = f->sibling) {
                if (w.aborted) break;
                char full[2048];
                snprintf(full, sizeof(full), "%s/%s", cur.path, f->name);
                if (f->is_dir) {
                    if (sph < 4096) {
                        stk[sph].n = f;
                        snprintf(stk[sph].path, sizeof(stk[sph].path), "%s", full);
                        sph++;
                    }
                    continue;
                }
                if (f->size == 0 || !f->first_cluster) continue;
                FILE *src = fopen(full, "rb");
                if (!src) continue;
                uint64_t left = f->size;
                uint32_t cl = f->first_cluster;
                uint8_t *cbuf = (uint8_t *)malloc(cluster_size);
                while (left) {
                    size_t want = left < cluster_size ? (size_t)left : cluster_size;
                    memset(cbuf, 0, cluster_size);
                    size_t got = fread(cbuf, 1, want, src);
                    exw_write_cluster(&w, cl, cbuf, cluster_size);
                    if (!cb_prog(&w, "writing")) break;
                    cl++;
                    left -= got ? got : want;
                    if (got < want) break;
                }
                free(cbuf);
                fclose(src);
            }
        }
        free(stk);
    }
    if (w.aborted) {
        fclose(w.f);
        remove(img_path);
        free(w.bitmap);
        tree_free(root.child);
        snprintf(err, errcap, "cancelled");
        return 0;
    }

    /* --- نوشتن bitmap --- */
    {
        uint32_t bmlen = (cluster_count + 7) / 8;
        uint8_t *tmp = (uint8_t *)calloc(1, (size_t)bitmap_clusters * cluster_size);
        memcpy(tmp, w.bitmap, bmlen);
        exw_write_cluster(&w, bitmap_start, tmp, (size_t)bitmap_clusters * cluster_size);
        free(tmp);
    }

    /* --- Boot Region --- */
    {
        uint8_t boot[SECTOR];
        memset(boot, 0, sizeof(boot));
        boot[0]=0xEB; boot[1]=0x76; boot[2]=0x90;
        memcpy(boot+3, "EXFAT   ", 8);
        w64(boot+0x40, 0);                 /* PartitionOffset */
        w64(boot+0x48, volume_sectors);     /* VolumeLength */
        w32(boot+0x50, fat_off);
        w32(boot+0x54, fat_len);
        w32(boot+0x58, heap_off);
        w32(boot+0x5C, cluster_count);
        w32(boot+0x60, root.first_cluster);
        /* اصلاح ممیزی دور دوم — مطابق استاندارد exFAT (مایکروسافت):
         * 0x64 VolumeSerialNumber | 0x68 FileSystemRevision | 0x6A VolumeFlags |
         * 0x6C BytesPerSectorShift | 0x6D SectorsPerClusterShift | 0x6E NumberOfFats |
         * 0x6F DriveSelect | 0x70 PercentInUse — نسخه‌ی قبلی ۴ بایت جابه‌جا می‌نوشت و با
         * هیچ خواننده‌ی exFAT واقعی سازگار نبود (کشف با اعتبارسنجی مستقل پایتون). */
        w32(boot+0x64, 0x4F1A55E7u);       /* VolumeSerialNumber */
        w16(boot+0x68, 0x0100);             /* FileSystemRevision 1.00 */
        w16(boot+0x6A, 0x0000);             /* VolumeFlags */
        boot[0x6C] = 9;                     /* BytesPerSectorShift (512) */
        uint8_t spcs = 0; uint32_t t = spc; while (t > 1) { spcs++; t >>= 1; }
        boot[0x6D] = spcs;                  /* SectorsPerClusterShift */
        boot[0x6E] = 1;                     /* NumberOfFats */
        boot[0x6F] = 0x80;                  /* DriveSelect */
        boot[0x70] = (uint8_t)((uint64_t)(w.next_free - 2) * 100 / cluster_count); /* PercentInUse */
        boot[0x1FE] = 0x55; boot[0x1FF] = 0xAA;

        uint8_t ext[SECTOR];
        memset(ext, 0, sizeof(ext));
        ext[SECTOR-4]=0x00; ext[SECTOR-3]=0x00; ext[SECTOR-2]=0x55; ext[SECTOR-1]=0xAA;

        uint8_t region[12 * SECTOR];
        memset(region, 0, sizeof(region));
        memcpy(region, boot, SECTOR);
        for (int i = 1; i <= 8; i++) memcpy(region + i * SECTOR, ext, SECTOR);
        /* سکتور 9 و 10 صفر؛ سکتور 11 = checksum */
        uint32_t cs = 0;
        for (int i = 0; i < 11 * SECTOR; i++) {
            if (i == 106 || i == 107 || i == 112) continue;
            cs = ((cs & 1) ? 0x80000000u : 0) + (cs >> 1) + region[i];
        }
        for (int i = 0; i < SECTOR; i += 4) {
            region[11*SECTOR+i]   = (uint8_t)cs;
            region[11*SECTOR+i+1] = (uint8_t)(cs>>8);
            region[11*SECTOR+i+2] = (uint8_t)(cs>>16);
            region[11*SECTOR+i+3] = (uint8_t)(cs>>24);
        }
        fseeko(w.f, 0, SEEK_SET);
        fwrite(region, 1, sizeof(region), w.f);
        fseeko(w.f, 12 * SECTOR, SEEK_SET);
        fwrite(region, 1, sizeof(region), w.f);   /* پشتیبان */
    }

    fclose(w.f);
    free(w.bitmap);
    tree_free(root.child);
    cb_prog(&w, "done");
    return 1;

space_err:
    fclose(w.f);
    remove(img_path);
    free(w.bitmap);
    tree_free(root.child);
    snprintf(err, errcap, "image too small (internal)");
    return 0;
}

/* =====================================================================
 * بخش خواننده — فهرست‌گیری و استخراج از ایمیج exFAT موجود
 * ===================================================================== */
typedef struct {
    FILE *f;
    uint32_t spc, cluster_size, fat_off, heap_off, cluster_count, root_cl;
    uint16_t *upcase;
} exrd;

static int exrd_open(exrd *r, const char *path)
{
    memset(r, 0, sizeof(*r));
    r->f = fopen(path, "rb");
    if (!r->f) return 0;
    uint8_t boot[512];
    if (fread(boot, 1, 512, r->f) != 512) { fclose(r->f); return 0; }
    if (memcmp(boot + 3, "EXFAT   ", 8) != 0 || boot[510] != 0x55 || boot[511] != 0xAA) {
        fclose(r->f);
        return 0;
    }
    uint8_t bps = boot[0x6C], spcs = boot[0x6D];   /* اصلاح ممیزی: مطابق استاندارد exFAT */
    if (bps < 9 || bps > 12) { fclose(r->f); return 0; }
    r->spc = 1u << spcs;
    r->cluster_size = (1u << bps) << spcs;
    r->fat_off = r32(boot + 0x50);
    r->heap_off = r32(boot + 0x58);
    r->cluster_count = r32(boot + 0x5C);
    r->root_cl = r32(boot + 0x60);
    upcase_init();
    r->upcase = g_upcase;
    return 1;
}

static void exrd_cluster_off(const exrd *r, uint32_t cl, uint64_t *off)
{
    *off = ((uint64_t)r->heap_off + (uint64_t)(cl - 2) * r->spc) * 512u;
}

static uint32_t exrd_fat_next(exrd *r, uint32_t cl)
{
    uint8_t b[4];
    uint64_t off = (uint64_t)r->fat_off * 512u + (uint64_t)cl * 4;
    fseeko(r->f, (off_t)off, SEEK_SET);
    if (fread(b, 1, 4, r->f) != 4) return 0xFFFFFFFFu;
    return r32(b);
}

static int read_cluster(exrd *r, uint32_t cl, uint8_t *buf)
{
    uint64_t off;
    exrd_cluster_off(r, cl, &off);
    fseeko(r->f, (off_t)off, SEEK_SET);
    return fread(buf, 1, r->cluster_size, r->f) == r->cluster_size ? 0 : -1;
}

typedef struct {
    char name[512];       /* UTF-8 */
    int  is_dir;
    uint64_t size;
    uint32_t first_cl;
    int    no_fat_chain;
    uint32_t mtime;
} ex_entry;

static int utf16_to_utf8(const uint16_t *u, int len, char *out, size_t cap)
{
    size_t o = 0;
    for (int i = 0; i < len && o + 4 < cap; i++) {
        uint32_t cp = u[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < len &&
            u[i+1] >= 0xDC00 && u[i+1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (u[i+1] - 0xDC00);
            i++;
        }
        if (cp < 0x80) out[o++] = (char)cp;
        else if (cp < 0x800) {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[o] = 0;
    return (int)o;
}

/* خواندن کل زنجیره‌ی یک دایرکتوری در بافر */
static uint8_t *read_dir_chain(exrd *r, uint32_t first_cl, uint64_t *out_len)
{
    size_t capsz = r->cluster_size * 4, len = 0;
    uint8_t *buf = (uint8_t *)malloc(capsz);
    uint32_t cl = first_cl;
    uint32_t guard = 0;
    while (cl >= 2 && cl < 0xFFFFFFF0u && guard++ < 100000) {
        if (len + r->cluster_size > capsz) {
            capsz *= 2;
            buf = (uint8_t *)realloc(buf, capsz);
        }
        if (read_cluster(r, cl, buf + len) != 0) break;
        len += r->cluster_size;
        cl = exrd_fat_next(r, cl);
    }
    *out_len = len;
    return buf;
}

/* تجزیه‌ی رکوردهای دایرکتوری به فهرست entryها */
static int parse_dir(const uint8_t *buf, uint64_t len, ex_entry **out, int *count)
{
    int capn = 64, n = 0;
    ex_entry *arr = (ex_entry *)calloc((size_t)capn, sizeof(ex_entry));
    for (uint64_t off = 0; off + 32 <= len; off += 32) {
        uint8_t t = buf[off];
        if (t == 0x00) break;              /* پایان دایرکتوری */
        if (t != 0x85) continue;
        uint8_t secondary = buf[off + 1];
        if (secondary < 2) continue;
        const uint8_t *s = buf + off + 32;
        if (s[0] != 0xC0) continue;
        int nlen = s[3];
        if (nlen > 255) nlen = 255;
        uint16_t name16[256];
        int got = 0;
        for (int k = 0; k + 2 <= secondary && got < nlen; k++) {
            const uint8_t *ne = buf + off + (uint64_t)(2 + k) * 32;
            if (ne[0] != 0xC1) break;
            for (int j = 0; j < 15 && got < nlen; j++)
                name16[got++] = r16(ne + 4 + j * 2);
        }
        if (n >= capn) {
            capn *= 2;
            arr = (ex_entry *)realloc(arr, (size_t)capn * sizeof(ex_entry));
        }
        ex_entry *e = &arr[n];
        memset(e, 0, sizeof(*e));
        utf16_to_utf8(name16, got, e->name, sizeof(e->name));
        e->is_dir = (r16(buf + off + 4) & 0x0010) ? 1 : 0;
        e->size = r64(s + 24);
        e->first_cl = r32(s + 20);
        e->no_fat_chain = (s[1] & 0x02) ? 1 : 0;
        e->mtime = r32(buf + off + 12);
        n++;
    }
    *out = arr;
    *count = n;
    return 1;   /* اصلاح: قبلاً 0 برمی‌گرداند و استخراج درختی را همیشه رد می‌کرد */
}

/* پیدا کردن entry با مسیر داخلی (مثل "a/b/c") */
static int find_entry(exrd *r, const char *inner, ex_entry *out)
{
    uint32_t cl = r->root_cl;
    ex_entry cur;
    memset(&cur, 0, sizeof(cur));
    cur.is_dir = 1;
    cur.first_cl = cl;
    char path[1024];
    snprintf(path, sizeof(path), "%s", inner ? inner : "");
    char *save = NULL;
    char *tok = strtok_r(path, "/", &save);
    while (tok) {
        uint64_t dlen = 0;
        uint8_t *dbuf = read_dir_chain(r, cur.first_cl, &dlen);
        ex_entry *ents = NULL; int cnt = 0;
        parse_dir(dbuf, dlen, &ents, &cnt);
        free(dbuf);
        int found = 0;
        for (int i = 0; i < cnt; i++) {
            if (!strcasecmp(ents[i].name, tok)) {
                cur = ents[i];
                found = 1;
                break;
            }
        }
        free(ents);
        if (!found) return 0;
        tok = strtok_r(NULL, "/", &save);
    }
    *out = cur;
    return 1;
}

int eng_exfat_probe(const char *img_path)
{
    exrd r;
    if (!exrd_open(&r, img_path)) return 0;
    fclose(r.f);
    return 1;
}

int eng_exfat_list_json(const char *img_path, const char *inner_dir, char *buf, size_t cap)
{
    exrd r;
    if (!exrd_open(&r, img_path)) {
        snprintf(buf, cap, "{\"ok\":false,\"error\":\"not an exFAT image\"}");
        return 0;
    }
    ex_entry dir;
    dir.is_dir = 1; dir.first_cl = r.root_cl;
    if (inner_dir && *inner_dir && strcmp(inner_dir, "/")) {
        if (!find_entry(&r, inner_dir, &dir) || !dir.is_dir) {
            fclose(r.f);
            snprintf(buf, cap, "{\"ok\":false,\"error\":\"not found\"}");
            return 0;
        }
    }
    uint64_t dlen = 0;
    uint8_t *dbuf = read_dir_chain(&r, dir.first_cl, &dlen);
    ex_entry *ents = NULL; int cnt = 0;
    parse_dir(dbuf, dlen, &ents, &cnt);
    free(dbuf);
    size_t o = 0;
    o = onix_snfmt(buf, cap, o, "{\"ok\":true,\"entries\":[");
    int i;
    for (i = 0; i < cnt && o + 600 < cap; i++) {
        char ne[600];
        onix_json_escape(ents[i].name, ne, sizeof(ne));
        o = onix_snfmt(buf, cap, o,
            "%s{\"n\":\"%s\",\"d\":%s,\"s\":%llu,\"t\":0,\"m\":493}",
            i ? "," : "", ne,
            ents[i].is_dir ? "true" : "false",
            (unsigned long long)(ents[i].is_dir ? 0 : ents[i].size));
    }
    free(ents);
    fclose(r.f);
    if (i < cnt) snprintf(buf + o, cap - o, "],\"truncated\":true}");
    else snprintf(buf + o, cap - o, "]}");
    return 1;
}

int eng_exfat_extract(const char *img_path, const char *inner, const char *dst_path,
                      char *err, size_t errcap)
{
    exrd r;
    if (!exrd_open(&r, img_path)) {
        snprintf(err, errcap, "not an exFAT image");
        return 0;
    }
    ex_entry e;
    if (!find_entry(&r, inner, &e)) {
        fclose(r.f);
        snprintf(err, errcap, "not found in image");
        return 0;
    }
    if (e.is_dir) {
        fclose(r.f);
        snprintf(err, errcap, "is a folder");
        return 0;
    }
    FILE *out = fopen(dst_path, "wb");
    if (!out) { fclose(r.f); snprintf(err, errcap, "cannot write destination"); return 0; }
    uint64_t left = e.size;
    uint32_t cl = e.first_cl;
    uint8_t *cbuf = (uint8_t *)malloc(r.cluster_size);
    uint32_t guard = 0;
    while (left && cl >= 2 && cl < 0xFFFFFFF0u && guard++ < 4000000) {
        if (read_cluster(&r, cl, cbuf) != 0) break;
        size_t take = left < r.cluster_size ? (size_t)left : r.cluster_size;
        fwrite(cbuf, 1, take, out);
        left -= take;
        cl = e.no_fat_chain ? cl + 1 : exrd_fat_next(&r, cl);
    }
    free(cbuf);
    fclose(out);
    fclose(r.f);
    if (left) { snprintf(err, errcap, "image truncated"); return 0; }
    return 1;
}

/* استخراج کل درخت ایمیج به پوشه — مسیر فراخوان‌های unpack/batch/patch.
 * قبلاً این فراخوان‌ها از eng_exfat_extract (تک‌فایل) با شرط >=0 استفاده
 * می‌کردند که خطای «is a folder» را موفقیت حساب می‌کرد و هیچ‌چیز استخراج
 * نمی‌شد؛ این تابع جای درست آن است و ایمیج بریده را هم رد می‌کند. */
typedef struct {
    exrd *r;
    const char *dst;
    uint64_t done, total;
    eng_progress_cb cb;
    void *u;
    int aborted;
} extree_t;

/* فهرست entryهای یک دایرکتوری داخل ایمیج (rel: "" برای ریشه) — 1 یعنی ok */
static int exfat_list_internal(exrd *r, const char *rel, ex_entry **out, int *count)
{
    ex_entry dir;
    dir.is_dir = 1;
    dir.first_cl = r->root_cl;
    if (rel && rel[0] && strcmp(rel, "/")) {
        if (!find_entry(r, rel, &dir) || !dir.is_dir) return 0;
    }
    uint64_t dlen = 0;
    uint8_t *dbuf = read_dir_chain(r, dir.first_cl, &dlen);
    if (!dbuf) return 0;
    int ok = parse_dir(dbuf, dlen, out, count);
    free(dbuf);
    return ok;
}

static void exfat_tree_total(exrd *r, const char *rel, uint64_t *total, int depth)
{
    if (depth > 24) return;
    ex_entry *ents = NULL;
    int cnt = 0;
    if (!exfat_list_internal(r, rel, &ents, &cnt)) return;
    for (int i = 0; i < cnt; i++) {
        if (ents[i].is_dir) {
            char sub[2048];
            if (rel[0]) snprintf(sub, sizeof(sub), "%s/%s", rel, ents[i].name);
            else snprintf(sub, sizeof(sub), "%s", ents[i].name);
            exfat_tree_total(r, sub, total, depth + 1);
        } else {
            *total += ents[i].size;
        }
    }
    free(ents);
}

static int exfat_write_entry(extree_t *x, const ex_entry *e, const char *dst_path)
{
    FILE *out = fopen(dst_path, "wb");
    if (!out) return 0;
    uint64_t left = e->size;
    uint32_t cl = e->first_cl;
    uint8_t *cbuf = (uint8_t *)malloc(x->r->cluster_size);
    if (!cbuf) { fclose(out); return 0; }
    uint32_t guard = 0;
    int ok = 1;
    while (left && cl >= 2 && cl < 0xFFFFFFF0u && guard++ < 4000000) {
        if (read_cluster(x->r, cl, cbuf) != 0) { ok = 0; break; }
        size_t take = left < x->r->cluster_size ? (size_t)left : x->r->cluster_size;
        if (fwrite(cbuf, 1, take, out) != take) { ok = 0; break; }
        left -= take;
        cl = e->no_fat_chain ? cl + 1 : exrd_fat_next(x->r, cl);
    }
    free(cbuf);
    fclose(out);
    if (left) ok = 0;
    return ok;
}

static int exfat_extract_rec(extree_t *x, const char *rel, int depth)
{
    if (depth > 24 || x->aborted) return 0;
    ex_entry *ents = NULL;
    int cnt = 0;
    if (!exfat_list_internal(x->r, rel, &ents, &cnt)) return 0;
    int ok = 1;
    for (int i = 0; i < cnt && ok && !x->aborted; i++) {
        char subrel[2048], full[4096];
        if (rel[0]) snprintf(subrel, sizeof(subrel), "%s/%s", rel, ents[i].name);
        else snprintf(subrel, sizeof(subrel), "%s", ents[i].name);
        snprintf(full, sizeof(full), "%s/%s", x->dst, subrel);
        /* محافظت مسیر: نام از خود ایمیج آمده — ../ و / اول را رد کن */
        if (strstr(subrel, "..") || ents[i].name[0] == '/') continue;
        if (ents[i].is_dir) {
            onix_mkdirs(full);
            if (!exfat_extract_rec(x, subrel, depth + 1)) ok = 0;
        } else {
            if (!exfat_write_entry(x, &ents[i], full)) { ok = 0; break; }
            x->done += ents[i].size;
            if (x->cb && !x->cb(x->done, x->total, "exFAT extracting", x->u)) {
                x->aborted = 1;
                ok = 0;
            }
        }
    }
    free(ents);
    return ok;
}

int eng_exfat_extract_tree(const char *img_path, const char *dst_dir,
                           eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    exrd r;
    if (!exrd_open(&r, img_path)) {
        snprintf(err, errcap, "not an exFAT image");
        return 0;
    }
    /* ایمیج بریده: خوشه‌ی ریشه باید داخل فایل باشد */
    uint64_t root_off = 0;
    exrd_cluster_off(&r, r.root_cl, &root_off);
    fseeko(r.f, 0, SEEK_END);
    long fsz = (long)ftell(r.f);
    if (fsz < 0 || root_off + 512 > (uint64_t)fsz) {
        fclose(r.f);
        snprintf(err, errcap, "truncated exFAT image");
        return 0;
    }
    uint64_t probe_len = 0;
    uint8_t *probe = read_dir_chain(&r, r.root_cl, &probe_len);
    free(probe);
    if (probe_len == 0) {
        fclose(r.f);
        snprintf(err, errcap, "truncated exFAT image (unreadable root directory)");
        return 0;
    }
    uint64_t total = 0;
    exfat_tree_total(&r, "", &total, 0);
    onix_mkdirs(dst_dir);
    {
        struct stat dst_st;
        if (stat(dst_dir, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
            snprintf(err, errcap, "destination is not a directory: %s", dst_dir);
            return 0;
        }
    }
    extree_t x;
    memset(&x, 0, sizeof(x));
    x.r = &r;
    x.dst = dst_dir;
    x.total = total;
    x.cb = cb;
    x.u = u;
    int ok = exfat_extract_rec(&x, "", 0);
    fclose(r.f);
    if (x.aborted) {
        snprintf(err, errcap, "cancelled");
        return 0;
    }
    if (!ok) {
        snprintf(err, errcap, "exFAT extract failed (corrupt or truncated image)");
        return 0;
    }
    return 1;
}
