/*
 * astra_odirect_dump.c -- ZV-E10 免 Pico 纯 USB 零磨损 O_RDONLY|O_DIRECT 分区流式读取与校验器
 *   1. 强制以 O_RDONLY|O_DIRECT (4KB 对齐) 直通 muminblk 物理 NAND, 彻底绕过 WBI1 bdev 页缓存 (s_sbh Page 0);
 *   2. 导出目标硬锁 /tmp/jiritsu/ram/ 内存 tmpfs 前缀, 物理上杜绝向任何 NAND / SD 分区发起写操作;
 *   3. 首片 (offset==0) 自动比对缓冲读与 O_DIRECT 读出的 Page 0, 输出 PAGE0_CACHE_SHADOW=0|1 诊断遥测.
 */
#define _GNU_SOURCE
#include <sys/types.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "astra_sha256_min.h"

#define ALIGN_4K        4096u
#define IO_CHUNK_BYTES  262144u
#define RAM_OUT_PREFIX  "/tmp/jiritsu/ram/"

static uint8_t *alloc_aligned_4k(size_t sz, void **raw_out) {
    void *p = malloc(sz + ALIGN_4K);
    if (!p) return NULL;
    *raw_out = p;
    return (uint8_t *)(((uintptr_t)p + (ALIGN_4K - 1u)) & ~(uintptr_t)(ALIGN_4K - 1u));
}

static ssize_t pread_retry(int fd, void *buf, size_t len, off_t off) {
    ssize_t n;
    do { n = pread(fd, buf, len, off); } while (n < 0 && errno == EINTR);
    return n;
}

