/* astra_usb_v4_tx.c -- ZV-E10 免 Pico 纯 USB 只读挂载态 O_DIRECT 6 级防撕裂固化与对称还原引擎
 * 全程保持 /usr ext2 ro 挂载，零写只读核验 WBI1 / WBI_DROPPED(NORM)、/proc/[pid]/maps 与 300 MiB O_DIRECT 哈希。
 */
#define _GNU_SOURCE
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>
#include "astra_sha256_min.h"

#define AV4B_MAGIC      "AV4B0001"
#define AV4B_HDR_SIZE   0x180u
#define AV4B_PAGE_SIZE  4096u
#define AV4B_MAX_PAGES  32u
#define ASTRA_USR_DEV   "/dev/nflasha15"
#define ASTRA_WBI1_DEV  "/dev/nflasha5"
#define V4_CUR_PATH     "/usr/lib/viewUnified4.so"
#define V4_ORIG_PATH    "/usr/lib/viewUnified4_orig.so"

typedef struct __attribute__((packed)) {
    char     magic[8];
    uint64_t part_bytes;
    uint32_t page_size, page_count;
    char     orig_sha[64], shim_sha[64], body_sha[64], v4_orig_sha[64], v4_shim_sha[64];
    uint8_t  reserved[40];
} av4b_hdr_t;

typedef struct __attribute__((packed)) {
    uint32_t page_idx;
    uint16_t install_rank, restore_rank;
    char     role[4];
    uint32_t reserved;
} av4b_entry_t;

typedef char av4b_hdr_assert[(sizeof(av4b_hdr_t) == AV4B_HDR_SIZE) ? 1 : -1];
typedef char av4b_ent_assert[(sizeof(av4b_entry_t) == 16u) ? 1 : -1];

typedef struct {
    uint8_t            *raw;
    size_t              raw_len;
    const av4b_hdr_t   *hdr;
    const av4b_entry_t *entries;
    const uint8_t      *pages_base;
    char                orig_hex[65], shim_hex[65];
} av4b_bundle_t;

enum { ST_FOREIGN = 0, ST_FACTORY = 1, ST_SHIM = 2, ST_PARTIAL = 3 };

static uint64_t now_ms(void) {
    struct timeval tv; gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000);
}
static uint8_t *alloc_aligned_4k(size_t sz, void **raw_out) {
    void *p = malloc(sz + AV4B_PAGE_SIZE);
    if (!p) return NULL;
    *raw_out = p;
    return (uint8_t *)(((uintptr_t)p + (AV4B_PAGE_SIZE - 1u)) & ~(uintptr_t)(AV4B_PAGE_SIZE - 1u));
}
static ssize_t pread_retry(int fd, void *buf, size_t len, off_t off) {
    ssize_t n; do { n = pread(fd, buf, len, off); } while (n < 0 && errno == EINTR); return n;
}
static ssize_t pwrite_retry(int fd, const void *buf, size_t len, off_t off) {
    ssize_t n; do { n = pwrite(fd, buf, len, off); } while (n < 0 && errno == EINTR); return n;
}
static void sha256_update_aligned64(astra_sha256_ctx_t *ctx, const uint8_t *p, size_t len) {
    for (size_t off = 0; off < len; off += 64u) astra_sha256_transform(ctx, p + off);
    ctx->bitlen += (uint64_t)len * 8ULL;
}

static int sha256_vfs_file(const char *path, char out_hex[65], off_t *sz_out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0) { close(fd); return -1; }
    astra_sha256_ctx_t ctx;
    astra_sha256_init(&ctx);
    uint8_t buf[16384];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) { if (errno == EINTR) continue; close(fd); return -1; }
        if (n == 0) break;
        astra_sha256_update(&ctx, buf, (size_t)n);
    }
    close(fd);
    astra_sha256_final_hex(&ctx, out_hex);
    if (sz_out) *sz_out = st.st_size;
    return 0;
}

