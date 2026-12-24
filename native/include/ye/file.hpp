#pragma once
#include "bytes.hpp"
#include <filesystem>
#include <memory>
namespace ye {
// Byte views stay valid as long as a copy of the input is retained. Files
// are mapped read-only and must not be truncated while being processed.
class Input {
  std::shared_ptr<const void> owner;
  ByteView data;

public:
  explicit Input(const std::filesystem::path &path);
  explicit Input(Bytes bytes);
  ByteView bytes() const { return data; }
};
// Creates a private sibling of the target. Commit cannot replace another
// file even if a competing export finishes after the initial check.
class OutputTransaction {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  explicit OutputTransaction(const std::filesystem::path &target);
  ~OutputTransaction();
  OutputTransaction(const OutputTransaction &) = delete;
  OutputTransaction &operator=(const OutputTransaction &) = delete;
  void write(ByteView chunk);
  void commit();
};
} // namespace ye
