#ifndef ASTRA_RAMLIVE_H22_PREFS_H
#define ASTRA_RAMLIVE_H22_PREFS_H
/*
 * astra_ramlive_h22_prefs.h —— H22v2 五代原生菜单参数跨拔电池与 STR 记忆 (<= 300 行)
 * 判据：appFw.so (0x0277c00e..0x02782290, 0x02bc3da0/0x02bc3ef4, 0x02bc3c14, 0x02bc52b0) 实证：
 *   1. Backup_nread_multi #1 (2886 项) 返回 -1 填满 SAVE_STRUCT_BASE (+0x07a3c240, 0x5bf0 B)，
 *      随后调用 #2 (1804 项 MR)；仅向 /log/astra_state/g5_backup.bin 原子落盘增量 diff (IEEE CRC32)；
 *   2. 语言/日期格式/12-24h (0x02cf0000/0001/1843) 经单字节 Backup_nread/Backup_write 读写，以 off=0xffff/len=1
 *      标量持久化并兼容旧档 0x02cf0401；过滤 0x02cf0b6d/0b6e/0f03..0f10 等瞬态导航 ID 消除菜单刷盘卡顿。
 */
#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#define RL_H22_STATE_DIR       "/log/astra_state"
#define RL_H22_PREFS_PATH      RL_H22_STATE_DIR "/g5_backup.bin"
#define RL_H22_PREFS_TMP       RL_H22_STATE_DIR "/g5_backup.bin.tmp"
#define RL_H22_MAGIC           0x4B423547u
#define RL_H22_VERSION         1u
#define RL_H22_SAVE_OFF        0x07a3c240u
#define RL_H22_SAVE_SIZE       0x5bf0u
#define RL_H22_MAX_ITEMS       3200u
#define RL_H22_MAX_REC_LEN     4096u
#define RL_H22_MAX_FILE_SZ     (96u * 1024u)
#define RL_H22_DEBOUNCE_MS     3000ULL
#define RL_H22_SETTLE_MS       1500ULL
#define RL_H22_SCALAR_OFF      0xffffu
#define RL_H22_SCALAR_CNT      3u
#define RL_H22_BKID_LANG       0x02cf0000u
#define RL_H22_BKID_DATE_FMT   0x02cf0001u
#define RL_H22_BKID_HOUR_FMT   0x02cf1843u
#define RL_H22_BKID_LANG_APP   0x02cf0401u
#define RL_H22_BKID_SHT_TYPE2  0x02cf02d9u
#define RL_H22_BKID_EFCS       0x02cf02ddu
#define RL_H22_BKID_AF_S_PRI   0x02cf037bu
#define RL_H22_BKID_AF_C_PRI   0x02cf037du
typedef struct __attribute__((packed)) { uint32_t magic; uint16_t version, flags; uint32_t save_size, rec_count, payload_sz, crc32, reserved; } rl_h22_hdr_t;
typedef struct __attribute__((packed)) { uint32_t bkid; uint16_t off, len; } rl_h22_rec_hdr_t;
typedef struct { uint32_t bkid; uint16_t off, raw_sz, mem_len; uint8_t touched, rsv; } rl_h22_item_t;
static const uint32_t    k_rl_h22_sc_ids[RL_H22_SCALAR_CNT] = { RL_H22_BKID_LANG, RL_H22_BKID_DATE_FMT, RL_H22_BKID_HOUR_FMT };
static pthread_mutex_t   g_rl_h22_mtx = PTHREAD_MUTEX_INITIALIZER, g_rl_h22_io_mtx = PTHREAD_MUTEX_INITIALIZER;
static uintptr_t         g_rl_h22_app_base = 0u;
static uint8_t           g_rl_h22_def_save[RL_H22_SAVE_SIZE], g_rl_h22_cur_save[RL_H22_SAVE_SIZE];
static uint8_t           g_rl_h22_sc_valid[RL_H22_SCALAR_CNT], g_rl_h22_sc_val[RL_H22_SCALAR_CNT];
static rl_h22_item_t     g_rl_h22_map[RL_H22_MAX_ITEMS];
static uint32_t          g_rl_h22_map_cnt = 0u, g_rl_h22_def_valid = 0u, g_rl_h22_disk_loaded = 0u, g_rl_h22_sc_loaded = 0u, g_rl_h22_expect_mr = 0u;
static volatile uint32_t g_rl_h22_dirty = 0u, g_rl_h22_r78_mask = 0u, g_rl_h22_bkw_log_cnt = 0u, g_rl_h22_flush_cnt = 0u;
static volatile uint64_t g_rl_h22_dirty_ts_ms = 0ULL, g_rl_h22_last_restore_ms = 0ULL;