static int load_bundle(const char *path, av4b_bundle_t *b) {
    memset(b, 0, sizeof(*b));
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)AV4B_HDR_SIZE) { close(fd); return -1; }
    b->raw_len = (size_t)st.st_size;
    b->raw = (uint8_t *)malloc(b->raw_len);
    if (!b->raw) { close(fd); return -1; }
    for (size_t got = 0; got < b->raw_len; ) {
        ssize_t n = read(fd, b->raw + got, b->raw_len - got);
        if (n <= 0) { if (n < 0 && errno == EINTR) continue; close(fd); return -1; }
        got += (size_t)n;
    }
    close(fd);
    b->hdr = (const av4b_hdr_t *)b->raw;
    uint32_t cnt = b->hdr->page_count;
    size_t need = AV4B_HDR_SIZE + (size_t)cnt * sizeof(av4b_entry_t) + (size_t)cnt * 2u * AV4B_PAGE_SIZE;
    if (memcmp(b->hdr->magic, AV4B_MAGIC, 8) != 0 || b->hdr->page_size != AV4B_PAGE_SIZE ||
        cnt == 0u || cnt > AV4B_MAX_PAGES || b->raw_len != need || (b->hdr->part_bytes % AV4B_PAGE_SIZE) != 0u) return -1;
    char body_hex[65], exp_body[65];
    memcpy(exp_body, b->hdr->body_sha, 64); exp_body[64] = '\0';
    astra_sha256_buf_hex(b->raw + AV4B_HDR_SIZE, b->raw_len - AV4B_HDR_SIZE, body_hex);
    if (strcmp(body_hex, exp_body) != 0) return -1;
    b->entries = (const av4b_entry_t *)(b->raw + AV4B_HDR_SIZE);
    b->pages_base = b->raw + AV4B_HDR_SIZE + (size_t)cnt * sizeof(av4b_entry_t);
    for (uint32_t i = 0; i < cnt; i++) {
        if (b->entries[i].page_idx >= (uint32_t)(b->hdr->part_bytes / AV4B_PAGE_SIZE)) return -1;
        if (i > 0u && b->entries[i].page_idx <= b->entries[i - 1u].page_idx) return -1;
    }
    memcpy(b->orig_hex, b->hdr->orig_sha, 64); b->orig_hex[64] = '\0';
    memcpy(b->shim_hex, b->hdr->shim_sha, 64); b->shim_hex[64] = '\0';
    return 0;
}

