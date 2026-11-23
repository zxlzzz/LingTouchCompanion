# MatePad 寻物链路交付（2026-11-12 更新）

上一轮已完成 v8s 和寻物链路。本轮针对 20261112_001823 的新杯子组，修复通用基准中的距离混层、实心 U 形和格距锁定，并重跑 26 对杯子与 7 对香蕉。默认目标改为瓶子，现场目标为 bottle=39、cup=41；香蕉保留为当前几何验收类别。瓶杯覆盖值现在逐项等于基准，没有填拟合数。

证据全部来自电脑：本轮是 26 对杯子与 7 对香蕉、相同 C++ 核心回放、15 项几何回归、13 项 ctest 和完整 HAP；三个 Lite 运行时的模型对照沿用上一轮，模型没有修改。平板 v8n 70–80 ms 沿用 Hsinlung 先前实测；v8s 的平板速度明确列为比例推算。

## 1. 直接使用的产物

- [entry-default-signed.hap](entry/build/default/outputs/default/entry-default-signed.hap)：254,272,830 字节。
- SHA-256：`973788ad15674feadfb55fe2338dc86699ece67b97c5cdd3fe6bd736f645d7d0`。
- [最终构建日志](../../experiment_runs/find_v8s/hap-build.log)：`BUILD SUCCESSFUL in 27 s 563 ms`，包括 ARM64 native、ArkTS、资源打包和签名。
- [交付核验 JSON](../../experiment_runs/find_v8s/delivery_validation.json)：逐字节核验 HAP 中的 12 个模型与资源目录一致；9 个 v8n 全部保留，新增 3 个 v8s；核对 ARM64 ELF、默认 v8s 模型路径和嵌入的 FIND 配置。
- [杯子检测框评估](../../experiment_runs/find_v8s/eval_cup_001823/results.json)、[逐帧格距/点数 CSV](../../experiment_runs/find_v8s/eval_cup_001823/scores.csv)、[两组修复前后汇总](../../experiment_runs/find_v8s/geometry_layers/geometry_validation.json)。
- [香蕉检测框评估](../../experiment_runs/find_v8s/eval_banana/results.json)、[给定框几何评估](../../experiment_runs/find_v8s/eval_banana_boxes/results.json)、[原型逐图对照](../../experiment_runs/find_v8s/prototype_comparison.png)。

正式入口仍是 `pages/Home`，首页、语音、BLE 和新板方向 A 沿用上一轮实现。主阵 9×6，信号位全平，保留实物协议既有 20 点上限。

## 2. Git 与 IMU 范围

PR #8 已按 Hsinlung 提供的当前状态合入本地。本轮没有 fetch、commit、push，也没有删除已有文件。上一轮的 `Engine::locate_find` 参数扩展保留；本轮没有修改 engine.cpp 或 IMU。修改集中在 find/config、电脑评估和测试。项目备忘未改。

## 3. 彩色与深度如何对应

### 3.1 来源与坐标变换

使用现有标定 blob `perception/cs30/calibration_0.bin`，通过仓库 `cs30_calibration.cpp` 解码：字段 1、2 是深度内参与畸变，15 是彩色内参和畸变，16、17 是深度到彩色的旋转与毫米平移。依据还包括 [REPORT_COLOR.md](../../perception/cs30/REPORT_COLOR.md) 中的 SDK 已知点投影对照，而不是另拟外参。

深度 VGA 内参 `fx,fy,cx,cy`：

```text
364.875274658, 364.778320312, 324.415710449, 231.050521851
```

SDK 给出的彩色内参属于 1920×1080。把三种 VGA 关系投影到这次 9 对实拍，逐图查看桌子外缘、椅背和杯沿：

1. 分别按 `640/1920`、`480/1080` 缩放；
2. 水平裁成 4:3 后等比缩放；
3. 假设 VGA 多出上下视野，等比缩放后加纵向偏移。

第一种在这些可见边缘上吻合，后两种出现成片偏移。采用的 VGA 彩色内参为：

```text
fx=310.342753092, fy=413.647298177
cx=325.654663086, cy=246.587890625
```

保留标定 blob 的彩色畸变。转换为：

```text
P_depth = undistort_depth(u,v) * depth_z_in_metres
P_rgb   = R * P_depth + T_mm / 1000
rgb_uv  = distorted_project(K_rgb_vga, P_rgb)
```

