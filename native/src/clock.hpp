#pragma once
#ifdef __SIZEOF_INT128__
namespace ye::detail {
using Wide = __int128;
}
#else
#include <boost/multiprecision/cpp_int.hpp>
namespace ye::detail {
using Wide = boost::multiprecision::int128_t;
}
#endif
