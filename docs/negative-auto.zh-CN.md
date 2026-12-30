# 负片翻拍与 LUT 导出

[English](negative-auto.md) · [3D LUT 调色](features-and-usage.zh-CN.md) · [合成指南](ai-build-prompt.zh-CN.md)

这是默认关闭的实验模块。编入 `--enable negative-auto` 后，在照片模式进入 **扳手 → Z8 扩展设置 → 3D LUT 调色 → 负片翻拍**。先开启 3D LUT 总开关。菜单只读取已拍的 JPG，不会触发快门，也不会改写原片。无需额外的识别模型。

## 拍一卷彩负

1. 固定灯板、曝光和白平衡，先关「照片直出应用」和其他调色。选择 JPG 或 NEF + JPG。双卡时，让 JPG 写入有 `FWEXT/` 的活动卡。只存 NEF 无法在机内测算。
2. 选一格有明暗层次的画面，保留干净的橙色片边。片基是已冲洗且没有画面的胶片材料，不要把齿孔中露出的灯板、字码或片夹当成片基。避免红通道过曝。拍好后等写卡结束。
3. 「负片模式」选「彩色」。黑白卷选「黑白」，不做彩色去绿。把「倒数第几张」设为 1，只读最新一张。
4. 在「自动去绿并保存 LUT」按一次右键。**等下一行显示「已保存 FWEXT/NEG01.cube」或其他编号。** 只见照片编号或片基数值时，还没有保存确认。若显示未刷新，上下移动一次光标。再执行一次会另存一份。
5. 只要文件可以到此结束。要检查画面，打开「应用 LUT」，回到上级开启「实时取景预览」。要直出正片 JPG，再开启「照片直出应用」，重新拍一张并回放检查。已反相的 JPG 不要再拿来测算。
6. 同卷同光源可先沿用同一份 LUT。换卷、曝光或光源后重新测算。收工时选「退出并恢复」，检查是否恢复了原来的普通 LUT。要完全关闭调色，再关总开关，并检查优化校准、白平衡和曝光。

## 没有片边或自动识别失败

保持同一光源、曝光和白平衡。先拍 A，让同卷空片基填满画面中心。再拍 B，选择有明暗细节的一格。中间不要插拍。

| 顺序 | 操作 | 结果 |
| --- | --- | --- |
| 1 | 「最近照片数量」调到 3 或以上，「倒数第几张」选 2，执行「从 JPG 中心取片基」 | 从 A 取得片基，未对画面测光 |
| 2 | 保持同一片卷，倒数选 1，执行「锁定片基  从 JPG 测光」 | 保留 A 的片基，按 B 的细节测光 |
| 3 | 预览、微调，然后选「另存当前 LUT」 | 直接保存当前结果，不重新选片基 |

若只想试算一张含片边的照片，选「仅识别和测光」，满意后另存。最近数量可选 1、3、5、10、20、48，默认 3。先定数量再选倒数序号。自动选择按相机目录号和文件编号排序，筛选有效照片，要求相近片基占有效候选过半。最终使用一张照片，票数不足时请指定单张。

## 微调、撤销和复用

- 「RGB 调色和撤销」可切换四个临时片卷、调反差与曝光、重置影调但保留片基，或撤销上一次调整。换卡、关机前把满意的结果另存。返回上级和「退出并恢复」作用不同。
- 进入「调色和片基微调」。偏绿试「色调」加一档，偏蓝试「暖调」加一档，肤色太浓就减饱和度。先调曝光，再调阴影和高光。每次改一项并重新开启应用比较。暖调、色调、饱和度、阴影、高光越过 +4 会循环到 −4。
- 「调整步长」只影响片基 R/G/B，步长为 +1、−1、+5、−5，通道范围 12 至 254。改片基后锁定并重新测光，再开始手调。自动校色另有关闭、标准、强三档。黑白模式忽略彩色调节。
- 彩色自动去绿在试算正片的 16 × 16 网格中寻找近中性色。至少 12 点且跨两个象限，才根据绿色相对红蓝均值的中位偏差给出 0 至 +4 的色调。证据不足可保持 0。大面积单色、有色光和红通道截断都可能影响判断。重测会重新计算色调。**微调后选「另存当前 LUT」**。
- 成品是 33³、35,937 节点的普通 LUT。在「照片拍摄菜单 → 选择 LUT → 根目录 LUT」选 `NEGxx.cube`。也可备份后移到 `FWEXT/LUTS/Negative/` 并从对应分类选择。列表没更新时等写卡完成再正常重启。

## 遇到提示时

| 现象 | 处理 |
| --- | --- |
| 没有入口 | 核对构建计划包含 negative-auto、lut-3d 和中日韩字库，检查活动卡和安全旁路标志 |
| 预设片基、固定影调 | 仅选择了模式，另行执行识别或保存 |
| 没有对应的 JPG、无法读取 JPG 小图 | 检查活动卡、倒数序号和相机原始 JPG。程序只读前 69,632 字节内的 Exif IFD1 基线 JPEG 小图，支持 4:2:2 和 4:2:0。电脑重存的文件可能缺失小图 |
| 请用未反相负片、未识别片基、请选单张 | 关直出后重拍，排除正片和混卷。橙色罩很淡时可能误判。必要时改用 A/B 两张法 |
| 红色估算、反差不足 | 降低曝光避免红通道截断，测光时选有层次的画面。不要用空片基测光 |
| 处理中、读取超时、内存不足 | 扫描限时 30 秒。处理中可在状态行按 OK 请求取消，已经提交的保存可能完成。改为只读一张，检查读写情况 |
| 保存位置已满、保存失败 | 检查卡是否可写、空间是否足够。程序在 01 至 99 中跳过已有 .cube 或 .TMP 的编号。写卡时不要拔卡。备份后整理旧编号，保留模型和配置 |

