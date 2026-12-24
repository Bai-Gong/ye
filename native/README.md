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
