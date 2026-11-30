# Negative Auto · 尼康 Z8 机内负片

[English](README.md) · 简体中文 · [日本語](README.ja.md)

拍一张彩色底片，Negative Auto 在 Z8 上分析独立的 JPG，自动寻找未曝光的片基，为这一张底片生成 33×33×33 的去色罩转正 LUT。生成后，在相机的「选择 LUT」里加载它，就能用取景器或背屏看转正效果并拍出套用 LUT 的 JPEG。分析、写出、选择和删除都可以在机内完成。

**作者碎碎念。** 我现在最头疼的是手头还没有一套好用的底片翻拍工具。每次想把底片压平、把背光弄均匀，都得折腾一会儿。能在相机里直接看转正效果，至少省了来回导照片的工夫。

## 安装

选片、自动裁切、转正预览和色彩微调可以在 [v0.6.0-rc.1 测试版](https://github.com/Ackermancxy/z8-negative-auto/releases/tag/v0.6.0-rc.1) 体验。

适用于已运行 **Nikon Z8 C3.11 + Fenestra V71.7-r7**、已有 3D LUT 功能的相机。将 `negative_auto.wlm` 复制到存储卡的 `FENESTRA/`，重新开机后在设置菜单的「Fenestra → 插件管理」检查模块。保留原有 `lut.wlm`。从旧版升级时，覆盖同名文件，只保留一份 `negative_auto.wlm`。[直接下载 WLM](https://github.com/Ackermancxy/z8-negative-auto/releases/latest/download/negative_auto.wlm) · [版本说明与校验文件](https://github.com/Ackermancxy/z8-negative-auto/releases/latest)

## 在相机上使用

1. 在「照片拍摄菜单 → 选择 LUT」先选「无LUT」。用稳定的背光翻拍彩色负片，保留画面和一点透光的片边。35 mm 底片可保留一排齿孔和齿孔旁的橙色细条。用 sRGB、JPEG 或 RAW+JPEG 拍摄，无须拍单独的空白底片。
2. 打开「机内负片 / Negative Auto → 取样调试 → 检测最新 JPG」。默认自动检查两张卡的 DCIM，页面显示选中的文件名和查找、读卡、解码、计算进度。需要时可在「照片卡槽」指定 A（CFexpress）或 B（SD）。
3. 检测结束后查看片基 RGB、采样数量和密度范围。可选柔和、标准或高反差，再按「写出 LUT」。文件名形如 `NC1_XXXXXXXX.cube`，存到当前「选择 LUT」使用的卡槽的 `FENESTRA/LUTS/Negative-Auto/`。
4. 到「照片拍摄菜单 → 选择 LUT → Negative-Auto」选择刚生成的文件。重新拍摄正片 JPEG。更换底片、背光、曝光或白平衡后，重新检测并生成对应的 LUT。

扫描完成后，「选择照片」可按页查看扫描卡槽中的最多 48 张近期 JPG，每条显示卡槽、文件夹和文件名。选中后会重新分析该张照片。「预览与色彩微调」提供亮度、冷暖、绿／品红和饱和度调节。进入「查看转正预览」看效果，返回即可继续调整。「写出 LUT」会包含当前微调和反差设置。

### 裁切已拍好的 JPG

检测或选片后，打开「自动裁切」。选「只保留画面」去掉检测出的片边，或选「保留片边和齿孔」去掉已识别的片夹边缘。可先打开「查看裁切边框」检查范围。证据不足的边会留在照片里。

「另存裁切 JPG」会在原图所在卡的 `FENESTRA/Negative-Auto-JPG/` 另存一份，并回读校验。基线 JPG 按压缩块向外取整裁切，保留量化数据和旋转方向。其余 EXIF 和内嵌缩略图会省略。裁切保留原 JPG 的颜色。

默认保留原图。成功生成并校验新文件后，才可确认「删除原图 JPG」。删除前会核对原 JPG 是否还是扫描时的同一份数据。受保护的文件和 RAW 始终保留。

### 管理 LUT

打开「机内负片 → LUT 管理」，选择目录和文件，再打开「删除所选 LUT」。确认窗口会显示文件名。可浏览 Negative-Auto、其他一级分类以及根目录里的 LUT，也可分页和刷新。删除正在套用的文件之前，先在「选择 LUT」选「无LUT」。切换卡槽后从「返回目录」刷新列表。

### 片基怎么找

插件流式解码普通基线 JPG，累积低分辨率的色彩统计，不必将 45MP 图片整张解码到内存。采样会沿四边寻找连续且和画面有明显分界的橙色片基，排除透出背光的齿孔、压片夹和离群窗口，再对有效区域求平均。齿孔拍不全或完全看不到时，也可以用可见的连续片边取样。界面会区分连续片边和较弱的边缘估计。证据不足时，重新翻拍并多留一点未曝光片边。

去色罩以本张照片的片基为零密度参考，在近似线性 RGB 中把透射率换算成相对光学密度。测光和反转曲线参考 NegPy 的中性暗房印相模型，针对 Z8 的 sRGB JPEG 和 3D LUT 用定点计算实现。原片的曝光、白平衡和相机色彩处理都会影响结果。LUT 做全局颜色变换，裁剪片边仍由构图决定。相机原有 LUT 管线可影响预览和 JPEG，NEF 数据保持原样。

## 从源码构建

在 Linux 上准备 Git、Bash、Python 3 和支持 AArch64 的 Clang / LLD（已用 21 验证）。构建单独的 WLM 不需要尼康固件文件。

```sh
git clone https://github.com/Ackermancxy/z8-negative-auto.git
cd z8-negative-auto
git clone https://github.com/YCX81/fenestra-z8.git r7-sdk
git -C r7-sdk checkout --detach 8d18ee5be3dab774b69e6034f6c20e57435cd72e
./build-wlm
```

产物在 `build/negative_auto.wlm`，校验信息在 `build/module.json`。可以用 `Z8_SDK` 指定一个可写的同版本 SDK 目录，或用 `Z8_PYTHON` 指定 Python。构建脚本会在 SDK 的 `modules/negative_auto` 建立编译目录。

可选的电脑回归测试需要 Pillow 和 Clang。在上述 SDK 就绪后运行 `./tests/run-workflow`。测试生成两张合成负片，模拟界面和双卡 IO，覆盖 JPG 搜索、LUT 导出和删除流程。写卡前也用实拍的 45MP JPG 跑过同一流程。LUT 管理页和删除操作目前完成了电脑模拟测试，尚未在真机上验收。

## Z8 整机模拟

可用 YCX81 的 `z8-qemu` 做整机启动测试。脚本会把 WLM 和合成负片放进一张虚拟卡。公开版模拟器通过了机型自检，r7 也显示了原生拍摄界面。插件菜单、LUT 导出和删除仍待整机模拟验证。[模拟环境与复跑命令](docs/z8-qemu.md)

原创模块源码使用 MIT 许可，各依赖和参考项目保留各自条款。[依赖、出处和许可](THIRD_PARTY_NOTICES.md)
