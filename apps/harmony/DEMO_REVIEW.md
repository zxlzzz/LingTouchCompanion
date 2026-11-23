# 灵触随行 MatePad 决赛 App 复核

2026-11-12。基于当前本机工作区（Git HEAD `1e51830`，含未提交的寻物及 PR #9 出行接入）。检查正式入口 `EntryAbility → Home`，沿 CS30 RGB-D、出行与寻物、Core Speech、BLE 到 PCB1_2 固件确认。目标机为 MatePad Pro DAL-W00，API 26，工程兼容 API 18。

**结论**：正常流程通过本机回归。故障注入复现了两类现场风险：旧触点可能留在手柄上，寻物模型故障可连带阻断出行。建议在准备现场包前先处理前三项。

## 发现

| 优先级 | 问题与证据 |
| --- | --- |
| 高 | **退出时丢失刷新确认，清平帧可能根本未发送。** 先发送凸起帧，关闭页面并丢弃确认。模拟复现 1.5 秒后直接断链，排队的全平帧被清掉。现有固件断链时只更新连接标志，触点可能保留最后图案。应区分“请求清平”和“确认清平”。[退出清平](entry/src/main/ets/device/HandleLink.ets#L149) · [刷新失败](entry/src/main/ets/device/HandleLink.ets#L300) · [固件断链](../../hardware/firmware/pcb1_2_drive/pcb1_2_drive.ino#L187) |
| 高 | **寻物模型加载失败会阻断默认出行。** 模拟 `detector.init()` 拒绝后，USB 开流调用数为 0，出行页显示“寻物启动失败”。出行只需要原生深度检障。模型失败应留在寻物模式，相机和出行仍可启动。[启动顺序](entry/src/main/ets/find/FindSession.ets#L170) |
| 高 | **寻物推理挂起会阻断切回出行及重连。** 模拟 `detector.run()` 一直未完成后切回出行，共用轮询被 `processing` 挡住，界面随后报相机中断。USB 重开后也无法消费新帧。已验证旧结果完成后会被丢弃，仍需处理旧任务一直未完成的分支。[轮询和推理](entry/src/main/ets/find/FindSession.ets#L293) · [重连](entry/src/main/ets/find/FindSession.ets#L555) |
| 中 | **手柄卡在“正在连接”时，点重连也无法重新发起。** 模拟 GATT 一直没有终态回调，12 秒后点重连仍持有原客户端。连接及服务发现缺少应用侧超时，按钮只处理 `disconnected`。[GATT 连接](entry/src/main/ets/device/HandleLink.ets#L179) · [服务发现](entry/src/main/ets/device/HandleLink.ets#L240) · [重连按钮](entry/src/main/ets/find/FindSession.ets#L560) |
| 中 | **标定异常时寻物可一直显示“开始寻找”。** 开流返回成功时，内参失败只写入 USB 对象的诊断状态。模拟定位持续返回“缺少同帧图像或标定”后，首页仍显示相机就绪与开始寻物。另据代码，核心重开流没有重置标定分片收集器，旧分片可能跨启动保留。复核换相机或标定分片不全时的处理。[开流标定结果](entry/src/main/ets/usb/Cs30Usb.ets#L179) · [定位失败分支](entry/src/main/ets/find/FindSession.ets#L355) · [核心重置](../../core/src/engine.cpp#L140) |
| 中 | **重播可以绕过最新形状帧的确认。** 模拟 A 帧已确认、B 帧尚未确认时点“再说一遍”，仍播报“形状已显示在手柄上”。重播检查的是曾播报过形状及当前有形状，未比较最新帧标签。[重播条件](entry/src/main/ets/find/FindSession.ets#L549) |

## 本机验收

- `tools/test-find.cjs` 五组通过。覆盖语音和手动接管、刷新确认、出行 → 寻物 → 回出行及过期结果。上表故障注入沿用同一套 SDK 模拟和正式会话代码。
- Windows 宿主 `ctest` 13/13 通过，`perception/cs30/test_find.py` 的 15 项几何检查通过。上一轮出行 native 对照的 4 帧 PR 夹具和 1 组带历史帧的合成场景逐格一致。
- 正式 DevEco 构建任务 `BuildNativeWithNinja` 和 `CompileArkTS` 通过。强制非增量构建首次在 `CompileResource` 报 `Failed to delete …/yolov8n_320x256_ms2.1.0.ms`。只解除生成目录内模型副本的只读属性后重跑成功，耗时 6.694 秒。[成功日志](.hvigor/review-compile.log) · [首次报错](.hvigor/review-compile-first.log)
- 当前默认路径中的签名 HAP 仍是 12:47 生成的旧包，SHA-256 仍为 `72c879891fdff3f6e05db48161148d69937c492374ba1cfc63bc70ab6aecda10`。本轮止于编译、回归和报告。

## 真机待验

供电扩展坞下冷启动、断线重插、两种模式往返、实际触点清平、现场噪声下收音与播报，以及横屏预览和刷新时延。正式首页目前没有调用保持亮屏，只有调试页 Probe 有该设置。复核提前开流等候与熄屏恢复；旧的 v8n 合跑记录不能替代当前 v8s 寻物和 PR #9 出行的真机验证。[正式入口](entry/src/main/ets/entryability/EntryAbility.ets#L6) · [Probe 亮屏设置](entry/src/main/ets/pages/Probe.ets#L104)