这也解释了不能在彩色框同一个数组坐标直接读深度。实际平移 X 约 −43.895 mm，且两路焦距不同，偏移会随距离变化。

复现脚本：[measure_registration.py](../../perception/cs30/measure_registration.py)。三方案叠边图保存在：

- [shot_000 三方案对照](../../perception/cs30/capture_runs/20261111_163811/registration/shot_000.jpg)
- [shot_007 三方案对照](../../perception/cs30/capture_runs/20261111_163811/registration/shot_007.jpg)
- [全部逐图测量 JSON](../../perception/cs30/capture_runs/20261111_163811/registration/edge_residuals.json)

### 3.2 实拍边缘误差

量化方法：选固定彩色 ROI `x=165..270, y=300..470` 内的桌边；提取深度前景侧的深度跳变/无效边界，投到彩色后，计算到彩色 Canny 边缘的最近像素距离。三个候选关系评分使用相同的深度像素。该数是实拍边缘残差，包含深度边缘飞点、遮挡和像素取整，不是尺量物体距离的绝对误差。

| shot | 点数 | 采用方案中位 / P95（px） | 裁切方案中位（px） | 上下扩展方案中位（px） |
| --- | ---: | ---: | ---: | ---: |
| 000 | 181 | 2.00 / 3.16 | 9.43 | 6.71 |
| 001 | 169 | 1.00 / 4.00 | 8.25 | 6.32 |
| 002 | 183 | 1.41 / 4.00 | 8.49 | 6.00 |
| 003 | 367 | 2.83 / 14.14 | 14.04 | 7.07 |
| 004 | 263 | 2.00 / 9.83 | 13.45 | 7.00 |
| 005 | 247 | 1.00 / 4.37 | 14.87 | 6.71 |
| 006 | 209 | 1.00 / 3.16 | 13.60 | 6.32 |
| 007 | 310 | 2.00 / 11.02 | 6.56 | 8.94 |
| 008 | 318 | 2.24 / 12.41 | 6.36 | 9.95 |

另外用实拍桌面做了深度含义对照，防止直接沿用旧注释里“光轴 Z 尚未确认”的前提：同一桌面 ROI、同一 20 mm RANSAC 内点阈值，比较光轴 Z＋去畸变、径向距离＋去畸变、光轴 Z＋不去畸变。9 张图的平面 RMS 分别为 **3.17–4.30 mm、7.46–11.40 mm、5.37–8.65 mm**。因此本次沿用的 `optical_z` 与去畸变设置有这批实拍支持。具体 ROI、内点数、RMS/P95 一并写入测量 JSON。

## 4. 识别、定位、点阵与语音

### 4.1 v8s 与识别后处理

正式模型为 `models/yolov8s_640x480_ms2.1.0.ms`，CPU 4 线程、`enforce_fp32`。输入仍为原始 640×480 JPEG 解码出的 RGB float32、NHWC `[1,480,640,3]`、除以 255；输出 `[1,84,6300]`。只读取用户指定类别的分数通道，门槛 0.15，同类 NMS IoU 沿用 0.45。

最近 3 帧中有 2 帧通过才确认，允许中间漏一帧。多个初始候选先用同帧深度算距离，选择最近、能持续关联的目标。确认后以与前框的最大位置重合关联，忽略其他同类候选；无关联时不把更高分或更近的另一个物体顶替进来。1 秒内保持上次位置和显示，超时清平并重新确认。回归实际覆盖了“另一同类后来变得更近”与“只剩另一同类”的情况。

保留同帧约束：`latestFindPair` 保存识别所用 RGBD 对和帧号，`locateFind` 拒绝别的帧号。超过 500 ms 的曝光不进入识别，推理完成时曝光总年龄超过 FIND 保持时间则丢弃；结束/换目标通过 generation 拒绝在途旧结果。

### 4.2 支撑面、深度俯视形状与退回

深度点按标定外参和 `stretch` 关系投到彩色坐标。支撑面取框外 40 px 环带，排除框及 3 px 保护边；全分辨率取点，用 200 次 RANSAC、10 mm 内点阈值和最小二乘拟合，至少 40 内点、55% 占比。该取样与阈值按保留的 Python 原型对齐。7 张给定框实拍支撑面 RMS 为 2.22–2.62 mm。