static uint32_t rl_h22_crc32(const uint8_t *data, size_t len)
{ uint32_t crc = 0xffffffffu; for (size_t i = 0u; i < len; ++i) { crc ^= (uint32_t)data[i]; for (unsigned b = 0u; b < 8u; ++b) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u))); } return ~crc; }
static inline int rl_h22_scalar_slot(uint32_t bkid) { return (bkid == RL_H22_BKID_LANG) ? 0 : (bkid == RL_H22_BKID_DATE_FMT) ? 1 : (bkid == RL_H22_BKID_HOUR_FMT) ? 2 : -1; }
static inline int rl_h22_is_skipped_bkid(uint32_t bkid)
{
    if ((bkid >= 0x02cf0f03u && bkid <= 0x02cf0f10u) || (bkid >= 0x02cf0f1eu && bkid <= 0x02cf0f24u)) return 1;
    return (bkid == 0x02cf0007u || bkid == 0x02cf0015u || bkid == 0x02cf0016u || bkid == 0x02cf0b6du ||
            bkid == 0x02cf0b6eu || bkid == 0x02cf0b70u || bkid == 0x02cf0bc8u || bkid == 0x02cf10f0u) ? 1 : 0;
}
static inline uint32_t rl_h22_r78_bit(uint32_t bkid)
{ return (bkid == RL_H22_BKID_SHT_TYPE2) ? 1u : (bkid == RL_H22_BKID_EFCS) ? 2u : (bkid == RL_H22_BKID_AF_S_PRI) ? 4u : (bkid == RL_H22_BKID_AF_C_PRI) ? 8u : 0u; }
static int rl_h22_find_item_locked(uint32_t bkid)
{ uint32_t lo = 0u, hi = g_rl_h22_map_cnt; while (lo < hi) { uint32_t m = lo + ((hi - lo) >> 1), k = g_rl_h22_map[m].bkid; if (k == bkid) return (int)m; if (k < bkid) lo = m + 1u; else hi = m; } return -1; }

