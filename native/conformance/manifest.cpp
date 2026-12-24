#include "checks.hpp"
#include <map>
#include <set>
#include <stdexcept>
namespace checks {
namespace {
using namespace std;
string trim(string s) {
  auto i = s.find_first_not_of(" \t\r");
  if (i == string::npos)
    return {};
  return s.substr(i, s.find_last_not_of(" \t\r") - i + 1);
}
bool safe(const string &s) {
  return !s.empty() && s.front() != '.' &&
         s.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLM"
                             "NOPQRSTUVWXYZ-_.") == string::npos;
}
} // namespace
Manifest Manifest::parse(std::istream &in) {
  using namespace std;
  Manifest result;
  set<string> names;
  enum { Header, Vector, Pending } kind = Header;
  map<string, string> table;
  int line = 0;
  auto require = [&](bool ok, string what) {
    if (!ok)
      throw invalid_argument("manifest line " + to_string(line) + ": " + what);
  };
  auto finish = [&] {
    if (kind == Header) {
      require(table.size() == 1 && table["manifest_version"] == "1",
              "expected manifest_version = 1");
    } else {
      auto field = [&](string key) {
        require(table.contains(key) && !table.at(key).empty(),
                "missing " + key);
        return table.at(key);
      };
      string name = field("name");
      require(safe(name) && names.insert(name).second,
              "invalid or duplicate vector name " + name);
      if (kind == Pending) {
        field("source");
        require(table.size() == 2 + table.count("note"),
                "unknown pending vector field");
        result.pending.push_back(name);
      } else {
        const set<string> keys{"name", "codec",  "container", "sha256",
                               "set",  "source", "generate",  "ffmpeg_version"};
        for (auto &[k, v] : table)
          require(keys.contains(k) && !v.empty(), "invalid field " + k);
        require(table.contains("source") != table.contains("generate"),
                "expected exactly one of source or generate");
        require(table.contains("generate") == table.contains("ffmpeg_version"),
                "generate requires ffmpeg_version");
        auto sha = field("sha256"), container = field("container");
        require(sha.size() == 64 &&
                    sha.find_first_not_of("0123456789abcdef") == string::npos,
                "invalid SHA256");
        require(safe(container), "invalid extension");
        result.vectors.push_back(
            {name, field("codec"), container, sha, table["set"]});
      }
    }
    table.clear();
  };
  string s;
  while (getline(in, s)) {
    ++line;
    s = trim(s);
    if (s.empty() || s[0] == '#')
      continue;
    if (s == "[[vector]]" || s == "[[pending_vector]]") {
      finish();
      kind = s == "[[vector]]" ? Vector : Pending;
      continue;
    }
    auto eq = s.find('=');
    require(eq != string::npos, "missing =");
    auto k = trim(s.substr(0, eq)), v = trim(s.substr(eq + 1));
    if (kind != Header) {
      require(v.size() >= 2 && v.front() == '"' && v.back() == '"',
              "quoted value required");
      v = v.substr(1, v.size() - 2);
    }
    require(table.emplace(k, v).second, "duplicate key " + k);
  }
  require(!in.bad(), "read error");
  finish();
  return result;
}
} // namespace checks