主路径先取投影落在框内且高出支撑面 0.8–40 cm 的三维深度点，在投影到支撑面之前做密度连通聚类，仅保留点数最多的一簇。半径 r = clamp(3 × 三维最近邻距离的中位数, 5 mm, 20 mm)；半径内含自身至少 8 点才是核心点，只有核心点扩展连接。边缘点归到 2r 内最近的核心簇，不继续扩展，避免一串稀疏飞点连接杯身和背景，同时保留物体边缘。选中簇再沿法线垂直投到支撑面，去掉 1 cm 内点数少于 8 的点。距离、near 和形状共用这一簇的最终投影点，不再混用框内其他距离层。邻域计数与原型一致，包含查询点自身。保留点少于 50 才退回原来的颜色差最大连通轮廓；cup、bottle 的退回使用可见底部接触边。没有可用支撑面时仍返回失败，不编距离。

保留同帧地面拟合建立导航坐标；未看到地面时，以实测支撑面法线提供相机倾斜方向。近距仍要求水平距离 ≤0.8 m、横向绝对值 ≤0.4 m、目标在前方；未达到时只语音引导、点阵全平。

长宽比采用俯视点云 PCA 主轴上的最大跨度之比。≥2 画中线：沿主轴每 1 cm 分段，取横向中位数并连线，只点亮线经过的格；小于 2 画实心：对该簇俯视点求凸包，填充凸包内的格子中心，包含内部没有直接深度观测的格子，封闭原来的 U 形。旧的 3/6 点占据判据不再用于实心填充。中线拟合前与原型一样再做一次局部密度筛选，并固定主轴符号，避免反向分箱产生不同端点。偶数点中位数采用两中值平均，与 NumPy 一致。

形状能放进 22.5×15 cm 时自动用 2.5 cm，否则用 5 cm；窗口中心始终钉在形状中心。自动格距已默认打开。不再以物体高度沿彩色射线投出桌面上的长影作为主形状。

### 4.3 时间稳定

稳定器在 `core/src/find.cpp`，正式 App 和电脑用的是同一实现。确认后收集 3 帧投影点，各自减去中心再合并，计算并锁住一次形状；前两帧 `shape_ready=false`，不发送未完成的形状，也不会因全平 ACK 说“已在手柄上显示”。

锁定后只更新当前点云主轴，按 180° 轴向角平均最近 3 帧；与当前显示相差至少 15° 才重新栅格化。格距在 3 帧合并形状首次锁定时一并保存；后续旋转重画显式传入这个格距，不再根据旋转后的包围尺寸重新选择。只有重建形状时才重新选格距。长宽比小于 1.5 的锁定形状不旋转。中心相邻更新跳动超过 5 cm，或位置超过 1 秒未更新，就重新收集 3 帧。结束、换类别、重新确认也重置形状。

### 4.4 基准与类别覆盖：现场如何切

唯一参数源是 [lingtouch_defaults.conf](../../core/config/lingtouch_defaults.conf)。`FIND_` 是通用基准，`FIND_BOTTLE_` 和 `FIND_CUP_` 是两组完整覆盖；现在与基准逐项相等。核心按 category 选择，App 从 `core.configText()` 读取相同的解析后配置，电脑评估默认分数也读该文件。

| 后缀（以上三种前缀通用） | 基准值 |
| --- | --- |
| SCORE / CONFIRM_HITS / CONFIRM_WINDOW / HOLD_MS | 0.15 / 2 / 3 / 1000 |
| HEIGHT_MIN_M / HEIGHT_MAX_M | 0.008 / 0.4 |
| NEIGHBOR_RADIUS_M / MIN_NEIGHBORS / MIN_POINTS | 0.01 / 8 / 50 |
| LINE_RATIO / ROTATE_RATIO | 2 / 1.5 |
| FINE_MIN_POINTS / COARSE_MIN_POINTS | 3 / 6（旧占据式兼容参数；当前凸包填充不读取） |
| CLUSTER_MIN_RADIUS_M / CLUSTER_MAX_RADIUS_M | 0.005 / 0.02 |
| CLUSTER_SPACING_SCALE / CLUSTER_MIN_NEIGHBORS / CLUSTER_BORDER_SCALE | 3 / 8 / 2 |
| ANGLE_DEG / CENTER_JUMP_M | 15 / 0.05 |
| SHAPE_FRAMES / ANGLE_FRAMES | 3 / 3 |
| FINE_CELL_M / COARSE_CELL_M / LINE_BIN_M | 0.025 / 0.05 / 0.01 |

