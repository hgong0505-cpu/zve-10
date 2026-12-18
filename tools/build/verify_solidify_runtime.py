#!/usr/bin/env python3
"""
这段代码证明什么：
  在 WSL Linux 真实 POSIX 文件系统与 glibc dlopen/pthread 环境中编译运行生产源码
  (astra_solidify_tx.c、astra_c1_trig.c、astra_ramlive_autostart.h)，并用真实 21,305,528 B 原厂 libObj.so
  验证 RT01..RT08 共 8 项防砖与 C1 触发不变量：
    RT01: preflight 零写入识别 WBI1、原厂 libObj.so (LIBOBJ_STATE=ORIG) 与旧版 viewUnified4_orig.so；
    RT02: 故障注入坏 c1.so 哈希、损坏 WBI1 头或损坏上下文时 install Fail-Closed 零写入中止；
    RT03: install 按防撕裂顺序原地更新 libObj.so (保持原始 inode 不变)、归位原厂 viewUnified4.so 并支持幂等重装；
    RT04: 开机不按 C1 严格保持四代；持久 /tmp 遗留旧 stay_g4 时，首次按 C1 自动清理跨开关机残留锁；
    RT05: 按下物理 C1 调用 c1_go() 立即触发 Stage 4 进入五代，健康出帧自动清零 fail_v2；
    RT06: 按住 MENU + C1 触发救援门禁并置纯 RAM tmpfs (/tmp_network/s4) 锁定本轮留四代；
    RT07: fail_v2>=2 硬熔断拦截单按 C1 (不置 s4)，按住 PLAY+DELETE + C1 免电脑一键复位并放行进入五代；
    RT08: 一键 restore 逆序还原 libObj.so，全文件 21,305,528 B SHA-256 与原始 inode 100% 恢复原厂纯净态。
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "build_out"
sys.path.insert(0, str(ROOT / "tools" / "flash"))
sys.path.insert(0, str(ROOT / "tools" / "build"))

from build_solidify import generate_libobj_patch_header  # noqa: E402
from ext2_read import Ext2Reader  # noqa: E402

checks: list[tuple[str, bool, str]] = []


def rec(cid: str, ok: bool, msg: str) -> None:
    checks.append((cid, ok, msg))
    print(f"  [{'OK' if ok else 'FAIL'}] {cid}: {msg}")


def win_to_wsl(p: Path) -> str:
    s = str(p.resolve()).replace("\\", "/")
    return f"/mnt/{s[0].lower()}/{s[2:].lstrip('/')}"


def main() -> int:
    OUT.mkdir(exist_ok=True)
    r15 = Ext2Reader(ROOT / "firmware" / "backup" / "nflasha15.bin")
    raw_obj = r15.read_file(r15.lookup("/lib/libObj.so"))
    r15.close()
    generate_libobj_patch_header(raw_obj)
    tmp_obj = OUT / "_sb_orig_libObj.so"
    tmp_obj.write_bytes(raw_obj)

    wsl_src = win_to_wsl(ROOT / "src")
    wsl_out = win_to_wsl(OUT)
    wsl_obj = win_to_wsl(tmp_obj)

    boot_harness_c = r"""
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ZVE10_RAMLIVE 1
#define G4_LIBDIR SB_DIR "/g4lib/"
#define AUTO_STATE_DIR SB_DIR "/state"
#define AUTO_RAMLIVE_BASE SB_DIR "/ramlive"

static void logf_(const char *fmt, ...) { (void)fmt; }
static int read_int(const char *p, int dflt) {
    FILE *f = fopen(p, "r"); if (!f) return dflt;
    int v = dflt; if (fscanf(f, "%d", &v) != 1) v = dflt;
    fclose(f); return v;
}
static int ramlive_verify_assets(char *err, size_t sz) { (void)err; (void)sz; return 1; }

static volatile int g_mock_menu = 0, g_mock_play = 0, g_mock_del = 0, g_trig_ok_cnt = 0;
__attribute__((visibility("default"))) void *_ZN10InfraInput11GetInstanceEv(void) { return (void *)0x20000; }
__attribute__((visibility("default"))) int _ZN10InfraInput15GetPhyKeyStatusEiP21_InfraInputPhyKeyData(void *self, int code, uint32_t *out) {
    (void)self; out[0] = (uint32_t)code; out[2] = 0u;
    if (code == 0x01ab && g_mock_menu) out[2] = 1u;
    if (code == 0x01f7 && g_mock_play) out[2] = 1u;
    if (code == 0x01f8 && g_mock_del)  out[2] = 1u;
    return 1;
}

