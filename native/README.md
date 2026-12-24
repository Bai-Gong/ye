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
