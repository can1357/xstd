#include <type_traits>
#include <xstd/type_helpers.hpp>

using xstd::extract_t;
using xstd::extract_v;
using xstd::first_of_t;
using xstd::first_of_v;
using xstd::last_of_t;
using xstd::last_of_v;

static_assert( std::is_same_v<first_of_t<int&, const double, volatile char&&>, int&> );
static_assert( std::is_same_v<extract_t<1, int&, const double, volatile char&&>, const double> );
static_assert( std::is_same_v<last_of_t<int&, const double, volatile char&&>, volatile char&&> );

static_assert( first_of_v<true, 'x', 42u> && std::is_same_v<decltype( first_of_v<true, 'x', 42u> ), const bool> );
static_assert( extract_v<1, true, 'x', 42u> == 'x' && std::is_same_v<decltype( extract_v<1, true, 'x', 42u> ), const char> );
static_assert( last_of_v<true, 'x', 42u> == 42u && std::is_same_v<decltype( last_of_v<true, 'x', 42u> ), const unsigned> );

int main() {}
