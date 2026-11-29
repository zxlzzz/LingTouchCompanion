# 任务二 · 鸿蒙手机联调

适用 main 提交 `0fcec23530a64930d4c1edf0669a568faa1b916f`。将增量包中的 apps、core、perception 合并到这个版本的仓库根目录。用 DevEco Studio 打开 apps/harmony，选择 entry 和真机运行。按本机开发证书签名。旧独立应用的 librotation.so 和 Cs30Link.ets 不参与构建。

## 实测步骤

1. 将 BWT901BLECL5.0 刚性固定在相机壳内。按实际安装填 C，使相机方向向量等于 C 乘以 IMU 方向向量。相机使用右、下、前为正 X、Y、Z；C 的三列分别是 IMU 的三个正轴在这个相机系里的方向，输入时按行展开。改变安装朝向后重新应用并设参考。
2. 手机打开 App，允许蓝牙，点“扫描并连接 IMU”。查看姿态数值，轻转整套设备确认数值变化。只测 BLE 时可以单独记录 IMU。
3. CS30 通过团队验证的 USB 主机接法连手机。点“连接相机（深度和彩色）”，确认深度图及接收计数持续更新。
4. 输入 C 后点“确认并应用安装方向”，点“开始记录”。保持镜头朝前、机身水平，收到新 IMU 样本后点“将当前姿态设为参考”。若提示 time_mismatch，保持静止，确认 IMU 数据在更新再设一次。连接或重启相机、重新连接 IMU、应用安装方向、开始新记录都会清除参考；先连设备再设参考。
5. 从相机后方看，依次向右转、向左转、低头、向右歪头，每次回到初始姿态后再做下一项。右转 yaw 为正、左转为负，低头 pitch 为正，顺时针歪头 roll 为正。可用量角器标记约 30°，记录标记角和测量角。回正时记录残差。每个姿态保持约两秒，留下一段稳定数据。
6. 点“结束记录”再点“导出 JSONL”。把实测文件连同手机型号、安装矩阵、动作顺序和实际观察保存在 perception/docs/vision/validation/camera-rotation/ 下。检查 type=imu 的时间、欧拉角、角速度，type=rotation 的 estimate.frame_id、capture_time_ns、imu_before_ns、imu_after_ns、nearest_delta_ns、status 和 angles。断线重连后重新设参考，单独注明断线区间。

## 时间与验收边界

应用用 native 单调时钟，为 BLE 通知到达和 CS30 深度帧组装完成取时。前台页面大约每 200 ms 查询最新深度帧，日志按采集时间去重。时间差为最近 IMU 样本时间减去深度帧时间。双侧样本跨度不超过 100 ms 时插值，单侧样本须在 50 ms 内；最近深度帧超过 500 ms 时显示 no_recent_frame。日志说明手机侧软件时间对齐，不能直接测量传感器曝光和 IMU 采样之间的硬件延迟。原始 IMU 记录不依赖摄像头。测试时保持页面在前台。

core/src/camera_rotation_estimator.cpp 实现 CameraRotationEstimator，声明与安装配置放在 core/include/lingtouch/camera_rotation.h。安装配置独立于通用占用栅格配置。接收/解包沿用 main 的 BLE 适配器，相机沿用 main 的 CS30 USB 驱动与帧时间戳。

主机验证：16/16 CTest，通过 Node 原生接口与模拟 USB 采集测试。模拟原始 BLE 数据及深度帧得到预期的 +45°，断开 IMU 后旧角度失效。当前增量未在 DevEco SDK 编译、签名或用物理设备测试。真机方向、角度误差、时间差分布及长时间稳定性须按以上流程实测。
