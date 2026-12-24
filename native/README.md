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
- audio.hpp 支持单、双声道 PCM 和 RIFF/WAVE，含受限的 WAVE_FORMAT_EXTENSIBLE。编辑使用交错 float，32 位整数经 float 转换可能损失低位精度。无损直通应复制原始字节。

当前 C++ 实现与 Cargo 工程并存。消费者只应切换已经通过样本对照的能力。