static void check_system_gates(int *wbi_ok, int *usr_ro_ok, int *v4_map_hits) {
    *wbi_ok = 0; *usr_ro_ok = 0; *v4_map_hits = 0;
    char bm[24] = "UNKNOWN"; const char *wbi_mode = "INVALID";
    int bfd = open("/proc/udm/upm_bootmode", O_RDONLY);
    if (bfd >= 0) {
        ssize_t bn = read(bfd, bm, sizeof(bm) - 1u); close(bfd);
        if (bn > 0) { bm[bn] = '\0'; bm[strcspn(bm, "\r\n")] = '\0'; }
    }
    int wfd = open(ASTRA_WBI1_DEV, O_RDONLY);
    if (wfd >= 0) {
        uint8_t h[AV4B_PAGE_SIZE];
        if (pread_retry(wfd, h, sizeof(h), 0) == (ssize_t)sizeof(h)) {
            if (memcmp(h, "WBI1", 4) == 0) { *wbi_ok = 1; wbi_mode = "WBI1"; }
            else {
                unsigned z = 0u, nz = 0u;
                for (unsigned i = 0; i < 512u; i++) z |= h[i];
                for (unsigned i = 512u; i < AV4B_PAGE_SIZE; i++) nz |= h[i];
                if (z == 0u && nz != 0u && strncmp(bm, "NORM", 4) == 0) { *wbi_ok = 1; wbi_mode = "WBI_DROPPED"; }
            }
        }
        close(wfd);
    }
    FILE *mf = fopen("/proc/mounts", "r");
    if (mf) {
        char line[512];
        while (fgets(line, sizeof(line), mf)) {
            char *sv = NULL, *dev = strtok_r(line, " \t", &sv), *mnt = dev ? strtok_r(NULL, " \t", &sv) : NULL;
            char *fs = mnt ? strtok_r(NULL, " \t", &sv) : NULL, *opt = fs ? strtok_r(NULL, " \t", &sv) : NULL;
            if (mnt && strcmp(mnt, "/usr") == 0 && dev && strcmp(dev, ASTRA_USR_DEV) == 0 &&
                fs && strcmp(fs, "ext2") == 0 && opt && (strcmp(opt, "ro") == 0 || strncmp(opt, "ro,", 3) == 0)) *usr_ro_ok = 1;
        }
        fclose(mf);
    }
    DIR *dp = opendir("/proc");
    if (dp) {
        struct dirent *de;
        while ((de = readdir(dp)) != NULL) {
            if (de->d_name[0] < '1' || de->d_name[0] > '9') continue;
            char mp[64], ln[384]; snprintf(mp, sizeof(mp), "/proc/%s/maps", de->d_name);
            FILE *pf = fopen(mp, "r"); if (!pf) continue;
            while (fgets(ln, sizeof(ln), pf)) if (strstr(ln, "viewUnified4") != NULL) { (*v4_map_hits)++; break; }
            fclose(pf);
        }
        closedir(dp);
    }
    struct statvfs sv;
    if (statvfs("/log", &sv) == 0) {
        unsigned long long fk = ((unsigned long long)sv.f_bavail * (unsigned long long)sv.f_frsize) / 1024ULL;
        printf("FS_LOG_FREE_KB=%llu\nFS_LOG_RO=%d\n", fk, (sv.f_flag & ST_RDONLY) ? 1 : 0);
    }
    printf("WBI1_OK=%d\nWBI_MODE=%s\nUPM_BOOTMODE=%s\nUSR_MOUNT_RO=%d\nMAPS_V4_HITS=%d\n", *wbi_ok, wbi_mode, bm, *usr_ro_ok, *v4_map_hits);
}

static int scan_odirect_state(const av4b_bundle_t *b, char actual_hex[65]) {
    void *raw_a = NULL;
    uint8_t *buf = alloc_aligned_4k(262144u, &raw_a);
    int dfd = buf ? open(ASTRA_USR_DEV, O_RDONLY | O_DIRECT) : -1;
    if (dfd < 0) { free(raw_a); return -1; }
    uint64_t dev_sz = 0; int ro_val = -1;
    if (ioctl(dfd, BLKGETSIZE64, &dev_sz) != 0 || dev_sz != b->hdr->part_bytes ||
        ioctl(dfd, BLKROGET, &ro_val) != 0 || ro_val != 0) { close(dfd); free(raw_a); return -1; }
    astra_sha256_ctx_t c_act, c_proj;
    astra_sha256_init(&c_act); astra_sha256_init(&c_proj);
    uint32_t total_pages = (uint32_t)(b->hdr->part_bytes / AV4B_PAGE_SIZE), ei = 0, mo = 0, ms = 0, mx = 0;
    uint64_t t0 = now_ms();
    for (uint32_t p0 = 0; p0 < total_pages; p0 += 64u) {
        uint32_t np = (total_pages - p0 >= 64u) ? 64u : (total_pages - p0);
        size_t chunk = (size_t)np * AV4B_PAGE_SIZE;
        if (pread_retry(dfd, buf, chunk, (off_t)p0 * (off_t)AV4B_PAGE_SIZE) != (ssize_t)chunk) { close(dfd); free(raw_a); return -1; }
        sha256_update_aligned64(&c_act, buf, chunk);
        for (uint32_t k = 0; k < np; k++) {
            const uint8_t *pg = buf + (size_t)k * AV4B_PAGE_SIZE;
            if (ei < b->hdr->page_count && b->entries[ei].page_idx == (p0 + k)) {
                const uint8_t *op = b->pages_base + (size_t)ei * 2u * AV4B_PAGE_SIZE, *sp = op + AV4B_PAGE_SIZE;
                int is_o = (memcmp(pg, op, AV4B_PAGE_SIZE) == 0), is_s = (memcmp(pg, sp, AV4B_PAGE_SIZE) == 0);
                if (is_o) mo++; else if (is_s) ms++; else mx++;
                sha256_update_aligned64(&c_proj, (is_o || is_s) ? op : pg, AV4B_PAGE_SIZE);
                ei++;
            } else {
                sha256_update_aligned64(&c_proj, pg, AV4B_PAGE_SIZE);
            }
        }
    }
    close(dfd); free(raw_a);
    char proj_hex[65];
    astra_sha256_final_hex(&c_act, actual_hex); astra_sha256_final_hex(&c_proj, proj_hex);
    printf("ODIRECT_SCAN_MS=%llu\nODIRECT_SHA256=%s\nMATCH_ORIG=%u/%u\nMATCH_SHIM=%u/%u\nMATCH_OTHER=%u\n",
           (unsigned long long)(now_ms() - t0), actual_hex, mo, b->hdr->page_count, ms, b->hdr->page_count, mx);
    if (strcmp(actual_hex, b->orig_hex) == 0 && mo == b->hdr->page_count) return ST_FACTORY;
    if (strcmp(actual_hex, b->shim_hex) == 0 && ms == b->hdr->page_count) return ST_SHIM;
    if (strcmp(proj_hex, b->orig_hex) == 0 && mx == 0u && (mo + ms) == b->hdr->page_count) return ST_PARTIAL;
    return ST_FOREIGN;
}

