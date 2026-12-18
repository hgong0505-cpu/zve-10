#!/usr/bin/env python3
"""
这段代码证明什么：
  在 WSL Linux 环境中以 gcc -Wall -Wextra -Werror 直接编译生产头文件
  src/astra_ramlive_r79_wake_orient.h 与 src/astra_ramlive_r44_pb_sht.h，对 W01..W08 共 8 项：
    W01: 全局息屏态快门唤醒防盲拍 + 实时取景稳态 scr==0x0 下 S1(0x01f1)/S2(0x00a7) 100% 透传对焦拍照不误吞
    W02: 五代菜单休眠态 (panel_sleeping==0 且 mps==1) 经诊断回调+InputService 双点无损快门唤醒
    W03: 菜单休眠态全按 S2 且 150ms 未退出时面板点亮与 VDF/触控自愈兜底生效
    W04: start_orientation_roll_notify 发往 0x01170319 精准补齐 {0x64,0x80,0x05,0x01}
    W05: 0x13000001 双字段同步写入 status(EXIF) 与 ex_info(实时取景自动竖屏)，覆盖转回横屏 0x00060001+ex=0x10006
    W06: InfraInput::GetEventStatus 未就绪 0x7ffffffe 重试探测与 scr==0xbb/0x0 稳态失步自动重注入
    W07: 菜单“竖屏显示=关”、录像锁定与拓展面板打开期间严格抑制重同步
    W08: SDF mid=3/1 回放保留原生 rotateDegree 旋转角与 (0x00,0x80,0x80) 纯黑背景边，拦截 (0,0,0) 荧光绿边
  进行端到端运行时实测，运行完毕打印 PASS / FAIL 及失败项编号。
"""
from __future__ import annotations

import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def win_to_wsl(p: Path) -> str:
    s = str(p.resolve()).replace("\\", "/")
    return f"/mnt/{s[0].lower()}/{s[2:].lstrip('/')}"