默认 `FIND_USE_CLASS_OVERRIDES = true`。切回基准只改同一文件这一行：

`FIND_USE_CLASS_OVERRIDES = false`

这是构建配置，修改后按第 6 节命令重建并安装 HAP，不是首页按钮；不用另改 ArkTS 或 C++。`test_config` 用不同 bottle/cup 分数验证了两类分别覆盖、banana 仍取基准，以及改为 false 后两类都回到基准。本轮新杯子用于修复通用基准，没有填类别覆盖值；后续类别拟合仍只改对应组。

### 4.5 语音与 BLE

默认目标为瓶子。离线语音仍支持找瓶子、杯子、香蕉等已有类别，以及结束/取消；未知命令不更改目标。每 3 秒播报方位、水平距离。只有收到与当前非全平目标帧一致的 FFE3 刷新确认，才说“已在手柄上显示”。手柄按钮重播当前句；结束、超时、相机中断清平。麦克风、TTS、BLE 协议和首页流程沿用上一轮。

## 5. 模型与电脑实拍结果

### 5.1 导出、转换与逐框对照

权重是指定的 `experiment_runs/find_v8s/yolov8s.pt`，SHA-256 已核对为 `1f47a78bf100391c2a140b7ac73a1caae18c32779be7d310658112f7ac9aa78a`。没有下载权重、换模型家族或改分割模型。

沿用 [export_onnx.py](../../perception/models/yolov8n_coco/export_onnx.py) 的 Opset 12、显式 C2f Split、DFL Softmax→Mul→ReduceSum、删除默认 MaxPool dilation 流程。三次转换均返回 `CONVERT RESULT SUCCESS:0`，本轮没有新的转换器失败。第一次导出遇到的原始依赖错误为 `ModuleNotFoundError: No module named 'google.protobuf'`；使用本机 `D:/anaconda/Lib/site-packages` 已有 protobuf 解决。`local_network.py` 从原 wheel 复用网络模块，避免导入训练/云服务客户端；没有修改原权重。

| 资源文件 | 字节 | SHA-256 |
| --- | ---: | --- |
| yolov8s_640x480_ms2.1.0.ms | 44,808,504 | `df17c0bdedfcac156f241f7e61e02577f66700fb64ea78be8de4f8e096e08d00` |
| yolov8s_640x480_ms2.11.0.ms | 44,808,528 | `6afc04dfe62e113eb6d08b63c4557da15c1835cdfd00c4c691837094207ea0e6` |
| yolov8s_640x480_ms2.7.0.ms | 44,808,528 | `10befcaa1a5d51083d7be32414178c5aae23afc2a37edfc84f8866114b95b92d` |

[verify.py](../../perception/models/yolov8n_coco/verify.py) 直接调用对应版本的 Lite C 运行时，以原始未修改 PyTorch 网络作对照。每版覆盖 coffee 和 7 张实拍，0.15 阈值下共 46 个框，逐框断言类别、IoU 和分数；还单独比对 bottle/cup/banana 三类的最高分，包含低于阈值的 shot_005 香蕉。

三个版本结果相同：最小框 IoU **0.9999965323**，最大逐框分数差 **0.0000038147**；全原始输出最大绝对差 **0.0184326**（包括框坐标通道，不是类别分数误差）。日志是 [2.1.0](../../experiment_runs/find_v8s/2.1.0.verify.jsonl)、[2.7.0](../../experiment_runs/find_v8s/2.7.0.verify.jsonl)、[2.11.0](../../experiment_runs/find_v8s/2.11.0.verify.jsonl)。

### 5.2 同运行时速度

[benchmark.json](../../experiment_runs/find_v8s/benchmark.json)：同一台电脑、Lite **2.1.0 Windows x64**、同一张 shot_000、640×480、CPU **4 线程**。v8n/v8s 交替 3 组，各组预热 5 次、测 30 次，分别合并 90 次取中位；只计 `MSModelPredict`，不计建模、JPEG、复制、后处理。

