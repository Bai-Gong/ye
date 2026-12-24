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

长时间线可用 PcmDevice::beginStream 提供首批 PCM 和每声道总帧数，首批应覆盖至少四个 20 ms 设备块或整个短片。在控制线程查询 writableFrames，按可用帧数调用 append 补充交错 PCM，最多缓存两秒。设备回调只消费已准备好的样本。供给中断会设置 failed，播放方应停止并提示。

ye.device 不访问系统音频设备。它分别模拟十分钟输入和输出，验证跨线程读写、绕回、溢出、非数值、循环播放、尾帧与停机。系统授权、硬件热插拔和延迟仍需各平台实机验收。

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

ye.blocks 对比旧版 7 组不同边界数据，覆盖 4×4、8×8 亮度预测的 9 种方向，16×16 亮度与 8×8 色度的 4 种模式、逆变换与 52 档量化。量化系数按码流扫描顺序输入，块内变换与存储统一使用光栅顺序。

ye.intra 直接读取独立关键帧，验证小块预测、PCM、裁剪、跨分片规则、去块滤波、重叠分片与缺块。设置 YE_IDR_VERIFY_DIR 为包含同名 .mp4 和 .yuv 的测试目录，可按显示时间核对所有 IDR 图像。参考数据为独立解码得到的紧排 8 位 YUV420p，逐字节比较三个平面。

### H.264 解码器

h264.hpp 的 H264Decoder 接受 avcC 配置及带长度的 MP4 样本，也可接收完整的 Annex B 单元。push 后持续 pull 获取按显示顺序排列的 VideoFrame，结束时调用 finish 并取完剩余帧。定位时 reset 清除参考画面，保留参数集，从独立的 IDR 重新输入。遇到错误也应这样恢复。默认参考和待交付画面预算为 768 MiB，输出的裁剪副本由调用方持有并另计内存。

支持逐行 8 位 4:2:0 的 I/P/B 片、CAVLC 和 CABAC、4×4 及 8×8 变换、自定义量化矩阵、多分片、显式及隐式加权、时域与空域直接预测、短期和长期参考帧、三种图像顺序计数模式。暂不解码场图、MBAFF、FMO、数据分区、SP/SI、无损变换旁路、10 位或 4:2:2/4:4:4。遇到缺片和无效参考会报错，不插补缺失画面。

ye.h264 内置显示顺序、裁剪、反复定位、队列预算及异常输入恢复测试。设置 YE_H264_VERIFY_DIR 可与同目录下同名的 MP4 和 YUV420p 文件逐帧比对。将独立解码的原始帧按显示顺序紧排保存，禁止补帧或变帧率。逐帧检查的是 MP4 原轨道的显示时间和时长，不包含编辑列表映射。开发中验证了本机现有基准和补充的 57 个测试图案视频，合计 3,167 帧，三个平面与独立解码结果逐字节一致。

### H.264 编码器

H264Encoder 输出 Baseline、CAVLC、逐行 8 位 YUV420p。构造时指定正偶数宽高、帧率、色彩和关键帧间隔。encode 接受紧排或带行尾填充的平面，按输入顺序返回 AVCC 包，可在剪辑点要求新的 IDR。config 可直接用于 Mp4Format::avc。内部采用 4×4 或 16×16 帧内预测和单参考帧、四分之一像素运动补偿。超出画面的编码边缘重复末行末列，SPS 记录裁剪范围。reconstruction 返回上一帧去块滤波后的可见区域。

质量取 1 到 51。Qp 为固定量化，Crf 根据亮度变化量上调最多四档。指定每秒比特数后，Qp 模式以其为目标，Crf 模式以其为软上限。控制器依据两秒缓冲区调整下一帧的量化值，不能保证恒定瞬时码率。短片、纯色或复杂画面可能偏离目标。

ye.encode 验证旧版混合画面码率区间、行尾填充字节、GOP、场景切换、帧号回绕、分数帧率、量化边界和重建误差。设置 YE_ENCODE_VERIFY_DIR 为已有临时目录可生成四组同名的 MP4 和重建 YUV420p，供独立解码逐字节比较。

### 输入、抽帧、音轨与输出

file.hpp 的 Input 可接收自有字节或以只读方式映射本地普通文件。复制输入只共享原始数据，任务执行中不能截断或原地改写源文件。OutputTransaction 独占同目录临时文件，按块 write，成功后 commit。写入或同步失败、取消或目标已存在时不覆盖目标。macOS 和 Windows 采用禁止替换的重命名，其他平台要求文件系统支持硬链接。