static int write_all(int fd, const uint8_t *buf, size_t len) {
    for (size_t done = 0; done < len; ) {
        ssize_t n = write(fd, buf + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static void sha256_update_aligned64(astra_sha256_ctx_t *ctx, const uint8_t *p, size_t len) {
    for (size_t off = 0; off < len; off += 64u) astra_sha256_transform(ctx, p + off);
    ctx->bitlen += (uint64_t)len * 8ULL;
}

static int parse_u64_exact(const char *s, uint64_t *out) {
    if (!s || !*s) return -1;
    uint64_t base = 10u, v = 0u;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16u; s += 2; if (!*s) return -1; }
    for (; *s; s++) {
        uint32_t d = (*s >= '0' && *s <= '9') ? (uint32_t)(*s - '0') :
                     (*s >= 'a' && *s <= 'f') ? (uint32_t)(*s - 'a' + 10) :
                     (*s >= 'A' && *s <= 'F') ? (uint32_t)(*s - 'A' + 10) : 99u;
        if (d >= base || v > (UINT64_MAX - d) / base) return -1;
        v = v * base + d;
    }
    *out = v;
    return 0;
}

static int probe_page0_shadow(const char *dev_path, const uint8_t *odirect_pg0) {
    int bfd = open(dev_path, O_RDONLY);
    if (bfd < 0) return -1;
    uint8_t bbuf[ALIGN_4K];
    ssize_t n = pread_retry(bfd, bbuf, ALIGN_4K, 0);
    close(bfd);
    if (n != (ssize_t)ALIGN_4K) return -1;
    return (memcmp(bbuf, odirect_pg0, ALIGN_4K) != 0) ? 1 : 0;
}

static int open_source_odirect(const char *dev_path, uint64_t need_end, int allow_reg) {
    struct stat st;
    if (stat(dev_path, &st) != 0) return -1;
    int is_blk = S_ISBLK(st.st_mode);
    if (!is_blk && !(allow_reg && S_ISREG(st.st_mode))) { errno = ENOTBLK; return -1; }
    int fd = open(dev_path, O_RDONLY | O_DIRECT);
    if (fd < 0 && !is_blk && allow_reg && errno == EINVAL) fd = open(dev_path, O_RDONLY);
    if (fd < 0) return -1;
    uint64_t total = 0;
    if (is_blk) {
        if (ioctl(fd, BLKGETSIZE64, &total) != 0) { close(fd); return -1; }
    } else {
        total = (uint64_t)st.st_size;
    }
    if (need_end > total || need_end > 0x7FFF0000ULL) { close(fd); errno = ERANGE; return -1; }
    return fd;
}

static int run_stream(const char *dev_path, uint64_t off_b, uint64_t len_b, const char *out_path, int allow_reg) {
    if (len_b == 0u || (off_b % ALIGN_4K) != 0u || (len_b % ALIGN_4K) != 0u) {
        fprintf(stderr, "FAIL | UNALIGNED_4K off=%llu len=%llu\n", (unsigned long long)off_b, (unsigned long long)len_b);
        return 2;
    }
    if (out_path && strncmp(out_path, RAM_OUT_PREFIX, sizeof(RAM_OUT_PREFIX) - 1u) != 0) {
        fprintf(stderr, "FAIL | OUT_PATH_NOT_RAM_TMPFS path=%s\n", out_path);
        return 3;
    }
    int dfd = open_source_odirect(dev_path, off_b + len_b, allow_reg);
    if (dfd < 0) {
        fprintf(stderr, "FAIL | OPEN_ODIRECT_SRC errno=%d path=%s\n", errno, dev_path);
        return 4;
    }
    int ofd = -1;
    if (out_path) {
        ofd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (ofd < 0) {
            fprintf(stderr, "FAIL | OPEN_RAM_OUT errno=%d path=%s\n", errno, out_path);
            close(dfd);
            return 5;
        }
    }
    void *raw_a = NULL;
    uint8_t *buf = alloc_aligned_4k(IO_CHUNK_BYTES, &raw_a);
    if (!buf) { if (ofd >= 0) close(ofd); close(dfd); return 6; }

    astra_sha256_ctx_t ctx;
    astra_sha256_init(&ctx);
    int shadow = -1;
    for (uint64_t pos = 0; pos < len_b; ) {
        size_t cur = (len_b - pos > IO_CHUNK_BYTES) ? IO_CHUNK_BYTES : (size_t)(len_b - pos);
        if (pread_retry(dfd, buf, cur, (off_t)(off_b + pos)) != (ssize_t)cur) {
            fprintf(stderr, "FAIL | PREAD_ODIRECT errno=%d off=%llu\n", errno, (unsigned long long)(off_b + pos));
            free(raw_a); if (ofd >= 0) close(ofd); close(dfd); return 7;
        }
        if (off_b == 0u && pos == 0u) shadow = probe_page0_shadow(dev_path, buf);
        sha256_update_aligned64(&ctx, buf, cur);
        if (ofd >= 0 && write_all(ofd, buf, cur) != 0) {
            fprintf(stderr, "FAIL | WRITE_RAM_OUT errno=%d\n", errno);
            free(raw_a); close(ofd); close(dfd); return 8;
        }
        pos += (uint64_t)cur;
    }
    free(raw_a);
    if (ofd >= 0 && close(ofd) != 0) { close(dfd); return 8; }
    close(dfd);

    char hex[65];
    astra_sha256_final_hex(&ctx, hex);
    if (shadow >= 0) printf("PAGE0_CACHE_SHADOW=%d\n", shadow);
    printf("%s=%s\nBYTES=%llu\n", out_path ? "CHUNK_SHA256" : "DEV_ODIRECT_SHA256", hex, (unsigned long long)len_b);
    return 0;
}

int main(int argc, char **argv) {
    int allow_reg = 0;
    if (argc > 1 && strcmp(argv[argc - 1], "--allow-regfile") == 0) { allow_reg = 1; argc--; }
    uint64_t off_b = 0, len_b = 0;
    if (argc == 6 && strcmp(argv[1], "slice") == 0 && parse_u64_exact(argv[3], &off_b) == 0 && parse_u64_exact(argv[4], &len_b) == 0) {
        return run_stream(argv[2], off_b, len_b, argv[5], allow_reg);
    }
    if (argc == 4 && strcmp(argv[1], "sha256") == 0 && parse_u64_exact(argv[3], &len_b) == 0) {
        return run_stream(argv[2], 0u, len_b, NULL, allow_reg);
    }
    fprintf(stderr, "Usage: %s slice <dev> <off_bytes> <len_bytes> /tmp/jiritsu/ram/<file> | sha256 <dev> <len_bytes>\n", argv[0]);
    return 1;
}