| 模型 | 单次推理中位数 |
| --- | ---: |
| v8n | 26.14175 ms |
| v8s | 52.95020 ms |

**比值 2.0255。** 平板既有 v8n 实测 70–80 ms 乘这个比值，得到 v8s **约 142–162 ms**。这是跨设备比例推算，不是新平板实测，也不是整条寻物链路的帧耗时。

### 5.3 香蕉重跑：与修复前逐张对照

同一组 20261111_224657、同一份 [banana_boxes.json](../../experiment_runs/find_v8s/banana_boxes.json)，修复前 JSON 保存在 [banana_boxes_before.json](../../experiment_runs/find_v8s/geometry_layers/banana_boxes_before.json)。没有为香蕉设类别特例。给定框 7/7 成功、全部 2.5 cm、无退回。实际 v8s 检测仍是 6/7，005 最高分 0.010838，按 0.15 门槛保持未检出。

| shot | 修复前形状/点数 | 本轮形状/点数 | 去噪点数 前/后 | 本轮长宽比 | 改变的格数 |
| --- | --- | --- | ---: | ---: | ---: |
| 000 | 中线 8 | 中线 8 | 428 / 415 | 2.015 | 0 |
| 001 | 中线 8 | 中线 9 | 346 / 340 | 2.114 | 1 |
| 002 | 中线 7 | 中线 7 | 172 / 172 | 2.693 | 0 |
| 003 | 中线 7 | 中线 7 | 123 / 123 | 2.702 | 0 |
| 004 | 中线 9 | 中线 9 | 528 / 513 | 2.188 | 0 |
| 005 | 实心 16 | 中线 8 | 535 / 504 | 2.200 | 8 |
| 006 | 中线 10 | 中线 10 | 330 / 330 | 2.239 | 0 |

原有六张中线仍为 7–10 点：000/002/003/004/006 逐格不变；001 筛去 6 个边缘点后，PCA 主轴从 −55.69° 变为 −55.10°、窗口中心前移约 8.8 mm；原有 8 格全部保留，仅新增第 6 行第 7 列这一格（行列从 1 开始）。005 在三维密度筛选后长宽比从 1.94968 变成 2.20008，因此由实心 16 格改为中线 8 格；这 8 格均在原来的 16 格内。该变化来自通用点云筛选，没有改长宽比门槛或加香蕉专用数值。

[当前原型对照图](../../experiment_runs/find_v8s/prototype_comparison.png) 保留旧原型在左栏、当前核心在右栏；不再声称新聚类后与旧原型每张都完全相同。对照脚本用 C++ 导出的选中三维点独立重投影，再复算中线/凸包栅格，7 张的 core_raster_xor 都为 0；细节在 [prototype_comparison.json](../../experiment_runs/find_v8s/prototype_comparison.json)。

### 5.4 新杯子组：混层、尺寸、凸包与格距

输入为 20261112_001823/preview 的 26 对。13–25 的 cup 最高分为 0.634–0.877，13 张全部进入深度主路径；全组 24/26 检出，004、006 未过门槛。修复前后都用原版 v8s 实际检测框，权重、分数门槛和检测框未调。下表宽 × 长是俯视点云在手柄右/前方向上的跨度，**不是尺量杯径真值**。凸起/编码列表示几何图案经过 20 点上限前后的点数；near=False 时正式 App 仍发送全平，不会把表中的远距候选形状发到手柄。