media.hpp 的 Media 共享只读索引。header 返回容器和所有轨道的时长、起点、格式及配置检查结果。配置通过后仍可能遇到损坏的压缩包。相同类型有多条轨道时，select 要求指定轨道索引。文件按内容探测，支持 MP4、分片 MP4、MOV、WAV、FLAC、MP3 和 ADTS 或 LOAS 封装的 AAC。

VideoReader 以编辑列表映射的显示时间返回逐帧数据，并处理轨道旋转。seek 找到前一个独立 IDR，开放 GOP 的恢复点仍向前追溯。frameRgba、framePng 与 framesRgba 选取目标时间或其后第一帧。批量时间要求非递减，超出末帧时报告错误。

AudioReader 的位置单位为每声道采样帧，处理 MP4 提前量、首尾裁剪与起始静音。MP4 中的 AAC 和 WAV 分块读取。独立 MP3、FLAC 和 AAC 使用现有整段解码器，最多 134,217,728 个标量样本。waveform 按显示时间计算各声道 1 至 8192 个桶的最小值、最大值和均方根。exportWave 流式写出并保留原采样率与声道数，超过 RIFF 长度上限时拒绝写入。Job 在读取或提交下一个处理块时检查取消。

ye.file 覆盖并发提交、异常清理和中文路径。ye.media 检查显式选轨、旋转、关键帧定位、音轨延迟、任意长度分块、波形与 WAV 回读。设置 YE_MEDIA_VERIFY_DIR 为基准 MP4 的目录，可逐个核对四次随机定位和顺序解码得到的画面。

### 转码

convert.hpp 的 checkConvert 校验指定视频、音频及目标参数。convertMedia 向字节接收器输出普通或分片 MP4。convertFile 采用同目录事务，拒绝既有文件，取消或写失败时丢弃临时结果。convertFrames 可直接消费按显示时间排列的图片和 PCM 块，可选择像素格式和缩放。进度以微秒报告，处理时间单调递增，回调也可以触发取消。

视频可选轨、缩放、调整帧率、GOP、质量与目标码率。输出为固定帧率，在每个时点保持已出现的最近画面，段首尚无画面时取首帧。保留源时长和起始偏移，编码前应用轨道旋转。默认保留所有 AAC 轨的原始压缩包，亦可指定音轨、去音轨或重编码至标准 AAC-LC 采样率及单/双声道。转码重采样接受单/双声道。重编码保留起始空白，解码时预备样本只用于恢复重叠区。

ye.convert 覆盖分数帧率、首尾裁剪、两条 AAC 轨逐包直通、44.1 kHz 单声道与 48 kHz 立体声转换、抽取音频、取消、无覆盖与写失败。设置 YE_CONVERT_VERIFY_DIR 为 MP4 目录并预先创建空的 result 子目录，会转成 128×72、30000/1001 帧每秒的 MP4 并回读核对时长与帧数。

### 时间线和顺序拼接

timeline.hpp 的 Timeline 将视频与音频片段分开。每层按容器内流编号选择素材，未指定时须能唯一确定。也可使用带透明度的静态 RGBA 图像。源窗口和时间线窗口均含起点、不含终点，长度相同。时间以微秒表示，关键帧相对于片段起点，支持线性插值、保持和淡入淡出。checkTimeline 在解码前汇总窗口、引用、画幅、音频和动画配置错误。

TimelineRenderer 持有决策快照和当前活动层的读取位置。frame 与 audio 可供预览随机访问。renderFrames 逐块交付未压缩数据，render 通过与转码相同的编码器输出 MP4。视频以黑色为底，按 z 值稳定排序，以图像中心为基准平移、等比缩放、顺时针旋转并按透明度合成。默认 BT.709 限幅，不做 HDR 到 SDR 映射。音频按 48 kHz 双声道混合，声像居中保留两声道，最后限幅。混音从实际源时刻取样，分段预览及导出共用同一计算。

compose 沿用旧版顺序拼接接口的逐段取整规则。每段视频时长分别向上取整到整帧，段内取当前时刻及之前的最近画面，空窗报错。音轨须同采样率与声道数，按原始采样窗口连续累积后统一编码。反复拼接非整帧窗口时可能积累时差。多轨编辑应使用 TimelineRenderer 的全局时间线。

ye.timeline 测试跨层排序、保持与插值的分数帧边界、区间验证、静音空隙、重复定位、混音限幅、异步取消和拼接。设置 YE_TIMELINE_VERIFY_DIR 指向含测试视频 in.mp4 的空闲工作目录，可输出 audio.wav、timeline.rgba、timeline.f32 和 timeline.mp4 用于对照，测试会覆盖这些同名文件。迁移时用旧版渲染同一段 160×96、30000/1001 帧每秒、两层视频与两条 44.1 kHz 音轨的素材。30 帧 RGBA 逐字节一致，96,000 个浮点混音值的最大绝对误差小于 1e-16。