static void print_vfs_telemetry(void) {
    char h[65]; off_t sz = 0;
    if (sha256_vfs_file(V4_CUR_PATH, h, &sz) == 0) printf("VFS_V4_SHA=%s\nVFS_V4_SIZE=%lld\n", h, (long long)sz);
    else printf("VFS_V4_SHA=MISSING\n");
    printf("VFS_V4_ORIG_SHA=%s\n", (sha256_vfs_file(V4_ORIG_PATH, h, &sz) == 0) ? h : "MISSING");
}

static int apply_ranked_pages(const av4b_bundle_t *b, int to_shim) {
    void *rw = NULL, *rv = NULL;
    uint8_t *wbuf = alloc_aligned_4k(AV4B_PAGE_SIZE, &rw), *vbuf = alloc_aligned_4k(AV4B_PAGE_SIZE, &rv);
    int wfd = (wbuf && vbuf) ? open(ASTRA_USR_DEV, O_RDWR | O_DIRECT) : -1;
    if (wfd < 0) { free(rw); free(rv); return -1; }
    for (uint16_t cur_rank = 0; ; ) {
        uint16_t next_rank = 0xFFFFu;
        for (uint32_t i = 0; i < b->hdr->page_count; i++) {
            uint16_t rk = to_shim ? b->entries[i].install_rank : b->entries[i].restore_rank;
            if (rk > cur_rank && rk < next_rank) next_rank = rk;
        }
        if (next_rank == 0xFFFFu) break;
        cur_rank = next_rank;
        for (uint32_t i = 0; i < b->hdr->page_count; i++) {
            if ((to_shim ? b->entries[i].install_rank : b->entries[i].restore_rank) != cur_rank) continue;
            const uint8_t *base = b->pages_base + (size_t)i * 2u * AV4B_PAGE_SIZE;
            memcpy(wbuf, to_shim ? (base + AV4B_PAGE_SIZE) : base, AV4B_PAGE_SIZE);
            off_t off = (off_t)b->entries[i].page_idx * (off_t)AV4B_PAGE_SIZE;
            if (pread_retry(wfd, vbuf, AV4B_PAGE_SIZE, off) == (ssize_t)AV4B_PAGE_SIZE && memcmp(vbuf, wbuf, AV4B_PAGE_SIZE) == 0) continue;
            if (pwrite_retry(wfd, wbuf, AV4B_PAGE_SIZE, off) != (ssize_t)AV4B_PAGE_SIZE || fsync(wfd) != 0 ||
                pread_retry(wfd, vbuf, AV4B_PAGE_SIZE, off) != (ssize_t)AV4B_PAGE_SIZE || memcmp(vbuf, wbuf, AV4B_PAGE_SIZE) != 0) {
                fprintf(stderr, "FAIL | PAGE_WRITE_VERIFY rank=%u page=%u\n", cur_rank, b->entries[i].page_idx);
                close(wfd); free(rw); free(rv); return -1;
            }
        }
        if (fsync(wfd) != 0) { close(wfd); free(rw); free(rv); return -1; }
        printf("RANK_COMMIT_OK=%u\n", cur_rank);
    }
    close(wfd); free(rw); free(rv); sync();
    int ffd = open(ASTRA_USR_DEV, O_RDONLY);
    if (ffd >= 0) { (void)ioctl(ffd, BLKFLSBUF, 0); close(ffd); }
    int dc = open("/proc/sys/vm/drop_caches", O_WRONLY);
    if (dc >= 0) { ssize_t wr = write(dc, "3\n", 2); (void)wr; close(dc); }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3 || (strcmp(argv[1], "preflight") != 0 && strcmp(argv[1], "install") != 0 && strcmp(argv[1], "restore") != 0)) {
        fprintf(stderr, "Usage: %s <preflight|install|restore> <v4_usb_tx.bundle>\n", argv[0]);
        return 1;
    }
    av4b_bundle_t b;
    if (load_bundle(argv[2], &b) != 0) { fprintf(stderr, "FAIL | BUNDLE_INVALID\n"); free(b.raw); return 2; }
    int wbi_ok = 0, usr_ro = 0, map_hits = 0, is_restore = (strcmp(argv[1], "restore") == 0);
    check_system_gates(&wbi_ok, &usr_ro, &map_hits);
    if ((!is_restore && !wbi_ok) || !usr_ro || map_hits != 0) { fprintf(stderr, "FAIL | SYSTEM_GATES_REJECTED\n"); free(b.raw); return 3; }
    char cur_sha[65] = {0};
    int st = scan_odirect_state(&b, cur_sha);
    if (st < 0) { fprintf(stderr, "FAIL | ODIRECT_SCAN_IO errno=%d\n", errno); free(b.raw); return 4; }
    const char *st_name = (st == ST_FACTORY) ? "FACTORY_PURE" : (st == ST_SHIM) ? "V4SHIM_SOLIDIFIED" : (st == ST_PARTIAL) ? "PARTIAL_RECOVERABLE" : "FOREIGN_REJECTED";
    printf("PARTITION_STATE=%s\n", st_name);
    if (st == 0) { fprintf(stderr, "FAIL | FOREIGN_PARTITION_ABORT\n"); free(b.raw); return 4; }
    if (strcmp(argv[1], "preflight") == 0) { print_vfs_telemetry(); printf("PASS | USB_V4_PREFLIGHT_OK state=%s\n", st_name); free(b.raw); return 0; }
    int to_shim = !is_restore;
    if ((to_shim && st == ST_SHIM) || (!to_shim && st == ST_FACTORY)) { print_vfs_telemetry(); printf("PASS | USB_V4_ALREADY_TARGET state=%s\n", st_name); free(b.raw); return 0; }
    if (apply_ranked_pages(&b, to_shim) != 0) { free(b.raw); return 5; }
    int post_st = scan_odirect_state(&b, cur_sha);
    print_vfs_telemetry();
    free(b.raw);
    if (to_shim ? (post_st != ST_SHIM) : (post_st != ST_FACTORY)) { fprintf(stderr, "FAIL | POST_VERIFY_SHA_MISMATCH\n"); return 6; }
    printf("PASS | %s sha256=%s\n", to_shim ? "USB_V4_INSTALL_OK" : "USB_V4_RESTORE_OK", cur_sha);
    return 0;
}
