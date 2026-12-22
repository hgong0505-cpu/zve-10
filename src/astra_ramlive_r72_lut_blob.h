#ifndef ASTRA_RAMLIVE_R72_LUT_BLOB_H
#define ASTRA_RAMLIVE_R72_LUT_BLOB_H
/*
 * SPDX-License-Identifier: GPL-3.0-only
 * Derived from nolan2628/ZVE10-Plugin (GPL-3.0): https://github.com/nolan2628/ZVE10-Plugin
 * astra_ramlive_r72_lut_blob.h —— R72v2 LIRO 16KiB 共享内存 ABI、原厂 VTable/EC_Dir 基线与 405 项 3D LUT 置换表
 * 这段代码证明什么：
 *   本表全部 7+17 个 CC VTable、72 项 EC_Dir、405 项 3D LUT 置换表 (0x63ED54FE) 与 0x63B024B5 前言均经本机 nflasha3.bin 核验。
 */
#ifdef ZVE10_RAMLIVE
#include <stdint.h>

#define RL_R72_COLOR_SHM_VMA     0x64720000u
#define RL_R72_COLOR_SHM_PA      0x04720000u
#define RL_R72_COLOR_CODE_VMA    0x64724000u
#define RL_R72_COLOR_CODE_PA     0x04724000u
#define RL_R72_COLOR_MAGIC       0x5A50434Cu
#define RL_R72_COLOR_HDR_MAGIC   0x5A504348u
#define RL_R72_EC_DIR_VA         0x645F5C28u
#define RL_R72_VMA_TO_PA(v)      ((uint32_t)(v) - 0x60000000u)

typedef struct { uint32_t y[96], exps[9], bit_depth, flag0, flag1, flag2; } rl_r72_ec_rec_t;
typedef struct {
    uint32_t generation, ch_mask, flags;
    int16_t  photo_mat3x3[9], live_mat3x3[9], photo_coef8[8], live_coef8[8];
    uint8_t  lut_blend_y, lut_blend_c, lut_mode_flag, lut_bypass_hi;
    uint32_t lut3d_hw[405];
    rl_r72_ec_rec_t ec_rec_sub0, ec_rec_sub1;
    int16_t  dyn_d1[8], dyn_d2[8], dyn_ref_offset[8];
    uint16_t dyn_sat_mul_q10, dyn_reserved0;
    uint32_t dyn_reserved[3];
} rl_r72_color_bank_t;

typedef struct { uint32_t coord_va, valid; int16_t stock_mat[9], post_mat[9]; } rl_r72_mat_cache_t;
typedef struct { uint32_t seq, flags, coord_va, stock_lut_ptr; int16_t stock_mat0, post_mat0; uint32_t live_gen; } rl_r72_diag_ev_t;

typedef struct {
    volatile uint32_t magic, proto_ver, mode, active_bank, generation;
    uint32_t orig_cap_fn[7], orig_live_fn[11], orig_ec_dir[72];
    volatile uint32_t ec_dir_redirected, live_lut_applied_gen, live_lut_refresh_left;
    volatile uint32_t cap_hits, live_hits, matrix_writes, coef_writes, lut3d_writes, ec_sync_count;
    volatile uint32_t bypass_hits, null_guard_hits, last_cap_slot, last_live_slot, last_coord_out;
    int16_t  sampled_stock_mat[9], sampled_stock_coef[8];
    uint16_t pad0;
    uint32_t sampled_stock_lut_ptr;
    uint8_t  sampled_stock_lut_en, pad1[3];
    rl_r72_color_bank_t banks[2];
    rl_r72_mat_cache_t mat_cache[4];
    volatile uint32_t diag_inited, diag_prev_live_idx, diag_prev_coord_va, mat_skip_rewrite_hits, lut_reset_hits;
    volatile uint32_t live_hook_hits[11], cap_hook_hits[7], diag_seq;
    rl_r72_diag_ev_t diag_events[64];
    volatile int16_t  sampled_chroma_corr[8];
    volatile uint16_t sampled_chroma_weights[5], dyn_chroma_reserved;
    volatile int16_t  sampled_dyn_coef[8];
    volatile uint32_t dyn_chroma_writes, dyn_chroma_fallback;
    /* 16 槽 LRU 防连乘扩展、BYPASS 还原与 #80 零表 SRAM 冲洗（前 7620B 偏移不变） */
    rl_r72_mat_cache_t mat_cache_ext[12];
    volatile uint32_t  mat_cache_lru[16], mat_cache_clock;
    volatile uint32_t  coord_lut_gen[16], coord_stock_lut_ptr[16];
    volatile uint8_t   coord_lut_refresh[16], coord_lut_dirty[16], coord_stock_lut_bytes[16][5], coord_lut_pad[16];
    volatile int16_t   coord_stock_coef8[16][8], coord_post_coef8[16][8];
    volatile uint8_t   coord_coef_dirty[16];
    volatile uint32_t  hw_lut3d_dirty, hw_lut3d_flush_left, hw_lut3d_stock_nudges, hw_lut3d_bypass_tries;
    uint32_t           zero_lut3d_hw[405];
} rl_r72_color_shm_t;