static void rl_h22_build_map_locked(const uint32_t *ids, void *const *bufs, const uint32_t *sizes, uint32_t cnt)
{
    uintptr_t save_base = g_rl_h22_app_base + RL_H22_SAVE_OFF;
    uint16_t offs[RL_H22_MAX_ITEMS]; uint32_t n = 0u;
    for (uint32_t i = 0u; i < cnt && n < RL_H22_MAX_ITEMS; ++i) {
        uintptr_t bp = (uintptr_t)bufs[i]; uint32_t sz = sizes[i];
        if (bp < save_base || bp >= save_base + RL_H22_SAVE_SIZE || sz == 0u || sz > RL_H22_MAX_REC_LEN) continue;
        uint16_t off = (uint16_t)(bp - save_base);
        if ((uint32_t)off + sz > RL_H22_SAVE_SIZE) continue;
        g_rl_h22_map[n] = (rl_h22_item_t){ ids[i], off, (uint16_t)sz, (uint16_t)sz, 0u, 0u }; offs[n++] = off;
    }
    for (uint32_t gap = n >> 1; gap > 0u; gap >>= 1) {
        for (uint32_t i = gap; i < n; ++i) {
            rl_h22_item_t ti = g_rl_h22_map[i]; uint32_t j = i;
            while (j >= gap && g_rl_h22_map[j - gap].bkid > ti.bkid) { g_rl_h22_map[j] = g_rl_h22_map[j - gap]; j -= gap; }
            g_rl_h22_map[j] = ti;
            uint16_t to = offs[i]; j = i;
            while (j >= gap && offs[j - gap] > to) { offs[j] = offs[j - gap]; j -= gap; }
            offs[j] = to;
        }
    }
    uint32_t u = 0u;
    for (uint32_t i = 0u; i < n; ++i) if (u == 0u || offs[i] != offs[u - 1u]) offs[u++] = offs[i];
    for (uint32_t i = 0u; i < n; ++i) {
        uint16_t off = g_rl_h22_map[i].off, sz = g_rl_h22_map[i].raw_sz; uint32_t lo = 0u, hi = u;
        while (lo < hi) { uint32_t m = lo + ((hi - lo) >> 1); if (offs[m] <= off) lo = m + 1u; else hi = m; }
        uint32_t next_off = (lo < u) ? (uint32_t)offs[lo] : RL_H22_SAVE_SIZE;
        uint32_t gap = (next_off > (uint32_t)off) ? (next_off - (uint32_t)off) : (uint32_t)sz;
        if (sz < 4u && (off & 3u) == 0u && gap >= 4u && (uint32_t)off + 4u <= RL_H22_SAVE_SIZE) g_rl_h22_map[i].mem_len = 4u;
    }
    g_rl_h22_map_cnt = n;
    logf_("RL_H22_PREFS_MAP: mapped=%u/%u save_base=0x%lx", n, cnt, (unsigned long)save_base);
}

static void rl_h22_load_disk_locked(int scalars_only)
{
    int fd = open(RL_H22_PREFS_PATH, O_RDONLY); if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(rl_h22_hdr_t) || st.st_size > (off_t)RL_H22_MAX_FILE_SZ) { close(fd); return; }
    uint8_t *buf = (uint8_t *)malloc((size_t)st.st_size); if (!buf) { close(fd); return; }
    ssize_t got = read(fd, buf, (size_t)st.st_size); close(fd);
    if (got != st.st_size) { free(buf); return; }
    rl_h22_hdr_t hdr; memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != RL_H22_MAGIC || hdr.version != RL_H22_VERSION || hdr.save_size != RL_H22_SAVE_SIZE ||
        hdr.payload_sz > (uint32_t)got - (uint32_t)sizeof(hdr) || rl_h22_crc32(buf + sizeof(hdr), hdr.payload_sz) != hdr.crc32) {
        logf_("RL_H22_PREFS_LOAD: invalid header/CRC32 -> clean defaults"); free(buf); return;
    }
    const uint8_t *p = buf + sizeof(hdr);
    uint32_t pos = 0u, loaded = 0u, sc_loaded = 0u, r78m = 0u;
    int has_lang_sc = 0, has_lang_fb = 0; uint8_t lang_fb = 0u;
    for (uint32_t r = 0u; r < hdr.rec_count && pos + sizeof(rl_h22_rec_hdr_t) <= hdr.payload_sz; ++r) {
        rl_h22_rec_hdr_t rh; memcpy(&rh, p + pos, sizeof(rh)); pos += (uint32_t)sizeof(rh);
        if (rh.len == 0u || pos + rh.len > hdr.payload_sz) break;
        int sl = rl_h22_scalar_slot(rh.bkid);
        if (sl >= 0 && rh.off == RL_H22_SCALAR_OFF && rh.len == 1u) {
            g_rl_h22_sc_val[sl] = p[pos]; g_rl_h22_sc_valid[sl] = 1u; ++sc_loaded; if (sl == 0) has_lang_sc = 1;
        } else {
            if (rh.bkid == RL_H22_BKID_LANG_APP && rh.len == 4u) {
                uint32_t lv = 0u; memcpy(&lv, p + pos, 4u); if (lv <= 0x21u) { lang_fb = (uint8_t)lv; has_lang_fb = 1; }
            }
            if (!scalars_only) {
                int idx = rl_h22_find_item_locked(rh.bkid);
                if (idx >= 0 && !rl_h22_is_skipped_bkid(rh.bkid) && g_rl_h22_map[idx].off == rh.off && g_rl_h22_map[idx].mem_len == rh.len) {
                    memcpy(g_rl_h22_cur_save + rh.off, p + pos, rh.len); g_rl_h22_map[idx].touched = 1u; r78m |= rl_h22_r78_bit(rh.bkid); ++loaded;
                }
            }
        }
        pos += rh.len;
    }
    if (!has_lang_sc && has_lang_fb && !g_rl_h22_sc_valid[0]) { g_rl_h22_sc_val[0] = lang_fb; g_rl_h22_sc_valid[0] = 1u; ++sc_loaded; }
    free(buf); g_rl_h22_sc_loaded = 1u;
    if (!scalars_only) {
        __atomic_store_n(&g_rl_h22_r78_mask, r78m, __ATOMIC_RELEASE);
        logf_("RL_H22_PREFS_LOAD: restored=%u+%usc/%u recs r78_mask=0x%x (%u B)", loaded, sc_loaded, hdr.rec_count, r78m, (unsigned)got);
    } else if (sc_loaded > 0u) {
        logf_("RL_H22_PREFS_SC_LOAD: restored=%u scalars (lang_v=%u val=0x%02x)", sc_loaded, (unsigned)g_rl_h22_sc_valid[0], (unsigned)g_rl_h22_sc_val[0]);
    }
}