| shot | cup 分数 | 水平 range m | near | 俯视宽 × 长 cm | 自动格距 cm | 凸起 / 编码点数 |
| --- | ---: | ---: | --- | --- | ---: | ---: |
| 000 | 0.570 | 1.347 | false | 8.99 × 7.79 | 2.5 | 7 / 7 |
| 001 | 0.798 | 1.364 | false | 8.88 × 7.29 | 2.5 | 6 / 6 |
| 002 | 0.705 | 1.450 | false | 8.22 × 5.65 | 2.5 | 5 / 5 |
| 003 | 0.179 | 1.603 | false | 9.28 × 7.03 | 2.5 | 5 / 5 |
| 004 | 0.005923 | — | — | 未检出 | — | 0 / 0 |
| 005 | 0.347 | 1.856 | false | 10.83 × 7.47 | 2.5 | 7 / 7 |
| 006 | 0.000407 | — | — | 未检出 | — | 0 / 0 |
| 007 | 0.736 | 1.354 | false | 7.74 × 6.65 | 2.5 | 6 / 6 |
| 008 | 0.732 | 1.301 | false | 8.35 × 6.32 | 2.5 | 6 / 6 |
| 009 | 0.621 | 1.186 | false | 8.10 × 5.42 | 2.5 | 6 / 6 |
| 010 | 0.731 | 1.132 | false | 8.02 × 7.35 | 2.5 | 5 / 5 |
| 011 | 0.733 | 1.048 | false | 7.76 × 6.17 | 2.5 | 5 / 5 |
| 012 | 0.702 | 1.208 | false | 8.25 × 6.43 | 2.5 | 6 / 6 |
| 013 | 0.817 | 0.842 | false | 8.85 × 10.14 | 2.5 | 11 / 11 |
| 014 | 0.753 | 0.834 | false | 10.49 × 12.45 | 2.5 | 13 / 13 |
| 015 | 0.790 | 0.729 | true | 9.67 × 8.60 | 2.5 | 9 / 9 |
| 016 | 0.779 | 0.618 | true | 8.72 × 6.86 | 2.5 | 6 / 6 |
| 017 | 0.854 | 0.548 | true | 9.55 × 5.81 | 2.5 | 5 / 5 |
| 018 | 0.847 | 0.507 | true | 9.05 × 6.38 | 2.5 | 5 / 5 |
| 019 | 0.876 | 0.477 | true | 9.28 × 6.20 | 2.5 | 5 / 5 |
| 020 | 0.877 | 0.467 | true | 8.75 × 9.39 | 2.5 | 10 / 10 |
| 021 | 0.861 | 0.412 | true | 8.29 × 10.42 | 2.5 | 10 / 10 |
| 022 | 0.679 | 0.749 | true | 8.03 × 10.08 | 2.5 | 8 / 8 |
| 023 | 0.689 | 0.789 | false | 8.05 × 7.17 | 2.5 | 5 / 5 |
| 024 | 0.634 | 0.833 | false | 8.42 × 7.63 | 2.5 | 5 / 5 |
| 025 | 0.684 | 0.817 | false | 7.54 × 8.80 | 2.5 | 6 / 6 |

**010/011：**本机复现的旧输出分别是 range 0.805 / 0.672 m、长 0.806 / 0.859 m；010 旧 near 实际为 False，011 为 True。本轮为 **1.132 / 1.048 m，均 near=False**，俯视尺寸为 **8.02×7.35 / 7.76×6.17 cm**。选中三维簇为 700 / 769 点，次大簇为 14 / 55 点；后者中的近处层不再参与定位。010/011 目标簇光轴 z 中位约 1.10 / 1.00 m，水平 range 还包含相机倾斜和支撑面垂直投影，不能强行把它写成恰好 1.00 m。

**连接尺度依据：**[layer_measurements.json](../../experiment_runs/find_v8s/geometry_layers/layer_measurements.json) 对原始高度带点比较了 8/12/15/20/25 mm 连接半径，并记录三维最近邻分位数。010/011 的最近邻中位为 3.17 / 2.94 mm，因此最后采用 9.50 / 8.81 mm；近处 017 为 1.78 mm，对应 5.33 mm。杯子全组实际 r 为 5.00–14.92 mm。固定 12 mm 仍会把稀疏边缘链连接回背景，固定 8 mm 又会分裂远处稀疏样本，故用与采样密度相关的半径、核心连通及不扩展的边缘归属。比较脚本和中间测量保存在 geometry_layers/。

**选簇依据：**选择点数最多的密集簇。010/011 的主簇显著大于次簇，且投回彩色覆盖杯身；两组全部使用同一准则。没有把最前面的深度层当目标，也没有为 cup 设置特例。

**实心与尺寸：**017/019 不再按“每格有没有直接深度点”留下 U 形缺口，凸包内部被填充，自动形状均为 5 点；013–025 测得宽 7.54–10.49 cm、前向跨度 5.81–12.45 cm。014 仍是本组偏大的 10.49×12.45 cm，报告保留该数，不把所有视角包装成恰好 8 cm。凸包填的是可见簇的内部，没有外推出不可见的完整后侧圆周；因此 017/019 的前向跨度约 5.8/6.2 cm，也不能当作杯子真实直径。