## 从源码合成

从仓库根目录执行。按[原库合成指南](ai-build-prompt.zh-CN.md)安装 Python 依赖及 LLVM，准备自己的 Z8 C 3.11 原厂输入。替换示例路径，使用空输出目录。每一步都要成功才继续。任何校验失败都应停下查明原因。

```bash
stock=/path/to/Z_8_0311.bin
out=/tmp/z8-film
python3 -B compat/nfp/packager.py --probe-toolchain
python3 -B compat/nfp/packager.py --check-stock "$stock"
python3 -B verify.py --audit-source
python3 -B build.py --check-paths --profile full
python3 -B build.py --check-paths --profile core-no-lut
python3 -B build.py --check-paths --profile full --enable negative-auto
python3 -B -m unittest discover -s tests -v
bash tests/run_host_c_tests.sh
```

普通 full 默认不包含本功能。用原库的模块开关显式启用。不要同时使用 `core-no-lut`、`--disable lut-3d` 或 `--skip-fontzh`。

```bash
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --version 04.71 --tag p3 --dry-run
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --version 04.71 --tag p3
python3 -B verify.py --check-package "$out/Z_8_0471.bin"
```

如需合成 NFP 四组，在仓库外另备未修改的 NikonFirmwarePatch v0.5.2，改用以下流程。核对预演结果的模块、有效组、字库和版本，再执行实际合成。

```bash
nfp=/path/to/NikonFirmwarePatch
out=/tmp/z8-film-nfp
python3 -B compat/nfp/packager.py --list --with-nfp "$nfp"
python3 -B build.py --plan --profile full --enable negative-auto --with-nfp "$nfp"
groups=video-recording,log-colour,still-photo-tools,raw-precapture
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --with-nfp "$nfp" --groups "$groups" --version 04.71 --tag p3 --dry-run
python3 -B compat/nfp/packager.py --patch --stock "$stock" \
  --output "$out/Z_8_0471.bin" --profile full --enable negative-auto \
  --with-nfp "$nfp" --groups "$groups" --version 04.71 --tag p3
python3 -B verify.py --check-package "$out/Z_8_0471.bin"
```

检查输出中的 `stage3/negative-auto.json`、`ownership.json` 和包校验结果。直接指定单个 .bin 输出时，中间文件可能只保留在临时目录。要保留全部记录，可把 `--output` 指向新目录。只在全套检查通过后按上游说明准备卡。安全旁路沿用 `FWEXT/SAFE.FLAG` 空文件及兼容旧目录规则。使用 NFP 后若要刷回原厂 3.11，先把照片拍摄菜单的影像区域恢复为 **FX**。包校验不能替代机身验证。

## 电脑离线导出

独立工具需要 C11 编译器、Python 3 和 Pillow。NEF 另需 LibRaw 的 `dcraw_emu`，其显影结果不能假定与相机 JPG 相同。以下示例分别为自动、单拍片基、手动片基和黑白。将文件名换成自己的照片。

```bash
tools=modules/negative-auto/tools
bash "$tools/build.sh" "$tools/negative-engine"
"$tools/negative-auto" --help
"$tools/negative-auto" FRAME.JPG --green-fix -o RollA.cube
"$tools/negative-auto" FRAME.JPG --reference BASE.JPG --green-fix -o RollB.cube
"$tools/negative-auto" FRAME.JPG --base 234,156,76 --tint 1 --warmth 1 -o Trial.cube
"$tools/negative-auto" BW.JPG --mono -o Mono.cube
```

输出目录必须存在，使用支持硬链接的本地文件系统。文件名主体限 1 至 26 个英文字母、数字、下划线或短横线，不能覆盖旧文件。先在电脑上导出，再复制 .cube 到卡。用 `--center` 可只取中心片基，`--fixed` 使用固定影调，`--green-fix` 不能和黑白、固定影调、只取中心或非零手动色调并用。工具会按机内解析器回读 LUT 后再发布文件。

## 维护与回归

模块由 `module.json` 声明，功能区自动放置，不新增私有 ROM Bank、原厂 Hook 或固定地址。菜单和照片工作线程之间沿用 LUT 的票据与卡代次。扫描临时空间小于 304 KiB。导出先写临时文件，完成后再改名。中断可能留下 .TMP，后续保存会跳过该编号。

单独运行 `bash modules/negative-auto/tests/check-math.sh` 和 `bash modules/negative-auto/tests/check-menu.sh` 可检查数值与卡操作。两者也接入原库 Host C 测试。模拟器应覆盖无卡、安全旁路、正常卡、重启、连续保存两次和恢复普通 LUT。真机另查双卡、待机、取景与直出，以及其他模块共存。勿将原厂固件、实拍照片或模型提交到仓库。