static inline int rl_h22_on_backup_nread(uint32_t id, void *buf, uint32_t sz, int *handled)
{
    int sl = rl_h22_scalar_slot(id);
    if (sl < 0 || !buf || sz == 0u) { *handled = 0; return -1; }
    pthread_mutex_lock(&g_rl_h22_mtx);
    if (!g_rl_h22_sc_loaded) { g_rl_h22_sc_loaded = 1u; rl_h22_load_disk_locked(1); }
    int ok = (g_rl_h22_sc_valid[sl] != 0u); uint8_t val = g_rl_h22_sc_val[sl];
    pthread_mutex_unlock(&g_rl_h22_mtx);
    if (!ok) { *handled = 0; return -1; }
    *(uint8_t *)buf = val; *handled = 1; return 1;
}

static void rl_h22_apply_overlay_locked(const char *why)
{
    uint8_t *live = (uint8_t *)(g_rl_h22_app_base + RL_H22_SAVE_OFF); uint32_t applied = 0u;
    for (uint32_t i = 0u; i < g_rl_h22_map_cnt; ++i)
        if (g_rl_h22_map[i].touched) { memcpy(live + g_rl_h22_map[i].off, g_rl_h22_cur_save + g_rl_h22_map[i].off, g_rl_h22_map[i].mem_len); ++applied; }
    __atomic_store_n(&g_rl_h22_last_restore_ms, g5_msec_now(), __ATOMIC_RELEASE);
    if (applied > 0u) logf_("RL_H22_PREFS_APPLY [%s]: overlaid=%u saved items", why, applied);
}

