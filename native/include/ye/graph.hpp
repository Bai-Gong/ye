#pragma once
#include "frame.hpp"
#include <string>
#include <variant>
namespace ye {
struct FilterPort {
  std::string name;
  MediaType media;
};
struct Crop {
  uint32_t x, y, width, height;
};
struct Fps {
  Rational rate;
};
struct Gain {
  float linear;
};
struct Filter {
  std::string name;
  std::vector<FilterPort> inputs, outputs;
  std::variant<std::monostate, Crop, Fps, Gain> params;
};
struct Port {
  size_t node, index;
  bool operator==(const Port &) const = default;
};
struct Edge {
  Port source, target;
  bool operator==(const Edge &) const = default;
};
class FilterGraph {
  std::vector<Filter> filters;
  std::vector<Edge> links;

public:
  size_t add(Filter);
  void connect(Port source, Port target);
  const auto &nodes() const { return filters; }
  const auto &edges() const { return links; }
  std::vector<size_t> order() const;
};
} // namespace ye
