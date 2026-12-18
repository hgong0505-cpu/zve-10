#ifndef ASTRA_RAMLIVE_R25_AVBBC_H
#define ASTRA_RAMLIVE_R25_AVBBC_H

/*
 * astra_ramlive_r25_avbbc.h —— R25 四代/五代 AVBBC DSP 回复队列 (0x00c70047) 移交与防死锁模块
 *
 * 判据（这段代码证明什么）：
 *   1. 经真机 R24f 日志 (L1325..L1327, L1405..L1623) 与 libmp5.so / libmpr.so / libosal_uipc.so
 *      三边反汇编实证：
 *      - 插物理 SD 卡进入 RL_SEQ_MODE_TRANS #1 (curr[1]->next[3]) 时，mpr::EnterRec 成功分配 DMM 并向
 *        execRecMovie 依次入队 ExecEncOpen 与 ExecIssueEvent(0x1030)；
 *      - ExecEncOpen -> Codec::EncOpen -> SendMsgToAvbbc (libmp5+0x21367c) 向 AVBBC 队列 0x0055001f
 *        发送 36B 消息后阻塞于 signalLock::wait(-1) (libmp5+0x213728)，等待回复队列 0x00c70047；
 *      - 但四代 libmpr.so 开机已在 libmpr+0x377676 对同一内核队列 0x00c70047 注册回调 libmpr+0x372d9d
 *        （且丢弃了 cb_id），导致五代 mpr::Codec::Init (+0x211670) 的 osal_reg_msg_queue_cb(0x00c70047)
 *        被拒或回包被四代回调吞掉并 osal_free_msg，致 execRecMovie 永久死锁、evt=0x1030 永不发出，
 *        进而死锁 RL_SEQ_MODE_TRANS #1 及后续全部拍照切模式、光圈/快门 UI、快门释放与回放 (Accessing...)。
 *   2. 经实证，Gen4 libmpr+0x372d9c 与 Gen5 libmp5+0x215a3c 回调签名完全一致 (void cb(void *msg, void *arg))，
 *      且 AVBBC 消息头 (+0x1c msg_id, +0x02 cmd_id) 与 0x440/0x4e0/0x190 事件码跨代一致：
 *      - 校验 8B 签名后将四代 libmpr+0x372d9c 纯内存 COW 跳转至 rl_r25_avbbc_cb_relay，直接转发给五代
 *        libmp5+0x215a3d (CallbackFromAvbbc)；
 *      - Hook libmp5 GOT[osal_reg_msg_queue_cb] (+0x286a54)：当 qid==0x00c70047 且原注册因四代已占位
 *        返回非 0 时，凭借已接管的四代回调返回 0，让 Codec::Init 完成 SetExpectedCodecEvent 与 s_isInitialized=1；
 *      - Hook libmp5 GOT[SendMsgToAvbbc] (+0x285be0) 与 GOT[signalLock::wait] (+0x284754)：记录前 24 次
 *        AVBBC 交互耗时，并将来自 SendMsgToAvbbc 的无限等待 (-1) 兜底限幅为 2.5s，杜绝任何编解码命令死锁序列线程。
 */
#ifdef ZVE10_RAMLIVE

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <dlfcn.h>
#include <sys/mman.h>

#define RL_R25_AVBBC_RX_QID       0x00c70047u
#define RL_R25_AVBBC_WAIT_CAP_US  2500000u  /* 2.5s 防永久死锁上限，正常回执 <10ms */

typedef void (*rl_r25_avbbc_cb_fn_t)(void *msg, void *arg);
typedef int  (*rl_r25_reg_qcb_fn_t)(uint32_t qid, uint32_t *out_cb_id, void *cb, void *arg);
typedef int  (*rl_r25_sig_wait_fn_t)(void *lock, uint32_t timeout_us);
typedef int  (*rl_r25_send_avbbc_fn_t)(void *payload_mpr, void *payload_codec);