static inline void rl_h22_on_nread_multi(uintptr_t a0, uintptr_t a1, uintptr_t a2)
{
    if (!g_rl_h22_app_base || a0 < 0x10000u || a1 < 0x10000u || a2 < 0x10000u) return;
    const uint32_t *ids = (const uint32_t *)a0, *sizes = (const uint32_t *)a2; void *const *bufs = (void *const *)a1;
    uint32_t cnt = 0u; while (cnt < RL_H22_MAX_ITEMS && ids[cnt] != 0u) ++cnt;
    pthread_mutex_lock(&g_rl_h22_mtx);
    if (cnt >= 2000u) { if (g_rl_h22_map_cnt == 0u) rl_h22_build_map_locked(ids, bufs, sizes, cnt); g_rl_h22_expect_mr = 1u; }
    else if (g_rl_h22_expect_mr && g_rl_h22_map_cnt > 0u) {
        g_rl_h22_expect_mr = 0u;
        const uint8_t *live = (const uint8_t *)(g_rl_h22_app_base + RL_H22_SAVE_OFF);
        if (!g_rl_h22_def_valid) { memcpy(g_rl_h22_def_save, live, RL_H22_SAVE_SIZE); memcpy(g_rl_h22_cur_save, live, RL_H22_SAVE_SIZE); g_rl_h22_def_valid = 1u; }
        if (!g_rl_h22_disk_loaded) { g_rl_h22_disk_loaded = 1u; rl_h22_load_disk_locked(0); rl_h22_apply_overlay_locked("cold_boot"); }
        else                       { rl_h22_apply_overlay_locked("str_wake"); }
    }
    pthread_mutex_unlock(&g_rl_h22_mtx);
}

static inline void rl_h22_on_backup_write(uintptr_t subsys, uintptr_t id, uintptr_t ptr)
{
    if (!g_rl_h22_app_base || subsys != 0x02cfu || __atomic_load_n(&g_real_drawfb_done_cnt, __ATOMIC_ACQUIRE) < 10u) return;
    uint64_t now = g5_msec_now(), rst = __atomic_load_n(&g_rl_h22_last_restore_ms, __ATOMIC_ACQUIRE);
    if (rst != 0ULL && (now - rst) < RL_H22_SETTLE_MS) return;
    uint32_t bkid = (uint32_t)id; if (rl_h22_is_skipped_bkid(bkid)) return;
    int sl = rl_h22_scalar_slot(bkid);
    pthread_mutex_lock(&g_rl_h22_mtx);
    if (sl >= 0 && ptr >= 0x10000u && ptr < 0xc0000000u) {
        uint8_t sv = *(const volatile uint8_t *)ptr;
        if (!g_rl_h22_sc_valid[sl] || g_rl_h22_sc_val[sl] != sv) {
            g_rl_h22_sc_val[sl] = sv; g_rl_h22_sc_valid[sl] = 1u; g_rl_h22_sc_loaded = 1u;
            __atomic_store_n(&g_rl_h22_dirty_ts_ms, now, __ATOMIC_RELAXED); __atomic_store_n(&g_rl_h22_dirty, 1u, __ATOMIC_RELEASE);
            logf_("RL_H22_PREFS_SC_SET: bkid=0x%08x val=0x%02x", bkid, (unsigned)sv);
        }
        pthread_mutex_unlock(&g_rl_h22_mtx); return;
    }
    int idx = g_rl_h22_def_valid ? rl_h22_find_item_locked(bkid) : -1;
    if (idx >= 0) {
        uint16_t off = g_rl_h22_map[idx].off, mlen = g_rl_h22_map[idx].mem_len;
        const uint8_t *live = (const uint8_t *)(g_rl_h22_app_base + RL_H22_SAVE_OFF + off);
        uint8_t prev_t = g_rl_h22_map[idx].touched; uint32_t rbit = rl_h22_r78_bit(bkid);
        int diff_cur = (memcmp(g_rl_h22_cur_save + off, live, mlen) != 0);
        if (diff_cur) memcpy(g_rl_h22_cur_save + off, live, mlen);
        uint8_t new_t = (memcmp(g_rl_h22_cur_save + off, g_rl_h22_def_save + off, mlen) == 0 && rbit == 0u) ? 0u : 1u;
        g_rl_h22_map[idx].touched = new_t;
        if (rbit) __atomic_or_fetch(&g_rl_h22_r78_mask, rbit, __ATOMIC_RELEASE);
        if (diff_cur || new_t != prev_t) {
            __atomic_store_n(&g_rl_h22_dirty_ts_ms, now, __ATOMIC_RELAXED); __atomic_store_n(&g_rl_h22_dirty, 1u, __ATOMIC_RELEASE);
            uint32_t n = __sync_add_and_fetch(&g_rl_h22_bkw_log_cnt, 1u);
            if (n <= 32u) {
                uint32_t v = (mlen >= 4u) ? *(const uint32_t *)(g_rl_h22_cur_save + off) : (uint32_t)g_rl_h22_cur_save[off];
                logf_("RL_H22_PREFS_SET #%u: bkid=0x%08x off=0x%x len=%u val=0x%x t=%u", n, bkid, (unsigned)off, (unsigned)mlen, v, (unsigned)new_t);
            }
        }
    }
    pthread_mutex_unlock(&g_rl_h22_mtx);
}

