# 冶 · C++ 媒体库

独立的 C++20 静态库，CMake 3.24+。整数时钟使用 128 位中间值。Clang、GCC 用编译器内建类型，未提供内建类型的 MSVC 需要 Boost.Multiprecision 头文件。

```sh
cmake -S native -B build-native -DCMAKE_INSTALL_PREFIX="$HOME/BaiGongSDK"
cmake --build build-native
ctest --test-dir build-native --output-on-failure
cmake --install build-native
```

消费者设置 CMAKE_PREFIX_PATH，使用 `find_package(Ye 0.1.0 EXACT CONFIG REQUIRED)` 和 `target_link_libraries(app PRIVATE Ye::Media)`。

- time.hpp 保留 7,056,000 Hz 公共时钟，跨时基比较不舍入。零分母和溢出以异常报告。
- frame.hpp 描述 14 种像素格式及交错、平面音频。分配前检查布局和大小。
- audio.hpp 支持1 至 32 声道 PCM 和 RIFF/WAVE，含受限的 WAVE_FORMAT_EXTENSIBLE。编辑使用交错 float，32 位整数经 float 转换可能损失低位精度。无损直通应复制原始字节。

- filter.hpp 提供逐声道 min/max/RMS 波形、音量、声道转换、整数相位的流式重采样和整段重采样。流式输出帧数向上取整，整段转换按乐的规则四舍五入，边界只用有效样本归一化。

当前 C++ 实现与 Cargo 工程并存。消费者只应切换已经通过样本对照的能力。

### FLAC

flac.hpp 以交织浮点样本对接乐。写入 1 至 8 声道、16 或 24 位 FLAC，按子帧选择常量、原样或固定预测及 Rice 余数。读取含 LPC、分区残差、左右差分和中侧声道的原生 FLAC 流。检查帧号、块长度、样本数及头部和整帧 CRC。写入时 STREAMINFO 的可选 MD5 字段留零，读取时不验证整文件 MD5。不会把输入元数据或封面复制到新文件。

### MP3

mp3.hpp 支持 MPEG-1、2、2.5 Layer III 单声道和双声道，检查 ID3、APE、Xing、Info 及编码延迟和尾部填充。读取长窗、短窗和混合窗，处理位储备、联合立体声及多相合成。写入 CBR 时使用长窗、按帧选择中侧立体声，跨帧分配可用字节。与旧编码器的瞬态处理和量化决策有差异，暂不支持自由码率。解码输入应包含完整文件头及起始帧。

原生版只使用 C++，MPEG 码表与合成窗数据由旧版使用的 rusty_mp3 1.2.5 数据转换。安装 SDK 时一并安装 notices 下的署名与许可。应用通过 CMake 的 ye_deploy_notices(目标名) 将其放入预览包。

### AAC

aac.hpp 提供 AAC-LC 原始访问单元、AudioSpecificConfig、esds、ADTS 写入及 ADTS、单层 LOAS/LATM 读取。支持标准 13 档采样率、单声道或立体声、1024 帧长。读取支持长短窗、TNS、脉冲、PNS、中侧与强度立体声。编码使用正弦长窗、自适应中侧立体声、频带掩蔽估计、段代价优化和逐帧字节预算，每声道每块至多 6144 位。极低及极高目标码率会受帧头和预算上下限约束。暂不支持 HE-AAC、PCE、CCE、960 帧或每个 ADTS 帧包含多块数据。

流式编码每次传入 1024 个交错采样帧，末段可短于 1024，最后再传一次空输入以保留重叠窗尾部。裸 ADTS 没有规定通用的原始长度字段，解码时保留 1024 帧编码延迟与末尾填充。MP4 封装可通过编辑列表记录精确播放范围。码表为旧版 ye-codec-aac 已使用的标准数值表，出处详见 src/aac/tables.hpp。

### MP4、MOV 与 M4A

mp4.hpp 在不可变输入上建立索引，样本只保存偏移、字节数、解码与显示时间、时长、同步帧标志。读取连续 MP4、MOV（包括无 ftyp 的文件）、分片 MP4 的样本表，按轨道原时基定位，支持旋转、颜色、单段编辑列表和前置空白。AAC 音轨按显示时钟对齐，间隙补零，末尾按播放范围裁切。索引和数据必须来自同一份输入。