**格距和 20 点：**013–025 的单帧自动格距全部为 **2.5 cm**，最大 **13 点**；整个杯子组最大也为 13 点，clipped_dots 全为 0。CSV、JSON 和控制台现在每张明确列出实际自动格距、尺寸、距离、near、凸起数/编码数/裁剪数。时间稳定器另有“原始帧因旋转会选 5 cm，但锁定结果仍保持 2.5 cm；超时重建后才允许改成 5 cm”的回归。

结果入口：[修复前](../../experiment_runs/find_v8s/eval_cup_001823_before/results.json)、[修复后](../../experiment_runs/find_v8s/eval_cup_001823/results.json)、[CSV](../../experiment_runs/find_v8s/eval_cup_001823/scores.csv)、[汇总](../../experiment_runs/find_v8s/geometry_layers/geometry_validation.json)。杯子目录包含 78 张 PNG（26×自动/2.5/5 cm），每张未检出也有全平图。文件名 _0cm.png 表示自动选格，图上和 CSV 内写实际格距。

复现（仓库根）：

```powershell
& D:/anaconda/envs/LING/python.exe -B perception/cs30/evaluate_find.py perception/cs30/capture_runs/20261112_001823/preview --target cup --weights experiment_runs/find_v8s/yolov8s.pt --out experiment_runs/find_v8s/eval_cup_001823
& D:/anaconda/envs/LING/python.exe -B perception/cs30/evaluate_find.py perception/cs30/capture_runs/20261111_224657/preview --target banana --weights experiment_runs/find_v8s/yolov8s.pt --out experiment_runs/find_v8s/eval_banana
& D:/anaconda/envs/LING/python.exe -B perception/cs30/evaluate_find.py perception/cs30/capture_runs/20261111_224657/preview --target banana --boxes-json experiment_runs/find_v8s/banana_boxes.json --out experiment_runs/find_v8s/eval_banana_boxes
& D:/anaconda/envs/LING/python.exe -B experiment_runs/find_v8s/geometry_layers/summarize.py
```

给定框 JSON 为 `{"shot_000.jpg":[x0,y0,x1,y1],...}`，该模式跳过模型推理。两组照片按独立曝光回放；稳定性用相同核心的可控连续序列验收，没有把不同摆放的照片冒充连续视频。

## 6. 回归与编译

- **ctest 13/13 通过**：[ctest.log](../../experiment_runs/find_v8s/ctest.log)。保留全部既有核心/IMU/取流/配准/几何/引擎测试，新增 test_find_shape。没有跳过失败项或放松原断言。
- **test_find.py 15 项通过**：[find-geometry-tests.json](.hvigor/find-geometry-tests.json)。保留原 7 个几何场景；所有主动挖空目标深度的场景断言 depth_points<50、fallback=true；新增长条中线、圆形实心。本轮新增三维前景/目标/背景分层、稀疏点桥不能合并两层、U 形凸包内部有格子、旋转中格距保持/超时重建重新选格，以及 010/011 实拍回归。C++ 内部仍检查圆形 20 帧朝向噪声不转、三帧建形状、15° 门槛、6 cm 跳动和 1 秒超时。
- **生产 ArkTS 会话回归通过**：[test-find.cjs](tools/test-find.cjs)、[运行日志](../../experiment_runs/find_v8s/session-tests.log)。54 个触点映射、20 点上限、信号全平、二取三（中间漏一帧）、ACK 后才报显示、短漏保持、超时清平、远距清平、在途取消、语音类别、旧曝光，以及最近候选/同类锁定/超时重获。
- **完整 HAP 成功**：最终日志为 27 s 563 ms，签名也通过。已检查包内 12 个模型、ARM64 libentry.so、默认 v8s 路径和配置，与第 1 节摘要一致。

