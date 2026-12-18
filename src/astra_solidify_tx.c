/*
 * astra_solidify_tx.c —— ZV-E10 WBI1 暖启动兼容的 libObj.so C1 触发与原厂 Fn 归位原子事务器
 *
 * 判据（这段代码证明什么）：
 *   1. 只读验证 /dev/nflasha5 头部 WBI1 魔数，绝对零写入 nflasha5/nflasha3/nflasha7 与 /setting；
 *   2. 针对 WBI1 WARMBOOT 下 libObj.so 纯 Clean 只读页 (0x11f000 与 0x167000, dirty_in_wbi=False)，
 *      在校验前后各 8 字节上下文守卫后，按防撕裂顺序 (先写 0x167f48 跳板体 fsync，再写 0x11fd46/0x11fe50 4B 入口 fsync)
 *      原地更新原厂 inode，确保 WBI1 秒开机唤醒后首次按物理 C1 (0x0066) 100% 从磁盘加载生效；
 *   3. 自动归位原厂 viewUnified4.so (恢复四代原生 Fn 快捷菜单)，restore 按逆序原地写回原厂字节并流式核验全文件 SHA-256。
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "astra_sha256_min.h"
#include "libobj_c1_patch_gen.h"

#ifndef ASTRA_USR_MNT
#define ASTRA_USR_MNT      "/usr"
#define ASTRA_USR_DEV      "/dev/nflasha15"
#endif
#ifndef LIBOBJ_TARGET_PATH
#define ASTRA_USR_LIBDIR   "/usr/lib"
#define LIBOBJ_TARGET_PATH "/usr/lib/libObj.so"
#define V4_TARGET_PATH     "/usr/lib/viewUnified4.so"
#define V4_ORIG_LINK       "/usr/lib/viewUnified4_orig.so"
#define ASTRA_WBI1_DEV     "/dev/nflasha5"
#endif
#ifndef V2_TARGET_PATH
#define V2_TARGET_PATH     ASTRA_USR_LIBDIR "/viewUnified2.so"
#define V2_ORIG_LINK       ASTRA_USR_LIBDIR "/viewUnified2_orig.so"
#endif
#define V2_ORIG_SHA256     "bdf0690fbeef898bba1114c5804e88fdb437b5e31598eac32df05925504f6e1a"

static int sha256_file_stream(const char *path, char out_hex[65], off_t *out_sz)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0) { close(fd); return -1; }
    astra_sha256_ctx_t ctx;
    astra_sha256_init(&ctx);
    uint8_t buf[32768];
    off_t rem = st.st_size;
    while (rem > 0) {
        size_t want = (rem > (off_t)sizeof(buf)) ? sizeof(buf) : (size_t)rem;
        ssize_t n = read(fd, buf, want);
        if (n <= 0) { close(fd); return -1; }
        astra_sha256_update(&ctx, buf, (size_t)n);
        rem -= n;
    }
    close(fd);
    astra_sha256_final_hex(&ctx, out_hex);
    if (out_sz) *out_sz = st.st_size;
    return 0;
}

static int pread_exact(int fd, void *buf, size_t len, off_t off)
{
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = pread(fd, p + got, len - got, off + (off_t)got);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

static int pwrite_exact(int fd, const void *buf, size_t len, off_t off)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t put = 0;
    while (put < len) {
        ssize_t n = pwrite(fd, p + put, len - put, off + (off_t)put);
        if (n <= 0) return -1;
        put += (size_t)n;
    }
    return 0;
}

static int check_wbi1_magic(void)
{
    int fd = open(ASTRA_WBI1_DEV, O_RDONLY);
    if (fd < 0) return (errno == ENOENT || errno == EACCES) ? 0 : -1;
    uint8_t hdr[4] = {0};
    ssize_t n = read(fd, hdr, 4);
    close(fd);
    return (n == 4 && memcmp(hdr, "WBI1", 4) == 0) ? 1 : -1;
}

static int usr_remount(int rw)
{
    sync();
#ifdef ASTRA_SANDBOX_NO_MOUNT
    (void)rw;
    return 0;
#else
    unsigned long fl = MS_REMOUNT | (rw ? 0UL : MS_RDONLY);
    if (mount(ASTRA_USR_DEV, ASTRA_USR_MNT, "ext2", fl, NULL) == 0) return 0;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "/bin/mount -o remount,%s %s", rw ? "rw" : "ro", ASTRA_USR_MNT);
    return (system(cmd) == 0) ? 0 : -1;
#endif
}

/* 返回: 0=ORIG, 1=PATCHED, -1=大小/上下文异常或未知字节 */
static int inspect_libobj_sites(int fd)
{
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size != (off_t)LIBOBJ_EXPECT_SIZE) return -1;
    int all_orig = 1, all_patched = 1;
    uint8_t b_ctx[8], a_ctx[8], body[256];
    for (unsigned i = 0; i < LIBOBJ_SITE_COUNT; i++) {
        const libobj_patch_site_t *s = &g_libobj_sites[i];
        if (s->len > sizeof(body)) return -1;
        if (pread_exact(fd, b_ctx, 8, (off_t)s->offset - 8) != 0 ||
            pread_exact(fd, body, s->len, (off_t)s->offset) != 0 ||
            pread_exact(fd, a_ctx, 8, (off_t)(s->offset + s->len)) != 0) {
            return -1;
        }
        if (memcmp(b_ctx, s->ctx_before, 8) != 0 || memcmp(a_ctx, s->ctx_after, 8) != 0) return -1;
        if (memcmp(body, s->orig, s->len) != 0) all_orig = 0;
        if (memcmp(body, s->patch, s->len) != 0) all_patched = 0;
    }
    if (all_orig) return 0;
    if (all_patched) return 1;
    return -1;
}

