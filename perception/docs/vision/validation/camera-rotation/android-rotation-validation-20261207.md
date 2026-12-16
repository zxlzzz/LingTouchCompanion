# 安卓任务二：相机相对姿态与实测记录（2026-12-07）

## 实现与接入摘要

- 复用鸿蒙端已合入的 `CameraRotationEstimator` 与公共联调会话 `apps/common/rotation_session.h`，安卓端只改四个文件：
  - `jni_bridge.cpp`：每个 `NativeState` 持有一个 `RotationSession`（来源标 `android_live`），IMU 样本经 `DebugRecording` 回调送入；按实际相机帧的 `frame_id` 和 `capture_time_ns` 查相对姿态；IMU 启停、相机流重置时清掉历史姿态和参考。
  - `NativeCore.kt`：五个 JNI 接口（配置、设参考、查询、开始/结束记录）。
  - `StreamService.kt`：经 `nativeConfigText` 读全局 `imu.axes_in_camera`，每 200 ms 查一次最新帧姿态；记录放在服务里，不依赖页面刷新，服务退出时自动结束记录。
  - `MainActivity.kt`：显示左右/俯仰/滚转角，提供设参考、开始/结束记录，通过系统文件选择器导出 JSONL。
- 无有效结果时 `angles` 为 `null`，不按零度处理。JSONL 按最新帧轮询写入，不是每个相机帧都有一条。

## 时间对齐参数与当前限制

- 沿用公共核心参数：`max_bracket_ns = 130 ms`、`max_nearest_ns = 50 ms`、`max_frame_age_ns = 500 ms`，IMU 回传速率未改（默认约 10 Hz）。
- 与鸿蒙端相同，仍有 `time_mismatch`（三轮约占 rotation 条数的 19%–25%），根因同鸿蒙记录：10 Hz 回传下 50 ms 容差兜不住约 100 ms 的样本间隔。

## 真机实测证据（华为平板 HarmonyOS 4.2 运行安卓版 + CS30 + BWT901BLECL5.0）

- 平板具体型号未提供。安装方向与鸿蒙测试相同：`imu.axes_in_camera = -x,-z,-y`（IMU +X 朝相机左、+Y 朝相机后、+Z 朝上；仅本轮支架实测值，未写入全仓默认配置）。设参考时做重力调平，所以日志里的矩阵可能与原始轴映射不同。
- 三轮按“右、左、下、上”转动的原始 JSONL 统计（IMU 全部 accepted）：

| 日志文件 | 时长/s | IMU 条数 | rotation 条数 | ok | time_mismatch | no_reference | no_imu | 实测范围 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `rotation-1796643554972.jsonl` | 23.85 | 238 | 113 | 79 | 26 | 7 | 1 | yaw -30.73°～25.62°，pitch -35.48°～45.77° |
| `rotation-1796643988821.jsonl` | 30.48 | 304 | 145 | 110 | 28 | 6 | 1 | yaw -30.42°～35.97°，pitch -36.09°～45.39° |
| `rotation-1796644095525.jsonl` | 19.53 | 195 | 92 | 63 | 23 | 6 | 0 | yaw -36.03°～39.94°，pitch -54.87°～32.85° |

- 三轮参考均设置成功，首次有效角度接近零；右转 `yaw_right_deg` 为正、左转为负，低头 `pitch_down_deg` 为正、抬头为负，变化顺序与操作一致；无 `no_recent_frame` 或 `frame_diagnostic`。范围为手持操作输出，不是精度标定值。
- 后两轮是在转动途中结束记录的，末尾非零角度不能当作回零误差或漂移。
- 未验收项目：绝对角度精度、精确回零、长时间稳定性、完整断连重连及后台场景。

## 复测说明

- 本地按真实安装填写 `imu.axes_in_camera` 后编译安装（默认留空）。
- 关闭“调试录制相机与 IMU”，连接相机与 IMU 并确认深度帧持续增长 → 开始记录 → 镜头水平静止后设参考 → 依次右/左/下/上转动 → 结束记录并导出 JSONL。开始记录会清掉旧参考，需要重新设置。