电脑原有 GCC 6.3 缺少 C++17 头和 std::thread 支持。[build_core_host.py](../../perception/cs30/build_core_host.py) 只在 build 下生成头文件和真实 Win32 线程/互斥/条件变量适配，不编入 HAP。旧 32 位 GCC 在默认 x87 设置下的引擎摘要回归失败，指定 SSE2 后通过；没有改引擎/IMU 算法或测试断言。Harmony 仍使用 DevEco 原生 C++17 SDK。

HAP 首次资源编译遇到构建缓存中的旧 .ms 文件被标为 ReadOnly；只解除 entry/build 下生成文件的只读属性后正常完成，没有删除源资源或既有模型。构建日志中的 API/弃用提示保留在日志，没有当成编译失败。

复现：

```powershell
& D:/anaconda/envs/LING/python.exe -B perception/cs30/build_core_host.py
& D:/anaconda/envs/LING/python.exe -B perception/cs30/test_find.py
& 'D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools/tool/node/node.exe' apps/harmony/tools/test-find.cjs
powershell -NoProfile -ExecutionPolicy Bypass -File apps/harmony/tools/build-find.ps1
& D:/anaconda/envs/LING/python.exe -B experiment_runs/find_v8s/validate_delivery.py
```

模型重现使用 `experiment_runs/find_v8s/run_models.py`；仅复查已转换文件可加 `--verify-only`。测速用同目录 `benchmark.py`。

## 7. 实测到的与尚未排除的

### 实测到的

- 010/011 原来的超长形状和 011 假近距已消失，具体前后数见第 5.4 节；没有把 010 原 near=False 写成 True。
- 近处杯子 13–25 全部为 2.5 cm、最多 13 点，未发生 20 点裁剪；017/019 的实心内部不再是空 U 形。
- 014 的俯视跨度仍达 10.49×12.45 cm，017/019 的前向跨度约 5.8/6.2 cm；这些是点云凸包的测量，不能据此宣称恢复了完整底面或给出绝对尺量精度。
- 香蕉 005 识别仍漏检（0.010838）；给定框形状成功。001 的中线新增一格，005 因三维筛选后长宽比跨过 2.0 改为中线，其余五张原中线逐格不变。

### 现有证据尚未排除

- 当前没有尺量杯径/距离真值，杯中又有笔和剪刀。已报告每张所选簇的真实投影跨度，未将名义“约 8 cm”当作调参真值。
- 决赛包装瓶还没有这轮对应实拍；bottle/cup 覆盖仍逐项等于通用基准，没有借新杯子数据填类别拟合值。
- v8s 的平板 142–162 ms 仍是上一轮同运行时比例推算；本轮不修改模型，也不把几何回放结果冒充平板速度。

## 8. 本轮修改范围

| 文件/目录 | 作用 |
| --- | --- |
| core/config/lingtouch_defaults.conf、core/include/lingtouch/config.h、core/src/config.cpp | FIND 基准、瓶杯覆盖、统一解析和输出 |
| core/include/lingtouch/find.h、core/src/find.cpp | 深度俯视、中线/实心、可观测退回、三帧锁形与朝向稳定 |
| core/include/lingtouch/engine.h、core/src/engine.cpp | 仅寻物调用传递类别/稳定/重置参数 |
| entry/src/main/cpp/napi_init.cpp、types/libentry/index.d.ts | 对应 NAPI 参数 |
| entry/src/main/ets/find/FindConfig.ets、FindDetector.ets、FindSession.ets | v8s、统一配置、二取三、最近连续候选、单目标锁定 |
| rawfile/models/yolov8s_640x480_ms*.ms | 三个版本的新模型；原 v8n 保留 |
| perception/models/yolov8n_coco/{local_network,export_onnx,verify}.py | 离线网络加载、同一导出流程、逐框强断言 |
| perception/cs30/{evaluate_find,test_find,build_find_host,build_core_host}.py | 实拍/给定框回放、几何及宿主构建 |
| core/tests/find_cli.cpp、test_config.cpp、CMakeLists.txt；tools/test-find.cjs | 稳定器、配置回退、会话回归 |
| experiment_runs/find_v8s/ | 原权重/原型保留，转换日志、测速、逐张图和交付证据 |

本轮通用修复、两组实拍重跑、ctest/test_find 和 HAP 编译签名均已完成。新聚类参数在 FIND_、FIND_BOTTLE_、FIND_CUP_ 三组中逐项相同；仍可按第 4.4 节一行切回基准。