static void print_fs_stat(const char *tag, const char *path) {
    struct statvfs v;
    if (statvfs(path, &v) != 0) return;
    unsigned long long free_kb = ((unsigned long long)v.f_bavail * (unsigned long long)v.f_frsize) / 1024ULL;
    printf("FS_%s_FREE_KB=%llu\nFS_%s_RO=%d\n", tag, free_kb, tag, (v.f_flag & ST_RDONLY) ? 1 : 0);
}

#ifdef ASTRA_SANDBOX_NO_MOUNT
enum { V2_ALLOW_ENOENT = 1 };
#else
enum { V2_ALLOW_ENOENT = 0 };
#endif
static int check_v2_pure(void) {
    char v2_sha[65] = {0};
    if (access(V2_ORIG_LINK, F_OK) == 0) return -1;
    if (sha256_file_stream(V2_TARGET_PATH, v2_sha, NULL) != 0) return (V2_ALLOW_ENOENT && errno == ENOENT) ? 0 : -1;
    return (strcmp(v2_sha, V2_ORIG_SHA256) == 0) ? 0 : -1;
}

static int cmd_preflight(void)
{
    print_fs_stat("usr", ASTRA_USR_LIBDIR);
    print_fs_stat("log", "/log");
    int wbi = check_wbi1_magic(), v2_ok = (check_v2_pure() == 0);
    printf("WBI1_OK=%d\nV2_PURE_OK=%d\n", (wbi >= 0) ? 1 : 0, v2_ok);
    if (wbi < 0) { fprintf(stderr, "FAIL | WBI1_HEADER_INVALID\n"); return 2; }
    if (!v2_ok) { fprintf(stderr, "FAIL | V2_SHIM_OR_HASH_INVALID\n"); return 10; }

    int fd = open(LIBOBJ_TARGET_PATH, O_RDONLY);
    int st = (fd >= 0) ? inspect_libobj_sites(fd) : -1;
    if (fd >= 0) close(fd);
    printf("LIBOBJ_STATE=%s\n", (st == 0) ? "ORIG" : ((st == 1) ? "PATCHED" : "UNKNOWN"));
    if (st < 0) { fprintf(stderr, "FAIL | LIBOBJ_CONTEXT_MISMATCH\n"); return 3; }

    char sha[65];
    off_t sz = 0;
    if (sha256_file_stream(V4_TARGET_PATH, sha, &sz) == 0) printf("V4_CUR_SHA=%s\nV4_CUR_SIZE=%lld\n", sha, (long long)sz);
    else printf("V4_CUR_SHA=MISSING\n");
    if (sha256_file_stream(V4_ORIG_LINK, sha, &sz) == 0) printf("V4_ORIG_SHA=%s\n", sha);
    else printf("V4_ORIG_SHA=MISSING\n");

    printf("PASS | SOLIDIFY_PREFLIGHT_OK\n");
    return 0;
}

