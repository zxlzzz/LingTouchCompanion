# YOLOv8n COCO · MindSpore Lite

已在 Windows 上逐个用同版本 MindSpore Lite C 运行时加载并执行。三种输入尺寸为 640×480、416×320、320×256。用于平板探针的文件在 [rawfile/models](../../../apps/harmony/entry/src/main/resources/rawfile/models/)，文件名为 `yolov8n_<宽>x<高>_ms<版本>.ms`。本目录的 [416×320 / 2.1.0 模型](yolov8n_416x320_ms2.1.0.ms) 与应用中的同名文件字节一致。

## 鸿蒙版本依据

- 华为 HarmonyOS V5 转换指南列出 **MindSpore Lite 2.1.0**。现行指南列出 **2.7.0**。平板系统构建号、API 18 和内置 MindSpore Lite 运行时的精确对应关系**没查到**，因此也提供本次查到的最新正式版 **2.11.0** 的转换结果。[华为 V5 指南](https://developer.huawei.com/consumer/cn/doc/harmonyos-guides-v5/mindspore-lite-converter-guidelines-V5/)、[华为现行指南](https://developer.huawei.com/consumer/en/doc/harmonyos-guides/mindspore-lite-converter-guidelines/)、[MindSpore Lite 正式下载页](https://www.mindspore.cn/lite/docs/en/master/use/downloads.html)
- 现行 Kit 文档提供 ONNX Opset 18 的 CPU 算子对照表。此次实际导出 Opset 12，图中算子为 `Add, Concat, Constant, Conv, Div, Gather, MaxPool, Mul, ReduceSum, Reshape, Resize, Shape, Sigmoid, Slice, Softmax, Split, Sub, Transpose`。API 18 专属算子表未确认。实际验证覆盖这三个版本的 Windows x64 CPU 运行时，MatePad 加载、推理和 NNRT 仍待真机验证。[华为算子支持表](https://developer.huawei.com/consumer/en/doc/harmonyos-guides/mindspore-lite-supported-operators/)

## 输入与输出

实际 `.ms` 输入 `images` 为 float32、RGB、NHWC、单张 `[1,H,W,3]`，像素除以 255 到 [0,1]。静态 ONNX 的同名输入是 NCHW。以下尺寸均按宽×高写。

| 模型尺寸 | `.ms` 输入形状 | 640×480 CS30 JPEG 预处理 | `output0` 形状 |
| --- | --- | --- | --- |
| 640×480 | [1,480,640,3] | 原尺寸，比例 1 | [1,84,6300] |
| 416×320 | [1,320,416,3] | 双线性缩到 416×312，上下各补 4 像素，比例 0.65 | [1,84,2730] |
| 320×256 | [1,256,320,3] | 双线性缩到 320×240，上下各补 8 像素，比例 0.5 | [1,84,1680] |

填充值为 RGB (114,114,114)，再归一化。任意尺寸输入用 `scale=min(W/w,H/h)`，四舍五入缩放尺寸，居中补边。验证脚本用 OpenCV 解码 BGR，再转 RGB。当前平板探针的 `decodeJpeg` 会请求直接缩到输入尺寸，等比补边是下面框坐标对比使用的预处理，端上复现这些框时应使用相同几何。

输出 `output0` 为连续 float32，布局 `[batch, 84, N]`。索引 `channel*N + anchor`，候选来自 stride 8、16、32 的三张特征图。前四个通道为输入画布上的 **中心 x、中心 y、宽、高（像素）**。通道 4–83 是 COCO 类别 0–79 的 sigmoid 后分数，直接使用，无独立 objectness。 [labels.txt](labels.txt) 按类别号排列（第一行为类别 0），`cup=41`（通道 45），`bottle=39`（通道 43）。

模型内无 NMS。验证用每个候选的最高类别分数 `>0.25`，按类做 IoU 0.45 NMS。转成 `xyxy=(cx-w/2,cy-h/2,cx+w/2,cy+h/2)`，x 减左侧补边、y 减顶部补边，再除以缩放比例并裁到原图范围。

## 来源和 SHA-256

YOLOv8n COCO 80 类权重来自 Ultralytics Assets v8.3.0。上游提供 AGPL-3.0 和 Enterprise 两种许可，本次使用公开 AGPL-3.0 权重。[Ultralytics YOLOv8](https://docs.ultralytics.com/models/yolov8)

| 文件 | 下载 | 实测 SHA-256 |
| --- | --- | --- |
| yolov8n.pt | [Ultralytics v8.3.0](https://github.com/ultralytics/assets/releases/download/v8.3.0/yolov8n.pt) | `f59b3d833e2ff32e194b5bb8e08d211dc7c5bdf144b90d2c8412c47ccfc83b36` |
| coffee.png | [scikit-image v0.19.3](https://raw.githubusercontent.com/scikit-image/scikit-image/v0.19.3/skimage/data/coffee.png) | `cc02f8ca188b167c775a7101b5d767d1e71792cf762c33d6fa15a4599b5a8de7` |
| Lite Windows x64 2.1.0 | [工具包](https://ms-release.obs.cn-north-4.myhuaweicloud.com/2.1.0/MindSpore/lite/release/windows/mindspore-lite-2.1.0-win-x64.zip) | `5b32178f2bcb57c1a0d33f3d99a7a966527d41f0745d5879fe3ae011704f93f6` |
| Lite Windows x64 2.7.0 | [工具包](https://ms-release.obs.cn-north-4.myhuaweicloud.com/2.7.0/MindSporeLite/lite/release/windows/mindspore-lite-2.7.0-win-x64.zip) | `282e133625286bc05744edf37580c9992662b52d6015bdaee4d5ea0e3f783a9d` |
| Lite Windows x64 2.11.0 | [工具包](https://ms-release.obs.cn-north-4.myhuaweicloud.com/2.11.0/MindSporeLite/lite/release/windows/mindspore-lite-2.11.0-win-x64.zip) | `d2897f764cc41c929f08c0f6687e6ca5b92e875ea3cbb98fc3d74dc3c830f3a6` |
| ultralytics-8.3.0 wheel | [PyPI](https://pypi.org/project/ultralytics/8.3.0/#files) | `3137c4921c18c8ddf610f64f1badc2dad2a9fd182e10218c2bbb29caee308b9e` |
| onnx-1.16.2 CPython 3.11 Windows x64 wheel | [PyPI](https://pypi.org/project/onnx/1.16.2/#files) | `e66e4512a30df8916db5cf84f47d47b3250b9ab9a98d9cffe142c98c54598ba0` |

三个 Lite zip 和两个 wheel 的实测 SHA-256 与发布页一致。测试照为 Rachel Michetti 拍摄的 600×400 咖啡杯照片，CC0。[图像来源与许可](https://scikit-image.org/docs/stable/api/skimage.data.html#skimage.data.coffee)

### 模型文件校验

| 文件 | SHA-256 |
| --- | --- |
| `yolov8n_640x480_ms2.1.0.ms` | `e00e33ba54e022e9ef4d450b5ed65a7530c20ffbcbfd6b79bce3b0581d8a196d` |
| `yolov8n_640x480_ms2.7.0.ms` | `fcc12cca5c5b9dce1458c57ab7ec01886e22766ab5452476c6539461a42edb30` |
| `yolov8n_640x480_ms2.11.0.ms` | `c68c04a64274064a4bee90ad485d2285313f3572aa2a58b5a192aa6f4bd4c8e6` |
| `yolov8n_416x320_ms2.1.0.ms` | `640c2600300cc3680bb0913d183f95ffbb41f8afecf05925a9d014fdb0163e6a` |
| `yolov8n_416x320_ms2.7.0.ms` | `dc424b027b61bf565fac07b3012f1e317f3efe569960a0313359f41e2c75f443` |
| `yolov8n_416x320_ms2.11.0.ms` | `320fec2eb46beb6af2fac6bc51f0d618bcc04c6775fb93eedd9ad38874a3dce1` |
| `yolov8n_320x256_ms2.1.0.ms` | `62ea29d447401c85839148e68ac1cbaf8fa1d53515afe317d7dd103b2ed9ab5c` |
| `yolov8n_320x256_ms2.7.0.ms` | `67ff39d02307c125d1070ee32c304d3428c1ee63a01294c950a3f308929e0ca1` |
| `yolov8n_320x256_ms2.11.0.ms` | `a99672f41dcfaa273d22dff2611b75856ab8b47d48585e7493658c52afe79ad0` |

## 复跑

从仓库根目录运行。所有下载、解压、ONNX 中间文件和 Python 附加依赖位于 `C:\Users\Hsinlung\Desktop\cs30_feasibility\model_downloads`。使用 `D:/anaconda/envs/LING/python.exe`（Python 3.11.15，PyTorch 2.13.0+cu126，推理使用 CPU，OpenCV 5.0.0，NumPy 2.4.4）及外部 `python_packages` 中的 Ultralytics 8.3.0、ONNX 1.16.2。现成依赖目录的安装方法如下。

```powershell
$d = 'C:/Users/Hsinlung/Desktop/cs30_feasibility/model_downloads'
$py = 'D:/anaconda/envs/LING/python.exe'
$m = 'perception/models/yolov8n_coco'
$captures = 'perception/cs30/capture_runs/20261111_113200/independent_reopen'
& $py -m pip install --no-deps --target "$d/python_packages" `
  "$d/ultralytics-8.3.0-py3-none-any.whl" "$d/onnx-1.16.2-cp311-cp311-win_amd64.whl" `
  protobuf==5.29.6 requests psutil pandas seaborn py-cpuinfo ultralytics-thop `
  certifi charset-normalizer idna urllib3 python-dateutil tzdata six
$env:PYTHONPATH = "$d/python_packages"
$env:YOLO_CONFIG_DIR = "$d/ultralytics_config"
```

解压各 zip 到 `$d/mslite`。2.1.0 已带 64 位 MinGW 运行库。2.7.0 和 2.11.0 的工具包缺这些 DLL，在本机直接启动返回 `0xC000007B`。以下命令使用单独目录提供 GCC 支持库，MindSpore Lite 的转换器和推理 DLL 始终来自选定版本。2.7.0 使用 2.1.0 包里的 GCC 支持库。2.11.0 需要带 `__emutls_v._ZSt11__once_call` 和 `__emutls_v._ZSt15__once_callable` 导出的 C++ DLL，使用本机 DevEco 附带的库。2.1.0 的库和试过的 MSYS2 16.2.0 库分别启动失败并返回 `0xC0000139`。

```powershell
$lite21 = "$d/mslite/mindspore-lite-2.1.0-win-x64"
$devCpp = 'D:/DevEco Studio/plugins/codescanner/cpp-agent/release'
$names = @('libgcc_s_seh-1.dll','libssp-0.dll','libstdc++-6.dll','libwinpthread-1.dll')
foreach ($dir in @('mingw_21_dlls','mingw_deveco_dlls')) {
  New-Item -ItemType Directory -Force "$d/$dir" | Out-Null
  foreach ($dll in $names) {
    $source = "$lite21/runtime/lib/$dll"
    if ($dir -eq 'mingw_deveco_dlls' -and (Test-Path "$devCpp/$dll")) {
      $source = "$devCpp/$dll"
    }
    Copy-Item -LiteralPath $source -Destination "$d/$dir/$dll" -Force
  }
}

$originalPath = $env:PATH
foreach ($size in @(@(416,320), @(640,480), @(320,256))) {
  $w, $h = $size
  $stem = "yolov8n_${w}x${h}"
  $onnx = "$d/$stem.onnx"
  & $py -B "$m/export_onnx.py" "$d/yolov8n.pt" $onnx --size $w $h
  if ($LASTEXITCODE) { throw "Export failed: $stem" }
  foreach ($v in @('2.1.0', '2.7.0', '2.11.0')) {
    $r = "$d/mslite/mindspore-lite-$v-win-x64"
    $env:PATH = "$r/tools/converter/lib;$originalPath"
    $extra = @()
    if ($v -ne '2.1.0') {
      $support = if ($v -eq '2.7.0') { "$d/mingw_21_dlls" } else { "$d/mingw_deveco_dlls" }
      $env:PATH = "$r/tools/converter/lib;$support;$originalPath"
      $extra += @('--support-dlls', $support)
    }
    $out = "$d/${stem}_ms$v"
    & "$r/tools/converter/converter/converter_lite.exe" --fmk=ONNX "--modelFile=$onnx" "--outputFile=$out" --saveType=MINDIR_LITE --inputDataFormat=NHWC --infer=true
    if ($LASTEXITCODE) { throw "Conversion failed: $out" }
    if ($w -eq 416 -and $v -eq '2.1.0') {
      $extra += @('--annotated', "$m/cup_comparison.png")
    }
    & $py -B "$m/verify.py" "$d/yolov8n.pt" $r "$out.ms" "$d/coffee.png" $captures --size $w $h @extra
    if ($LASTEXITCODE) { throw "Runtime validation failed: $out" }
  }
}
$env:PATH = $originalPath
```

导出脚本针对 2.1.0 处理了两处实际失败。转换器报 `pooling op not support dilations now`，因此删除 MaxPool 中和默认值相同的全 1 dilation 属性。它还报 `InferShape failed, name: /model.22/dfl/conv/Conv, type: Conv2DFusion`，导出时用相同权重的 `Softmax → Mul → ReduceSum` 求 DFL 期望值，C2f 使用显式 Split。对照侧使用未经这些改动的原始 PyTorch 权重和网络。修正后三版都转换并通过运行时测试。2.1.0 转换时仍出现 `node infer shape failed, node is /model.22/Slice` 警告，同次转换最终返回 `CONVERT RESULT SUCCESS:0`，运行时也成功读回输出。

## 实测结果

`verify.py` 直接调用 Windows `libmindspore-lite.dll` 的 `MSModelBuildFromFile` 和 `MSModelPredict`。原模型及三个转换版本用相同输入像素和相同后处理。下表为原图像素 `xyxy`，同尺寸的三版 Lite 得到相同的杯子框和分数（按表中精度）。[双栏杯子框对照图](cup_comparison.png)

| 尺寸 | PyTorch 杯子框 | PyTorch 分数 | Lite 杯子框 | Lite 分数 | 框 IoU |
| --- | --- | ---: | --- | ---: | ---: |
| 640×480 | (169.0659, 16.9619, 423.0895, 328.6166) | 0.91022736 | (169.0659, 16.9619, 423.0895, 328.6166) | 0.91022766 | 0.99999959 |
| 416×320 | (170.0798, 17.9010, 427.2985, 330.0926) | 0.92394376 | (170.0798, 17.9010, 427.2985, 330.0926) | 0.92394376 | 0.99999960 |
| 320×256 | (170.4856, 16.9177, 426.7386, 327.6269) | 0.91709548 | (170.4856, 16.9177, 426.7386, 327.6269) | 0.91709578 | 0.99999963 |

CS30 实拍 `pair_000.jpg` 至 `pair_003.jpg` 的报告如下。三个 Lite 版本与 PyTorch 在每种尺寸下的类别判定一致。画面中央是鼠标，320×256 报出的 `suitcase` 框覆盖它，属于误检。640×480 的 `cup` 框落在左侧小物体，单凭该图未确认其类别。

| 文件 | 640×480 | 416×320 | 320×256 |
| --- | --- | --- | --- |
| pair_000.jpg | cup 0.310 | — | suitcase 0.633 |
| pair_001.jpg | — | — | suitcase 0.506 |
| pair_002.jpg | — | — | suitcase 0.599 |
| pair_003.jpg | chair 0.274 | — | suitcase 0.609 |

Windows x64，Intel Core i7-14650HX，Lite CPU 4 线程。固定输入，预热 5 次后实测 30 次 `MSModelPredict`，耗时包含运行时调用，排除建模、JPEG 解码、输入复制、NMS 与绘图。单位毫秒，每格为平均值 / 中位数。各版本在不同时间测量，当时有并行构建和下载活动。

| 尺寸 | 2.1.0 | 2.7.0 | 2.11.0 |
| --- | ---: | ---: | ---: |
| 640×480 | 47.56 / 48.16 | 28.78 / 27.24 | 30.85 / 30.06 |
| 416×320 | 28.66 / 27.15 | 13.05 / 12.80 | 15.21 / 15.02 |
| 320×256 | 15.78 / 15.49 | 9.67 / 9.26 | 10.30 / 9.85 |
