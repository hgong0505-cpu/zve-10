/*
 * 这段代码证明什么：
 *   零外部依赖静态 ARMv7-A 防砖事务引擎 (astra_safe_tx)，提供：
 *   1. preflight：无写入探测 /usr /log /setting 剩余空间、挂载只读属性、WBI1 头部魔数与防砖门禁状态；
 *   2. atomic-patch：单进程内完成原厂哈希核对、原厂黄金备份、纯内存多点补丁拼装、目标哈希预验、
 *      写 .astra_new + fsync + 磁盘回读校验 + 单次 POSIX rename() 原子替换 + fsync(dir) + 最终校验，
 *      从根本上消除 ETXTBSY、运行期 mmap 污染及掉电半补丁变砖风险。
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "astra_sha256_min.h"

static int read_entire_file(const char *path, uint8_t **out_buf, size_t *out_sz, struct stat *out_st)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0 || st.st_size > 32 * 1024 * 1024) {
        close(fd);
        return -1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)st.st_size + 1u);
    if (!buf) { close(fd); return -1; }
    size_t got = 0;
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n <= 0) { free(buf); close(fd); return -1; }
        got += (size_t)n;
    }
    close(fd);
    *out_buf = buf;
    *out_sz = got;
    if (out_st) *out_st = st;
    return 0;
}

static int fsync_parent_dir(const char *filepath)
{
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", filepath);
    char *slash = strrchr(dir, '/');
    if (!slash) snprintf(dir, sizeof(dir), ".");
    else if (slash == dir) dir[1] = '\0';
    else *slash = '\0';
    int dfd = open(dir, O_RDONLY | O_DIRECTORY);
    if (dfd < 0) return -1;
    int rc = fsync(dfd);
    close(dfd);
    return rc;
}

static int write_file_atomic(const char *dst, const uint8_t *buf, size_t sz, mode_t mode, const char *expect_sha)
{
    char tmp[540];
    snprintf(tmp, sizeof(tmp), "%s.astra_new", dst);
    (void)unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777u);
    if (fd < 0) { fprintf(stderr, "FAIL_OPEN_TMP %s errno=%d\n", tmp, errno); return -1; }
    for (size_t off = 0; off < sz; ) {
        ssize_t n = write(fd, buf + off, sz - off);
        if (n <= 0) { fprintf(stderr, "FAIL_WRITE_TMP %s errno=%d\n", tmp, errno); close(fd); (void)unlink(tmp); return -1; }
        off += (size_t)n;
    }
    if (fchmod(fd, mode & 0777u) != 0 || fsync(fd) != 0) {
        fprintf(stderr, "FAIL_FSYNC_TMP %s errno=%d\n", tmp, errno);
        close(fd); (void)unlink(tmp); return -1;
    }
    close(fd);
    uint8_t *rb = NULL;
    size_t rb_sz = 0;
    if (read_entire_file(tmp, &rb, &rb_sz, NULL) != 0 || rb_sz != sz) {
        fprintf(stderr, "FAIL_READBACK_TMP %s\n", tmp);
        free(rb); (void)unlink(tmp); return -1;
    }
    char disk_sha[65];
    astra_sha256_buf_hex(rb, rb_sz, disk_sha);
    free(rb);
    if (strcmp(disk_sha, expect_sha) != 0) {
        fprintf(stderr, "FAIL_TMP_SHA got=%s exp=%s\n", disk_sha, expect_sha);
        (void)unlink(tmp); return -1;
    }
    if (rename(tmp, dst) != 0) {
        fprintf(stderr, "FAIL_RENAME %s -> %s errno=%d\n", tmp, dst, errno);
        (void)unlink(tmp); return -1;
    }
    (void)fsync_parent_dir(dst);
    sync();
    return 0;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_patch_spec(const char *spec, size_t *out_off, uint8_t *out_bytes, size_t max_b, size_t *out_len)
{
    const char *colon = strchr(spec, ':');
    if (!colon || colon == spec) return -1;
    char *endp = NULL;
    unsigned long off = strtoul(spec, &endp, 0);
    if (endp != colon) return -1;
    const char *hx = colon + 1;
    size_t hlen = strlen(hx);
    if (hlen == 0 || (hlen & 1u) != 0 || (hlen / 2u) > max_b) return -1;
    for (size_t i = 0; i < hlen / 2u; i++) {
        int hi = hex_nibble(hx[i * 2]), lo = hex_nibble(hx[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out_bytes[i] = (uint8_t)((hi << 4) | lo);
    }
    *out_off = (size_t)off;
    *out_len = hlen / 2u;
    return 0;
}

static int cmd_preflight(void)
{
    static const char *const mnts[] = { "/usr", "/log", "/setting" };
    for (unsigned i = 0; i < 3u; i++) {
        struct statvfs sv;
        if (statvfs(mnts[i], &sv) == 0) {
            unsigned long long free_kb = ((unsigned long long)sv.f_bavail * (unsigned long long)sv.f_frsize) / 1024ULL;
            printf("FS_%s_FREE_KB=%llu\nFS_%s_RO=%d\nFS_%s_FREE_INODES=%llu\n",
                   mnts[i] + 1, free_kb, mnts[i] + 1, (sv.f_flag & ST_RDONLY) ? 1 : 0,
                   mnts[i] + 1, (unsigned long long)sv.f_favail);
        } else {
            printf("FS_%s_ERR=%d\n", mnts[i] + 1, errno);
        }
    }
    int wfd = open("/dev/nflasha5", O_RDONLY);
    if (wfd >= 0) {
        char magic[5] = {0};
        ssize_t n = read(wfd, magic, 4);
        close(wfd);
        printf("WBI1_MAGIC=%s\n", (n == 4) ? magic : "READ_ERR");
    } else {
        printf("WBI1_MAGIC=UNREADABLE(%d)\n", errno);
    }
    printf("SHIM_EXISTS=%d\nDISABLE_EXISTS=%d\nENABLE_EXISTS=%d\nTRYONCE_EXISTS=%d\nMANIFEST_OK=%d\nPASS | PREFLIGHT_DONE\n",
           access("/usr/lib/appFwBoot.so", F_OK) == 0 ? 1 : 0,
           access("/setting/astra/disable", F_OK) == 0 ? 1 : 0,
           access("/setting/astra/enable", F_OK) == 0 ? 1 : 0,
           access("/setting/astra/try_once", F_OK) == 0 ? 1 : 0,
           access("/log/astra_g5/.manifest_ok", F_OK) == 0 ? 1 : 0);
    return 0;
}

static int cmd_atomic_patch(int argc, char **argv)
{
    if (argc < 7) {
        fprintf(stderr, "USAGE: atomic-patch <target> <backup_dst|-> <orig_sha256> <new_sha256> <off:hex>...\n");
        return 2;
    }
    const char *target = argv[2];
    const char *backup = argv[3];
    const char *orig_sha = argv[4];
    const char *new_sha = argv[5];

    uint8_t *buf = NULL;
    size_t sz = 0;
    struct stat st;
    if (read_entire_file(target, &buf, &sz, &st) != 0) {
        fprintf(stderr, "FAIL_READ_TARGET %s errno=%d\n", target, errno);
        return 1;
    }
    char cur_sha[65];
    astra_sha256_buf_hex(buf, sz, cur_sha);
    if (strcmp(cur_sha, new_sha) == 0) {
        printf("PASS | ALREADY_PATCHED %s sha256=%s\n", target, cur_sha);
        free(buf);
        return 0;
    }
    if (strcmp(cur_sha, orig_sha) != 0) {
        fprintf(stderr, "FAIL_ORIG_HASH_MISMATCH target=%s got=%s exp=%s\n", target, cur_sha, orig_sha);
        free(buf);
        return 1;
    }

    struct statvfs sv;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", target);
    char *sl = strrchr(dir, '/');
    if (sl) *sl = '\0'; else snprintf(dir, sizeof(dir), ".");
    if (statvfs(dir, &sv) == 0) {
        unsigned long long free_b = (unsigned long long)sv.f_bavail * (unsigned long long)sv.f_frsize;
        if (free_b < (unsigned long long)sz * 2ULL + 512ULL * 1024ULL) {
            fprintf(stderr, "FAIL_NO_SPACE dir=%s free=%llu need=%llu\n",
                    dir, free_b, (unsigned long long)sz * 2ULL + 512ULL * 1024ULL);
            free(buf);
            return 1;
        }
    }

    if (strcmp(backup, "-") != 0) {
        uint8_t *bk = NULL;
        size_t bk_sz = 0;
        int need_bk = 1;
        if (read_entire_file(backup, &bk, &bk_sz, NULL) == 0) {
            char bk_sha[65];
            astra_sha256_buf_hex(bk, bk_sz, bk_sha);
            if (strcmp(bk_sha, orig_sha) == 0) need_bk = 0;
            free(bk);
        }
        if (need_bk) {
            if (write_file_atomic(backup, buf, sz, st.st_mode, orig_sha) != 0) {
                fprintf(stderr, "FAIL_BACKUP %s\n", backup);
                free(buf);
                return 1;
            }
            printf("BACKUP_OK %s sha256=%s\n", backup, orig_sha);
        }
    }

    for (int i = 6; i < argc; i++) {
        size_t off = 0, plen = 0;
        uint8_t pbytes[256];
        if (parse_patch_spec(argv[i], &off, pbytes, sizeof(pbytes), &plen) != 0 || off + plen > sz) {
            fprintf(stderr, "FAIL_BAD_PATCH_SPEC %s\n", argv[i]);
            free(buf);
            return 1;
        }
        memcpy(buf + off, pbytes, plen);
    }

    char ram_sha[65];
    astra_sha256_buf_hex(buf, sz, ram_sha);
    if (strcmp(ram_sha, new_sha) != 0) {
        fprintf(stderr, "FAIL_RAM_TARGET_SHA got=%s exp=%s (target untouched)\n", ram_sha, new_sha);
        free(buf);
        return 1;
    }

    if (write_file_atomic(target, buf, sz, st.st_mode, new_sha) != 0) {
        free(buf);
        return 1;
    }
    free(buf);

    uint8_t *fin = NULL;
    size_t fin_sz = 0;
    if (read_entire_file(target, &fin, &fin_sz, NULL) != 0 || fin_sz != sz) {
        fprintf(stderr, "FAIL_FINAL_READBACK %s\n", target);
        free(fin);
        return 1;
    }
    char fin_sha[65];
    astra_sha256_buf_hex(fin, fin_sz, fin_sha);
    free(fin);
    if (strcmp(fin_sha, new_sha) != 0) {
        fprintf(stderr, "FAIL_FINAL_SHA got=%s exp=%s\n", fin_sha, new_sha);
        return 1;
    }
    printf("PASS | ATOMIC_PATCH_OK %s sha256=%s\n", target, fin_sha);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "USAGE: astra_safe_tx <preflight|atomic-patch ...>\n");
        return 2;
    }
    if (strcmp(argv[1], "preflight") == 0) return cmd_preflight();
    if (strcmp(argv[1], "atomic-patch") == 0) return cmd_atomic_patch(argc, argv);
    fprintf(stderr, "UNKNOWN_CMD %s\n", argv[1]);
    return 2;
}
