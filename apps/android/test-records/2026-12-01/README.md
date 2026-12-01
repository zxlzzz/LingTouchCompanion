# 自动准备与前台唤醒接入

移除加载入口，首次使用自动准备本地语音，增加“灵触随行”前台唤醒。手动开始绕过唤醒等待；页面退出停止录音/播放，播报后恢复唤醒监听。录音前在工作线程再次检查麦克风权限。

仅执行compileDebugKotlin、lintDebug和externalNativeBuildDebug，没有assemble/package任务，没有生成或安装新APK。编译与lint通过（0错误19警告），见voice-compile.txt。语音控制器4组主机生命周期通过（含麦克风拒绝），见voice-host.txt；Android音频/原生接口为模拟。实际唤醒门控在共用核心与真实ASR合成回放中验证，详见仓库根apps/harmony/test-records/2026-12-01/voice-fix.md。

未在安卓真机测麦克风、扬声器、唤醒准确率、后台或锁屏。用户确认本轮只支持前台唤醒，安装包须明确要求后再生成。

随后用户反馈华为测试效果不错，并明确要求生成安卓手机测试APK。已生成0.1.1/versionCode2调试包，详见[APK交付记录](apk-delivery.md)和[本次提交说明草稿](APK_COMMIT_MESSAGE.md)。前文只编译记录保留此前轮次状态，APK仍待用户手机实测。

APK交付后，用户反馈“测试效果不错”并授权提交原GitHub仓库。按用户基础使用反馈记录；未补采安卓机型、麦克风录音、逐项验收或量化准确率/时延日志。此前“未实测”描述对应当时代理验证状态，不否认后续用户反馈。