static void rl_h22_flush_now(const char *why)
{
    int is_pwr = (why && strcmp(why, "poweroff") == 0), sync_dir = (is_pwr || (why && why[0] == 's'));
    if (__atomic_exchange_n(&g_rl_h22_dirty, 0u, __ATOMIC_ACQ_REL) == 0u) {
        if (is_pwr) { pthread_mutex_lock(&g_rl_h22_io_mtx); pthread_mutex_unlock(&g_rl_h22_io_mtx); }
        return;
    }
    pthread_mutex_lock(&g_rl_h22_mtx);
    uint32_t rec_cnt = 0u, pay_sz = 0u;
    if (g_rl_h22_def_valid)
        for (uint32_t i = 0u; i < g_rl_h22_map_cnt; ++i)
            if (g_rl_h22_map[i].touched) { ++rec_cnt; pay_sz += (uint32_t)sizeof(rl_h22_rec_hdr_t) + (uint32_t)g_rl_h22_map[i].mem_len; }
    for (uint32_t s = 0u; s < RL_H22_SCALAR_CNT; ++s)
        if (g_rl_h22_sc_valid[s]) { ++rec_cnt; pay_sz += (uint32_t)sizeof(rl_h22_rec_hdr_t) + 1u; }
    size_t tot_sz = sizeof(rl_h22_hdr_t) + (size_t)pay_sz;
    uint8_t *blob = (rec_cnt > 0u && tot_sz <= RL_H22_MAX_FILE_SZ) ? (uint8_t *)malloc(tot_sz) : NULL;
    if (blob) {
        uint8_t *p = blob + sizeof(rl_h22_hdr_t);
        if (g_rl_h22_def_valid)
            for (uint32_t i = 0u; i < g_rl_h22_map_cnt; ++i) {
                if (!g_rl_h22_map[i].touched) continue;
                rl_h22_rec_hdr_t rh = { g_rl_h22_map[i].bkid, g_rl_h22_map[i].off, g_rl_h22_map[i].mem_len };
                memcpy(p, &rh, sizeof(rh)); p += sizeof(rh); memcpy(p, g_rl_h22_cur_save + rh.off, rh.len); p += rh.len;
            }
        for (uint32_t s = 0u; s < RL_H22_SCALAR_CNT; ++s) {
            if (!g_rl_h22_sc_valid[s]) continue;
            rl_h22_rec_hdr_t rh = { k_rl_h22_sc_ids[s], RL_H22_SCALAR_OFF, 1u };
            memcpy(p, &rh, sizeof(rh)); p += sizeof(rh); *p++ = g_rl_h22_sc_val[s];
        }
        rl_h22_hdr_t hdr = { RL_H22_MAGIC, RL_H22_VERSION, 0u, RL_H22_SAVE_SIZE, rec_cnt, pay_sz, rl_h22_crc32(blob + sizeof(rl_h22_hdr_t), pay_sz), 0u };
        memcpy(blob, &hdr, sizeof(hdr));
    }
    pthread_mutex_unlock(&g_rl_h22_mtx);

    pthread_mutex_lock(&g_rl_h22_io_mtx);
    if (rec_cnt == 0u) { (void)unlink(RL_H22_PREFS_PATH); pthread_mutex_unlock(&g_rl_h22_io_mtx); return; }
    if (!blob) { pthread_mutex_unlock(&g_rl_h22_io_mtx); return; }
    (void)mkdir(RL_H22_STATE_DIR, 0755);
    int fd = open(RL_H22_PREFS_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644), ok = 0;
    if (fd >= 0) {
        size_t wr = 0u; while (wr < tot_sz) { ssize_t w = write(fd, blob + wr, tot_sz - wr); if (w <= 0) break; wr += (size_t)w; }
        if (wr == tot_sz && fsync(fd) == 0) ok = 1;
        close(fd);
    }
    free(blob);
    if (ok && rename(RL_H22_PREFS_TMP, RL_H22_PREFS_PATH) == 0) {
        if (sync_dir) { int dfd = open(RL_H22_STATE_DIR, O_RDONLY | O_DIRECTORY); if (dfd >= 0) { (void)fsync(dfd); close(dfd); } }
        uint32_t fc = __sync_add_and_fetch(&g_rl_h22_flush_cnt, 1u);
        if (fc <= 32u || (fc % 16u) == 0u) logf_("RL_H22_PREFS_FLUSH #%u [%s]: saved %u recs (%u B)", fc, why ? why : "?", rec_cnt, (unsigned)tot_sz);
    } else { (void)unlink(RL_H22_PREFS_TMP); __atomic_store_n(&g_rl_h22_dirty, 1u, __ATOMIC_RELEASE); }
    pthread_mutex_unlock(&g_rl_h22_io_mtx);
}

