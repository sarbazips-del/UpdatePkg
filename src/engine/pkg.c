/*
 * pkg.c — موتور PKG و PFS پلی‌استیشن ۵ (بازرسی / فهرست / استخراج / ساخت)
 *
 * پیاده‌سازی clean-room بر اساس سند فرمت PS5 PKG (third_party/PS5-PKG-FORMAT-SPEC.md)
 * و ساختارهای مستند ایمیج PFS. هیچ کدی کپی نشده؛ چیدمان‌ها از روی مشخصات نوشته شده‌اند.
 *
 * قابلیت‌ها:
 *  - eng_pkg_inspect  : خواندن سرآیند FIH (LE) و CNT (BE) — PKG واقعی و ساخته‌شده
 *  - eng_pkg_list_json: فهرست entryهای CNT + درخت فایل‌های PFS داخلی
 *  - eng_pkg_extract  : استخراج entryها و فایل‌های PFS (با پاس‌کد برای entryهای رمز‌شده)
 *  - eng_pkg_build    : ساخت PKG دیباگ با پروفایل مستند ONIX: [FIH 0x10000][PFS][CNT 0x80000][SI]
 *
 * نکته‌ی صداقت: PKGهای retail واقعی با کلیدهای سونی رمز/امضا شده‌اند که در هیچ ابزار
 * قانونی‌ای قابل توزیع نیستند؛ این موتور آن‌ها را «بازرسی و گزارش» می‌کند و ایمیج‌های
 * دیباگ/بدون‌رمز را کامل می‌خواند و می‌سازد. امضاهای RSA در پروفایل دیباگ صفر هستند.
 */
#include "engine.h"
#include "../onix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <ctype.h>

/* آمار آخرین build — برای پیام مرحله‌ای CLI */
static uint64_t g_last_maps = 0, g_last_dirs = 0;
static int g_last_excl = 0;
uint64_t eng_pkg_last_maps(void) { return g_last_maps; }
uint64_t eng_pkg_last_dirs(void) { return g_last_dirs; }
int      eng_pkg_last_excl(void) { return g_last_excl; }

/* از crypto.c */
void aes128_expand_key(const uint8_t key[16], uint8_t rk[176]);
void aes128_decrypt_block_rk(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]);

