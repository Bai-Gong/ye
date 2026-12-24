#include "check.hpp"
#include "fixture.hpp"
int main(int argc, char **argv) {
  CHECK(argc == 2);
  ye::OutputTransaction result(argv[1]);
  result.write(fixture::movie());
  result.commit();
}