static uintptr_t               g_rl_r25_mp5_base      = 0u;
static rl_r25_avbbc_cb_fn_t    g_rl_r25_g5_cb         = NULL;
static rl_r25_reg_qcb_fn_t     g_rl_r25_orig_reg_qcb  = NULL;
static rl_r25_sig_wait_fn_t    g_rl_r25_orig_sig_wait = NULL;
static rl_r25_send_avbbc_fn_t  g_rl_r25_orig_send     = NULL;
static volatile int            g_rl_r25_g4_relay_ok   = 0;
static volatile uint32_t       g_rl_r25_cb_cnt        = 0u;
static volatile uint32_t       g_rl_r25_tx_cnt        = 0u;
static volatile uint32_t       g_rl_r25_pb_cb_cnt     = 0u;
static volatile uint32_t       g_rl_r25_pb_tx_cnt     = 0u;
static volatile uint32_t       g_rl_r25_tmo_cnt       = 0u;

static inline int rl_r25_ptr_ok(uintptr_t p)
{
    return (p >= 0x10000u && p < 0xc0000000u && (p & 3u) == 0u);
}

static inline int rl_r25_is_pb_msg(uint32_t msg_id, uint16_t cmd_id)
{
    if (msg_id == 0x220u || msg_id == 0x1620u || msg_id == 0x1510u) return 1;
    if (msg_id == 0x4e0u && ((cmd_id >= 0x2du && cmd_id <= 0x35u) ||
                             (cmd_id >= 0x8au && cmd_id <= 0x92u))) return 1;
    return 0;
}

static void rl_r25_avbbc_cb_relay(void *msg, void *arg)
{
    uint32_t seq = __sync_add_and_fetch(&g_rl_r25_cb_cnt, 1u);
    if (rl_r25_ptr_ok((uintptr_t)msg)) {
        uint32_t msg_id = *(const uint32_t *)((const uint8_t *)msg + 0x1cu);
        uint16_t cmd_id = *(const uint16_t *)((const uint8_t *)msg + 0x02u);
        uint32_t err    = *(const uint32_t *)((const uint8_t *)msg + 0x0cu);
        int is_pb = rl_r25_is_pb_msg(msg_id, cmd_id);
        uint32_t pb_seq = is_pb ? __sync_add_and_fetch(&g_rl_r25_pb_cb_cnt, 1u) : 0u;
        if (seq <= 24u || (is_pb && pb_seq <= 120u)) {
            logf_("RL_R25_AVBBC_CB #%u: g4_relay(0x00c70047) -> g5 CallbackFromAvbbc msg=%p id=0x%x cmd=0x%x err=0x%x",
                  seq, msg, msg_id, (unsigned)cmd_id, err);
        }
    }
    if (g_rl_r25_g5_cb) {
        g_rl_r25_g5_cb(msg, arg);
    }
}

static int rl_r25_wrap_reg_qcb(uint32_t qid, uint32_t *out_cb_id, void *cb, void *arg)
{
    int rc = g_rl_r25_orig_reg_qcb ? g_rl_r25_orig_reg_qcb(qid, out_cb_id, cb, arg) : -1;
    if (qid == RL_R25_AVBBC_RX_QID) {
        int final_rc = rc;
        if (rc != 0 && g_rl_r25_g4_relay_ok) {
            if (out_cb_id) *out_cb_id = 0u;
            final_rc = 0;
        }
        logf_("RL_R25_AVBBC_REG: qid=0x%08x orig_rc=%d final_rc=%d cb=%p g4_relay=%d",
              qid, rc, final_rc, cb, g_rl_r25_g4_relay_ok);
        return final_rc;
    }
    return rc;
}