/* ---------- کمک‌های بایتی ---------- */
static uint16_t r16le(const uint8_t *p){return (uint16_t)(p[0]|(p[1]<<8));}
static uint32_t r32le(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static uint64_t r64le(const uint8_t *p){return (uint64_t)r32le(p)|((uint64_t)r32le(p+4)<<32);}
static uint32_t r32be(const uint8_t *p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static uint64_t r64be(const uint8_t *p){return ((uint64_t)r32be(p)<<32)|r32be(p+4);}
static void w16le(uint8_t *p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void w32le(uint8_t *p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
static void w64le(uint8_t *p,uint64_t v){w32le(p,(uint32_t)v);w32le(p+4,(uint32_t)(v>>32));}
static void w16be(uint8_t *p,uint16_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static void w32be(uint8_t *p,uint32_t v){p[0]=(uint8_t)(v>>24);p[1]=(uint8_t)(v>>16);p[2]=(uint8_t)(v>>8);p[3]=(uint8_t)v;}
static void w64be(uint8_t *p,uint64_t v){w32be(p,(uint32_t)(v>>32));w32be(p+4,(uint32_t)v);}

/* ---------- SHA-256 + HMAC-SHA256 ---------- */
static const uint32_t K256[64]={
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define ROR32(x,n) (((x)>>(n))|((x)<<(32-(n))))
typedef struct{uint32_t h[8];uint8_t buf[64];uint64_t len;size_t blen;} s256_ctx;
static void s256_block(s256_ctx*c,const uint8_t*p){
    uint32_t w[64],a,b,d,e,f,g,hh,h2,t1,t2;int i;
    for(i=0;i<16;i++)w[i]=((uint32_t)p[i*4]<<24)|((uint32_t)p[i*4+1]<<16)|((uint32_t)p[i*4+2]<<8)|p[i*4+3];
    for(;i<64;i++){uint32_t s0=ROR32(w[i-15],7)^ROR32(w[i-15],18)^(w[i-15]>>3),s1=ROR32(w[i-2],17)^ROR32(w[i-2],19)^(w[i-2]>>10);w[i]=w[i-16]+s0+w[i-7]+s1;}
    a=c->h[0];b=c->h[1];hh=c->h[2];d=c->h[3];e=c->h[4];f=c->h[5];g=c->h[6];h2=c->h[7];
    for(i=0;i<64;i++){
        t1=h2+(ROR32(e,6)^ROR32(e,11)^ROR32(e,25))+((e&f)^((~e)&g))+K256[i]+w[i];
        t2=(ROR32(a,2)^ROR32(a,13)^ROR32(a,22))+((a&b)^(a&hh)^(b&hh));
        h2=g;g=f;f=e;e=d+t1;d=hh;hh=b;b=a;a=t1+t2;
    }
    c->h[0]+=a;c->h[1]+=b;c->h[2]+=hh;c->h[3]+=d;c->h[4]+=e;c->h[5]+=f;c->h[6]+=g;c->h[7]+=h2;
}
static void s256_init(s256_ctx*c){c->h[0]=0x6a09e667;c->h[1]=0xbb67ae85;c->h[2]=0x3c6ef372;c->h[3]=0xa54ff53a;c->h[4]=0x510e527f;c->h[5]=0x9b05688c;c->h[6]=0x1f83d9ab;c->h[7]=0x5be0cd19;c->len=0;c->blen=0;}
static void s256_update(s256_ctx*c,const void*d,size_t n){const uint8_t*p=(const uint8_t*)d;c->len+=n;while(n){size_t k=64-c->blen;if(k>n)k=n;memcpy(c->buf+c->blen,p,k);c->blen+=k;p+=k;n-=k;if(c->blen==64){s256_block(c,c->buf);c->blen=0;}}}
static void s256_final(s256_ctx*c,uint8_t out[32]){uint64_t bits=c->len*8;uint8_t pad=0x80;s256_update(c,&pad,1);pad=0;while(c->blen!=56)s256_update(c,&pad,1);uint8_t L[8];for(int i=0;i<8;i++)L[i]=(uint8_t)(bits>>(56-8*i));s256_update(c,L,8);for(int i=0;i<8;i++){out[i*4]=(uint8_t)(c->h[i]>>24);out[i*4+1]=(uint8_t)(c->h[i]>>16);out[i*4+2]=(uint8_t)(c->h[i]>>8);out[i*4+3]=(uint8_t)c->h[i];}}
static void sha256_buf(const void*d,size_t n,uint8_t out[32]){s256_ctx c;s256_init(&c);s256_update(&c,d,n);s256_final(&c,out);}
static void hmac_sha256(const uint8_t*key,size_t klen,const uint8_t*msg,size_t mlen,uint8_t out[32]){
    uint8_t k[64]={0},x[64],op[32];s256_ctx c;
    if(klen>64)sha256_buf(key,klen,k);else memcpy(k,key,klen);
    for(int i=0;i<64;i++)x[i]=k[i]^0x36;
    s256_init(&c);s256_update(&c,x,64);s256_update(&c,msg,mlen);s256_final(&c,op);
    for(int i=0;i<64;i++)x[i]=k[i]^0x5c;
    s256_init(&c);s256_update(&c,x,64);s256_update(&c,op,32);s256_final(&c,out);
}
static void sha3_buf(const void*d,size_t n,uint8_t out[32]){sha3_256(d,n,out);}

/* AES-128-CBC decrypt (بدون padding) — برای entryهای رمز‌شده‌ی CNT */
static void aes128_cbc_decrypt(const uint8_t key[16], const uint8_t iv[16], uint8_t *data, size_t len){
    uint8_t rk[176], prev[16], blk[16];
    aes128_expand_key(key, rk);
    memcpy(prev, iv, 16);
    for (size_t off = 0; off + 16 <= len; off += 16) {
        memcpy(blk, data + off, 16);
        aes128_decrypt_block_rk(rk, blk, data + off);
        for (int i = 0; i < 16; i++) data[off + i] ^= prev[i];
        memcpy(prev, blk, 16);
    }
}

/* ---------- CRC-32 (IEEE، برای ZIP) و CRC-32C (کاستانیولی، برای SI) ---------- */
static uint32_t crc32_tab[256], crc32c_tab[256];
static void crc_init(void){
    for(uint32_t i=0;i<256;i++){
        uint32_t c=i; for(int k=0;k<8;k++) c=(c&1)?(0xEDB88320u^(c>>1)):(c>>1); crc32_tab[i]=c;
        c=i;       for(int k=0;k<8;k++) c=(c&1)?(0x82F63B78u^(c>>1)):(c>>1); crc32c_tab[i]=c;
    }
}
static uint32_t crc32_ieee(const uint8_t*d,size_t n){uint32_t c=~0u;for(size_t i=0;i<n;i++)c=crc32_tab[(c^d[i])&0xff]^(c>>8);return ~c;}
static uint32_t crc32c_run(uint32_t c,const uint8_t*d,size_t n){c=~c;for(size_t i=0;i<n;i++)c=crc32c_tab[(c^d[i])&0xff]^(c>>8);return ~c;}

/* ---------- بافر رشدپذیر ---------- */
typedef struct { uint8_t *d; size_t len, cap; } buf_t;
static int buf_reserve(buf_t *b, size_t need){
    if (need <= b->cap) return 1;
    size_t nc = b->cap ? b->cap : 0x20000;
    while (nc < need) nc *= 2;
    uint8_t *nd = (uint8_t*)realloc(b->d, nc);
    if (!nd) return 0;
    memset(nd + b->cap, 0, nc - b->cap);
    b->d = nd; b->cap = nc;
    return 1;
}
static int buf_wr(buf_t *b, size_t off, const void *src, size_t n){
    if (!buf_reserve(b, off + n)) return 0;
    memcpy(b->d + off, src, n);
    if (off + n > b->len) b->len = off + n;
    return 1;
}

/* =====================================================================
 *                    PFS — ساخت ایمیج داخلی (بدون امضا/رمز)
 * ===================================================================== */
#define PFS_BS 0x10000u
#define INODE_D32_SZ 0xA8
#define PFS_MAGIC 20130315
#define INO_DIR  0x4000
#define INO_FILE 0x8000
#define INO_RX   0x16D
#define IFLG_READONLY 0x10
#define IFLG_INTERNAL 0x20000
#define DIRENT_MAX 280

typedef struct pnode {
    char name[256];
    int is_dir;
    struct pnode *parent;
    struct pnode **ch; int nch, chcap;
    uint32_t ino, start_block, blocks, nlink;
    uint64_t size;
    char *src;
    /* direntهای این پوشه */
    struct { uint32_t ino, type; char name[256]; } *de;
    int nde, decap;
} pnode;

static pnode *pn_new(const char *name, int is_dir){
    pnode *n = (pnode*)calloc(1, sizeof(pnode));
    snprintf(n->name, sizeof(n->name), "%s", name);
    n->is_dir = is_dir; n->nlink = 1;
    return n;
}
static void pn_add(pnode *p, pnode *c){
    if (p->nch == p->chcap) { p->chcap = p->chcap ? p->chcap*2 : 8; p->ch = (pnode**)realloc(p->ch, p->chcap*sizeof(pnode*)); }
    p->ch[p->nch++] = c; c->parent = p;
}
static void pn_addent(pnode *p, uint32_t ino, uint32_t type, const char *name){
    if (p->nde == p->decap) { p->decap = p->decap ? p->decap*2 : 8; p->de = realloc(p->de, (size_t)p->decap*sizeof(*p->de)); }
    p->de[p->nde].ino = ino; p->de[p->nde].type = type;
    snprintf(p->de[p->nde].name, sizeof(p->de[p->nde].name), "%s", name);
    p->nde++;
}
static int pn_cmp(const void *a, const void *b){
    const pnode *x=*(const pnode*const*)a, *y=*(const pnode*const*)b;
    return strcmp(x->name, y->name);
}
static void pn_free(pnode *n){ if(!n)return; for(int i=0;i<n->nch;i++) pn_free(n->ch[i]); free(n->ch); free(n->de); free(n->src); free(n); }

typedef struct { pnode **v; int n, cap; } pnlist;
static void pnl_add(pnlist *l, pnode *p){ if(l->n==l->cap){l->cap=l->cap?l->cap*2:64;l->v=(pnode**)realloc(l->v,(size_t)l->cap*sizeof(pnode*));} l->v[l->n++]=p; }

/* نام‌های sce_sys که به‌جای PFS وارد CNT می‌شوند (نگاشت مستند سند §2.3/§8.1) */
typedef struct { const char *name; uint32_t id; } sysmap;
static const sysmap SYSMAP[] = {
    {"license.dat",0x400},{"license.info",0x401},{"nptitle.dat",0x402},{"npbind.dat",0x403},
    {"selfinfo.dat",0x404},{"imageinfo.dat",0x406},{"target-deltainfo.dat",0x407},
    {"origin-deltainfo.dat",0x408},{"psreserved.dat",0x409},{"param.sfo",0x1000},
    {"playgo-chunk.dat",0x1001},{"playgo-chunk.sha",0x1002},{"playgo-manifest.xml",0x1003},
    {"pronunciation.xml",0x1004},{"pronunciation.sig",0x1005},{"pic1.png",0x1006},
    {"pubtoolinfo.dat",0x1007},{"shareparam.json",0x100B},{"shareoverlayimage.png",0x100C},
    {"save_data.png",0x100D},{"shareprivacyguardimage.png",0x100E},{"icon0.png",0x1200},
    {"pic0.png",0x1220},{"snd0.at9",0x1240},{"changeinfo/changeinfo.xml",0x1260},
    {"icon0.dds",0x1280},{"pic0.dds",0x12A0},{"pic1.dds",0x12C0},
    {"param.json",0x2000},{"playgo-hash-table.dat",0x2010},{"playgo-ficm.dat",0x2011},
    {NULL,0}
};
static const char *sysmap_name(uint32_t id){
    for(int i=0;SYSMAP[i].name;i++) if(SYSMAP[i].id==id) return SYSMAP[i].name;
    return NULL;
}
static int sysmap_lookup(const char *rel, uint32_t *id){
    for(int i=0;SYSMAP[i].name;i++) if(!strcmp(SYSMAP[i].name, rel)){ *id = SYSMAP[i].id; return 1; }
    int idx;
    if (sscanf(rel,"icon0_%2d.png",&idx)==1 && idx>=0 && idx<100){ *id = 0x1200u + (uint32_t)idx; return 1; }
    if (sscanf(rel,"icon0_%2d.dds",&idx)==1 && idx>=0 && idx<100){ *id = 0x1280u + (uint32_t)idx; return 1; }
    return 0;
}

/* فایل‌های sce_sys که به CNT می‌روند */
typedef struct { char rel[512]; char *src; uint32_t id; uint8_t *data; size_t len; } cntsrc;
typedef struct { cntsrc *v; int n, cap; } cntsrc_list;
static void cntsrc_add(cntsrc_list *l, const char *rel, const char *src, uint32_t id){
    if(l->n==l->cap){l->cap=l->cap?l->cap*2:16;l->v=(cntsrc*)realloc(l->v,(size_t)l->cap*sizeof(cntsrc));}
    cntsrc *c=&l->v[l->n++]; memset(c,0,sizeof(*c));
    snprintf(c->rel,sizeof(c->rel),"%s",rel); c->src=strdup(src); c->id=id;
}
static void cntsrc_free(cntsrc_list *l){ for(int i=0;i<l->n;i++){free(l->v[i].src);free(l->v[i].data);} free(l->v); memset(l,0,sizeof(*l)); }

static void scan_dir(pnode *node, const char *base, const char *rel, cntsrc_list *outer)
{
    char full[2048];
    if (rel[0]) snprintf(full,sizeof(full),"%s/%s",base,rel); else snprintf(full,sizeof(full),"%s",base);
    DIR *d = opendir(full);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name,".")||!strcmp(de->d_name,"..")) continue;
        char rel2[1024], full2[2048];
        if (rel[0]) snprintf(rel2,sizeof(rel2),"%s/%s",rel,de->d_name); else snprintf(rel2,sizeof(rel2),"%s",de->d_name);
        snprintf(full2,sizeof(full2),"%s/%s",base,rel2);
        struct stat st;
        if (stat(full2,&st)!=0) continue;
        if (S_ISDIR(st.st_mode)) {
            pnode *sub = pn_new(de->d_name, 1);
            pn_add(node, sub);
            scan_dir(sub, base, rel2, outer);
        } else if (S_ISREG(st.st_mode)) {
            if (!strncmp(rel2,"sce_sys/",8)) {
                uint32_t id;
                if (sysmap_lookup(rel2+8, &id)) { cntsrc_add(outer, rel2+8, full2, id); continue; }
            }
            pnode *f = pn_new(de->d_name, 0);
            f->src = strdup(full2);
            f->size = (uint64_t)st.st_size;
            pn_add(node, f);
        }
    }
    closedir(d);
    if (node->nch > 1) qsort(node->ch, (size_t)node->nch, sizeof(pnode*), pn_cmp);  /* ch==NULL وقتی خالی است؛ مرتب‌سازی ۰/۱ عضوی بی‌اثر */
}

static void full_path(const pnode *n, char *out, size_t cap){
    out[0] = 0;
    if (!n->parent) return;
    char tmp[1024]; tmp[0]=0;
    const pnode *chain[128]; int depth=0;
    for (const pnode *p = n; p && p->parent && depth < 128; p = p->parent) chain[depth++] = p;
    for (int i = depth-1; i >= 0; i--) {
        size_t l = strlen(tmp);
        snprintf(tmp+l, sizeof(tmp)-l, "/%s", chain[i]->name);
    }
    snprintf(out, cap, "%s", tmp);
}
static uint32_t fpt_hash(const char *s){
    uint32_t h = 0;
    /* ASCII-only upper-casing: a hash must be locale-independent, and the
     * FreeBSD ctype macro pulls in the _ThreadRuneLocale TLS variable which
     * the PS5 payload runtime does not provide. Identical to toupper() in
     * the "C" locale for every byte value. */
    for (const char *p = s; *p; p++) {
        uint32_t c = (uint8_t)*p;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        h = c + (31u * h);
    }
    return h;
}

/* ---------- نوشتن dirent ---------- */
static uint32_t dirent_entsize(uint32_t namelen){ uint32_t e = namelen + 17; if (e % 8) e += 8 - (e % 8); return e; }
static size_t write_dirent(buf_t *b, size_t off, uint32_t ino, uint32_t type, const char *name){
    uint32_t nl = (uint32_t)strlen(name);
    uint32_t es = dirent_entsize(nl);
    uint8_t rec[288]; memset(rec, 0, es);
    w32le(rec, ino); w32le(rec+4, type); w32le(rec+8, nl); w32le(rec+12, es);
    memcpy(rec+16, name, nl);
    buf_wr(b, off, rec, es);
    return es;
}

/* رکورد inode D32 */
typedef struct {
    uint16_t mode, nlink; uint32_t flags;
    uint64_t size, size_comp;
    uint32_t blocks; int32_t db[12];
} d32ino;
static void write_d32(buf_t *b, size_t off, const d32ino *n){
    uint8_t r[INODE_D32_SZ]; memset(r, 0, sizeof(r));
    w16le(r, n->mode); w16le(r+2, n->nlink); w32le(r+4, n->flags);
    w64le(r+8, n->size); w64le(r+16, n->size_comp);
    /* زمان‌ها (t1..t4 ثانیه + nsec) = صفر — خروجی تکرارپذیر */
    /* uid/gid/unk = صفر */
    w32le(r+88, n->blocks);
    for (int i = 0; i < 12; i++) w32le(r+92+4*i, (uint32_t)n->db[i]);
    /* ib[5] = صفر */
    buf_wr(b, off, r, sizeof(r));
}

typedef struct {
    uint32_t ino_count, dinode_blocks, ndblock;
    uint64_t image_size;
    uint32_t file_count, dir_count;
} pfs_build_result;

static uint32_t ceildiv(uint64_t a, uint64_t b){ return (uint32_t)(a / b + (a % b ? 1 : 0)); }

/* پیمایش درخت: ابتدا زیرپوشه‌های مستقیم، سپس بازگشتی، سپس فایل‌های مستقیم */
static void pn_collect(pnode *n, pnlist *dirs, pnlist *files){
    for (int i=0;i<n->nch;i++) if (n->ch[i]->is_dir) pnl_add(dirs, n->ch[i]);
    for (int i=0;i<n->nch;i++) if (n->ch[i]->is_dir) pn_collect(n->ch[i], dirs, files);
    for (int i=0;i<n->nch;i++) if (!n->ch[i]->is_dir) pnl_add(files, n->ch[i]);
}

/*
 * چیدمان PFS بدون امضا (مسیر مستند):
 *   بلوک0 سوپربلاک | بلوک‌های جدول inode | direntهای سوپرروت | جدول مسیر تخت |
 *   یک بلوک خالی | داده‌ی گره‌ها (uroot، پوشه‌ها، فایل‌ها)
 */
static int pfs_build(const char *src_dir, buf_t *out, cntsrc_list *outer, pfs_build_result *res,
                     eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    pnode *uroot = pn_new("uroot", 1);
    scan_dir(uroot, src_dir, "", outer);

    /* فهرست پوشه‌ها (بدون uroot) و فایل‌ها — پیمایش مرتب: ابتدا زیرپوشه‌ها سپس فایل‌ها */
    pnlist dirs={0}, files={0};
    pn_collect(uroot, &dirs, &files);

    /* شماره‌گذاری inode: 0=سوپرروت 1=flat_path_table 2=uroot سپس پوشه‌ها سپس فایل‌ها */
    uint32_t next_ino = 3;
    uroot->ino = 2; uroot->nlink = 3; uroot->size = PFS_BS; uroot->blocks = 1;
    for (int i=0;i<dirs.n;i++){
        pnode *d = dirs.v[i];
        d->ino = next_ino++;
        d->nlink = 2; d->size = PFS_BS; d->blocks = 1;
    }
    for (int i=0;i<files.n;i++){
        pnode *f = files.v[i];
        f->ino = next_ino++;
        f->nlink = 1;
        f->blocks = ceildiv(f->size, PFS_BS);
    }
    /* nlink والد‌ها و direntها */
    pn_addent(uroot, uroot->ino, 4, ".");
    pn_addent(uroot, uroot->ino, 5, "..");
    for (int i=0;i<dirs.n;i++){
        pnode *d = dirs.v[i];
        pn_addent(d, d->ino, 4, ".");
        pn_addent(d, d->parent->ino, 5, "..");
        pn_addent(d->parent, d->ino, 3, d->name);
        d->parent->nlink++;
    }
    for (int i=0;i<files.n;i++){
        pnode *f = files.v[i];
        pn_addent(f->parent, f->ino, 2, f->name);
    }
    uint32_t ino_count = next_ino;

    /* جدول مسیر تخت: برای همه‌ی پوشه‌ها و فایل‌ها (نه uroot) */
    typedef struct { uint32_t h, v; } fpte;
    fpte *fpt = (fpte*)calloc((size_t)(dirs.n + files.n + 1), sizeof(fpte));
    int nfpt = 0, collision = 0;
    for (int i=0;i<dirs.n + files.n;i++){
        pnode *n = (i < dirs.n) ? dirs.v[i] : files.v[i - dirs.n];
        char fp[1024]; full_path(n, fp, sizeof(fp));
        uint32_t h = fpt_hash(fp);
        fpt[nfpt].h = h;
        fpt[nfpt].v = n->ino | (n->is_dir ? 0x20000000u : 0u);
        nfpt++;
    }
    /* مرتب‌سازی بر اساس هش + تشخیص برخورد */
    for (int i=1;i<nfpt;i++){ fpte k=fpt[i]; int j=i-1; while(j>=0 && fpt[j].h>k.h){fpt[j+1]=fpt[j];j--;} fpt[j+1]=k; }
    for (int i=1;i<nfpt;i++) if (fpt[i].h == fpt[i-1].h) collision = 1;
    if (collision) {
        free(fpt); free(dirs.v); free(files.v); pn_free(uroot);
        snprintf(err, errcap, "flat-path hash collision between two file names (rename one of them)");
        return 0;
    }
    uint64_t fpt_size = (uint64_t)nfpt * 8;

    /* چیدمان بلوکی */
    uint32_t inodes_per_block = PFS_BS / INODE_D32_SZ;   /* 385 */
    uint32_t dinode_blocks = ceildiv(ino_count, inodes_per_block);
    uint32_t nd = 1;                                     /* بلوک 0 = سوپربلاک */
    uint32_t dinode_start = nd; nd += dinode_blocks;
    uint32_t superroot_start = nd; nd += 1;
    uint32_t fpt_start = nd; nd += 1;
    uint32_t fpt_blocks = fpt_size ? ceildiv(fpt_size, PFS_BS) : 0;
    for (uint32_t i = 1; i < fpt_blocks && i < 12; i++) nd++;
    nd += 1;                                             /* بلوک خالی پس از FPT */
    /* داده‌ی گره‌ها: uroot، پوشه‌ها، فایل‌ها */
    uroot->start_block = nd; nd += uroot->blocks;
    for (int i=0;i<dirs.n;i++){ dirs.v[i]->start_block = nd; nd += dirs.v[i]->blocks; }
    for (int i=0;i<files.n;i++){ files.v[i]->start_block = nd; nd += files.v[i]->blocks; }
    uint32_t ndblock = nd;
    uint64_t image_size = (uint64_t)ndblock * PFS_BS;

    if (!buf_reserve(out, (size_t)image_size)) { free(fpt); free(dirs.v); free(files.v); pn_free(uroot); snprintf(err,errcap,"out of memory"); return 0; }
    memset(out->d, 0, (size_t)image_size);
    out->len = (size_t)image_size;

    /* ---- سوپربلاک ---- */
    {
        uint8_t sb[0x400]; memset(sb, 0, sizeof(sb));
        w64le(sb+0x00, 2);            /* version */
        w64le(sb+0x08, PFS_MAGIC);    /* magic */
        w64le(sb+0x10, 0);            /* id */
        sb[0x18]=0; sb[0x19]=0; sb[0x1A]=1 /*readonly*/; sb[0x1B]=0;
        w16le(sb+0x1C, 0x0008);       /* mode: UnknownFlagAlwaysSet (بدون امضا/رمز) */
        w16le(sb+0x1E, 0);
        w32le(sb+0x20, PFS_BS);
        w32le(sb+0x24, 0);            /* nbackup */
        w64le(sb+0x28, 1);            /* nblock */
        w64le(sb+0x30, ino_count);    /* dinode count */
        w64le(sb+0x38, ndblock);      /* ndblock */
        w64le(sb+0x40, dinode_blocks);
        w64le(sb+0x48, 0);
        /* InodeBlockSig به‌شکل S64 در 0x50 */
        uint8_t *s64 = sb + 0x50;
        w16le(s64+0, 0); w16le(s64+2, 1); w32le(s64+4, IFLG_READONLY);
        w64le(s64+8, (uint64_t)dinode_blocks*PFS_BS);
        w64le(s64+16, (uint64_t)dinode_blocks*PFS_BS);
        /* زمان‌ها/uid/gid/unk = صفر */
        w64le(s64+88, (uint64_t)dinode_blocks);   /* Blocks (u64 در خواندن مرجع؛ u32+pad در نوشتن) */
        w32le(s64+88, dinode_blocks);              /* دقیقاً: u32 blocks + 4 بایت pad */
        w32le(s64+92, 0);
        for (int i=0;i<12;i++){
            uint8_t *e = s64 + 104 + i*40;
            /* sig صفر؛ block: */
            int64_t blk = 0;
            if (i == 0) blk = (int64_t)dinode_start;
            else if ((uint32_t)i < dinode_blocks) blk = -1;
            w64le(e+32, (uint64_t)blk);
        }
        /* ib[5] صفر */
        w32le(sb+0x368, 1);          /* UnknownIndex */
        buf_wr(out, 0, sb, sizeof(sb));
    }

    /* ---- جدول inode ---- */
    {
        size_t off = (size_t)dinode_start * PFS_BS;
        d32ino t;
        /* 0: سوپرروت */
        memset(&t,0,sizeof t); t.mode=INO_DIR|INO_RX; t.nlink=1; t.flags=IFLG_INTERNAL|IFLG_READONLY;
        t.size=PFS_BS; t.size_comp=PFS_BS; t.blocks=1; t.db[0]=(int32_t)superroot_start;
        write_d32(out, off, &t); off += INODE_D32_SZ;
        /* 1: flat_path_table */
        memset(&t,0,sizeof t); t.mode=INO_FILE|INO_RX; t.nlink=1; t.flags=IFLG_INTERNAL|IFLG_READONLY;
        t.size=fpt_size; t.size_comp=fpt_size; t.blocks=fpt_blocks?fpt_blocks:0; t.db[0]=(int32_t)fpt_start;
        for (uint32_t i=1;i<fpt_blocks && i<12;i++) t.db[i]=-1;
        write_d32(out, off, &t); off += INODE_D32_SZ;
        /* 2: uroot */
        memset(&t,0,sizeof t); t.mode=INO_DIR|INO_RX; t.nlink=(uint16_t)uroot->nlink; t.flags=IFLG_READONLY;
        t.size=PFS_BS; t.size_comp=PFS_BS; t.blocks=1; t.db[0]=(int32_t)uroot->start_block;
        write_d32(out, off, &t); off += INODE_D32_SZ;
        for (int i=0;i<dirs.n;i++){
            pnode *d = dirs.v[i];
            memset(&t,0,sizeof t); t.mode=INO_DIR|INO_RX; t.nlink=(uint16_t)d->nlink; t.flags=IFLG_READONLY;
            t.size=PFS_BS; t.size_comp=PFS_BS; t.blocks=1; t.db[0]=(int32_t)d->start_block;
            write_d32(out, off, &t); off += INODE_D32_SZ;
            if ((off % PFS_BS) > PFS_BS - INODE_D32_SZ) off += PFS_BS - (off % PFS_BS);
        }
        for (int i=0;i<files.n;i++){
            pnode *f = files.v[i];
            memset(&t,0,sizeof t); t.mode=INO_FILE|INO_RX; t.nlink=1; t.flags=IFLG_READONLY;
            t.size=f->size; t.size_comp=f->size; t.blocks=f->blocks; t.db[0]=(int32_t)f->start_block;
            for (uint32_t k=1;k<f->blocks && k<12;k++) t.db[k]=-1;
            write_d32(out, off, &t); off += INODE_D32_SZ;
            if ((off % PFS_BS) > PFS_BS - INODE_D32_SZ) off += PFS_BS - (off % PFS_BS);
        }
    }

    /* ---- direntهای سوپرروت ---- */
    {
        size_t off = (size_t)superroot_start * PFS_BS;
        off += write_dirent(out, off, 1, 2, "flat_path_table");
        off += write_dirent(out, off, 2, 3, "uroot");
    }

    /* ---- جدول مسیر تخت ---- */
    for (int i=0;i<nfpt;i++){
        uint8_t e[8]; w32le(e, fpt[i].h); w32le(e+4, fpt[i].v);
        buf_wr(out, (size_t)fpt_start*PFS_BS + (size_t)i*8, e, 8);
    }

    /* ---- داده‌ی گره‌ها ---- */
    {
        pnlist all={0};
        pnl_add(&all, uroot);
        for (int i=0;i<dirs.n;i++) pnl_add(&all, dirs.v[i]);
        for (int i=0;i<files.n;i++) pnl_add(&all, files.v[i]);
        uint64_t done = 0, total = 0;
        for (int i=0;i<files.n;i++) total += files.v[i]->size;
        for (int i=0;i<all.n;i++){
            pnode *n = all.v[i];
            size_t off = (size_t)n->start_block * PFS_BS;
            if (n->is_dir) {
                uint32_t cur = n->start_block;
                for (int k=0;k<n->nde;k++){
                    off += write_dirent(out, off, n->de[k].ino, n->de[k].type, n->de[k].name);
                    if ((off % PFS_BS) > PFS_BS - DIRENT_MAX) { cur++; off = (size_t)cur * PFS_BS; }
                }
            } else {
                FILE *f = fopen(n->src, "rb");
                if (!f) { free(all.v); free(fpt); free(dirs.v); free(files.v); pn_free(uroot); snprintf(err,errcap,"cannot read source file"); return 0; }
                if (n->size) {
                    if (fread(out->d + off, 1, (size_t)n->size, f) != (size_t)n->size) {
                        fclose(f); free(all.v); free(fpt); free(dirs.v); free(files.v); pn_free(uroot);
                        snprintf(err,errcap,"short read on source file"); return 0;
                    }
                }
                fclose(f);
                done += n->size;
                if (cb && !cb(done, total, "PFS: writing files", u)) {
                    free(all.v); free(fpt); free(dirs.v); free(files.v); pn_free(uroot);
                    snprintf(err,errcap,"cancelled"); return 0;
                }
            }
        }
        free(all.v);
    }

    res->ino_count = ino_count;
    res->dinode_blocks = dinode_blocks;
    res->ndblock = ndblock;
    res->image_size = image_size;
    res->file_count = (uint32_t)files.n;
    res->dir_count = (uint32_t)dirs.n;
    free(fpt); free(dirs.v); free(files.v); pn_free(uroot);
    return 1;
}

/* =====================================================================
 *                    PFS — خواندن (بدون امضا، D32)
 * ===================================================================== */
typedef struct {
    uint32_t bs, ino_count, dinode_blocks;
    uint16_t mode;
    int encrypted, signedf, is64;
    uint32_t dinode_start;
} pfs_hdr;

static int pfs_parse_header(const uint8_t *img, size_t len, pfs_hdr *h){
    if (len < 0x400) return 0;
    if (r64le(img) != 2 || r64le(img+8) != PFS_MAGIC) return 0;
    h->mode = r16le(img+0x1C);
    h->bs = r32le(img+0x20);
    if (h->bs < 0x1000 || h->bs > 0x200000 || (h->bs & (h->bs-1))) return 0;
    h->ino_count = (uint32_t)r64le(img+0x30);
    h->dinode_blocks = (uint32_t)r64le(img+0x40);
    h->encrypted = (h->mode & 0x4) != 0;
    h->signedf = (h->mode & 0x1) != 0;
    h->is64 = (h->mode & 0x2) != 0;
    h->dinode_start = 1;   /* مسیر بدون امضا: جدول inode از بلوک ۱ */
    return 1;
}

typedef struct {
    uint16_t mode, nlink; uint32_t flags;
    uint64_t size; uint32_t blocks; uint32_t start_block;
} ino_info;

static int pfs_read_inode(const uint8_t *img, size_t len, const pfs_hdr *h, uint32_t ino, ino_info *o){
    if (ino >= h->ino_count) return 0;
    uint32_t per = h->bs / INODE_D32_SZ;
    size_t off = (size_t)h->dinode_start * h->bs;
    /* هر بلوک فقط per اینود کامل جا می‌دهد */
    uint32_t blk = ino / per, idx = ino % per;
    off += (size_t)blk * h->bs + (size_t)idx * INODE_D32_SZ;
    if (off + INODE_D32_SZ > len) return 0;
    const uint8_t *r = img + off;
    o->mode = r16le(r); o->nlink = r16le(r+2); o->flags = r32le(r+4);
    o->size = r64le(r+8);
    o->blocks = r32le(r+88);
    o->start_block = r32le(r+92);
    return 1;
}

/* پیمایش درخت PFS از uroot؛ callback برای هر گره */
typedef int (*pfs_walk_cb)(const char *path, int is_dir, uint64_t size,
                           const uint8_t *data, void *u);
static int pfs_walk_dir(const uint8_t *img, size_t len, const pfs_hdr *h, uint32_t dir_ino,
                        const char *prefix, pfs_walk_cb cb, void *u, int depth)
{
    if (depth > 64) return 1;
    ino_info di;
    if (!pfs_read_inode(img, len, h, dir_ino, &di)) return 0;
    if (!di.start_block || (uint64_t)di.start_block * h->bs >= len) return 0;
    /* direntها را در بلوک‌های متوالی بخوان */
    uint64_t dsize = di.size ? di.size : h->bs;
    if (dsize > (uint64_t)len) dsize = len;
    uint64_t off = (uint64_t)di.start_block * h->bs;
    uint64_t end = off + dsize;
    while (off + 16 <= end && off + 16 <= len) {
        const uint8_t *r = img + off;
        uint32_t ino = r32le(r), type = r32le(r+4), nlen = r32le(r+8), esize = r32le(r+12);
        if (esize < 17 || esize > 512 || nlen > 255) break;
        char name[256];
        memcpy(name, r+16, nlen); name[nlen] = 0;
        if (type != 4 && type != 5) {
            char path[1024];
            snprintf(path, sizeof(path), "%s/%s", prefix, name);
            ino_info ci;
            if (pfs_read_inode(img, len, h, ino, &ci)) {
                if (type == 3) {
                    if (!cb(path, 1, 0, NULL, u)) return 0;
                    if (!pfs_walk_dir(img, len, h, ino, path, cb, u, depth+1)) return 0;
                } else if (type == 2) {
                    const uint8_t *data = NULL;
                    if (ci.start_block && (uint64_t)ci.start_block * h->bs + ci.size <= len)
                        data = img + (uint64_t)ci.start_block * h->bs;
                    if (!cb(path, 0, ci.size, data, u)) return 0;
                }
            }
        }
        off += esize;
        if ((off % h->bs) > h->bs - DIRENT_MAX) off += h->bs - (off % h->bs);
    }
    return 1;
}

/* uroot را از direntهای سوپرروت پیدا کن */
static int pfs_find_uroot(const uint8_t *img, size_t len, const pfs_hdr *h, uint32_t *uroot_ino){
    ino_info sr;
    if (!pfs_read_inode(img, len, h, 0, &sr)) return 0;
    uint64_t off = (uint64_t)sr.start_block * h->bs;
    if (!sr.start_block || off >= len) return 0;
    for (int guard = 0; guard < 16 && off + 16 <= len; guard++) {
        const uint8_t *r = img + off;
        uint32_t ino = r32le(r), type = r32le(r+4), nlen = r32le(r+8), esize = r32le(r+12);
        if (esize < 17 || esize > 512 || nlen > 255) break;
        char name[256]; memcpy(name, r+16, nlen); name[nlen] = 0;
        if (type == 3 && !strcmp(name, "uroot")) { *uroot_ino = ino; return 1; }
        off += esize;
    }
    return 0;
}

/* =====================================================================
 *                        CNT — خواندن سرآیند و entryها
 * ===================================================================== */
typedef struct {
    uint32_t id, name_off, flags1, flags2, data_off, data_size;
} cnt_entry;

typedef struct {
    uint64_t cnt_off, cnt_size;      /* محل کانتینر در فایل */
    uint32_t entry_count, entry_table_off;
    uint64_t body_offset, body_size;
    uint64_t pfs_image_offset, pfs_image_size, package_size;
    uint32_t drm_type, content_type;
    char content_id[48];
    uint8_t image_seed[16];
    cnt_entry *ents;
    char *names; size_t names_len;
} cnt_info;

static void cnt_free(cnt_info *c){ free(c->ents); free(c->names); memset(c,0,sizeof(*c)); }

static int cnt_parse(const uint8_t *base, size_t avail, uint64_t cnt_off, cnt_info *c)
{
    memset(c, 0, sizeof(*c));
    if (cnt_off + 0x5A0 > avail) return 0;
    const uint8_t *p = base + cnt_off;
    if (p[0] != 0x7F || p[1] != 'C' || p[2] != 'N' || p[3] != 'T') return 0;
    c->cnt_off = cnt_off;
    c->entry_count = r32be(p+0x10);
    c->entry_table_off = r32be(p+0x18);
    c->body_offset = r64be(p+0x20);
    c->body_size = r64be(p+0x28);
    memcpy(c->content_id, p+0x40, 36); c->content_id[36] = 0;
    c->drm_type = r32be(p+0x70);
    c->content_type = r32be(p+0x74);
    c->pfs_image_offset = r64be(p+0x410);
    c->pfs_image_size = r64be(p+0x418);
    c->package_size = r64be(p+0x430);
    memcpy(c->image_seed, p+0x4A0, 16);
    if (c->entry_count > 4096 || c->entry_table_off < 0x5A0 || c->entry_table_off > 0x100000) return 0;
    if (cnt_off + c->entry_table_off + (uint64_t)c->entry_count*0x20 > avail) return 0;
    c->ents = (cnt_entry*)calloc(c->entry_count ? c->entry_count : 1, sizeof(cnt_entry));
    for (uint32_t i = 0; i < c->entry_count; i++) {
        const uint8_t *r = p + c->entry_table_off + (size_t)i*0x20;
        c->ents[i].id = r32be(r);
        c->ents[i].name_off = r32be(r+4);
        c->ents[i].flags1 = r32be(r+8);
        c->ents[i].flags2 = r32be(r+12);
        c->ents[i].data_off = r32be(r+16);
        c->ents[i].data_size = r32be(r+20);
    }
    /* جدول نام‌ها (entry 0x200) */
    for (uint32_t i = 0; i < c->entry_count; i++) {
        if (c->ents[i].id == 0x200 && c->ents[i].data_size && c->ents[i].data_size < 0x100000 &&
            cnt_off + c->ents[i].data_off + c->ents[i].data_size <= avail) {
            c->names_len = c->ents[i].data_size;
            c->names = (char*)malloc(c->names_len + 1);
            memcpy(c->names, p + c->ents[i].data_off, c->names_len);
            c->names[c->names_len] = 0;
            break;
        }
    }
    return 1;
}

static const char *cnt_entry_name(const cnt_info *c, uint32_t i){
    static char hexbuf[16];
    if (c->ents[i].id == 0x200) return ".entry_names";
    /* entryهای بی‌نام ساختاری */
    switch (c->ents[i].id) {
        case 0x1: return ".digests";
        case 0x10: return ".entry_keys";
        case 0x20: return ".image_key";
        case 0x80: return ".general_digests";
        case 0x100: return ".metas";
        case 0x40A: return "imagedigs.dat";
    }
    if (c->names && c->ents[i].name_off < c->names_len && c->names[c->ents[i].name_off])
        return c->names + c->ents[i].name_off;
    const char *n = sysmap_name(c->ents[i].id);
    if (n) return n;
    snprintf(hexbuf, sizeof(hexbuf), "entry_%08x", c->ents[i].id);
    return hexbuf;
}

/* ---------- تشخیص نوع فایل ---------- */
#define PKG_T_NONE 0
#define PKG_T_FIH  1
#define PKG_T_CNT  2
#define PKG_T_PFS  3

typedef struct {
    int type;
    uint64_t pfs_off, pfs_size, cnt_off, cnt_size;
    int debug_signed_byte;
    uint8_t game_digest[32];
} pkg_layout;

static int pkg_detect(const uint8_t *d, size_t len, pkg_layout *L){
    memset(L, 0, sizeof(*L));
    if (len >= 0x5A0 && d[0]==0x7F && d[1]=='F' && d[2]=='I' && d[3]=='H') {
        L->type = PKG_T_FIH;
        L->debug_signed_byte = d[5];
        L->pfs_off = r64le(d+0x10);
        L->pfs_size = r64le(d+0x18);
        L->cnt_off = r64le(d+0x58);
        L->cnt_size = r64le(d+0xA0);
        memcpy(L->game_digest, d+0x30, 32);
        if (L->pfs_off > len || L->cnt_off > len) return 0;
        return 1;
    }
    if (len >= 0x5A0 && d[0]==0x7F && d[1]=='C' && d[2]=='N' && d[3]=='T') {
        L->type = PKG_T_CNT;
        cnt_info c;
        if (!cnt_parse(d, len, 0, &c)) return 0;
        L->cnt_off = 0; L->cnt_size = len;
        L->pfs_off = c.pfs_image_offset; L->pfs_size = c.pfs_image_size;
        cnt_free(&c);
        return 1;
    }
    if (len >= 0x400 && r64le(d)==2 && r64le(d+8)==PFS_MAGIC) {
        L->type = PKG_T_PFS;
        L->pfs_off = 0; L->pfs_size = len;
        return 1;
    }
    return 0;
}

/* خواندن کل فایل در حافظه (برای فایل‌های کوچک/متوسط) */
static uint8_t *read_whole(const char *path, size_t *outlen){
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseeko(f, 0, SEEK_END);
    off_t sz = ftello(f);
    fseeko(f, 0, SEEK_SET);
    if (sz <= 0 || (uint64_t)sz > (uint64_t)2*1024*1024*1024) { fclose(f); return NULL; }
    uint8_t *d = (uint8_t*)malloc((size_t)sz);
    if (!d) { fclose(f); return NULL; }
    if (fread(d, 1, (size_t)sz, f) != (size_t)sz) { free(d); fclose(f); return NULL; }
    fclose(f);
    *outlen = (size_t)sz;
    return d;
}

/* استخراج فیلد ساده از param.json (برای title/version) */
static int json_get(const char *json, const char *key, char *out, size_t cap){
    char pat[64]; snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return 0;
    p++;
    size_t k = 0;
    while (*p && *p != '"' && k + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        out[k++] = *p++;
    }
    out[k] = 0;
    return 1;
}

/* =====================================================================
 *                             API عمومی
 * ===================================================================== */

int eng_pkg_inspect(const char *pkg_path, eng_pkg_info *out, char *err, size_t errcap)
{
    memset(out, 0, sizeof(*out));
    size_t len = 0;
    uint8_t *d = read_whole(pkg_path, &len);
    if (!d) { snprintf(err, errcap, "cannot read file"); return 0; }
    pkg_layout L;
    if (!pkg_detect(d, len, &L)) { free(d); snprintf(err, errcap, "not a PS5 PKG (bad magic)"); return 0; }
    out->valid = 1;
    out->pfs_off = L.pfs_off; out->pfs_size = L.pfs_size;
    out->cnt_off = L.cnt_off; out->cnt_size = L.cnt_size;
    if (L.type == PKG_T_FIH) {
        out->encrypted = 0;
        out->entry_count = -1;
        cnt_info c;
        if (L.cnt_size && cnt_parse(d, len, L.cnt_off, &c)) {
            snprintf(out->content_id, sizeof(out->content_id), "%s", c.content_id);
            out->entry_count = (int)c.entry_count;
            cnt_free(&c);
        }
        /* وضعیت رمزنگاری PFS */
        if (L.pfs_off + 0x400 <= len) {
            pfs_hdr ph;
            if (pfs_parse_header(d + L.pfs_off, (size_t)(len - L.pfs_off), &ph))
                out->encrypted = ph.encrypted;
        }
    } else if (L.type == PKG_T_CNT) {
        cnt_info c;
        if (cnt_parse(d, len, 0, &c)) {
            snprintf(out->content_id, sizeof(out->content_id), "%s", c.content_id);
            out->entry_count = (int)c.entry_count;
            cnt_free(&c);
        }
    } else {
        pfs_hdr ph;
        if (pfs_parse_header(d, len, &ph)) out->encrypted = ph.encrypted;
        out->entry_count = -1;
    }
    /* title_id از content_id: «UPxxxx-YYYYY_00-...» → ۹ کاراکتر اول بخش دوم */
    if (out->content_id[0]) {
        const char *dash = strchr(out->content_id, '-');
        if (dash) {
            size_t k = 0; dash++;
            while (dash[k] && dash[k] != '_' && k + 1 < sizeof(out->title_id)) { out->title_id[k] = dash[k]; k++; }
            out->title_id[k] = 0;
        }
        /* param.json برای نام و نسخه */
        cnt_info c;
        uint64_t coff = (L.type == PKG_T_CNT) ? 0 : L.cnt_off;
        if ((L.type == PKG_T_CNT || (L.type == PKG_T_FIH && L.cnt_size)) && cnt_parse(d, len, coff, &c)) {
            for (uint32_t i = 0; i < c.entry_count; i++) {
                if (c.ents[i].id == 0x2000 && !(c.ents[i].flags1 & 0x80000000) &&
                    coff + c.ents[i].data_off + c.ents[i].data_size <= len && c.ents[i].data_size < 65536) {
                    char *pj = (char*)malloc(c.ents[i].data_size + 1);
                    memcpy(pj, d + coff + c.ents[i].data_off, c.ents[i].data_size);
                    pj[c.ents[i].data_size] = 0;
                    char tn[128] = "", cv[16] = "", dl[16] = "";
                    if (json_get(pj, "titleName", tn, sizeof(tn))) snprintf(out->title_name, sizeof(out->title_name), "%s", tn);
                    if (json_get(pj, "contentVersion", cv, sizeof(cv))) snprintf(out->content_version, sizeof(out->content_version), "%s", cv);
                    /* localizedParameters.defaultLanguage — شاهد: param بسته‌ی PPSA01959 */
                    if (json_get(pj, "defaultLanguage", dl, sizeof(dl))) snprintf(out->default_lang, sizeof(out->default_lang), "%s", dl);
                    free(pj);
                    break;
                }
            }
            cnt_free(&c);
        }
    }
    free(d);
    return 1;
}

/* --- list --- */
typedef struct { char *buf; size_t cap, used; int first; } jsb;
static void jsb_add(jsb *j, const char *s){ size_t l = strlen(s); if (j->used + l + 1 < j->cap) { memcpy(j->buf + j->used, s, l + 1); j->used += l; } }
static void jsb_esc(jsb *j, const char *s){ char e[1024]; onix_json_escape(s, e, sizeof(e)); jsb_add(j, e); }

typedef struct { jsb *j; uint64_t files, bytes; } list_ctx;
static int list_cb(const char *path, int is_dir, uint64_t size, const uint8_t *data, void *u){
    (void)data;
    list_ctx *lc = (list_ctx*)u;
    char num[64];
    if (!lc->j->first) jsb_add(lc->j, ",");
    lc->j->first = 0;
    jsb_add(lc->j, "{\"p\":\""); jsb_esc(lc->j, path);
    jsb_add(lc->j, is_dir ? "\",\"d\":true}" : "\",\"d\":false,\"s\":");
    if (!is_dir) { snprintf(num, sizeof(num), "%llu}", (unsigned long long)size); jsb_add(lc->j, num); }
    if (!is_dir) { lc->files++; lc->bytes += size; }
    return 1;
}

int eng_pkg_list_json(const char *pkg_path, char *buf, size_t cap)
{
    size_t len = 0;
    uint8_t *d = read_whole(pkg_path, &len);
    if (!d) { snprintf(buf, cap, "{\"ok\":false,\"error\":\"cannot read file\"}"); return 0; }
    pkg_layout L;
    if (!pkg_detect(d, len, &L)) { free(d); snprintf(buf, cap, "{\"ok\":false,\"error\":\"not a PS5 PKG\"}"); return 0; }
    jsb j = { buf, cap, 0, 1 };
    jsb_add(&j, "{\"ok\":true,\"type\":");
    jsb_add(&j, L.type==PKG_T_FIH?"\"FIH\"":L.type==PKG_T_CNT?"\"CNT\"":"\"PFS\"");
    jsb_add(&j, ",\"content_id\":\"");
    char cid[48] = "";
    cnt_info c; int has_cnt = 0;
    uint64_t coff = (L.type == PKG_T_CNT) ? 0 : L.cnt_off;
    if (L.type != PKG_T_PFS && (L.type == PKG_T_CNT || L.cnt_size) && cnt_parse(d, len, coff, &c)) {
        has_cnt = 1;
        snprintf(cid, sizeof(cid), "%s", c.content_id);
    }
    jsb_esc(&j, cid);
    char num[128];
    snprintf(num, sizeof(num), "\",\"pfs_offset\":%llu,\"pfs_size\":%llu,",
             (unsigned long long)L.pfs_off, (unsigned long long)L.pfs_size);
    jsb_add(&j, num);
    if (L.type == PKG_T_FIH) {
        snprintf(num, sizeof(num), "\"finalized\":\"%s\",", L.debug_signed_byte ? "retail" : "debug");
        jsb_add(&j, num);
    }
    /* entryها */
    jsb_add(&j, "\"entries\":[");
    if (has_cnt) {
        for (uint32_t i = 0; i < c.entry_count; i++) {
            if (i) jsb_add(&j, ",");
            snprintf(num, sizeof(num), "{\"id\":%u,\"name\":\"", c.ents[i].id);
            jsb_add(&j, num);
            jsb_esc(&j, cnt_entry_name(&c, i));
            snprintf(num, sizeof(num), "\",\"size\":%u,\"encrypted\":%s}",
                     c.ents[i].data_size, (c.ents[i].flags1 & 0x80000000) ? "true" : "false");
            jsb_add(&j, num);
        }
    }
    jsb_add(&j, "]");
    /* PFS داخلی */
    if (L.pfs_off + 0x400 <= len) {
        pfs_hdr ph;
        if (pfs_parse_header(d + L.pfs_off, (size_t)(len - L.pfs_off), &ph)) {
            snprintf(num, sizeof(num), ",\"pfs\":{\"block_size\":%u,\"inodes\":%u,\"encrypted\":%s,\"signed\":%s,\"files\":[",
                     ph.bs, ph.ino_count, ph.encrypted?"true":"false", ph.signedf?"true":"false");
            jsb_add(&j, num);
            if (!ph.encrypted && !ph.signedf && !ph.is64) {
                uint32_t ui;
                list_ctx lc = { &j, 0, 0 };
                j.first = 1;
                if (pfs_find_uroot(d + L.pfs_off, (size_t)(len - L.pfs_off), &ph, &ui))
                    pfs_walk_dir(d + L.pfs_off, (size_t)(len - L.pfs_off), &ph, ui, "", list_cb, &lc, 0);
            }
            jsb_add(&j, "]}");
        } else {
            jsb_add(&j, ",\"pfs\":null");
        }
    }
    jsb_add(&j, "}");
    if (has_cnt) cnt_free(&c);
    free(d);
    return 1;
}

/* --- extract --- */
static int mkparent(const char *path){
    char tmp[2048]; snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *q = tmp + 1; *q; q++) {
        if (*q == '/') { *q = 0; mkdir(tmp, 0777); *q = '/'; }
    }
    return 0;
}

typedef struct { const char *dst; uint64_t nfiles, nbytes; eng_progress_cb cb; void *u; int aborted; int failed; } ext_ctx;
static int extract_cb(const char *path, int is_dir, uint64_t size, const uint8_t *data, void *u){
    ext_ctx *ec = (ext_ctx*)u;
    char out[2048];
    snprintf(out, sizeof(out), "%s%s", ec->dst, path);
    if (is_dir) { onix_mkdirs(out); return 1; }
    if (size && !data) return 1;
    mkparent(out);
    FILE *f = fopen(out, "wb");
    if (!f) { ec->failed = 1; return 0; }
    if (size) fwrite(data, 1, (size_t)size, f);
    fclose(f);
    ec->nfiles++; ec->nbytes += size;
    if (ec->cb && !ec->cb(ec->nbytes, ec->nbytes, "PFS: extracting", ec->u)) {
        ec->aborted = 1;
        return 0;
    }
    return 1;
}

/* ComputeKeys: H( H(index BE4) || H(content_id padded48) || passcode ) با H=SHA3 یا SHA256 */
static void compute_keys(const char *content_id, const char *passcode, uint32_t index, int use_sha3, uint8_t out[32])
{
    uint8_t idx_be[4] = {(uint8_t)(index>>24),(uint8_t)(index>>16),(uint8_t)(index>>8),(uint8_t)index};
    uint8_t cid48[48]; memset(cid48, 0, 48); memcpy(cid48, content_id, strlen(content_id) > 48 ? 48 : strlen(content_id));
    uint8_t h1[32], h2[32], data[96];
    if (use_sha3) { sha3_buf(idx_be,4,h1); sha3_buf(cid48,48,h2); }
    else { sha256_buf(idx_be,4,h1); sha256_buf(cid48,48,h2); }
    memcpy(data, h1, 32); memcpy(data+32, h2, 32);
    memcpy(data+64, passcode, 32);
    if (use_sha3) sha3_buf(data, 96, out); else sha256_buf(data, 96, out);
}

int eng_pkg_extract(const char *pkg_path, const char *dst_dir, const char *passcode,
                    eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    size_t len = 0;
    uint8_t *d = read_whole(pkg_path, &len);
    if (!d) { snprintf(err, errcap, "cannot read file"); return 0; }
    pkg_layout L;
    if (!pkg_detect(d, len, &L)) { free(d); snprintf(err, errcap, "not a PS5 PKG"); return 0; }
    onix_mkdirs(dst_dir);
    int wf_fail = 0;
    {
        struct stat dst_st;
        if (stat(dst_dir, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
            free(d);   /* audit ایمنی: نشت بافر فایل در مسیر خطا (ASan) */
            snprintf(err, errcap, "destination is not a directory: %s", dst_dir);
            return 0;
        }
    }
    const char *pass = (passcode && strlen(passcode) == 32) ? passcode : NULL;

    uint64_t coff = (L.type == PKG_T_CNT) ? 0 : L.cnt_off;
    /* ۱) entryهای CNT */
    if (L.type != PKG_T_PFS && (L.type == PKG_T_CNT || L.cnt_size)) {
        cnt_info c;
        if (cnt_parse(d, len, coff, &c)) {
            for (uint32_t i = 0; i < c.entry_count; i++) {
                if (c.ents[i].id == 0x200) continue;   /* جدول نام‌ها */
                uint32_t doff = c.ents[i].data_off, dsz = c.ents[i].data_size;
                if ((uint64_t)coff + doff + dsz > len) continue;
                const char *name = cnt_entry_name(&c, i);
                char outp[2048];
                if (name[0] == '.') snprintf(outp, sizeof(outp), "%s/.pkg_entries/%s", dst_dir, name + 1);
                else snprintf(outp, sizeof(outp), "%s/sce_sys/%s", dst_dir, name);
                mkparent(outp);
                uint8_t *payload = (uint8_t*)malloc(dsz ? dsz : 1);
                memcpy(payload, d + coff + doff, dsz);
                if (c.ents[i].flags1 & 0x80000000) {
                    if (pass && strlen(c.content_id) == 36) {
                        /* رمزگشایی CBC طبق قرارداد مستند */
                        uint8_t meta[32] = {0};
                        w32be(meta, c.ents[i].id); w32be(meta+16, doff); w32be(meta+20, dsz);
                        uint32_t kidx = (c.ents[i].flags2 & 0xF000) >> 12;
                        uint8_t pk[32], tmp[32], ivk[32];
                        compute_keys(c.content_id, pass, kidx, 0, pk);
                        memcpy(tmp, meta, 32);
                        uint8_t cat[64]; memcpy(cat, tmp, 32); memcpy(cat+32, pk, 32);
                        sha256_buf(cat, 64, ivk);
                        aes128_cbc_decrypt(ivk+16, ivk, payload, dsz);
                    } else {
                        free(payload);
                        continue;   /* بدون پاس‌کد، entry رمز‌شده رد می‌شود */
                    }
                }
                FILE *f = fopen(outp, "wb");
                if (f) { if (dsz) fwrite(payload, 1, dsz, f); fclose(f); }
                else wf_fail = 1;
                free(payload);
            }
            cnt_free(&c);
        }
    }
    /* ۲) فایل‌های PFS */
    if (L.pfs_off + 0x400 <= len) {
        pfs_hdr ph;
        if (pfs_parse_header(d + L.pfs_off, (size_t)(len - L.pfs_off), &ph)) {
            if (ph.encrypted || ph.signedf || ph.is64) {
                free(d);
                snprintf(err, errcap,
                    "PFS image is %s%s%s — its file list was reported, but extraction needs debug keys "
                    "(encrypted/signed retail images cannot be decrypted without console keys)",
                    ph.signedf ? "signed " : "", ph.is64 ? "64-bit " : "", ph.encrypted ? "AES-XTS encrypted" : "");
                /* entryهای CNT استخراج شده‌اند؛ خطا گزارش می‌شود ولی کار انجام‌شده باقی می‌ماند */
                return 0;
            }
            uint32_t ui;
            ext_ctx ec = { dst_dir, 0, 0, cb, u, 0, 0 };
            if (pfs_find_uroot(d + L.pfs_off, (size_t)(len - L.pfs_off), &ph, &ui)) {
                pfs_walk_dir(d + L.pfs_off, (size_t)(len - L.pfs_off), &ph, ui, "", extract_cb, &ec, 0);
                if (ec.aborted) {
                    free(d);
                    snprintf(err, errcap, "cancelled");
                    return 0;
                }
                if (ec.failed) {
                    free(d);
                    snprintf(err, errcap, "some files could not be written");
                    return 0;
                }
            }
        }
    }
    if (wf_fail) {
        free(d);
        snprintf(err, errcap, "some entries could not be written");
        return 0;
    }
    free(d);
    return 1;
}

/* =====================================================================
 *                        ساخت PKG دیباگ (پروفایل ONIX)
 * ===================================================================== */
#define CNT_BLOB_SIZE   0x80000u
#define FIH_REGION      0x10000u
#define CNT_BODY_OFF    0x2000u

typedef struct {
    uint32_t id; char name[128];
    uint8_t *data; uint32_t size;
    uint32_t name_off;    /* آفست در جدول نام‌ها */
    uint32_t data_off;    /* آفست در blob */
} bent;
typedef struct { bent *v; int n, cap; } bent_list;
static bent *bent_add(bent_list *l, uint32_t id, const char *name, const uint8_t *data, uint32_t size){
    if (l->n == l->cap) { l->cap = l->cap ? l->cap*2 : 16; l->v = (bent*)realloc(l->v, (size_t)l->cap*sizeof(bent)); }
    bent *e = &l->v[l->n++];
    memset(e, 0, sizeof(*e));
    e->id = id;
    if (name) snprintf(e->name, sizeof(e->name), "%s", name);
    e->size = size;
    if (size) { e->data = (uint8_t*)malloc(size); memcpy(e->data, data, size); }
    return e;
}
static int bent_cmp(const void *a, const void *b){
    const bent *x=(const bent*)a, *y=(const bent*)b;
    return x->id < y->id ? -1 : x->id > y->id ? 1 : 0;
}

/* نوشتن ZIP فقط-STORED (برای سگمنت SI) */
typedef struct { char name[256]; uint32_t crc, size, off; } zmember;
static int zip_stored_write(const char *path, zmember *m, int nm, buf_t *payloads, char *err, size_t errcap)
{
    FILE *f = fopen(path, "wb");
    if (!f) { snprintf(err, errcap, "cannot create SI zip"); return 0; }
    uint32_t *offs = (uint32_t*)calloc((size_t)nm, 4);
    for (int i = 0; i < nm; i++) {
        offs[i] = (uint32_t)ftello(f);
        uint8_t h[30]; memset(h, 0, sizeof(h));
        w32le(h, 0x04034b50); w16le(h+4, 20); w16le(h+12, 0);   /* STORED */
        w32le(h+14, m[i].crc); w32le(h+18, m[i].size); w32le(h+22, m[i].size);
        w16le(h+26, (uint16_t)strlen(m[i].name));
        fwrite(h, 1, 30, f);
        fwrite(m[i].name, 1, strlen(m[i].name), f);
        if (m[i].size) fwrite(payloads[i].d, 1, m[i].size, f);
    }
    uint32_t cd_off = (uint32_t)ftello(f);
    for (int i = 0; i < nm; i++) {
        uint8_t h[46]; memset(h, 0, sizeof(h));
        w32le(h, 0x02014b50); w16le(h+4, 20); w16le(h+6, 20);
        w32le(h+16, m[i].crc); w32le(h+20, m[i].size); w32le(h+24, m[i].size);
        w16le(h+28, (uint16_t)strlen(m[i].name));
        w32le(h+42, offs[i]);
        fwrite(h, 1, 46, f);
        fwrite(m[i].name, 1, strlen(m[i].name), f);
    }
    uint32_t cd_size = (uint32_t)ftello(f) - cd_off;
    uint8_t e[22]; memset(e, 0, sizeof(e));
    w32le(e, 0x06054b50); w16le(e+8, (uint16_t)nm); w16le(e+10, (uint16_t)nm);
    w32le(e+12, cd_size); w32le(e+16, cd_off);
    fwrite(e, 1, 22, f);
    free(offs);
    fclose(f);
    return 1;
}

int eng_pkg_build(const char *src_dir, const char *out_path, const char *content_id,
                  const char *passcode, eng_progress_cb cb, void *u, char *err, size_t errcap)
{
    crc_init();
    /* اعتبارسنجی ورودی‌ها */
    struct stat st;
    if (stat(src_dir, &st) != 0 || !S_ISDIR(st.st_mode)) { snprintf(err, errcap, "source folder not found"); return 0; }
    char cid[48], pass[40];
    if (content_id && content_id[0]) snprintf(cid, sizeof(cid), "%s", content_id);
    else snprintf(cid, sizeof(cid), "UP9999-ONIX00001_00-ONIXHUBAPP000000");
    if (strlen(cid) != 36) { snprintf(err, errcap, "content_id must be exactly 36 characters (e.g. UP9999-ONIX00001_00-ONIXHUBAPP000000)"); return 0; }
    if (passcode && strlen(passcode) == 32) snprintf(pass, sizeof(pass), "%s", passcode);
    else snprintf(pass, sizeof(pass), "00000000000000000000000000000000");
    /* فقط کاراکترهای مجاز content_id */
    for (size_t i = 0; i < 36; i++) {
        char ch = cid[i];
        if (!((ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='_'||ch=='-')) {
            snprintf(err, errcap, "content_id contains invalid characters (allowed: A-Z 0-9 _ -)");
            return 0;
        }
    }

    /* مطابق باینری اصلی (رشته‌های رمزگشایی‌شده در ممیزی دور دوم):
     * «%s/sce_sys/keystone» و «keep-keystone needs a 96-byte file at %s» */
    {
        char ks[2100];
        struct stat kst;
        snprintf(ks, sizeof(ks), "%s/sce_sys/keystone", src_dir);
        if (stat(ks, &kst) == 0) {
            if (!S_ISREG(kst.st_mode) || kst.st_size != 96) {
                snprintf(err, errcap, "keep-keystone needs a 96-byte file at %s", ks);
                return 0;
            }
        }
    }

    if (cb && !cb(0, 100, "PKG: building inner PFS image", u)) {
        snprintf(err, errcap, "cancelled"); return 0;
    }

    /* ۱) ایمیج PFS داخلی */
    cntsrc_list outer = {0};
    buf_t pfs = {0};
    pfs_build_result pr;
    if (!pfs_build(src_dir, &pfs, &outer, &pr, cb, u, err, errcap)) { cntsrc_free(&outer); return 0; }
    uint64_t pfs_size = pr.image_size;
    /* آمار برای پیام مرحله‌ای CLI («GP5 OK: … (%d file mappings, %d excluded)») */
    g_last_maps = pr.file_count;
    g_last_dirs = pr.dir_count;
    g_last_excl = 0;   /* scan_dir فقط . و .. را رد می‌کند — استثنایی ندارد [PROVEN از کد] */

    if (cb && !cb(30, 100, "PKG: assembling CNT container", u)) {
        free(pfs.d); cntsrc_free(&outer);
        snprintf(err, errcap, "cancelled"); return 0;
    }

    /* ۲) entryهای CNT */
    bent_list ents = {0};
    /* entryهای ساختاری */
    bent_add(&ents, 0x0020, NULL, NULL, 0);            /* image key — بعداً پر می‌شود */
    bent_add(&ents, 0x0080, NULL, NULL, 0);            /* general digests */
    bent_add(&ents, 0x0100, NULL, NULL, 0);            /* metas */
    bent_add(&ents, 0x0200, NULL, NULL, 0);            /* entry names */
    bent_add(&ents, 0x0001, NULL, NULL, 0);            /* digests */
    bent_add(&ents, 0x0010, NULL, NULL, 0);            /* entry keys */
    /* imagedigs: N بلوک × 32 بایت SHA3 */
    {
        uint32_t nblk = (uint32_t)(pfs_size / PFS_BS);
        uint8_t *idg = (uint8_t*)malloc((size_t)nblk * 32);
        for (uint32_t i = 0; i < nblk; i++) sha3_buf(pfs.d + (size_t)i*PFS_BS, PFS_BS, idg + (size_t)i*32);
        bent_add(&ents, 0x040A, NULL, idg, nblk * 32);
        free(idg);
    }
    /* فایل‌های sce_sys */
    for (int i = 0; i < outer.n; i++) {
        FILE *f = fopen(outer.v[i].src, "rb");
        if (!f) continue;
        fseeko(f, 0, SEEK_END); long sz = (long)ftello(f); fseeko(f, 0, SEEK_SET);
        if (sz < 0 || sz > 64*1024*1024) { fclose(f); continue; }
        uint8_t *b = (uint8_t*)malloc(sz ? (size_t)sz : 1);
        if (sz && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); fclose(f); continue; }
        fclose(f);
        bent_add(&ents, outer.v[i].id, outer.v[i].rel, b, (uint32_t)sz);
        free(b);
    }
    /* سورت بر اساس id */
    qsort(ents.v, (size_t)ents.n, sizeof(bent), bent_cmp);

    /* بارگذاری entryهای ساختاری */
    uint8_t image_key[256]; memset(image_key, 0, sizeof(image_key));
    /* entry keys: seedDigest + 7 digest درست (SHA3) + 7×384 صفر (RSA دیباگ) */
    uint8_t entry_keys[32 + 7*32 + 7*384];
    memset(entry_keys, 0, sizeof(entry_keys));
    {
        uint8_t cid48[48]; memset(cid48, 0, 48); memcpy(cid48, cid, 36);
        sha3_buf(cid48, 48, entry_keys);
        for (uint32_t i = 0; i < 7; i++) {
            uint8_t k[32]; compute_keys(cid, pass, i, 1, k);
            uint8_t h[32]; sha3_buf(k, 32, h);
            for (int j = 0; j < 32; j++) entry_keys[32 + i*32 + j] = h[j] ^ k[j];
        }
        /* اسلات‌های RSA (کلید 0 = پاس‌کد خام) در پروفایل دیباگ صفر می‌مانند — مستند */
    }
    uint8_t metas[6*0x20]; memset(metas, 0, sizeof(metas));

    /* جدول نام‌ها — قرارداد: آفست ۰ رشته‌ی تهی است؛ name_off=0 یعنی «بی‌نام» */
    buf_t names = {0};
    { uint8_t z = 0; buf_wr(&names, 0, &z, 1); }
    for (int i = 0; i < ents.n; i++) {
        if (ents.v[i].name[0]) {
            ents.v[i].name_off = (uint32_t)names.len;
            buf_wr(&names, names.len, ents.v[i].name, strlen(ents.v[i].name) + 1);
        }
    }

    /* جای‌گذاری payloadها در blob */
    buf_t cnt = {0};
    uint8_t *fih = NULL; /* initialized before any goto fail/oom path */
    if (!buf_reserve(&cnt, CNT_BLOB_SIZE)) goto oom;
    memset(cnt.d, 0, CNT_BLOB_SIZE);
    cnt.len = CNT_BLOB_SIZE;

    /* ابتدا payloadها را می‌چینیم (از 0x2000) */
    uint32_t body_cur = CNT_BODY_OFF;
    bent *e_imkey = NULL, *e_gdig = NULL, *e_metas = NULL, *e_names = NULL, *e_digests = NULL, *e_ekeys = NULL, *e_imagedigs = NULL;
    (void)e_metas; (void)e_names; (void)e_ekeys;
    for (int i = 0; i < ents.n; i++) {
        bent *e = &ents.v[i];
        switch (e->id) {
            case 0x0020: e->data = (uint8_t*)malloc(256); memcpy(e->data, image_key, 256); e->size = 256; break;
            case 0x0010: e->data = (uint8_t*)malloc(sizeof(entry_keys)); memcpy(e->data, entry_keys, sizeof(entry_keys)); e->size = (uint32_t)sizeof(entry_keys); break;
            case 0x0100: e->data = (uint8_t*)malloc(sizeof(metas)); memcpy(e->data, metas, sizeof(metas)); e->size = (uint32_t)sizeof(metas); break;
            case 0x0200: e->data = (uint8_t*)malloc(names.len ? names.len : 1); if (names.len) memcpy(e->data, names.d, names.len); e->size = (uint32_t)names.len; break;
        }
        if (e->id == 0x0020) e_imkey = e;
        if (e->id == 0x0080) e_gdig = e;
        if (e->id == 0x0100) e_metas = e;
        if (e->id == 0x0200) e_names = e;
        if (e->id == 0x0001) e_digests = e;
        if (e->id == 0x0010) e_ekeys = e;
        if (e->id == 0x040A) e_imagedigs = e;
    }
    /* general digests (0x180 بایت) — اینجا فقط تخصیص صفر؛ محاسبه بعد از پرشدن هدر، پایین همین تابع */
    uint8_t gdig[0x180]; memset(gdig, 0, sizeof(gdig));
    w16be(gdig, 0xD256); w16be(gdig+2, 0x0100);
    if (e_gdig) { e_gdig->data = (uint8_t*)malloc(0x180); memcpy(e_gdig->data, gdig, 0x180); e_gdig->size = 0x180; }
    /* digest هر entry (n×32) — اینجا تخصیص صفر؛ پس از چیدمان از SHA-256 داده‌ها پر می‌شود */
    if (e_digests) { e_digests->size = (uint32_t)ents.n * 32; e_digests->data = (uint8_t*)calloc(1, e_digests->size); }

    for (int i = 0; i < ents.n; i++) {
        bent *e = &ents.v[i];
        e->data_off = body_cur;
        if (e->size) buf_wr(&cnt, e->data_off, e->data, e->size);
        body_cur += (e->size + 15u) & ~15u;
        if (body_cur >= CNT_BLOB_SIZE) {
            snprintf(err, errcap, "package metadata too large for debug profile");
            goto fail;
        }
    }
    uint64_t body_size = body_cur - CNT_BODY_OFF;

    /* جدول entry در 0x5A0 */
    uint32_t etab_off = 0x5A0;
    for (int i = 0; i < ents.n; i++) {
        uint8_t r[0x20]; memset(r, 0, sizeof(r));
        w32be(r, ents.v[i].id);
        w32be(r+4, ents.v[i].name_off);
        w32be(r+8, 0);            /* flags1: بدون رمزنگاری */
        w32be(r+12, 0);           /* flags2 */
        w32be(r+16, ents.v[i].data_off);
        w32be(r+20, ents.v[i].size);
        buf_wr(&cnt, etab_off + (size_t)i*0x20, r, 0x20);
    }

    /* ---------- سرآیند CNT (big-endian) ---------- */
    {
        uint8_t *h = cnt.d;
        h[0]=0x7F; h[1]='C'; h[2]='N'; h[3]='T';
        w32be(h+0x04, 0x00020001);          /* FlagsPs5 */
        w32be(h+0x08, 0x80000000);
        w32be(h+0x0C, 0xC);
        w32be(h+0x10, (uint32_t)ents.n);    /* entry count */
        w16be(h+0x14, 6);                   /* sc_entry_count */
        w16be(h+0x16, (uint16_t)ents.n);
        w32be(h+0x18, etab_off);
        w32be(h+0x1C, (uint32_t)body_size); /* main_ent_data_size */
        w64be(h+0x20, CNT_BODY_OFF);        /* body_offset */
        w64be(h+0x28, body_size);
        w64be(h+0x30, e_imagedigs ? e_imagedigs->data_off : 0);   /* mandatory_size = آفست imagedigs */
        memcpy(h+0x40, cid, 36);
        w32be(h+0x70, 0);                   /* drm_type: none */
        w32be(h+0x74, 0x20);                /* content_type: game data */
        w32be(h+0x78, 0x02020000);          /* content_flags: GD_AC|GD_BASE */
        w32be(h+0x7C, CNT_BLOB_SIZE);       /* promote_size = اندازه‌ی کانتینر */
        w32be(h+0x80, 0x20200722);          /* version_date (ثابت فرمت) */
        w32be(h+0x84, 0x01fe52e9);          /* version_hash (ثابت فرمت) */
        w32be(h+0x98, 0);                   /* iro_tag */
        w32be(h+0x9C, 0);                   /* ekc_version */
        h[0x400+3] = 1;                     /* unk_0x400 = 1 (BE) */
        w32be(h+0x404, 1);                  /* pfs_image_count */
        w64be(h+0x408, 0xA00000000000030Cull); /* pfs_flags */
        /* در CNT تعبیه‌شده در FIH: pfs_image_offset = 0x10000 (نسبت به FIH) */
        w64be(h+0x410, FIH_REGION);
        w64be(h+0x418, pfs_size);
        w64be(h+0x420, 0);                  /* mount_image_offset */
        w64be(h+0x428, 0);                  /* mount_image_size */
        uint64_t total_no_si = (uint64_t)FIH_REGION + pfs_size + CNT_BLOB_SIZE;
        w64be(h+0x430, total_no_si);        /* package_size (بدون SI — پایین اصلاح می‌شود) */
        w32be(h+0x438, FIH_REGION);         /* pfs_signed_size */
        w32be(h+0x43C, 0);                  /* pfs_cache_size */
        /* image seed صفر (0x4A0) — ایمیج ما رمز نشده */
        w64be(h+0x4B0, (uint64_t)FIH_REGION + pfs_size);   /* cnt_region_offset */
        w64be(h+0x4B8, CNT_BLOB_SIZE);                     /* cnt_region_size */
        /* توصیفگر ناحیه‌ی محتوا */
        if (e_imkey) { w32be(h+0x510, e_imkey->data_off); w32be(h+0x514, e_imkey->size); }
        if (e_imagedigs) { w32be(h+0x518, e_imagedigs->data_off); w32be(h+0x51C, e_imagedigs->size); }
        /* digestهای ناحیه: SHA3(payload IMAGE_KEY) و SHA3(payload imagedigs) */
        if (e_imkey && e_imkey->data) sha3_buf(e_imkey->data, e_imkey->size, h+0x520);
        if (e_imagedigs && e_imagedigs->data) sha3_buf(e_imagedigs->data, e_imagedigs->size, h+0x540);
    }

    /* general digests را حالا که هدر پر شده حساب کن */
    if (e_gdig) {
        uint8_t *h = cnt.d;
        uint8_t gd[0x180]; memcpy(gd, gdig, sizeof(gd));
        uint32_t mask = 0;
        uint8_t dg[32];
        /* content digest = SHA3(CNT[0x40:0x78]) */
        sha3_buf(h+0x40, 0x38, dg); memcpy(gd+0x20, dg, 32); mask |= 1u<<0;
        /* game digest = SHA3(بلوک اول PFS) */
        sha3_buf(pfs.d, PFS_BS, dg); memcpy(gd+0x40, dg, 32); mask |= 1u<<1;
        /* header digest = SHA3(CNT[0:0x40] || CNT[0x400:0x480]) */
        { uint8_t tmp[0xC0]; memcpy(tmp, h, 0x40); memcpy(tmp+0x40, h+0x400, 0x80); sha3_buf(tmp, 0xC0, dg); }
        memcpy(gd+0x60, dg, 32); mask |= 1u<<2;
        /* param digest */
        for (int i = 0; i < ents.n; i++) {
            if (ents.v[i].id == 0x2000 && ents.v[i].data) {
                sha3_buf(ents.v[i].data, ents.v[i].size, dg); memcpy(gd+0xA0, dg, 32); mask |= 1u<<5;
                break;
            }
        }
        w32be(gd+0x1C, mask);
        memcpy(e_gdig->data, gd, 0x180);
        buf_wr(&cnt, e_gdig->data_off, gd, 0x180);
    }

    /* جدول digestهای per-entry (0x0001) */
    if (e_digests) {
        uint8_t *tab = (uint8_t*)calloc(1, (size_t)ents.n * 32);
        for (int i = 0; i < ents.n; i++) {
            if (ents.v[i].id == 0x0001) continue;   /* خودش بعداً */
            if (ents.v[i].data && ents.v[i].size) sha3_buf(ents.v[i].data, ents.v[i].size, tab + (size_t)i*32);
            else { uint8_t z = 0; sha3_buf(&z, 0, tab + (size_t)i*32); }
        }
        /* جایگاه خودِ جدول: SHA3 بقیه‌ی جدول */
        for (int i = 0; i < ents.n; i++) {
            if (ents.v[i].id == 0x0001) { sha3_buf(tab, (size_t)ents.n*32, tab + (size_t)i*32); break; }
        }
        memcpy(e_digests->data, tab, (size_t)ents.n*32);
        buf_wr(&cnt, e_digests->data_off, tab, (size_t)ents.n*32);
        free(tab);
    }

    /* مهر و موم سرآیند: digest در 0xFE0 + rollup بدنه در 0x160 */
    {
        uint8_t *h = cnt.d;
        sha3_buf(h, 0xFE0, h + 0xFE0);
        uint64_t boff = r64be(h+0x20);
        uint32_t msz = r32be(h+0x1C);
        if (boff + msz <= CNT_BLOB_SIZE) sha3_buf(h + boff, msz, h + 0x160);
    }

    if (cb && !cb(60, 100, "PKG: finalizing FIH image", u)) {
        snprintf(err, errcap, "cancelled"); goto fail;
    }

    /* ۳) سرآیند FIH (0x10000، little-endian) */
    fih = (uint8_t*)calloc(1, FIH_REGION);
    if (!fih) goto oom;
    {
        fih[0]=0x7F; fih[1]='F'; fih[2]='I'; fih[3]='H';
        fih[4]=0x01; fih[5]=0x00 /* debug */; fih[6]=0x03;
        w32le(fih+0x08, 1);
        w64le(fih+0x10, FIH_REGION);                 /* pfs image offset */
        w64le(fih+0x18, pfs_size);
        w64le(fih+0x20, FIH_REGION);                 /* آفست مطلق سوپربلاک */
        w64le(fih+0x28, FIH_REGION);                 /* اندازه‌ی بلوک هش‌شده */
        uint8_t gd[32]; sha3_buf(pfs.d, PFS_BS, gd);
        memcpy(fih+0x30, gd, 32);                    /* game digest */
        memcpy(fih+0x70, gd, 32);
        memcpy(fih+0xD0, gd, 32);
        w64le(fih+0x58, (uint64_t)FIH_REGION + pfs_size);   /* آفست CNT تعبیه‌شده */
        w64le(fih+0x60, FIH_REGION);
        w64le(fih+0x68, 0x800000000000ull);
        w64le(fih+0xA0, CNT_BLOB_SIZE);                        /* اندازه‌ی CNT تعبیه‌شده (سند §5.1) */
        /* 0xB0: digest محتوای ایمیج داخلی */
        sha3_buf(pfs.d, (size_t)pfs_size, fih+0xB0);
    }

    /* ۴) مونتاژ فایل + سگمنت SI */
    if (cb && !cb(80, 100, "PKG: writing package", u)) {
        snprintf(err, errcap, "cancelled"); goto fail;
    }
    {
        mkparent(out_path);
        /* سگمنت SI را اول در حافظه می‌سازیم تا package_size درست شود */
        crc_init();
        /* mount image = FIH + pfs + cnt */
        uint64_t mount_size = (uint64_t)FIH_REGION + pfs_size + CNT_BLOB_SIZE;
        /* playgo-chunk.crc: CRC-32C هر بلوک 64KiB از mount */
        uint32_t ncrcb = (uint32_t)((mount_size + PFS_BS - 1) / PFS_BS);
        buf_t crcbuf = {0};
        buf_reserve(&crcbuf, (size_t)ncrcb * 4);
        crcbuf.len = (size_t)ncrcb * 4;
        {
            uint32_t c = 0;
            uint64_t off = 0; uint32_t bi = 0;
            while (off < mount_size) {
                uint8_t blk[PFS_BS];
                size_t got = 0;
                while (got < PFS_BS && off + got < mount_size) {
                    uint64_t o = off + got;
                    if (o < FIH_REGION) { size_t k = FIH_REGION - (size_t)o; if (k > PFS_BS-got) k = PFS_BS-got; memcpy(blk+got, fih+o, k); got += k; }
                    else if (o < FIH_REGION + pfs_size) { size_t k = (size_t)(FIH_REGION + pfs_size - o); if (k > PFS_BS-got) k = PFS_BS-got; memcpy(blk+got, pfs.d + (o - FIH_REGION), k); got += k; }
                    else { uint64_t rel = o - FIH_REGION - pfs_size; size_t k = CNT_BLOB_SIZE - (size_t)rel; if (k > PFS_BS-got) k = PFS_BS-got; memcpy(blk+got, cnt.d + rel, k); got += k; }
                }
                c = crc32c_run(0, blk, got);
                w32le(crcbuf.d + (size_t)bi*4, c);
                bi++; off += PFS_BS;
            }
        }
        /* naps_meta_300/301/302 (۴۸ بایت، طبق سند §5.4) */
        uint64_t R = pfs_size > PFS_BS ? pfs_size - PFS_BS : 0;
        uint8_t naps[3][48];
        for (int i = 0; i < 3; i++) {
            memset(naps[i], 0, 48);
            w64le(naps[i]+0x10, R);
            w32le(naps[i]+0x18, 0x3E9);
            w64le(naps[i]+0x20, R);
            w32le(naps[i]+0x28, PFS_BS);
        }
        /* اعضای ZIP */
        zmember zm[6]; buf_t zdata[6]; int nz = 0;
        memset(zdata, 0, sizeof(zdata));
        const char *napnames[3] = {"common/etc/naps_meta_300.dat","common/etc/naps_meta_301.dat","common/etc/naps_meta_302.dat"};
        for (int i = 0; i < 3; i++) {
            snprintf(zm[nz].name, sizeof(zm[nz].name), "%s", napnames[i]);
            buf_wr(&zdata[nz], 0, naps[i], 48);
            zm[nz].size = 48; zm[nz].crc = crc32_ieee(zdata[nz].d, 48);
            nz++;
        }
        /* playgo-chunk.dat اگر در ورودی بود */
        for (int i = 0; i < outer.n; i++) {
            if (outer.v[i].id == 0x1001 && outer.v[i].src) {
                FILE *f = fopen(outer.v[i].src, "rb");
                if (f) {
                    fseeko(f, 0, SEEK_END); long sz = (long)ftello(f); fseeko(f, 0, SEEK_SET);
                    if (sz > 0 && sz < 65536) {
                        buf_reserve(&zdata[nz], (size_t)sz);
                        if (fread(zdata[nz].d, 1, (size_t)sz, f) == (size_t)sz) {
                            zdata[nz].len = (size_t)sz;
                            snprintf(zm[nz].name, sizeof(zm[nz].name), "common/etc/playgo-chunk.dat");
                            zm[nz].size = (uint32_t)sz; zm[nz].crc = crc32_ieee(zdata[nz].d, (size_t)sz);
                            nz++;
                        }
                    }
                    fclose(f);
                }
                break;
            }
        }
        /* playgo-chunk.crc */
        snprintf(zm[nz].name, sizeof(zm[nz].name), "config/%s/playgo-chunk.crc", cid);
        zdata[nz] = crcbuf;
        zm[nz].size = (uint32_t)crcbuf.len; zm[nz].crc = crc32_ieee(crcbuf.d, crcbuf.len);
        nz++;

        /* SI را در فایل موقت بساز و اندازه بگیر */
        char sipath[2048]; snprintf(sipath, sizeof(sipath), "%s.si.tmp", out_path);
        if (!zip_stored_write(sipath, zm, nz, zdata, err, errcap)) {
            for (int i = 0; i < nz; i++) free(zdata[i].d);
            goto fail;
        }
        FILE *sf = fopen(sipath, "rb");
        fseeko(sf, 0, SEEK_END); long si_size = (long)ftello(sf); fseeko(sf, 0, SEEK_SET);
        /* package_size نهایی (با SI) را در CNT اصلاح کن */
        w64be(cnt.d + 0x430, mount_size + (uint64_t)si_size);
        uint8_t hdr_digest[32];
        sha3_buf(cnt.d, 0xFE0, hdr_digest);
        memcpy(cnt.d + 0xFE0, hdr_digest, 32);

        FILE *out = fopen(out_path, "wb");
        if (!out) {
            fclose(sf); remove(sipath);
            snprintf(err, errcap, "cannot create output file");
            for (int i = 0; i < nz; i++) free(zdata[i].d);
            goto fail;
        }
        fwrite(fih, 1, FIH_REGION, out);
        fwrite(pfs.d, 1, (size_t)pfs_size, out);
        fwrite(cnt.d, 1, CNT_BLOB_SIZE, out);
        { char tmp[65536]; size_t n; while ((n = fread(tmp, 1, sizeof(tmp), sf)) > 0) fwrite(tmp, 1, n, out); }
        fclose(out);
        fclose(sf);
        remove(sipath);
        for (int i = 0; i < nz; i++) free(zdata[i].d);
        if (cb) cb(100, 100, "PKG: done", u);
    }

    free(fih); free(cnt.d); free(names.d); free(pfs.d);
    for (int i = 0; i < ents.n; i++) free(ents.v[i].data);
    free(ents.v);
    cntsrc_free(&outer);
    return 1;

fail:
    free(cnt.d); free(names.d); free(pfs.d); free(fih);
    for (int i = 0; i < ents.n; i++) free(ents.v[i].data);
    free(ents.v);
    cntsrc_free(&outer);
    return 0;
oom:
    snprintf(err, errcap, "out of memory");
    goto fail;
}