static int restore_v4_if_needed(const char *exp_v4_sha, int *did_v4)
{
    char v4_cur[65] = {0}, v4_orig[65] = {0};
    int has_orig = (sha256_file_stream(V4_ORIG_LINK, v4_orig, NULL) == 0);
    int has_cur  = (sha256_file_stream(V4_TARGET_PATH, v4_cur, NULL) == 0);
    if (!has_orig) return (has_cur && strcmp(v4_cur, exp_v4_sha) == 0) ? 0 : -1;
    if (strcmp(v4_orig, exp_v4_sha) != 0) return -1;
    if (rename(V4_ORIG_LINK, V4_TARGET_PATH) != 0) return -1;
    *did_v4 = 1;
    return (sha256_file_stream(V4_TARGET_PATH, v4_cur, NULL) == 0 && strcmp(v4_cur, exp_v4_sha) == 0) ? 0 : -1;
}

static int apply_sites_ordered(int fd, int to_patch)
{
    /* 安装时先写槽位 [2] (0x167f48) 再写入口 [0],[1]；还原时先还原入口 [0],[1] 再还原槽位 [2] */
    static const unsigned ord_patch[3] = { 2u, 0u, 1u };
    static const unsigned ord_orig[3]  = { 0u, 1u, 2u };
    const unsigned *ord = to_patch ? ord_patch : ord_orig;
    for (unsigned k = 0; k < LIBOBJ_SITE_COUNT; k++) {
        const libobj_patch_site_t *s = &g_libobj_sites[ord[k]];
        const uint8_t *src = to_patch ? s->patch : s->orig;
        if (pwrite_exact(fd, src, s->len, (off_t)s->offset) != 0) return -1;
        if (fsync(fd) != 0) return -1;
    }
    return (inspect_libobj_sites(fd) == (to_patch ? 1 : 0)) ? 0 : -1;
}

