#include <xstd/function_ref.hpp>
#include <memory>
#include <type_traits>

namespace {
	int twice( int n ) noexcept { return 2 * n; }
	int thrice( int n ) noexcept { return 3 * n; }

	struct counter {
		int value = 0;
		int& add( int n ) & noexcept { return value += n; }
		int read( int offset ) const noexcept { return value + offset; }
	};

	struct overloaded {
		int operator()() noexcept { return 1; }
		int operator()() const noexcept { return 2; }
	};
}

int main() {
	auto pointer = &twice;
	xstd::function_ref free_function{ twice };
	xstd::function_ref from_pointer{ pointer };
	static_assert( std::is_same_v<decltype( from_pointer ), xstd::function_ref<int( int ) noexcept>> );
	static_assert( std::is_trivially_copyable_v<decltype( from_pointer )> );
	static_assert( !std::is_default_constructible_v<decltype( from_pointer )> );
	static_assert( !std::is_constructible_v<decltype( from_pointer ), decltype( []( int ) { return 0; } )> );
	pointer = &thrice;
	if ( free_function( 3 ) != 6 || from_pointer( 3 ) != 6 )
		return 1;
	from_pointer = pointer;
	if ( from_pointer( 3 ) != 9 )
		return 2;

	auto stateful = [ state = 0 ]( int n ) mutable noexcept { return state += n; };
	const xstd::function_ref<int( int ) noexcept> by_reference{ stateful };
	static_assert( !std::is_assignable_v<decltype( from_pointer )&, decltype( stateful )&> );
	static_assert( !std::is_constructible_v<xstd::function_ref<int( int ) const>, decltype( stateful )&> );
	if ( by_reference( 1 ) != 1 || stateful( 2 ) != 3 || by_reference( 4 ) != 7 )
		return 3;

	overloaded callable;
	xstd::function_ref<int() const noexcept> const_call{ callable };
	xstd::function_ref<int() noexcept> mutable_call{ callable };
	static_assert( noexcept( const_call() ) );
	if ( const_call() != 2 || mutable_call() != 1 )
		return 4;

	xstd::function_ref constant{ xstd::cw<&twice> };
	from_pointer = xstd::cw<&twice>;
	if ( constant( 5 ) != 10 || from_pointer( 5 ) != 10 )
		return 5;

	counter object;
	xstd::function_ref add{ xstd::cw<&counter::add>, object };
	xstd::function_ref data{ xstd::cw<&counter::value>, &object };
	xstd::function_ref<int( int ) const noexcept> read{ xstd::cw<&counter::read>, &object };
	static_assert( std::is_same_v<decltype( data ), xstd::function_ref<int&() noexcept>> );
	if ( &add( 4 ) != &object.value || &data() != &object.value || read( 1 ) != 5 )
		return 6;

	auto identity = []( std::unique_ptr<int> p ) { return p; };
	xstd::function_ref<std::unique_ptr<int>( std::unique_ptr<int> )> move_value{ identity };
	auto p = move_value( std::make_unique<int>( 8 ) );
	if ( !p || *p != 8 )
		return 7;
	xstd::function_ref<void( int ) noexcept> discard{ twice };
	discard( 1 );
}