Mp4Writer 接收带时基的 Packet 或原轨道单位数据，以回调增量写入 AVC 和 AAC-LC。每轨解码时间从零连续递增，允许显示时间相对解码时间提前。普通文件分批写 mdat，最后写 moov。分片文件先写初始化信息，按需 flush，最后必须调用 finish。写出失败后不可重用。重封装不复制未知元数据。仅探测 HEVC 配置，不解码 HEVC。暂不支持多段编辑、变速编辑、同轨多种样本描述、加密轨和 QuickTime v2 音频描述。不同播放器处理分片末帧补齐的方式有差异，单文件音频导出默认用普通 M4A。

### 系统音频设备

需要录放的程序另行链接 Ye::Device。macOS 通过 Core Audio 的默认设备和 Audio Queue 交换浮点样本，Windows 通过 WinMM 交换 16 位 PCM（录制以 48 kHz 单声道请求默认设备）。其他平台目前返回不可用。设备库不负责弹出系统授权提示。应用应先请求麦克风权限，再调用 record，并定期 drain 取走数据。三秒队列满、格式异常或重新提交缓冲失败会停止接收，调用端应提示用户并保留已收到的样本。播放前在后台完成混缩及采样率转换。可由应用轮询帧计数与电平，主动超时并关闭断开的设备。

ye.device 不访问系统音频设备。它模拟十分钟输入，验证跨线程读写、绕回、溢出、非数值、循环播放、尾帧与停机。系统授权、硬件热插拔和延迟仍需各平台实机验收。

### PNG

png.hpp 写入非隔行的 RGBA8 图像，输入无行尾填充、使用直通透明度。支持原样存储或固定 Huffman 压缩，逐行可用原样、Sub 或按绝对值之和择优。压缩索引使用固定的 32 KiB 滑动窗口。ye.png 用旧版 ye-png 的完整文件校验值覆盖单像素、确定性噪声、1080p 渐变及周期边缘图案。设置 YE_PNG_VERIFY_DIR 为已有的临时目录可导出全部 24 份文件用于独立解码比对。

### 视频滤镜

video.hpp 使用 Image 表示独占像素的紧排帧，用 YuvView 接入带行间填充的只读 YUV420p。支持 8 位 RGB、BGR、RGBA、BGRA 与 YUV420p 互转，按 Color 选择 BT.601 或 BT.709、视频范围或全范围。转换至 YUV 时丢弃透明度，应用需提前合成背景。支持双线性缩放、裁剪和 90° 的整数倍旋转。YUV420p 缩放尺寸与裁剪窗口须按偶数对齐。frameIndices 在原始时基上选帧，等距取前帧，相同显示时间取首帧。

graph.hpp 定义滤镜、端口、参数和连接，可检查端口类型、读取连接、求依赖顺序及报告环路。各条处理链独立调用滤镜函数。ye.video 以旧版 ye-filter 的样本校验值测试色彩、裁剪与五种缩放尺寸，并检查跨时基、非紧排行、尺寸和图结构。

### H.264 码流

avc.hpp 可拆装 AVCC 与 Annex B、去除和插入防竞争字节、读写 AVC 配置记录，并解析 SPS、PPS、缩放矩阵、图像显示尺寸与颜色。拆包返回借用输入的视图。参数读取可识别的格式比解码器的支持范围广。旧测试中一条手工拼接的 4:4:4 SPS 缺少一位，标示存在 VUI 却没有给出完整内容。ye.avc 同时保留对截断输入的拒绝测试与修正后的尺寸测试。

设置 YE_AVC_VERIFY_DIR 指向本地基准 MP4 目录，ye.avc 会核对每个 AVC 视频的尺寸、参数集、avcC 和逐包重组结果。

分片头读取 I、P、B 片参数、参考帧调整、加权预测、滤波偏移和参考帧标记。内部 CAVLC 读写共用一组表，CABAC 按帧编码的 4:2:0 初始化 460 个上下文。ye.entropy 检查系数、符号、长前缀、算术解码状态和异常输入。

src/h264/vlc.inc、contexts.inc 是项目原有 ye-codec-h264 中 H.264 第 9 章标准数值的 C++ 表示。原 cavlc.rs 与 cabac_tables.rs 记录了数值对照来源（FFmpeg、x264、JM）。未链接这些程序。出包前需将数据表来源纳入依赖审查。