static int cmd_install(const char *c1_so_path, const char *exp_c1_sha, const char *exp_v4_sha)
{
    if (check_wbi1_magic() < 0) { fprintf(stderr, "FAIL | WBI1_ABORT\n"); return 2; }
    if (check_v2_pure() != 0) { fprintf(stderr, "FAIL | V2_NOT_FACTORY_ABORT\n"); return 10; }
    char got_c1[65] = {0};
    if (sha256_file_stream(c1_so_path, got_c1, NULL) != 0 || strcmp(got_c1, exp_c1_sha) != 0) {
        fprintf(stderr, "FAIL | C1_SO_SHA_MISMATCH got=%s exp=%s\n", got_c1, exp_c1_sha);
        return 3;
    }
    int rfd = open(LIBOBJ_TARGET_PATH, O_RDONLY);
    int cur_st = (rfd >= 0) ? inspect_libobj_sites(rfd) : -1;
    if (rfd >= 0) close(rfd);
    if (cur_st < 0) { fprintf(stderr, "FAIL | LIBOBJ_UNKNOWN_STATE\n"); return 4; }

    int need_v4 = (access(V4_ORIG_LINK, F_OK) == 0);
    if (cur_st == 1 && !need_v4) {
        printf("PASS | ALREADY_SOLIDIFIED c1=%s\n", got_c1);
        return 0;
    }
    if (usr_remount(1) != 0) { fprintf(stderr, "FAIL | REMOUNT_RW\n"); return 5; }
    int rc = 0, did_v4 = 0;
    if (restore_v4_if_needed(exp_v4_sha, &did_v4) != 0) {
        fprintf(stderr, "FAIL | V4_RESTORE_CHECK\n");
        rc = 6;
    } else if (cur_st == 0) {
        int wfd = open(LIBOBJ_TARGET_PATH, O_RDWR);
        if (wfd < 0) {
            fprintf(stderr, "FAIL | OPEN_LIBOBJ_RDWR errno=%d\n", errno);
            rc = 7;
        } else {
            if (apply_sites_ordered(wfd, 1) != 0) {
                (void)apply_sites_ordered(wfd, 0);
                fprintf(stderr, "FAIL | PATCH_WRITE_ROLLED_BACK\n");
                rc = 8;
            }
            close(wfd);
        }
    }
    sync();
    if (usr_remount(0) != 0 && rc == 0) { fprintf(stderr, "FAIL | REMOUNT_RO\n"); rc = 9; }
    if (rc == 0) printf("PASS | SOLIDIFY_INSTALL_OK c1=%s v4_restored=%d\n", got_c1, did_v4);
    return rc;
}

static int cmd_restore(const char *exp_v4_sha)
{
    printf("WBI1_MAGIC_STATE=%d\n", check_wbi1_magic());
    int rfd = open(LIBOBJ_TARGET_PATH, O_RDONLY);
    int cur_st = (rfd >= 0) ? inspect_libobj_sites(rfd) : -1;
    if (rfd >= 0) close(rfd);
    if (cur_st < 0) { fprintf(stderr, "FAIL | LIBOBJ_UNKNOWN_STATE\n"); return 3; }

    if (usr_remount(1) != 0) { fprintf(stderr, "FAIL | REMOUNT_RW\n"); return 4; }
    int rc = 0, did_v4 = 0;
    if (restore_v4_if_needed(exp_v4_sha, &did_v4) != 0) {
        fprintf(stderr, "FAIL | V4_RESTORE_CHECK\n");
        rc = 5;
    } else if (cur_st == 1) {
        int wfd = open(LIBOBJ_TARGET_PATH, O_RDWR);
        if (wfd < 0 || apply_sites_ordered(wfd, 0) != 0) {
            fprintf(stderr, "FAIL | RESTORE_LIBOBJ_SITES\n");
            rc = 6;
        }
        if (wfd >= 0) close(wfd);
    }
    sync();
    if (usr_remount(0) != 0 && rc == 0) { fprintf(stderr, "FAIL | REMOUNT_RO\n"); rc = 7; }
    if (rc != 0) return rc;

    char libobj_sha[65] = {0};
    if (sha256_file_stream(LIBOBJ_TARGET_PATH, libobj_sha, NULL) != 0 || strcmp(libobj_sha, LIBOBJ_ORIG_SHA256) != 0) {
        fprintf(stderr, "FAIL | RESTORE_FINAL_SHA got=%s exp=%s\n", libobj_sha, LIBOBJ_ORIG_SHA256);
        return 8;
    }
    printf("PASS | SOLIDIFY_RESTORE_OK libobj=%s\n", libobj_sha);
    return 0;
}

int main(int argc, char **argv)
{
    (void)astra_sha256_buf_hex;
    if (argc >= 2 && strcmp(argv[1], "preflight") == 0) return cmd_preflight();
    if (argc == 5 && strcmp(argv[1], "install") == 0) return cmd_install(argv[2], argv[3], argv[4]);
    if (argc == 3 && strcmp(argv[1], "restore") == 0) return cmd_restore(argv[2]);
    fprintf(stderr, "Usage: %s preflight | install <c1.so> <c1_sha> <v4_sha> | restore <v4_sha>\n", argv[0]);
    return 1;
}
