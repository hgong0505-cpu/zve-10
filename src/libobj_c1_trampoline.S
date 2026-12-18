/*
 * libobj_c1_trampoline.S —— ZV-E10 FW 2.03 (2026060501) libObj.so C1 按键 (0x0066) 异步跳板
 *
 * 判据（这段代码证明什么）：
 *   1. 在 InputService::callback_direct (0x11fd46) 与 callback_convert (0x11fe50) 入口检测物理 C1
 *      (keycode == 0x0066 && status == 1)；非 C1 事件在 4 条比较指令内零修改恢复原序言指令返回；
 *   2. 命中 C1 按下且纯 RAM tmpfs (/tmp_network/s4) 未置位时，经 pthread_create 异步启动独立线程加载
 *      /log/astra_g5/c1.so 并执行 c1_go()，不阻塞硬件输入回调线程。
 */
    .syntax unified
    .arch armv7-a
    .text

    /* 基址对齐至 access@PLT = 0x109d94，由链接器自动计算全部相对跳转与 interworking */
    .arm
    .globl _start
_start:
plt_access:
    bx      lr

    .org    0x10a1b4 - 0x109d94
    .arm
plt_pthread_detach:
    bx      lr

    .org    0x10c7c8 - 0x109d94
    .arm
plt_pthread_create:
    bx      lr

    .org    0x10cf8c - 0x109d94
    .arm
plt_dlsym:
    bx      lr

    .org    0x10ded0 - 0x109d94
    .arm
plt_dlopen:
    bx      lr

    /* 位点 1: InputService::callback_direct @ 0x11fd46 (原序言: push {r7, lr}; movs r2, #0) */
    .org    0x11fd46 - 0x109d94
    .thumb
    .thumb_func
entry_cb_direct:
    b.w     stub_from_direct
cont_cb_direct:
    nop

    /* 位点 2: InputService::callback_convert @ 0x11fe50 (原序言: push {r7, lr}; add r7, sp, #0) */
    .org    0x11fe50 - 0x109d94
    .thumb
    .thumb_func
entry_cb_convert:
    b.w     stub_from_convert
cont_cb_convert:
    nop

    /* 位点 3: 废弃空测试槽位 _ZN13BackupManager14view_test_blogEasssssss @ 0x167f48 (容量 208 B, 单页内 <=184 B) */
    .org    0x167f48 - 0x109d94
    .thumb
    .thumb_func
stub_from_direct:
    movs    r3, #0
    b.n     .Lcheck_c1

    .thumb_func
stub_from_convert:
    movs    r3, #1

.Lcheck_c1:
    cbz     r1, .Lorig_dispatch
    ldr     r2, [r1, #0]
    cmp     r2, #0x66
    bne     .Lorig_dispatch
    ldr     r2, [r1, #8]
    cmp     r2, #1
    beq     .Lfire_common

.Lorig_dispatch:
    cmp     r3, #0
    bne     .Lorig_convert
.Lorig_direct:
    push    {r7, lr}
    movs    r2, #0
    b.w     cont_cb_direct
.Lorig_convert:
    push    {r7, lr}
    add     r7, sp, #0
    b.w     cont_cb_convert

.Lfire_common:
    push    {r0, r1, r3, r4, r5, lr}
    sub     sp, #8

    adr     r0, .Lstr_s4
    movs    r1, #0
    blx     plt_access
    cmp     r0, #0
    beq     .Lpass_g4

    mov     r0, sp
    movs    r1, #0
    adr     r2, .Lc1_worker
    orr     r2, r2, #1
    movs    r3, #0
    blx     plt_pthread_create
    cmp     r0, #0
    bne     .Lpass_g4
    ldr     r0, [sp, #0]
    blx     plt_pthread_detach

    add     sp, #8
    pop     {r0, r1, r3, r4, r5, pc}

.Lpass_g4:
    add     sp, #8
    pop     {r0, r1, r3, r4, r5, lr}
    b.n     .Lorig_dispatch

    .p2align 2
    .thumb_func
.Lc1_worker:
    push    {r4, lr}
    adr     r0, .Lstr_so
    movs    r1, #1
    blx     plt_dlopen
    cmp     r0, #0
    beq     .Lw_exit
    adr     r1, .Lstr_sym
    blx     plt_dlsym
    cmp     r0, #0
    beq     .Lw_exit
    blx     r0
.Lw_exit:
    movs    r0, #0
    pop     {r4, pc}

    .p2align 2
.Lstr_s4:
    .asciz  "/tmp_network/s4"
    .p2align 2
.Lstr_so:
    .asciz  "/log/astra_g5/c1.so"
    .p2align 2
.Lstr_sym:
    .asciz  "c1_go"
    .p2align 2
stub_end_marker:
