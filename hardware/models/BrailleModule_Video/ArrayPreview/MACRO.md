# 手柄触点静帧渲染

使用 Blender 5.3.1 自带的 Python 和 Cycles CPU。完整拉取仓库，保留 [源场景](EnclosedArray.blend)、[脚本](macro_stills.py) 和 [三张贴图](assets/textures/Plastic003/) 的相对位置。单独下载配图 skill 会缺少这些文件。

在仓库根目录打开 PowerShell。如果 Blender 未加入 PATH，把第一行的 blender 换成 blender.exe 的完整路径。

```powershell
$bl = "blender"
$d = "hardware/models/BrailleModule_Video/ArrayPreview"
& $bl -b --factory-startup --disable-autoexec "$d/EnclosedArray.blend" --python-exit-code 1 -P "$d/macro_stills.py" -- --layout 9x6 --out .build/macro-9x6 --preview --save-blend
```

打开 `.build/macro-9x6` 查看 A 俯视、B 斜视、C 特写。每个视角有一张 PNG 和一份已打包贴图的可编辑静态场景。原场景保持不变。再次运行会覆盖同名输出，手改场景请另存。

- 去掉 `--preview` 输出 1920×1080、64 采样的正式图。预览为 768×432、3 采样。
- 只要 PNG 就去掉 `--save-blend`。只做斜视图可追加 `--view B`。
- 复现旧版布局时改用 `--layout 9x10 --out .build/macro-9x10`。

## 自定义 9×6 图案

把下方示例保存为仓库根目录的 `pattern.json`，在命令末尾追加 `--pattern pattern.json`。按俯视图从上到下、从左到右填写，1 凸起，0 落下。主阵六行九列，下方居中的信号位另填两行三列。脚本直接显示输入，不计算信号逻辑。

```json
{
  "main": ["000000000", "000000000", "000001100", "000001111", "000110111", "000110111"],
  "signal": ["011", "011"]
}
```

图注请写“渲染示意”。9×6 版本沿用旧手柄外形，调整模组和盖板开口来展示 PCB1_2 触点布局。外壳尺寸和内部结构不能用作新版加工依据。实测效果请现场拍摄。
