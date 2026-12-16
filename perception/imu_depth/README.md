# CS30 与 IMU 实验性检障

本模块从实测镜头高度、相机姿态和原生深度生成俯视出行图。它不使用 YOLO、彩色配准或地面拟合。默认出行图仍走原有管线，启用实验模式只影响本次实时采集。未验证实际检障准确率、坑洞识别、持续帧率或佩戴出行安全性。请在受控环境中联调。

## Android 与鸿蒙

1. 连接相机和 IMU，在相机相对姿态区输入安装方向和镜头离地高度（0.1–3 米）。按 IMU 外壳的 x、y、z 箭头依次填写带符号的相机轴。相机 x 向右，y 向下，z 向前。示例 `+z,-x,-y` 仅表示前、左、上的安装方式，不可跨支架照搬。
2. 选择「启用 IMU 检障」，保持镜头水平朝前、静止，收到连续五个静止样本后设置参考。改变支架、相机重连或开始姿态日志后应重新设置参考。用「恢复地面拟合」退出。
3. 观察出行图状态和同帧高度图。缺少参考或姿态匹配失败时，栅格状态为 `pose_unavailable`，所有格为未知，核心拒绝发送该出行图。普通调试录制期间只存传感器数据，算法暂停。录制文件不保存本次临时安装设置，原有 PC 顺序回放和单帧文件入口仍使用原管线。

移动端通过 `RotationSession` 按采集帧号、单调时钟取同帧姿态。使用公共估计器的时间规则，采集回调不等待未来样本。将水平参考相机系的右、下、前转换为右、前、上，去掉水平转向，再投影到以当前镜头朝向为前方的空间。JSON 中 `imu_depth=true` 标识此模式，`ground` 的高度是输入值，法线和倾角来自姿态，没有拟合残差或内点统计。

## 点阵含义

- 默认离地高度带为 0.15–2.4 米，10 cm 体素至少有 4 个有效回波才计为障碍。滤除无效深度、飞点和可疑反光团后，将沿高度有障碍的体素合并到俯视小格。
- 每个 40 cm 格包含 16 个小格，至少 K 个有障碍则点亮。移动端 K=3。PC 可在 1–16 间调节。点阵上远下近，左右各 1.8 米，前方 1.0–3.4 米。
- `matrix` 用 0/1 表示是否达到阈值。`states` 单独保留 0（射线覆盖且无回波占用）、1（障碍）、2（未知）。遮挡、缺测和低于门槛的零星回波都可能产生未知。空心点不能用来判断可通行。
- `Processor::create_aligned` 接受已标定的相机姿态。独立工具另可用 `Processor::create` 接收带明确安装参数的原始 IMU 样本或 BLE 数据。后者在自身的姿态缓存中插值，默认允许 100 ms 时间差。

## 离线复核

在仓库根目录构建核心，以下示例使用单配置 CMake 生成器。

```sh
cmake -S core -B build/core -DCMAKE_BUILD_TYPE=Release
cmake --build build/core --parallel
ctest --test-dir build/core --output-on-failure
python perception/imu_depth/tools/simulate.py --binary build/core/imu_depth/imu_depth_cli
```

Windows 在可执行文件名后加 `.exe`。模拟脚本依赖 NumPy 和 Pillow，生成的七个场景可用浏览器打开 `.build/imu-depth/simulation/index.html` 查看。运行 [PC 演示](../tools/cs30_imu_demo/) 的单元测试还会通过 C++ 动态库重算 [已入库的真实场景](../tests/imu_depth/fixtures/2026-12-05-pc-rig/scene/)，逐格比较小格、计数、点阵和三态。这是回归基准，未做人工真值标注。

## Windows 实时演示

使用 64 位 Python 3.10 或更新版、CMake 和 MSVC C++17 工具链。在仓库根目录运行以下 PowerShell 命令，建议使用已激活的虚拟环境。

```powershell
Set-Location perception/tools/cs30_imu_demo
python -m pip install -r requirements.txt
python build_native.py
python -m unittest discover -v
```

实机采集使用厂商 Windows SDK 和串口 IMU。将环境变量 `SYNEXENS_SDK_DLL` 指向本机可信的 `SynexensSDK.dll` 绝对路径，配套 DLL 放在同目录。替换下方串口号和实测高度。

```powershell
python session.py preflight --port COM8
python session.py horizontal --port COM8
```

保持镜头水平静止完成首次采样。再让整个支架向下俯视 8–60°，保持静止，将下方占位路径换成上一条命令打印的水平参考文件。

```powershell
python session.py down --port COM8 --reference "runs/<水平采样目录>/horizontal-reference.json"
python live.py --imu-port COM8 --height 0.5
```

打开 [本机演示页](http://127.0.0.1:8787/)，可对照 RGB、原始与校正深度、小格和点阵，调节 K、暂停或保存当前帧。PC 使用两次静止采样求安装矩阵，移动端使用实测安装方向加重力调平。SDK 内参与实际帧尺寸不一致时按实际尺寸处理并标记推断，深度含义暂按光轴 Z。RGB 只作参考。采集结果写入本机 `runs/`，不随代码提交。
