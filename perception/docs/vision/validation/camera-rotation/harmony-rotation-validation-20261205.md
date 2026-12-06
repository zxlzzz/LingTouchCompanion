# 鸿蒙任务二：相机相对姿态与实测记录（2026-12-05）

## 实现与接入摘要

- 接入 `core/include/lingtouch/camera_rotation.h` 的 `CameraRotationEstimator`（实现于 `core/src/camera_rotation_estimator.cpp`）与公共联调会话 `apps/common/rotation_session.h`。
- IMU 接收时间与 CS30 主机组帧完成时间均使用主机单调时钟（`native_steady_clock_ns`）；支持读取 `imu.axes_in_camera`，在鸿蒙端提供参考设置（含静止检查与重力调平）、左右/俯仰/滚转角显示及 JSONL 导出。
- 鸿蒙端通过进程内共享带锁帧元数据（`apps/harmony/entry/src/main/cpp/harmony_rotation.h`）打通 `CameraWorker` 采集侧与 UI 查询侧的帧状态传递，避免跨 NAPI 环境读取导致的 `no_recent_frame`。
- `DebugRecording` 保留任务二样本回调，通用录制停止并恢复 IMU 解析后继续转发样本。

## 时间对齐参数与当前限制

- 插值两端间隔上限 `max_bracket_ns = 130 ms`，单边最近样本容差 `max_nearest_ns = 50 ms`，手机端允许最旧帧年龄 `max_frame_age_ns = 500 ms`。
- 当前 10 Hz 默认回传速率下（实测 IMU 样本间隔中位数约 97–103 ms，p90 约 123–126 ms），轮询最新帧时若距离上一包 IMU 已超过 50 ms 且下一包尚未到达，仍会出现 `time_mismatch`（此时输出角度为 `null`，不按零度处理）。
- 本次提交仅包含鸿蒙入口与公共核心，Android 入口待后续提交。

## 真机实测证据（华为 nova14 + CS30 + BWT901BLECL5.0）

- 实测支架安装方向：`imu.axes_in_camera = -x,-z,-y`（IMU +X 朝相机左、+Y 朝相机后、+Z 朝上；该值为本轮测试支架实测值，未写入全仓默认配置）。
- 两次按“右、左、下、上”顺序转动测试的原始 JSONL 统计：

| 日志文件 | IMU 条数 | rotation 条数 | no_reference | ok | time_mismatch | 实测范围与备注 |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `rotation-1796436521108.jsonl` | 300 | 148 | 21 | 107 | 20 | 共享帧修复后首次实测 |
| `rotation-1796436667723.jsonl` | 401 | 199 | 60 | 98 | 41 | 约 40.26 s；右/左/下/上；yaw -36.59°～44.78°，pitch -44.97°～31.46° |
| `rotation-1796436750051.jsonl` | 304 | 151 | 23 | 109 | 19 | 约 30.54 s；右/左/下/上；yaw -33.54°～41.58°，pitch -36.79°～29.35°，roll -2.15°～1.77° |

- 后两份有效日志中，右转 `yaw_right_deg` 为正、左转为负，低头 `pitch_down_deg` 为正、抬头为负，变化顺序与操作一致，无 `frame_diagnostic` 或 `no_recent_frame`。
- 未验收项目：绝对角度尺标定精度、精确回零误差、长时间稳定性、全插拔重连组合及 Android 真机验收。

## 复测说明

- 主机端 CTest 共 25 个目标通过（含 `test_camera_rotation`、`test_rotation_session`）。
- 真机测试时需关闭“调试录制相机与 IMU”，使用页面任务二按钮：连接相机与 IMU 并确认深度帧持续增长 → 开始记录 → 镜头水平静止后设参考 → 依次右/左/下/上转动 → 结束记录并导出 JSONL。
