# `prebuilt/armv7/` — 零专有字节开源预编译 ARMv7 载荷

本目录下的 8 件 ARMv7 (`arm-linux-gnueabi.2.4`, `e_flags=0x05000002`) 二进制文件 **100% 由本仓库 `src/` 与 `tools/flash/camtool/payload/jit_exec_v11.s` 下的 MIT 开源代码编译生成，不包含任何 Sony 专有固件字节或分区切片**。

提供预编译产物的目的：
- 让没有安装 `ziglang` 交叉编译工具链、也没有 RP2040 Pico 硬件调试器的普通 ZV-E10 用户，仅凭标准 Python 环境即可运行 `astra_usb.py` 完成：
  1. 相机 `O_DIRECT` 原厂分区防脑裂备份；
  2. 本地纯 Python 动态合成绑定该机自身分区的 `v4_usb_tx.bundle`（`AV4B0001`）；
  3. 纯 Python BYOF 五代运行库转换与 6 级防撕裂纯 USB 固化 / 对称还原。

开发者从源码可复现重编全部载荷的命令：
```powershell
uv run --with ziglang --with pyelftools python tools/build/build_ramlive.py
uv run --with ziglang --with pyelftools python tools/build/build_libobjshim.py
uv run --with ziglang --with pyelftools python tools/build/build_v4_shim_image.py
uv run --with ziglang --with pyelftools python tools/build/build_usb_v4_tx.py
```
