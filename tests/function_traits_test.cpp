#include <xstd/type_helpers.hpp>

namespace {
	struct receiver {
		constexpr int member( int&& n ) { return n + 1; }
		constexpr int const_member( int&& n ) const { return n + 2; }
		int member_vararg( double, ... );
		int const_member_vararg( double, ... ) const;
	};

	template<typename F, typename Owner, typename Args, typename InvokeArgs, bool Vararg = false, bool Lambda = false>
	constexpr bool matches = [] {
		using traits = xstd::function_traits<F>;
		return traits::is_valid && traits::is_vararg == Vararg && traits::is_lambda == Lambda && std::is_same_v<typename traits::return_type, int> && std::is_same_v<typename traits::owner, Owner> &&
			   std::is_same_v<typename traits::arguments, Args> && std::is_same_v<typename traits::invoke_arguments, InvokeArgs>;
	}();

	using moved_int = std::tuple<int&&>;
	using real      = std::tuple<double>;
	static_assert( matches<int ( * )( int&& ), void, moved_int, moved_int> );
	static_assert( matches<int ( * )( double, ... ), void, real, real, true> );
	static_assert( matches<int ( * )( ... ), void, std::tuple<>, std::tuple<>, true> );
	static_assert( matches<decltype( &receiver::member ), receiver, moved_int, std::tuple<receiver*, int&&>> );
	static_assert( matches<decltype( &receiver::const_member ), const receiver, moved_int, std::tuple<const receiver*, int&&>> );
	static_assert( matches<decltype( &receiver::member_vararg ), receiver, real, std::tuple<receiver*, double>, true> );
	static_assert( matches<decltype( &receiver::const_member_vararg ), const receiver, real, std::tuple<const receiver*, double>, true> );

	constexpr auto stateless = []( int&& n ) { return n + 3; };
	constexpr auto stateful  = [ offset = 4 ]( int&& n ) mutable { return n + offset; };
	static_assert( matches<decltype( stateless ), void, moved_int, moved_int, false, true> );
	static_assert( matches<decltype( stateful ), void, moved_int, moved_int, false, true> );

	template<typename F>
	constexpr bool rejected = !xstd::Function<F> && !xstd::Lambda<F> && !xstd::function_traits<F>::is_vararg;
	static_assert( rejected<int( int )> );
	static_assert( rejected<int ( * )( int ) noexcept> );
	static_assert( rejected<int ( receiver::* )( int ) volatile> );
	static_assert( rejected<int ( receiver::* )( int ) const volatile> );
	static_assert( rejected<int ( receiver::* )( int ) &> );
	static_assert( rejected<int ( receiver::* )( int ) const&&> );
	static_assert( rejected<int ( receiver::* )( int ) const noexcept> );
	static_assert( rejected<decltype( []( auto n ) { return n; } )> );

	constexpr int free_function( int&& n ) { return n; }
	static_assert( xstd::function_traits<decltype( &free_function )>::pack ( &free_function )( 10 ) == 10 );
	static_assert( [] {
		auto callable = stateful;
		return xstd::function_traits<decltype( callable )>::pack( callable )( 10 ) == 14;
	}() );
	static_assert( [] {
		receiver object;
		const receiver const_object;
		auto call       = xstd::function_traits<decltype( &receiver::member )>::pack( &receiver::member );
		using tag       = xstd::const_tag<&receiver::const_member>;
		auto const_call = xstd::function_traits<tag>::pack( tag{} );
		return call( &object, 10 ) == 11 && const_call( &const_object, 10 ) == 12;
	}() );
}

int main() {}