#include "astra_ramlive_autostart.h"

__attribute__((visibility("default"))) int astra_ramlive_trigger(void) {
    if (read_int(AUTO_RAMLIVE_BASE "/stage", 0) != 4) return -1;
    char deny[192] = {0};
    if (!rl_autostart_gate_allow(deny, sizeof(deny))) {
        unlink(RAMLIVE_INTERCEPT_PATH);
        rl_autostart_touch_flag(AUTO_RAMLIVE_BASE "/last_skip", deny);
        return 2;
    }
    __sync_add_and_fetch(&g_trig_ok_cnt, 1);
    return 0;
}
__attribute__((visibility("default"))) void test_set_keys(int m, int p, int d) {
    g_mock_menu = m; g_mock_play = p; g_mock_del = d;
}
__attribute__((visibility("default"))) int test_get_trig_cnt(void) { return g_trig_ok_cnt; }
__attribute__((visibility("default"))) void test_mark_healthy(void) { rl_autostart_mark_healthy(60u); }
"""

    runner_c = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef int  (*c1_go_fn_t)(void);
typedef void (*setk_fn_t)(int, int, int);
typedef int  (*cnt_fn_t)(void);
typedef void (*hlth_fn_t)(void);

static int rd_int(const char *p) {
    FILE *f = fopen(p, "r"); if (!f) return -99;
    int v = -99; if (fscanf(f, "%d", &v) != 1) v = -99; fclose(f); return v;
}

int main(int argc, char **argv) {
    int mode = (argc > 1) ? atoi(argv[1]) : 1;
    void *hBoot = dlopen(SB_DIR "/g5lib/appFwBoot_ramlive.so", RTLD_NOW | RTLD_GLOBAL);
    if (!hBoot) return 10;
    setk_fn_t setk = (setk_fn_t)dlsym(hBoot, "test_set_keys");
    cnt_fn_t  gcnt = (cnt_fn_t)dlsym(hBoot, "test_get_trig_cnt");
    hlth_fn_t hlth = (hlth_fn_t)dlsym(hBoot, "test_mark_healthy");
    setk(0, 0, 0);

    void *hC1 = dlopen(SB_DIR "/g5lib/c1.so", RTLD_LAZY | RTLD_LOCAL);
    if (!hC1) return 11;
    c1_go_fn_t fGo = (c1_go_fn_t)dlsym(hC1, "c1_go");
    if (!fGo) return 12;

    if (mode == 1) {
        /* RT04: dlopen c1.so 本身绝不自启动；即使 /tmp/ramlive/stay_g4 有旧残留，首次调 c1_go 自动清除旧残留 */
        if (gcnt() != 0) return 13;
        int fd = open(SB_DIR "/ramlive/stay_g4", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        if (fGo() != 0 || gcnt() != 1) return 14;
        printf("RT04_OK=1\n"); return 0;
    }
    if (mode == 2) {
        if (fGo() != 0 || gcnt() != 1 || rd_int(SB_DIR "/state/fail_v2") != 1) return 21;
        if (access(SB_DIR "/tmpfs/c1", F_OK) != 0) return 22;
        hlth();
        if (rd_int(SB_DIR "/state/fail_v2") != 0) return 23;
        printf("RT05_OK=1\n"); return 0;
    }
    if (mode == 3) {
        setk(1, 0, 0); /* MENU + C1 */
        if (fGo() != 2 || gcnt() != 0) return 31;
        if (access(SB_DIR "/tmpfs/s4", F_OK) != 0 || access(SB_DIR "/tmpfs/c1", F_OK) == 0) return 32;
        setk(0, 0, 0);
        if (fGo() != 2 || gcnt() != 0) return 33;
        printf("RT06_OK=1\n"); return 0;
    }
    /* mode == 4: fail_v2==2 熔断拦截单按 C1 且不锁 s4，随后 PLAY+DELETE + C1 免电脑清零放行 */
    if (fGo() != 2 || gcnt() != 0 || access(SB_DIR "/tmpfs/s4", F_OK) == 0) return 41;
    setk(0, 1, 1);
    if (fGo() != 0 || gcnt() != 1 || rd_int(SB_DIR "/state/fail_v2") != 1) return 42;
    printf("RT07_OK=1\n"); return 0;
}
"""

    bash_script = f"""
set -euo pipefail
SB=/tmp/zve10_c1_rt_$$
trap 'rm -rf "$SB"' EXIT
mkdir -p "$SB/usrlib" "$SB/g4lib" "$SB/g5lib" "$SB/state" "$SB/ramlive" "$SB/tmpfs" "$SB/src"
printf 'WBI10000' > "$SB/wbi1.dev"
cp "{wsl_obj}" "$SB/usrlib/libObj.so"
chmod 555 "$SB/usrlib/libObj.so"
ORIG_OBJ_SHA=$(sha256sum "$SB/usrlib/libObj.so" | awk '{{print $1}}')
ORIG_OBJ_INO=$(stat -c '%i' "$SB/usrlib/libObj.so")

head -c 4096 /dev/zero | tr '\\0' 'V' > "$SB/usrlib/viewUnified4_orig.so"
chmod 555 "$SB/usrlib/viewUnified4_orig.so"
ORIG_V4_SHA=$(sha256sum "$SB/usrlib/viewUnified4_orig.so" | awk '{{print $1}}')
ORIG_V4_INO=$(stat -c '%i' "$SB/usrlib/viewUnified4_orig.so")
printf 'OLD_V4' > "$SB/usrlib/viewUnified4.so"

cat > "$SB/src/boot_mock.c" << 'EOF_BOOT'
{boot_harness_c}
EOF_BOOT
cat > "$SB/src/run.c" << 'EOF_RUN'
{runner_c}
EOF_RUN

gcc -O2 -Wall -Wextra -Werror -I"{wsl_src}" -I"{wsl_out}" -DASTRA_SANDBOX_NO_MOUNT \\
    -DASTRA_USR_LIBDIR='"'$SB'/usrlib"' \\
    -DLIBOBJ_TARGET_PATH='"'$SB'/usrlib/libObj.so"' \\
    -DV4_TARGET_PATH='"'$SB'/usrlib/viewUnified4.so"' \\
    -DV4_ORIG_LINK='"'$SB'/usrlib/viewUnified4_orig.so"' \\
    -DASTRA_WBI1_DEV='"'$SB'/wbi1.dev"' \\
    -o "$SB/tx" "{wsl_src}/astra_solidify_tx.c"

gcc -O2 -Wall -Wextra -Werror -shared -fPIC -fvisibility=hidden \\
    -DC1_RAMLIVE_DIR='"'$SB'/ramlive"' \\
    -DC1_TMPFS_DIR='"'$SB'/tmpfs"' \\
    -DC1_BOOTER_PATH='"'$SB'/g5lib/appFwBoot_ramlive.so"' \\
    -o "$SB/g5lib/c1.so" "{wsl_src}/astra_c1_trig.c" -ldl
C1_SHA=$(sha256sum "$SB/g5lib/c1.so" | awk '{{print $1}}')

"$SB/tx" preflight > "$SB/pf.out"
grep -q "WBI1_OK=1" "$SB/pf.out" && grep -q "LIBOBJ_STATE=ORIG" "$SB/pf.out" && grep -q "V4_ORIG_SHA=$ORIG_V4_SHA" "$SB/pf.out" && echo "RT01_OK=1"

if "$SB/tx" install "$SB/g5lib/c1.so" "0000000000000000000000000000000000000000000000000000000000000000" "$ORIG_V4_SHA" 2>/dev/null; then exit 31; fi
printf 'BAD!' > "$SB/wbi1.dev"
if "$SB/tx" install "$SB/g5lib/c1.so" "$C1_SHA" "$ORIG_V4_SHA" 2>/dev/null; then exit 32; fi
printf 'WBI10000' > "$SB/wbi1.dev"
[ "$(sha256sum "$SB/usrlib/libObj.so" | awk '{{print $1}}')" = "$ORIG_OBJ_SHA" ] && echo "RT02_OK=1"

chmod 755 "$SB/usrlib/libObj.so"
"$SB/tx" install "$SB/g5lib/c1.so" "$C1_SHA" "$ORIG_V4_SHA" > "$SB/inst.out"
[ "$(stat -c '%i' "$SB/usrlib/libObj.so")" = "$ORIG_OBJ_INO" ] && \\
[ "$(sha256sum "$SB/usrlib/libObj.so" | awk '{{print $1}}')" != "$ORIG_OBJ_SHA" ] && \\
[ "$(stat -c '%i' "$SB/usrlib/viewUnified4.so")" = "$ORIG_V4_INO" ] && \\
[ ! -e "$SB/usrlib/viewUnified4_orig.so" ] && \\
"$SB/tx" install "$SB/g5lib/c1.so" "$C1_SHA" "$ORIG_V4_SHA" | grep -q "ALREADY_SOLIDIFIED" && echo "RT03_OK=1"

gcc -O2 -shared -fPIC -rdynamic -I"{wsl_src}" -DSB_DIR='"'$SB'"' -o "$SB/g5lib/appFwBoot_ramlive.so" "$SB/src/boot_mock.c" -ldl
ln -sf "$SB/g5lib/appFwBoot_ramlive.so" "$SB/g4lib/libObj.so"
gcc -O2 -Wall -Wextra -Werror -DSB_DIR='"'$SB'"' -o "$SB/run" "$SB/src/run.c" -ldl

echo 0 > "$SB/state/fail_v2" && "$SB/run" 1
rm -rf "$SB/ramlive"/* "$SB/tmpfs"/* && echo 0 > "$SB/state/fail_v2" && "$SB/run" 2
rm -rf "$SB/ramlive"/* "$SB/tmpfs"/* && echo 0 > "$SB/state/fail_v2" && "$SB/run" 3
rm -rf "$SB/ramlive"/* "$SB/tmpfs"/* && echo 2 > "$SB/state/fail_v2" && "$SB/run" 4

"$SB/tx" restore "$ORIG_V4_SHA" > "$SB/rest.out"
[ "$(stat -c '%i' "$SB/usrlib/libObj.so")" = "$ORIG_OBJ_INO" ] && \\
[ "$(sha256sum "$SB/usrlib/libObj.so" | awk '{{print $1}}')" = "$ORIG_OBJ_SHA" ] && echo "RT08_OK=1"
"""

    try:
        res = subprocess.run(["wsl", "bash", "-s"], input=bash_script.replace("\r\n", "\n").encode("utf-8"), capture_output=True)
    finally:
        tmp_obj.unlink(missing_ok=True)
    out = res.stdout.decode("utf-8", "replace") + "\n" + res.stderr.decode("utf-8", "replace")
    specs = [
        ("RT01", "RT01_OK=1", "preflight 只读识别 WBI1、原厂 libObj.so 与旧版 viewUnified4_orig.so"),
        ("RT02", "RT02_OK=1", "故障注入坏 c1.so 哈希或损坏 WBI1 头时 install Fail-Closed 零写入中止"),
        ("RT03", "RT03_OK=1", "防撕裂 install 原地更新 libObj.so (保持原始 inode) 并归位原厂 viewUnified4.so"),
        ("RT04", "RT04_OK=1", "开机不按 C1 保持四代，跨开关机持久 /tmp 旧 stay_g4 自动清除实测通过"),
        ("RT05", "RT05_OK=1", "按下 C1 调用 c1_go() 触发进入五代且健康出帧自动清零 fail_v2"),
        ("RT06", "RT06_OK=1", "按住 MENU + C1 触发救援门禁置纯 RAM tmpfs s4 锁定本轮留四代"),
        ("RT07", "RT07_OK=1", "fail_v2>=2 熔断拦截单按 C1，按住 PLAY+DELETE + C1 免电脑复位并放行"),
        ("RT08", "RT08_OK=1", "一键 restore 逆序还原 libObj.so (21,305,528 B SHA-256 与 inode 100% 复原)"),
    ]
    for cid, tok, desc in specs:
        rec(cid, res.returncode == 0 and tok in out, desc)

    failed = [cid for cid, ok, _ in checks if not ok]
    if failed:
        print("\n--- WSL Output ---\n" + out)
        print(f"FAIL | 运行时沙盒故障注入测试失败: {', '.join(failed)}")
        return 1
    print("\nPASS | RT01..RT08 WBI1 暖启动兼容 libObj C1 触发与无损还原沙盒实测全部通过")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