static int rl_r25_wrap_sig_wait(void *lock, uint32_t timeout_us)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1u;
    int from_avbbc = (g_rl_r25_mp5_base != 0u &&
                      lr >= g_rl_r25_mp5_base + 0x0021367cu &&
                      lr <  g_rl_r25_mp5_base + 0x00213764u);
    uint32_t eff = (from_avbbc && timeout_us == 0xffffffffu) ? RL_R25_AVBBC_WAIT_CAP_US : timeout_us;
    int rc = g_rl_r25_orig_sig_wait ? g_rl_r25_orig_sig_wait(lock, eff) : -1;
    if (from_avbbc && rc != 0) {
        uint32_t tc = __sync_add_and_fetch(&g_rl_r25_tmo_cnt, 1u);
        if (tc <= 16u) {
            logf_("RL_R25_AVBBC_WAIT_TMO #%u: SendMsgToAvbbc wait(%uus) rc=%d (防止死锁放行)",
                  tc, eff, rc);
        }
    }
    return rc;
}

static int rl_r25_wrap_send_avbbc(void *payload_mpr, void *payload_codec)
{
    uint32_t msg_id = 0u, psz = 0u, pva = 0u;
    uint16_t cmd_id = 0u;
    uint8_t  ctype  = 0u, fmt = 0u;
    uint32_t b03 = 0u, b47 = 0u;
    int clamped = 0;
    if (rl_r25_ptr_ok((uintptr_t)payload_mpr)) {
        uint8_t *p = (uint8_t *)payload_mpr;
        msg_id = *(const uint32_t *)(p + 0x1cu);
        cmd_id = *(const uint16_t *)(p + 0x02u);
        psz    = *(const uint32_t *)(p + 0x08u);
        ctype  = p[0x10u];
        fmt    = p[0x14u];
        pva    = *(const uint32_t *)(p + 0x20u);
        /* R34: Gen4 libmpr+0x3751a6 DecChangeSpeed(0x220/0x1620, cmd=2) 仅收 4B，Gen5 发 0x20B */
        if ((msg_id == 0x220u || msg_id == 0x1620u) && cmd_id == 2u && psz == 0x20u) {
            *(uint32_t *)(p + 0x08u) = 4u;
            psz = 4u;
            clamped = 1;
        }
        if (rl_r25_ptr_ok((uintptr_t)pva) && psz >= 4u) {
            b03 = *(const uint32_t *)(uintptr_t)pva;
            if (psz >= 8u) b47 = *(const uint32_t *)((uintptr_t)pva + 4u);
        }
    }
    uint64_t t0 = g5_msec_now();
    int rc = g_rl_r25_orig_send ? g_rl_r25_orig_send(payload_mpr, payload_codec) : 0;
    uint64_t dt = g5_msec_now() - t0;
    uint32_t seq = __sync_add_and_fetch(&g_rl_r25_tx_cnt, 1u);
    int is_pb = rl_r25_is_pb_msg(msg_id, cmd_id);
    uint32_t pb_seq = is_pb ? __sync_add_and_fetch(&g_rl_r25_pb_tx_cnt, 1u) : 0u;
    if (seq <= 24u || (is_pb && pb_seq <= 120u) || rc == 0 || dt >= 500u || clamped) {
        if (is_pb) {
            logf_("RL_R25_AVBBC_TX #%u: id=0x%x cmd=0x%x sz=0x%x%s ctype=0x%x fmt=0x%x w0=0x%08x w1=0x%08x -> rc=%d dt=%llums",
                  seq, msg_id, (unsigned)cmd_id, psz, clamped ? "(0x20->4)" : "",
                  (unsigned)ctype, (unsigned)fmt, b03, b47, rc, (unsigned long long)dt);
        } else {
            logf_("RL_R25_AVBBC_TX #%u: id=0x%x cmd=0x%x ctype=0x%x fmt=0x%x -> rc=%d dt=%llums",
                  seq, msg_id, (unsigned)cmd_id, (unsigned)ctype, (unsigned)fmt, rc, (unsigned long long)dt);
        }
    }
    return rc;
}