static void rl_h22_poll_flush_bg(int rec_busy)
{ if (!rec_busy && __atomic_load_n(&g_rl_h22_dirty, __ATOMIC_ACQUIRE) != 0u && (g5_msec_now() - __atomic_load_n(&g_rl_h22_dirty_ts_ms, __ATOMIC_RELAXED)) >= RL_H22_DEBOUNCE_MS) rl_h22_flush_now("bg_debounce"); }
static void rl_h22_reset_all(const char *why)
{
    pthread_mutex_lock(&g_rl_h22_mtx);
    for (uint32_t i = 0u; i < g_rl_h22_map_cnt; ++i) g_rl_h22_map[i].touched = 0u;
    memset(g_rl_h22_sc_valid, 0, sizeof(g_rl_h22_sc_valid)); memset(g_rl_h22_sc_val, 0, sizeof(g_rl_h22_sc_val)); g_rl_h22_sc_loaded = 1u;
    if (g_rl_h22_def_valid) memcpy(g_rl_h22_cur_save, g_rl_h22_def_save, RL_H22_SAVE_SIZE);
    __atomic_store_n(&g_rl_h22_dirty, 0u, __ATOMIC_RELEASE); __atomic_store_n(&g_rl_h22_r78_mask, 0u, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_rl_h22_mtx);
    pthread_mutex_lock(&g_rl_h22_io_mtx); (void)unlink(RL_H22_PREFS_TMP); (void)unlink(RL_H22_PREFS_PATH); pthread_mutex_unlock(&g_rl_h22_io_mtx);
    logf_("RL_H22_PREFS_RESET [%s]: cleared %s", why ? why : "?", RL_H22_PREFS_PATH);
}
static inline void rl_h22_init_prefs(uintptr_t app_base)
{ g_rl_h22_app_base = app_base; logf_("RL_H22_PREFS_INIT: path=%s save_off=0x%x save_sz=0x%x (zero factory-nvram writes)", RL_H22_PREFS_PATH, RL_H22_SAVE_OFF, RL_H22_SAVE_SIZE); }
#endif
#endif