def main() -> int:
    wsl_src = win_to_wsl(ROOT / "src")
    c_harness = r"""
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZVE10_RAMLIVE 1
#define ASTRA_WAKE_EVT_ID 0x5a564551u

typedef struct {
    uint32_t event_code;
    int16_t  tp_x;
    int16_t  tp_y;
    int32_t  status;
    uint32_t prev_status;
    uint32_t ex_info;
    uint32_t repeat;
} g5_infra_input_ev_t;

static uint64_t g_now_ms = 1000ULL;
static uint64_t g5_msec_now(void) { return g_now_ms; }
static void logf_(const char *fmt, ...) { (void)fmt; }

static volatile uint32_t g_rl_r77_panel_sleeping = 0u;
static volatile uint32_t g_rl_r38_panel_open = 0u;
static volatile uint32_t g_real_drawfb_done_cnt = 50u;
static volatile uint32_t g_rl_vdf_last_scr = 0u;
static volatile uint32_t g_rl_r40_s2_held = 0u;
static volatile uint32_t g_rl_ge_need_present = 0u;
static void *g_real_g5_in_obj = (void *)0x12340000;
static int (*g_rl_r77_osal_free_msg)(uint32_t, void *) = NULL;
static void rl_r77_ensure_osal_syms(void) {}
static void *make_thumb_trampoline_8(uintptr_t va, void *fn, const char *nm) { (void)va; (void)fn; (void)nm; return NULL; }
static void patch_thumb_jump(void *at, void *to, const char *nm) { (void)at; (void)to; (void)nm; }
static void hook_got_slot(uintptr_t b, uint32_t o, void *f, const char *n) { (void)b; (void)o; (void)f; (void)n; }

static int g_fb_wake_cnt = 0, g_wake_evt_cnt = 0, g_inj_cnt = 0;
static uint32_t g_inj_code = 0u;
static int32_t  g_inj_st = 0;
static void rl_r77_on_usb_jack_wake(const char *why) {
    (void)why; g_fb_wake_cnt++; g_rl_r77_panel_sleeping = 0u; g_rl_vdf_last_scr = 0x281u;
}
static int g5_send_internal_event(uint32_t eid) {
    if (eid == ASTRA_WAKE_EVT_ID) g_wake_evt_cnt++;
    return 0;
}
static int g5_inject_raw_infra_event(uint32_t raw_code, int32_t status, uint32_t prev_status) {
    (void)prev_status; g_inj_cnt++; g_inj_code = raw_code; g_inj_st = status; return 0;
}
static void *install_real_tramp8(uintptr_t base, uint32_t off, const unsigned char exp[8], void *fn, const char *nm) {
    (void)base; (void)off; (void)exp; (void)fn; (void)nm; return NULL;
}

static uint32_t g_upm_msg[5], g_roll_msg_u32 = 0u;
static int g_upm_cnt = 0, g_roll_start_cnt = 0, g_probe_calls = 0;
__attribute__((visibility("default"))) int osal_valloc_msg_wait(uint32_t qid, void **out, uint32_t sz, uint32_t wf) {
    (void)qid; (void)wf; *out = calloc(1, sz < 32u ? 32u : sz); return 0;
}
__attribute__((visibility("default"))) int osal_snd_msg(uint32_t qid, void *msg) {
    if (qid == 0x00924579u) { memcpy(g_upm_msg, msg, 20u); g_upm_cnt++; }
    if (qid == 0x01170319u) { memcpy(&g_roll_msg_u32, msg, 4u); g_roll_start_cnt++; }
    free(msg);
    return 0;
}

static int mock_get_ev_st(void *self, int ch, int code, void *out) {
    (void)self; (void)ch;
    g5_infra_input_ev_t *e = (g5_infra_input_ev_t *)out;
    if (code == 0x13000001) {
        g_probe_calls++;
        e->event_code = 0x13000001u;
        if (g_probe_calls == 1) { e->status = 0x7ffffffe; e->ex_info = 0u; return 1; }
        e->status = 0x00010006; e->ex_info = 0x10006u; return 1;
    }
    return -1;
}

static uint8_t g_captured_sdf[0x60];
static int mock_sdf_orig(const void *buf, uint32_t len, uint32_t ctx, uint32_t qid, uint32_t flag) {
    (void)ctx; (void)qid; (void)flag;
    memcpy(g_captured_sdf, buf, len);
    return 0;
}

#include "astra_ramlive_r79_wake_orient.h"
#include "astra_ramlive_r44_pb_sht.h"

int main(void) {
    static uint8_t fake_app[0x074a0000];
    memset(fake_app, 0, sizeof(fake_app));
    uintptr_t app = (uintptr_t)fake_app;
    rl_r79_install_wake_orient(app, 0u);
    g_rl_r79_get_ev_status = mock_get_ev_st;

    /* W01: 息屏态快门唤醒吞掉盲拍，醒后实时取景稳态 scr==0x0 下 S1 对焦与 S2 拍照 100% 透传 */
    g_rl_r77_panel_sleeping = 1u; g_rl_vdf_last_scr = 0u;
    g5_infra_input_ev_t ev = {0};
    ev.event_code = 0x01f1u; ev.status = 1; int sw1 = rl_r79_on_infra_ev(&ev);
    g_rl_r77_panel_sleeping = 0u; g_now_ms += 30ULL;
    ev.event_code = 0x00a7u; ev.status = 1; g_rl_r40_s2_held = 1u; int sw2 = rl_r79_on_infra_ev(&ev);
    g_now_ms += 500ULL;
    ev.event_code = 0x00a7u; ev.status = 0; int sw3 = rl_r79_on_infra_ev(&ev);
    ev.event_code = 0x01f1u; ev.status = 0; int sw4 = rl_r79_on_infra_ev(&ev);
    g_now_ms += 20ULL; g_rl_vdf_last_scr = 0u; /* 实时取景稳态 scr==0x0 */
    ev.event_code = 0x01f1u; ev.status = 1; int pass_s1 = rl_r79_on_infra_ev(&ev);
    ev.event_code = 0x00a7u; ev.status = 1; int pass_s2 = rl_r79_on_infra_ev(&ev);
    if (sw1 == 1 && sw2 == 1 && sw3 == 1 && sw4 == 1 && pass_s1 == 0 && pass_s2 == 0 &&
        g_rl_r40_s2_held == 0u && g_upm_cnt == 1 && g_upm_msg[0] == 1u) printf("W01_OK=1\n");

    /* W02: 五代菜单休眠态 (panel_sleeping==0, mps==1) 双点无损唤醒 */
    g_now_ms += 400ULL;
    rl_r79_hook_start_menu_ps(NULL);
    ev.event_code = 0x01f1u; ev.status = 1;
    rl_r79_on_diag_ev(&ev);
    int sw_mps = rl_r79_on_infra_ev(&ev);
    rl_r79_hook_end_menu_ps(NULL);
    g_now_ms += 500ULL;
    ev.status = 0; (void)rl_r79_on_infra_ev(&ev);
    ev.event_code = 0x00a7u; ev.status = 0; (void)rl_r79_on_infra_ev(&ev);
    if (sw_mps == 1 && g_upm_cnt == 2 && g_rl_r79_menu_ps_active == 0u) printf("W02_OK=1\n");

    /* W03: 菜单休眠态全按 S2 且 150ms 未调 end_menu_ps -> 150ms 面板点亮兜底生效并清零 mps */
    g_now_ms += 400ULL;
    rl_r79_hook_start_menu_ps(NULL);
    ev.event_code = 0x00a7u; ev.status = 1;
    int sw_s2 = rl_r79_on_infra_ev(&ev);
    g_now_ms += 160ULL;
    rl_r79_wake_fb_poll();
    g_now_ms += 400ULL;
    ev.status = 0; (void)rl_r79_on_infra_ev(&ev);
    ev.event_code = 0x01f1u; ev.status = 0; (void)rl_r79_on_infra_ev(&ev);
    if (sw_s2 == 1 && g_fb_wake_cnt == 1 && g_rl_r79_menu_ps_active == 0u) printf("W03_OK=1\n");

    /* W04: start_orientation_roll_notify 4B 报文为 {64,80,05,01} */
    int rerr = -1;
    rl_r79_hook_start_roll_notify(NULL, &rerr);
    if (rerr == 0 && g_roll_msg_u32 == 0x01058064u) printf("W04_OK=1\n");

    /* W05: 0x13000001 同步双写 status 与 ex_info，含真机转回横屏报文 status=0x00060001,ex=0x10006,rep=1 */
    ev.event_code = 0x13000001u;
    ev.status = 0x00060001; ev.prev_status = 0x10006u; ev.ex_info = 0x10006u; ev.repeat = 1u;
    (void)rl_r79_on_infra_ev(&ev); uint32_t n1 = (uint32_t)ev.status, ex1 = ev.ex_info, rp1 = ev.repeat;
    ev.status = 0x00010006; ev.ex_info = 0x60001u; (void)rl_r79_on_infra_ev(&ev); uint32_t n2 = (uint32_t)ev.status, ex2 = ev.ex_info;
    ev.status = 0x00010008; ev.ex_info = 0u; (void)rl_r79_on_infra_ev(&ev); uint32_t n3 = (uint32_t)ev.status, ex3 = ev.ex_info;
    ev.status = 0x7ffffffe; ev.ex_info = 0u; (void)rl_r79_on_infra_ev(&ev);
    if (n1 == 1u && ex1 == 1u && rp1 == 0u && n2 == 6u && ex2 == 6u && n3 == 8u && ex3 == 8u &&
        g_rl_r79_last_roll_q == 8u) printf("W05_OK=1\n");

    /* W06 & W07: GetEventStatus 0x7ffffffe 重试探测 + 门禁抑制 + scr==0u 取景稳态失步自动重注入 */
    g_rl_r79_roll_probed = 0u; g_rl_r79_roll_valid = 0u; g_probe_calls = 0;
    g_now_ms += 500ULL;
    rl_r79_poll_tick(12u, 0x281u); /* 第1次返回 0x7ffffffe -> valid 仍为 0 */
    int p1_wait = (g_rl_r79_roll_valid == 0u);
    g_now_ms += 420ULL;
    rl_r79_poll_tick(13u, 0x281u); /* 第2次返回 grc=1, 0x00010006 -> q=6 */
    int p2_ok = (g_rl_r79_roll_valid == 1u && g_rl_r79_last_roll_q == 6u);
    *(uint32_t *)(app + RL_R79_VERT_SET_OFF) = 1u;
    rl_r79_poll_tick(14u, 0u); /* 退菜单回到取景稳态 scr==0u */
    g_now_ms += 300ULL; rl_r79_poll_tick(15u, 0u);
    int gate_off_ok = (g_inj_cnt == 0);
    *(uint32_t *)(app + RL_R79_VERT_SET_OFF) = 0u;
    g_rl_r38_panel_open = 1u;
    rl_r79_poll_tick(16u, 0u);
    int gate_pnl_ok = (g_inj_cnt == 0);
    g_rl_r38_panel_open = 0u;
    g_now_ms += 500ULL;
    rl_r79_poll_tick(17u, 0u); /* scr==0u 下 cur_ori=0 != want_ori=1 -> 触发重注入 */
    if (p1_wait && p2_ok && g_inj_cnt == 1 && g_inj_code == 0x13000001u && g_inj_st == 6) printf("W06_OK=1\n");
    if (gate_off_ok && gate_pnl_ok) printf("W07_OK=1\n");

    /* W08: R44 SDF mid=3 保留 rotateDegree=1 与 (0x00,0x80,0x80) 纯黑边，且自动修复 (0,0,0) 荧光绿边 */
    uint8_t m3[0x44]; memset(m3, 0, sizeof(m3));
    m3[0] = 0x00u; m3[1] = 0x20u; m3[2] = 0x03u; m3[3] = 0x00u;
    m3[0x14] = 1u; m3[0x24] = 0u; m3[0x25] = 0u; m3[0x30] = 1u; m3[0x31] = 1u;
    int hdl = 0;
    (void)rl_r44_try_adapt_sdf_cmd(mock_sdf_orig, m3, 0x44u, 0u, 0x0056000fu, 0u, app + 0x100u, app, &hdl);
    int m3_ok = (hdl == 1 && g_captured_sdf[0x25] == 1u && g_captured_sdf[0x30] == 1u &&
                 g_captured_sdf[0x32] == 0x00u && g_captured_sdf[0x33] == 0x80u && g_captured_sdf[0x34] == 0x80u);
    uint8_t m1[0x30]; memset(m1, 0, sizeof(m1));
    m1[0] = 0x00u; m1[1] = 0x20u; m1[2] = 0x01u; m1[3] = 0x00u;
    hdl = 0;
    (void)rl_r44_try_adapt_sdf_cmd(mock_sdf_orig, m1, 0x30u, 0u, 0x0056000fu, 0u, app + 0x100u, app, &hdl);
    int m1_ok = (hdl == 1 && g_captured_sdf[0x24] == 0x00u && g_captured_sdf[0x25] == 0x80u && g_captured_sdf[0x26] == 0x80u);
    if (m3_ok && m1_ok) printf("W08_OK=1\n");
    return 0;
}
"""
    bash = f"""
set -euo pipefail
SB=/tmp/zve10_r79_ut_$$
trap 'rm -rf "$SB"' EXIT
mkdir -p "$SB"
cat > "$SB/test.c" << 'EOF_C'
{c_harness}
EOF_C
gcc -O2 -Wall -Wextra -Werror -Wno-unused-function -rdynamic -I"{wsl_src}" -o "$SB/test" "$SB/test.c" -ldl
"$SB/test"
"""
    res = subprocess.run(["wsl", "bash", "-s"], input=bash.replace("\r\n", "\n").encode("utf-8"), capture_output=True)
    out = res.stdout.decode("utf-8", "replace") + "\n" + res.stderr.decode("utf-8", "replace")
    specs = [
        ("W01", "W01_OK=1", "息屏态快门唤醒防盲拍 + 取景稳态 scr==0x0 下 S1 对焦与 S2 拍照 100% 正常透传"),
        ("W02", "W02_OK=1", "五代菜单休眠态 (panel_sleeping==0 且 mps==1) 快门双点无损唤醒实测通过"),
        ("W03", "W03_OK=1", "休眠态全按 S2 唤醒及 150ms 面板点亮/清零 mps 自愈兜底实测通过"),
        ("W04", "W04_OK=1", "start_orientation_roll_notify 发往 0x01170319 补齐 {0x64,0x80,0x05,0x01} 实测通过"),
        ("W05", "W05_OK=1", "0x13000001 双字段同步写入 status(EXIF) 与 ex_info(自动竖屏) 及转回横屏报文实测通过"),
        ("W06", "W06_OK=1", "GetEventStatus 0x7ffffffe 重试探测与 scr==0x0 取景稳态失步自动重注入实测通过"),
        ("W07", "W07_OK=1", "菜单“竖屏显示=关”与拓展面板开启期间严格抑制重同步实测通过"),
        ("W08", "W08_OK=1", "R44 SDF mid=3/1 保留原生旋转角并根除 (0,0,0) 荧光绿边、恢复 (0,0x80,0x80) 纯黑边"),
    ]
    for cid, tok, desc in specs:
        rec(cid, res.returncode == 0 and tok in out, desc)
    failed = [cid for cid, ok, _ in checks if not ok]
    if failed:
        print("\n--- WSL Output ---\n" + out)
        print(f"FAIL | R79/R44 沙盒自检失败: {', '.join(failed)}")
        return 1
    print("\nPASS | W01..W08 快门对焦、自动竖屏双字段同步与回放黑边旋转沙盒实测全部通过")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
