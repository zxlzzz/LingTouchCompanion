# 项目文档与记录索引

## 目录用途

本目录保存需求、方案、实施变更、检查结果和验收记录。目录中只保留 Markdown 文档；已退役的一次性迁移脚本已删除，历史用途和删除原因保存在[总变更记录](change_log.md)。工程正常使用的测试工具仍在对应平台的 `tools/` 或核心测试目录中。

本次整理日期：2026-11-24，时区为 Asia/Shanghai（北京时间，UTC+08:00）。历史内容的发生日期与本次整理日期分别记录；没有证据的具体时分明确写“未记录”。

本次整理登记时间：2026-11-24 19:55:39 +08:00；文件与引用核对完成时间：2026-11-24 20:06:21 +08:00。检查结果：12 份 Markdown、34 个文档内本地链接全部有效，5 份历史方案正文在去除新增概览、统一空白和路径重命名后与原文一致。

## 建议阅读顺序

1. [按时间的总变更记录](change_log.md)：时间、需求、目的、改动、验证和剩余边界。
2. [2026-11-28 鸿蒙 FD 采用与旧路径退役](2026-11-28_harmony_fd_adoption.md)：11-27 实机日志与唯一 FD 策略；随后关闭 22 与最新恢复修复见 [FD 重连记录](2026-11-28_harmony_fd_reconnect.md)。
3. [2026-11-25 鸿蒙预览与延迟诊断](2026-11-25_harmony_preview_latency.md)：当时的系统路径长时问题、固定槽位、性能诊断及测试入口演进；旧切换入口现已退役。
4. [2026-11-24 鸿蒙缺陷修复与独立复核](2026-11-24_harmony_camera_review.md)：历史修复和两位子代理的结论。
5. [2026-11-24 鸿蒙 USB 传输记录](2026-11-24_harmony_usb_transport.md)：当时的 Worker、双通道和取消/清理设计。
6. [CS30 手机端采集说明](cs30_mobile_capture.md)与[实机验收清单](device_tests.md)：当前结构、阶段记录和未完成验收。

## 完整文件列表

| 文件 | 记录类型 | 时间与状态 |
| --- | --- | --- |
| [change_log.md](change_log.md) | 总时间线与记录规范 | 覆盖已有证据中的阶段，持续追加 |
| [2026-11-28_harmony_fd_reconnect.md](2026-11-28_harmony_fd_reconnect.md) | 设备移除后关闭 22 与失效连接回收 | 11-28 实际故障、条件回收、23 项 FD 故障回归；修复版未部署 |
| [2026-11-28_harmony_fd_adoption.md](2026-11-28_harmony_fd_adoption.md) | FD 实机核对与系统取流退役 | 11-27 约 40 分钟有效采样；11-28 清理/编译/主机验证，未打包或部署 |
| [2026-11-25_harmony_preview_latency.md](2026-11-25_harmony_preview_latency.md) | 预览闪烁修复、长时延迟分段诊断 | 源码/原生库和主机验证通过，未生成安装包；实机待测 |
| [2026-10-28_repository_restructure.md](2026-10-28_repository_restructure.md) | 历史仓库重构及工程骨架实施报告 | 2026-10-28，当时结果保留 |
| [2026-11-24_harmony_usb_transport.md](2026-11-24_harmony_usb_transport.md) | 鸿蒙传输与恢复实施记录 | 2026-11-23 日志分析、11-24 实施；实机长期效果待验证 |
| [2026-11-24_harmony_camera_review.md](2026-11-24_harmony_camera_review.md) | 缺陷修复、验证和双代理审查 | 2026-11-24；本轮仅源码/原生库编译，未重新打包 |
| [cs30_mobile_capture.md](cs30_mobile_capture.md) | 持续维护的采集技术说明 | 各段保留对应阶段日期 |
| [device_tests.md](device_tests.md) | 验收要求与结果填写模板 | 待测项须补设备、版本、时间和证据 |
| [plans/2026-09-16_project_overview.md](plans/2026-09-16_project_overview.md) | 项目现状历史快照 | 原文标明更新于 2026-09-16 |
| [plans/2026-10-28_vision_design_v1.md](plans/2026-10-28_vision_design_v1.md) | 视觉 v1.0 原方案 | 方案记录，不代表全部实现 |
| [plans/2026-10-28_vision_design_review.md](plans/2026-10-28_vision_design_review.md) | 视觉方案评审 | 保留当时推断与未验证标签 |
| [plans/2026-10-28_project_handoff.md](plans/2026-10-28_project_handoff.md) | 开发交接历史记录 | 用于追溯当时需求，不覆盖当前要求 |
| [plans/app_interaction_and_technology_stack.md](plans/app_interaction_and_technology_stack.md) | 交互及技术栈方案 | 原文没有日期，未推定补写 |

## 命名与内容约定

- 文件名使用英文小写单词和下划线；固定日期的历史记录加 `YYYY-MM-DD_` 前缀，例如 `2026-11-24_harmony_camera_review.md`。
- 持续维护的说明文档保留稳定主题名，例如 `cs30_mobile_capture.md`；其内部记录更新日期。目录入口统一使用约定名称 `README.md`。
- 不使用作者或模型名作为文件名的一部分；作者、参与者和独立复核方式写在正文中。
- 每份文档开头填写统一的“记录概览”：当时的时间、依据/来源、需求、目的、修改范围、已解决问题、验证与结论、说明和边界、本次整理日期。
- 历史方案、已实现、主机验证通过、实机通过、待验证和推断分开写。当前有效参数以实际代码及最新明确需求为准，不能从旧方案自动覆盖。
- 用户未明确要求时，不生成安装包。历史构建记录不能被写成本轮产物；编译通过不等于实机验收。

## 本次文件名对照

| 旧名称 | 统一后的名称 |
| --- | --- |
| `REPORT_2026-10-28.md` | `2026-10-28_repository_restructure.md` |
| `harmony_usb_recovery.md` | `2026-11-24_harmony_usb_transport.md` |
| `harmony_camera_review_20261124.md` | `2026-11-24_harmony_camera_review.md` |
| `plans/lingtouch.md` | `plans/2026-09-16_project_overview.md` |
| `plans/视觉方案_v1.0_视觉同学.md` | `plans/2026-10-28_vision_design_v1.md` |
| `plans/视觉方案审阅意见要点_Claude.md` | `plans/2026-10-28_vision_design_review.md` |
| `plans/HANDOFF_2026-10-28.md` | `plans/2026-10-28_project_handoff.md` |
| `plans/App交互及技术栈方案_交互同学.md` | `plans/app_interaction_and_technology_stack.md` |

对照表中的旧名称仅用于查找历史，不是仍可使用的文件链接。
