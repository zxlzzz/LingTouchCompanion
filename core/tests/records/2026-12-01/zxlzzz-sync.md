# 更正目标仓库并保留现有更新

用户明确将推送目标更正为zxlzzz/LingTouchCompanion，详细commit、源代码及测试记录要求不变。该仓库main在共同基线f62ceee之后已有f5c8a1e、c58662d两次更新，不能用旧基线实现覆盖它们。

本次采用普通合并，保留上述历史及原离线实现34fe161，合并前本地分支codex/before-zxlzzz-sync用于追溯。用户进一步明确要求向原仓库发合并请求：GitHub确认Z-HUI-Z/LingTouchCompanion是zxlzzz/LingTouchCompanion的fork，现以origin指fork、upstream指原仓库，在codex/offline-agent-session-voice分支发PR，不直接推上游main，不强推或回退已有历史。

## 必要的兼容调整

- 保留状态2默认flat、坑算障碍及两端测试页提示；未修改上游感知算法。
- 保留正式StairUpdate、HazardAlert/HazardKind、StairView/HazardWatch接口，Session接on_stair_update；枚举增加别名兼容原App/Agent名称，数值不变。
- 按上游已确定规则：高度信号位全平，未走近的寻物和未正对的楼梯任务全平；换模式默认播报；SW1在任务中退出到出行图，取消对准也回出行图。
- 普通图同段楼梯不重复播报，最近出行图/楼梯共同用于前方描述；求助触发回调，Interaction向App暴露helpRequestId，不自动联系第三方。
- 正式楼梯输入使用face_deg/run_deg；默认只把face_deg明确为0视为正对，非零容差留调用者标定。正对后的方向线从主阵近端中心延伸，不生成楼梯检测结果。
- 迎面预警使用正式枚举，忽略无效类型、过期激活及倒序结果，解除后恢复当前最新画面。

## 验证

| 项目 | 结果 | 记录 |
|---|---|---|
| 核心CTest | 21/21，无跳过 | zxlzzz-ctest.txt |
| Session显示/接口/回调/有效期 | 17组通过，正式encode/decode核对 | zxlzzz-session.txt |
| 原有合成指令回放 | 11/11 | zxlzzz-speech-roundtrip.txt |
| 标准原生插件与ASR/TTS | 通过 | apps/harmony/test-records/2026-12-01/zxlzzz-interaction-host.txt |
| 唤醒门控实际ASR合成回放 | 标准Node和模拟OHOS字节数语义各4组通过 | apps/harmony/test-records/2026-12-01/zxlzzz-wake*.txt |
| 安卓Kotlin/原生/lint | 通过，0错误19警告，仅编译 | apps/android/test-records/2026-12-01/zxlzzz-compile.txt |
| 鸿蒙ArkTS/原生 | 通过，仅编译 | apps/harmony/test-records/2026-12-01/zxlzzz-compile.txt |

日志路径以仓库根为起点，只有本目录文件可直接使用短文件名。本轮未生成、签名或安装新的APK/HAP；此前测试包及用户反馈对应合并前实现。正式高度、寻物、楼梯和迎面风险感知生产者仍由其他模块交付，未以模拟或合成数据冒充完整外设真机闭环。

相对于正确目标origin/main，本次作者改动仍限agent/native、core、apps/android、apps/harmony；docs/device_tests.md等仅保留目标仓库现有内容，没有另行改写。
