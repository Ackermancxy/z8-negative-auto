# 第三方依赖和参考

## 运行和构建

- **WonderLantern/Fenestra** 提供 WLM SDK、模块服务和界面框架。**YCX81/fenestra-z8** 提供 Nikon Z8 C3.11 的移植、V71.7-r7 的读卡和原生 LUT 管线、`lut.wlm` 和 WLM 打包器。构建及测试使用提交 `8d18ee5be3dab774b69e6034f6c20e57435cd72e`。两者项目代码使用 CC BY-NC-SA 4.0，并有适用范围单列的商用拍摄许可。构建出的 WLM 会编入 SDK 的运行支持代码，重新分发时应遵守相应条款。本仓库发布模块源码，SDK 从上游单独取得。[Fenestra](https://github.com/WonderLantern/Fenestra) · [Z8 源码](https://github.com/YCX81/fenestra-z8/tree/8d18ee5be3dab774b69e6034f6c20e57435cd72e) · [Z8 许可证范围](https://github.com/YCX81/fenestra-z8/blob/8d18ee5be3dab774b69e6034f6c20e57435cd72e/LICENSE-Z8.md) · [商用拍摄许可](https://github.com/YCX81/fenestra-z8/blob/8d18ee5be3dab774b69e6034f6c20e57435cd72e/EXCEPTIONS.md)
- **picojpeg 1.1** 由 Rich Geldreich 编写，提供低内存基线 JPEG 解码。仓库包含提交 `8ab33a909b4115ace4a952b7ffcb64c350f9298d` 的 C 源码和头文件，并修正部分 C 运算和求值顺序，增加用于无重新量化裁切的 JPEG 系数读取接口。上游将其置于公有领域，并提供 MIT 备选许可。源文件保留了原作者标识。[picojpeg 源码和许可说明](https://github.com/richgel999/picojpeg/tree/8ab33a909b4115ace4a952b7ffcb64c350f9298d) · [随附许可](vendor/LICENSE-picojpeg)
- **Bash、Python 3、LLVM Clang 和 LLD** 用于执行构建脚本、生成数学查找表、编译及链接。分别采用 GPL-3.0-or-later、PSF 许可、Apache-2.0 WITH LLVM-exception。这些宿主工具单独安装。[Bash](https://www.gnu.org/software/bash/) · [Python](https://docs.python.org/3/license.html) · [LLVM](https://llvm.org/LICENSE.txt)

## 去色罩算法参考

- **NegPy**，作者 **marcinz606** 及贡献者。研究版本 `0.71.1`，提交 `95003af8f82a1f9e2fc284b3456f0b4cbff2e667`，上游采用 GPL-3.0。参考了其光学密度、通道测光边界、中性轴和中性相纸曲线，也读了其 Rust 印相曲线与 Python 曝光逻辑，用于核对模型。在本模块中，这些计算以独立的 C 定点实现和查表重写，输入取自 sRGB JPEG。没有随模块包含 NegPy 的 Rust 或 Python 源文件、特性表、相纸数据或桌面程序。[NegPy 源码](https://github.com/marcinz606/NegPy/tree/95003af8f82a1f9e2fc284b3456f0b4cbff2e667) · [算法文档](https://github.com/marcinz606/NegPy/blob/95003af8f82a1f9e2fc284b3456f0b4cbff2e667/docs/PIPELINE.md) · [许可证](https://github.com/marcinz606/NegPy/blob/95003af8f82a1f9e2fc284b3456f0b4cbff2e667/LICENSE)

## 仅用于测试或比较

- **Pillow**（HPND）用于生成测试 JPEG。`tests/workflow.c` 使用上游 **fenestra-z8** 附带的 C 解析器来验证导出文件。[Pillow](https://github.com/python-pillow/Pillow/blob/main/LICENSE)
- **NumPy**（BSD-3-Clause）用于电脑端的颜色比较。**QEMU** 用户态模拟用于补充验证 AArch64 程序，QEMU 主体使用 GPL-2.0。它们都不参与机内运行。[NumPy](https://github.com/numpy/numpy/blob/main/LICENSE.txt) · [QEMU](https://www.qemu.org/docs/master/about/license.html)
- **YCX81/z8-qemu** 用于可选的 Z8 整机启动测试，基于 WonderLantern/z9-qemu 和 QEMU 10.2.4。已核对的公开源码提交为 `7e1d0d80a88d10ea72dec2cbc56abf01fb53e12d`。上游模拟器的移植代码和测试工具采用 GPL-2.0-or-later，并从上游单独取得。虚拟卡准备还使用 **exfatprogs**（GPL-2.0-or-later）格式化并检查卡镜像。[z8-qemu 与许可证声明](https://github.com/YCX81/z8-qemu/blob/7e1d0d80a88d10ea72dec2cbc56abf01fb53e12d/NOTICE.md) · [exfatprogs](https://github.com/exfatprogs/exfatprogs)