### 命令行

默认同时构建和安装 ye，可用 -DYE_BUILD_CLI=OFF 只安装库。命令沿用原有参数，成功返回 0，运行失败返回 1，用法错误返回 2。进度写入标准错误，SIGINT 或 SIGTERM 会触发协作取消。转换和重封装保留源文件，目标已存在时失败。

```sh
ye probe input.mov
ye remux input.mov out.mp4
ye convert input.mp4 scaled.mp4 --size 1280x720 --vb 3000 --audio copy
ye convert audio.wav out.m4a --no-video --audio aac:128
ye export-wav input.mp4 track.wav --stream 1 --format f32
```

ye.cli 测试实际可执行文件，包括中文路径、五种 PCM 深度、音频抽取、尺寸与码率解析、退出码、已有文件保护和临时结果清理。CLI 不查找或启动外部编解码程序。

### 一致性测试工具

开启 BUILD_TESTING 会额外构建 `ye-conformance`，这个可执行文件仅用于开发机测试，不会安装。离线 CTest 覆盖清单、容差、样本缺席、集合选错、参数集对齐和摘要行。对照测试使用仓库原有 [清单](../tests/conformance/manifest.toml) 及本机缓存，需要构建时的 CMake、系统 FFmpeg 与 ffprobe。不会执行清单内的命令，也不会联网下载。缓存可用 YE_CONFORMANCE_CACHE 或 --cache 指定。

```sh
build-native/ye-conformance
build-native/ye-conformance --set intra
build-native/ye-conformance --manifest tests/conformance/manifest.toml --cache tests/conformance/.cache --set ip30
```

保留原有两行摘要与退出码。哈希变化会警告并继续对照，缺样本或缺参考工具会计入 skipped，选错集名返回 2。完整验收还需检查 skipped=0 且 sha_ok=ran，单看退出码不能确认向量版本。pending 另计。YUV 比较先核对 NAL 序列、SPS 属性，再逐帧检查最大绝对误差不超过 1 且完全一致占比至少 999‰。AAC 按完整的 1024 采样帧比较交错 S16，每帧最大绝对误差不超过 4 且误差不超过 1 的占比至少 999‰。原生解码器直接在内存中交付结果，参考文件放在独立临时目录。失败诊断写入缓存下的 native-failures，复测通过后清除对应诊断。旧版 .our.yuv 和 .our.pcm 不参与判定，也不被覆盖。

### Rust 工作区对应关系

全部旧目标在双轨验证期间保留，原生目标可独立构建。下表按使用能力映射，C++ 没有承诺兼容 Rust 类型或第三方注册接口。C++ 客户端直接使用构造函数、只读流索引、回调和异常，不需要注册默认解码器。详细支持范围和限制见前文。

| 旧目标 | C++ 入口 | 调用与验证 |
|---|---|---|
| ye-time、ye-pixfmt | time.hpp、frame.hpp | 全部媒体路径，ye.time、ye.frame |
| ye-codec、ye-container | media.hpp、file.hpp、frame.hpp | 编解码能力表、包、输入探测与显式选轨，ye.media、ye.file |
| ye-codec-pcm、ye-container-wav | audio.hpp | 乐、剪、锻，ye.audio、ye.media |
| ye-codec-mp3、ye-codec-aac | mp3.hpp、aac.hpp | 音频读写及视频音轨，ye.mp3、ye.aac |
| ye-codec-h264 | avc.hpp、h264.hpp | 剪、锻，ye.avc、ye.entropy、ye.blocks、ye.intra、ye.h264、ye.encode |
| ye-container-mp4 | mp4.hpp | 容器、索引、时间戳与重封装，ye.mp4 |
| ye-device | device.hpp，独立的 Ye::Device | 乐、剪，ye.device。真实设备需在授权的机器上另测 |
| ye-filter、ye-png | graph.hpp、filter.hpp、video.hpp、png.hpp | 波形、采样、预览和缩放，ye.filter、ye.video、ye.png |
| ye | media.hpp、convert.hpp、timeline.hpp | 抽帧、波形、事务、拼接、混音、渲染，ye.media、ye.convert、ye.timeline |
| ye-cli | cli/main.cpp | 独立命令，ye.cli |
| tests/conformance | conformance/ | 开发机工具，ye.conformance、ye.manifest 与外部逐帧对照 |
