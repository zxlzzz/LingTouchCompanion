任务：弄清 CS30 相机（USB 2207:0016，现在插在这台电脑上，厂家 Viewer 已关）怎么在不用厂家 SDK 的情况下，同时取到深度流和彩色流。

背景（Hsinlung 说的）：灵触项目线下演示要在鸿蒙平板上做"寻物"，彩色图用头上这台 CS30。平板上已经能不靠 SDK 取深度（实现在 perception/native，协议结论在 perception/cs30/REPORT.md 和 startup_sequence.json，PC 端独立实现是 perception/cs30/independent_proof.py）。这些是 10/25 在这台电脑上做出来的：用厂家 SDK 开流，记下 SDK 发给相机的全部控制请求，再用通用 libusb 独立复现，并和 SDK 输出逐像素比对。10/25 的工具和 SDK 在 C:\Users\Hsinlung\Desktop\cs30_feasibility\（capture_sdk.py、sdk_reference.py、capture_runs\、packages\、Windows SDK 4.2.5.0）。这次对彩色做同样的事。

这份结果决定什么：Claude 要照它把"深度+彩色同时取流"移植到平板的取流代码里。所以判断标准只有一条——一个不加载任何厂家 DLL 的独立程序，在这台电脑上能同时收到深度帧和彩色帧，彩色帧能解成一张看得出场景的正常图片。做到这条就算完成；做不到，就写清卡在哪一步、你实际看到了什么。

需要查清并写下来的（都以实际抓到、量到的为准，推测的单独标"推测"）：
1. 开彩色时 SDK 比只开深度多发或改了哪些控制请求（REPORT.md 里 SET_CUR 0xa100 那 25 字节现在是"只开深度"，Probe/Commit 的 26 字节也可能变），给出完整的"深度+彩色"启动序列，格式同 startup_sequence.json。
2. 彩色帧走哪个接口和端点，和深度帧怎么区分（规格书：彩色 1920×1080 或 640×480，和深度从同一根线同时出；REPORT.md 里设备只有一个等时端点 0x82）。彩色的像素格式、一帧多少字节、怎么拼帧。
3. 彩色 640×480 + 深度 640×480 同时开时，两路各自的实测帧率和总带宽（MB/s）。平板是 USB2 经扩展坞，这个数要有。1920×1080 顺手就测，不顺手不测。
4. 彩色像素对到深度像素要用的参数：perception/native/include/lingtouch/perception/cs30_calibration.h 的注释推测标定 protobuf 字段 15/16/17 是 RGB 内参畸变、RGB←深度旋转、平移。用 SDK 自己的 RGBD 对齐结果核实这三项的含义、方向、单位，以及内参对应的彩色分辨率；SDK 若另外从相机读了别的参数，写明是哪条请求。只查清来源和数值，不用实现对齐。

限制：
- 相机同一时间只能被一个程序占用。别启动厂家 Viewer 的界面；用完释放相机，接口切回 alt 0。
- 不要改 perception/native、apps/ 下任何现有文件，不要 git commit / push，不要新开分支。厂家 SDK 的二进制、反汇编、strings 不进仓库（见仓库根 CLAUDE.md）。

交付（都放 perception/cs30/ 下）：
- REPORT_COLOR.md：覆盖现有那份"未完成"的，写上面 1–4 的结论，写法照 REPORT.md，短，只写看到的。
- startup_sequence_rgbd.json：深度+彩色的完整启动序列。
- independent_proof_rgbd.py：独立程序（在 independent_proof.py 基础上另存后改，原文件不动）。
- capture_runs/<时间>/ 下放原始记录、3 张以上原始彩色帧和解出来的 PNG、同时刻的深度帧。
最后的回复要短：做到了没有、独立程序的运行命令、彩色格式一句话、帧率带宽两个数、标定核实结果一句话。每条风险都要对应看到的一个现象，没有就不写。