static inline void rl_r25_install_avbbc(uintptr_t mp5_base, uintptr_t mpr_base)
{
    if (!mp5_base) return;
    g_rl_r25_mp5_base = mp5_base;

    static const uint8_t sig_g4_cb[8] = { 0xb0u, 0xb5u, 0x04u, 0x46u, 0x00u, 0xafu, 0xc0u, 0x69u };
    static const uint8_t sig_g5_cb[8] = { 0xf0u, 0xb5u, 0x8du, 0xb0u, 0x04u, 0x46u, 0x00u, 0xafu };
    static const uint8_t sig_g5_tx[8] = { 0x2du, 0xe9u, 0xf0u, 0x41u, 0x8eu, 0xb0u, 0x00u, 0xafu };
    static const uint8_t sig_g5_sw[8] = { 0xb1u, 0xf1u, 0xffu, 0x3fu, 0xf0u, 0xb5u, 0x83u, 0xb0u };

    uintptr_t g5_cb_va = mp5_base + 0x00215a3cu;
    uintptr_t g5_tx_va = mp5_base + 0x0021367cu;
    uintptr_t g5_sw_va = mp5_base + 0x000c07fcu;

    int ok_g5_cb = (memcmp((const void *)g5_cb_va, sig_g5_cb, 8u) == 0);
    int ok_g5_tx = (memcmp((const void *)g5_tx_va, sig_g5_tx, 8u) == 0);
    int ok_g5_sw = (memcmp((const void *)g5_sw_va, sig_g5_sw, 8u) == 0);

    if (ok_g5_cb) {
        g_rl_r25_g5_cb = (rl_r25_avbbc_cb_fn_t)(g5_cb_va | 1u);
    }

    int relay_ok = 0;
    if (mpr_base && ok_g5_cb) {
        uintptr_t g4_cb_va = mpr_base + 0x00372d9cu;
        if (memcmp((const void *)g4_cb_va, sig_g4_cb, 8u) == 0) {
            patch_thumb_jump((void *)g4_cb_va, (void *)rl_r25_avbbc_cb_relay, "libmpr:CallbackFromAvbbc->g5");
            (void)mprotect((void *)(g4_cb_va & ~(uintptr_t)0xfffu), 4096u * 2u, PROT_READ | PROT_EXEC);
            relay_ok = 1;
            g_rl_r25_g4_relay_ok = 1;
        } else {
            logf_("RL_R25_AVBBC_INIT WARN: libmpr+0x372d9c 8B 签名不匹配，跳过回调接管");
        }
    }

    g_rl_r25_orig_reg_qcb = (rl_r25_reg_qcb_fn_t)dlsym(RTLD_DEFAULT, "osal_reg_msg_queue_cb");
    if (g_rl_r25_orig_reg_qcb) {
        hook_got_slot(mp5_base, 0x00286a54u, (void *)rl_r25_wrap_reg_qcb, "libmp5 GOT[osal_reg_msg_queue_cb]");
    }
    if (ok_g5_sw) {
        g_rl_r25_orig_sig_wait = (rl_r25_sig_wait_fn_t)(g5_sw_va | 1u);
        hook_got_slot(mp5_base, 0x00284754u, (void *)rl_r25_wrap_sig_wait, "libmp5 GOT[signalLock::wait]");
    }
    if (ok_g5_tx) {
        g_rl_r25_orig_send = (rl_r25_send_avbbc_fn_t)(g5_tx_va | 1u);
        hook_got_slot(mp5_base, 0x00285be0u, (void *)rl_r25_wrap_send_avbbc, "libmp5 GOT[SendMsgToAvbbc]");
    }

    logf_("RL_R25_AVBBC_INIT: mp5=0x%lx mpr=0x%lx relay=%d reg=%d sw=%d tx=%d (0x00c70047 handover ready)",
          (unsigned long)mp5_base, (unsigned long)mpr_base, relay_ok,
          g_rl_r25_orig_reg_qcb ? 1 : 0, ok_g5_sw, ok_g5_tx);
}

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R25_AVBBC_H */
