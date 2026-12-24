#include <stdexcept>
#include <ye/graph.hpp>
namespace ye {
size_t FilterGraph::add(Filter node) {
  filters.push_back(std::move(node));
  return filters.size() - 1;
}
void FilterGraph::connect(Port src, Port dst) {
  auto from = filters.at(src.node).outputs.at(src.index).media;
  auto to = filters.at(dst.node).inputs.at(dst.index).media;
  if (from != to)
    throw std::invalid_argument("filter port type mismatch");
  links.push_back({src, dst});
}
std::vector<size_t> FilterGraph::order() const {
  std::vector<size_t> remaining(filters.size());
  std::vector<std::vector<size_t>> out(filters.size());
  for (auto [from, to] : links) {
    ++remaining[to.node];
    out[from.node].push_back(to.node);
  }
  std::vector<size_t> result;
  result.reserve(filters.size());
  for (size_t i = 0; i < remaining.size(); i++)
    if (!remaining[i])
      result.push_back(i);
  for (size_t i = 0; i < result.size(); i++)
    for (auto next : out[result[i]])
      if (!--remaining[next])
        result.push_back(next);
  if (result.size() != filters.size())
    throw std::invalid_argument("filter graph cycle");
  return result;
}
} // namespace ye
