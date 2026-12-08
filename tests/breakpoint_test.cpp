#include <xstd/intrinsics.hpp>

#include <cstdio>
#include <type_traits>

static_assert( std::is_same_v<decltype( &xstd::breakpoint ), void ( * )() noexcept> );
static_assert( std::is_same_v<decltype( &xstd::breakpoint_if_debugging ), void ( * )() noexcept> );
static_assert( std::is_same_v<decltype( &xstd::is_debugger_present ), bool ( * )() noexcept> );

int main() {
	if ( xstd::is_debugger_present() ) {
		std::fputs( "FAIL: an untraced process reported a debugger\n", stderr );
		return 1;
	}
	xstd::breakpoint_if_debugging();
	return 0;
}