_Static_assert(sizeof(rl_r72_ec_rec_t) == 436u, "ec_rec_t size mismatch");
_Static_assert(sizeof(rl_r72_color_bank_t) == 2640u, "color_bank_t size mismatch");
_Static_assert(sizeof(rl_r72_mat_cache_t) == 44u, "mat_cache_t size mismatch");
_Static_assert(sizeof(rl_r72_diag_ev_t) == 24u, "diag_ev_t size mismatch");
_Static_assert(__builtin_offsetof(rl_r72_color_shm_t, dyn_chroma_fallback) == 7616u, "shm prefix mismatch");
_Static_assert(sizeof(rl_r72_color_shm_t) <= 0x4000u, "color_shm_t size overflow");

typedef struct {
    uint32_t hdr_magic, proto_ver, code_vma, shm_vma, code_size, sync_ec_dir_fn;
    uint32_t cap_thunks[7], live_thunks[11];
} rl_r72_color_hdr_t;

static const uint32_t g_rl_r72_cap_vas[7] = { 0x645f0864u, 0x645f0868u, 0x645f086cu, 0x645f0870u, 0x645f0878u, 0x645f087cu, 0x645f0880u };
static const uint32_t g_rl_r72_cap_orig[7] = { 0x63b2d70du, 0x63df093bu, 0x63df09b9u, 0x63df099bu, 0x63df08e9u, 0x63df0871u, 0x63df084fu };
static const uint32_t g_rl_r72_live_vas[17] = {
    0x645f0888u, 0x645f088cu, 0x645f0890u, 0x645f0894u, 0x645f0898u, 0x645f089cu, 0x645f08a0u, 0x645f08a4u, 0x645f08a8u,
    0x645f08acu, 0x645f08b0u, 0x645f08c4u, 0x645f08c8u, 0x645f08ccu, 0x645f08d0u, 0x645f08d8u, 0x645f08dcu
};
static const uint32_t g_rl_r72_live_orig[17] = {
    0x63df11b9u, 0x63df1165u, 0x63df1111u, 0x63df10a9u, 0x63df10a9u, 0x63b2eb0du, 0x63df10a9u, 0x63b2ea81u, 0x63b2ea81u,
    0x63b2e9edu, 0x63b2e94du, 0x63df1069u, 0x63b2e895u, 0x63b2e9edu, 0x63df1111u, 0x63df10a9u, 0x63df1033u
};
static const uint8_t  g_rl_r72_live_hidx[17] = { 10u, 0u, 1u, 2u, 2u, 3u, 2u, 4u, 4u, 5u, 6u, 7u, 8u, 5u, 1u, 2u, 9u };
static const uint32_t g_rl_r72_live_unq[11] = {
    0x63df1165u, 0x63df1111u, 0x63df10a9u, 0x63b2eb0du, 0x63b2ea81u, 0x63b2e9edu,
    0x63b2e94du, 0x63df1069u, 0x63b2e895u, 0x63df1033u, 0x63df11b9u
};
static const uint32_t g_rl_r72_ec_dir_orig[72] = {
    0x63eab400u, 0x63eab24cu, 0x63ea8604u, 0x63eaa144u, 0x00000000u, 0x00000000u, 0x63ea7d80u, 0x63ea829cu, 0x63eab5b4u,
    0x63ea896cu, 0x63ea93a4u, 0x63ea7bccu, 0x63eaa2f8u, 0x63ea80e8u, 0x63ea91f0u, 0x63ea9a74u, 0x63eaa9c8u, 0x63eaad30u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x63ea9c28u, 0x00000000u, 0x63ea8e88u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x63eab098u, 0x00000000u, 0x63ea8b20u, 0x00000000u, 0x63ea87b8u, 0x00000000u, 0x63ea9f90u, 0x00000000u, 0x63ea9558u,
    0x00000000u, 0x63ea98c0u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x63eaa814u, 0x00000000u, 0x00000000u, 0x00000000u, 0x63ea7f34u, 0x00000000u, 0x63ea9ddcu, 0x00000000u, 0x63ea8450u,
    0x00000000u, 0x63eaa4acu, 0x00000000u, 0x63ea970cu, 0x00000000u, 0x63eaa660u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x63ea7a18u, 0x00000000u, 0x63eaab7cu, 0x00000000u, 0x63ea8cd4u, 0x00000000u, 0x63eaaee4u, 0x00000000u, 0x63ea903cu
};
static const uint32_t g_rl_r72_ec_sub0[109] = {
    0x000001e3u, 0x000003c9u, 0x000005b2u, 0x0000079eu, 0x0000098du, 0x00000b7eu, 0x00000d72u, 0x00000f66u, 0x0000115cu, 0x00001352u,
    0x00001549u, 0x00001740u, 0x00001937u, 0x00001b2cu, 0x00001d21u, 0x00001f14u, 0x00002104u, 0x000022f2u, 0x000024ddu, 0x000026c4u,
    0x000028a8u, 0x00002a87u, 0x00002c61u, 0x00002e37u, 0x00003006u, 0x000031d0u, 0x00003394u, 0x00003551u, 0x00003708u, 0x000038b8u,
    0x00003a61u, 0x00003c01u, 0x00003f30u, 0x00004247u, 0x0000454au, 0x00004838u, 0x00004b14u, 0x00004ddeu, 0x00005098u, 0x00005342u,
    0x000055deu, 0x0000586cu, 0x00005aedu, 0x00005d61u, 0x00005fcau, 0x00006227u, 0x00006479u, 0x000066bfu, 0x00006b1fu, 0x00006f3eu,
    0x00007328u, 0x000076e4u, 0x00007a79u, 0x00007decu, 0x00008143u, 0x00008480u, 0x000087a5u, 0x00008ab3u, 0x00008da8u, 0x00009084u,
    0x00009345u, 0x000095ecu, 0x0000987bu, 0x00009b02u, 0x00009fddu, 0x0000a46du, 0x0000a8b8u, 0x0000acc1u, 0x0000b08cu, 0x0000b419u,
    0x0000b76au, 0x0000ba7du, 0x0000bd56u, 0x0000bff2u, 0x0000c266u, 0x0000c4c0u, 0x0000c703u, 0x0000c92du, 0x0000cb3cu, 0x0000cd36u,
    0x0000d4bfu, 0x0000db40u, 0x0000e185u, 0x0000e7bau, 0x0000ed90u, 0x0000f3adu, 0x0000f98eu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu,
    0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x00000002u, 0x00000002u, 0x00000003u, 0x00000004u,
    0x00000004u, 0x00000004u, 0x00000004u, 0x00000003u, 0x00000003u, 0x0000000cu, 0x00000000u, 0x00000001u, 0x00000001u
};
static const uint32_t g_rl_r72_ec_sub1[109] = {
    0x000003a5u, 0x00000792u, 0x00000bacu, 0x00000fdcu, 0x00001411u, 0x0000183cu, 0x00001c53u, 0x0000204eu, 0x0000242au, 0x000027e4u,
    0x00002b7bu, 0x00002ef1u, 0x00003245u, 0x0000357du, 0x0000389bu, 0x00003ba2u, 0x00003e97u, 0x0000417du, 0x00004456u, 0x00004727u,
    0x000049f2u, 0x00004cb8u, 0x00004f7au, 0x00005239u, 0x000054f4u, 0x000057abu, 0x00005a5du, 0x00005d07u, 0x00005fa6u, 0x00006239u,
    0x000064bbu, 0x00006723u, 0x00006bb9u, 0x00006fffu, 0x000073fau, 0x000077afu, 0x00007b29u, 0x00007e73u, 0x00008198u, 0x000084a0u,
    0x00008794u, 0x00008a7au, 0x00008d56u, 0x0000902au, 0x000092f3u, 0x000095b1u, 0x0000985fu, 0x00009afbu, 0x00009fe7u, 0x0000a475u,
    0x0000a8b9u, 0x0000acbbu, 0x0000b07fu, 0x0000b40cu, 0x0000b762u, 0x0000ba83u, 0x0000bd71u, 0x0000c02eu, 0x0000c2bau, 0x0000c519u,
    0x0000c74fu, 0x0000c963u, 0x0000cb60u, 0x0000cd55u, 0x0000d47au, 0x0000db2eu, 0x0000e07fu, 0x0000e47cu, 0x0000e823u, 0x0000eb64u,
    0x0000ee2du, 0x0000f02eu, 0x0000f30eu, 0x0000f561u, 0x0000f75fu, 0x0000f91eu, 0x0000fac0u, 0x0000fc5bu, 0x0000fe04u, 0x0000ffdcu,
    0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu,
    0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x0000ffdcu, 0x00000002u, 0x00000002u, 0x00000003u, 0x00000004u,
    0x00000004u, 0x00000004u, 0x00000003u, 0x00000003u, 0x00000004u, 0x0000000cu, 0x00000000u, 0x00000000u, 0x00000001u
};
static const uint16_t g_rl_r72_lut3d_perm[405] = {
      0u,  75u,   1u,  76u,   2u,  77u,   3u,  78u,   4u, 135u, 195u, 136u, 196u, 137u, 197u, 138u, 198u, 139u,   5u,  79u,
      6u,  80u,   7u,  81u,   8u,  82u,   9u, 140u, 199u, 141u, 200u, 142u, 201u, 143u, 202u, 144u,  10u,  83u,  11u,  84u,
     12u,  85u,  13u,  86u,  14u, 145u, 203u, 146u, 204u, 147u, 205u, 148u, 206u, 149u,  15u,  87u,  16u,  88u,  17u,  89u,
     18u,  90u,  19u, 150u, 207u, 151u, 208u, 152u, 209u, 153u, 210u, 154u,  20u,  91u,  21u,  92u,  22u,  93u,  23u,  94u,
     24u, 243u, 293u, 244u, 294u, 245u, 295u, 246u, 296u, 247u, 333u, 373u, 334u, 374u, 335u, 375u, 336u, 376u, 337u, 248u,
    297u, 249u, 298u, 250u, 299u, 251u, 300u, 252u, 338u, 377u, 339u, 378u, 340u, 379u, 341u, 380u, 342u, 253u, 301u, 254u,
    302u, 255u, 303u, 256u, 304u, 257u, 343u, 381u, 344u, 382u, 345u, 383u, 346u, 384u, 347u, 258u, 305u, 259u, 306u, 260u,
    307u, 261u, 308u, 262u, 348u, 385u, 349u, 386u, 350u, 387u, 351u, 388u, 352u, 263u, 309u, 264u, 310u, 265u, 311u, 266u,
    312u, 267u,  25u,  95u,  26u,  96u,  27u,  97u,  28u,  98u,  29u, 155u, 211u, 156u, 212u, 157u, 213u, 158u, 214u, 159u,
     30u,  99u,  31u, 100u,  32u, 101u,  33u, 102u,  34u, 160u, 215u, 161u, 216u, 162u, 217u, 163u, 218u, 164u,  35u, 103u,
     36u, 104u,  37u, 105u,  38u, 106u,  39u, 165u, 219u, 166u, 220u, 167u, 221u, 168u, 222u, 169u,  40u, 107u,  41u, 108u,
     42u, 109u,  43u, 110u,  44u, 170u, 223u, 171u, 224u, 172u, 225u, 173u, 226u, 174u,  45u, 111u,  46u, 112u,  47u, 113u,
     48u, 114u,  49u, 268u, 313u, 269u, 314u, 270u, 315u, 271u, 316u, 272u, 353u, 389u, 354u, 390u, 355u, 391u, 356u, 392u,
    357u, 273u, 317u, 274u, 318u, 275u, 319u, 276u, 320u, 277u, 358u, 393u, 359u, 394u, 360u, 395u, 361u, 396u, 362u, 278u,
    321u, 279u, 322u, 280u, 323u, 281u, 324u, 282u, 363u, 397u, 364u, 398u, 365u, 399u, 366u, 400u, 367u, 283u, 325u, 284u,
    326u, 285u, 327u, 286u, 328u, 287u, 368u, 401u, 369u, 402u, 370u, 403u, 371u, 404u, 372u, 288u, 329u, 289u, 330u, 290u,
    331u, 291u, 332u, 292u,  50u, 115u,  51u, 116u,  52u, 117u,  53u, 118u,  54u, 175u, 227u, 176u, 228u, 177u, 229u, 178u,
    230u, 179u,  55u, 119u,  56u, 120u,  57u, 121u,  58u, 122u,  59u, 180u, 231u, 181u, 232u, 182u, 233u, 183u, 234u, 184u,
     60u, 123u,  61u, 124u,  62u, 125u,  63u, 126u,  64u, 185u, 235u, 186u, 236u, 187u, 237u, 188u, 238u, 189u,  65u, 127u,
     66u, 128u,  67u, 129u,  68u, 130u,  69u, 190u, 239u, 191u, 240u, 192u, 241u, 193u, 242u, 194u,  70u, 131u,  71u, 132u,
     72u, 133u,  73u, 134u,  74u
};

#endif /* ZVE10_RAMLIVE */
#endif /* ASTRA_RAMLIVE_R72_LUT_BLOB_H */
