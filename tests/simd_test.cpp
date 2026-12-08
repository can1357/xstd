#include <xstd/simd.hpp>
#include <array>
#include <cstdio>
#include <limits>
#include <span>
#include <tuple>

namespace {
	namespace simd = xstd::simd;

	constexpr bool partial_transfers() {
		using V = simd::vec<uint16_t, 4>;
		constexpr std::array<int, 3> input{ 258, -1, 513 };
		const V v = simd::partial_load<V>( input, V::mask_type( 0b1101u ), simd::flag_convert );
		std::array<uint8_t, 5> output{ 9, 9, 9, 9, 9 };
		simd::partial_store( v, std::span{ output }.subspan( 1, 3 ), V::mask_type( 0b1101u ), simd::flag_convert );
		return v[ 1 ] == 0 && v[ 3 ] == 0 && output == std::array<uint8_t, 5>{ 9, 2, 9, 1, 9 };
	}

	constexpr bool rearrange() {
		using V = simd::vec<int, 5>;
		const V v( []( auto i ) { return 1 << i; } );
		const auto [ head, middle, tail ] = simd::chunk<2>( v );
		const auto out                    = simd::cat( tail, head, middle );
		const auto permuted               = simd::permute<4>( out, []( int i, int n ) { return i == 2 ? simd::zero_element : n - 1 - i; } );
		return permuted[ 0 ] == 8 && permuted[ 1 ] == 4 && permuted[ 2 ] == 0 && permuted[ 3 ] == 1 && simd::reduce( out, out > 2 ) == 28;
	}

	bool math() {
		using V = simd::vec<float, 4>;
		const V x( []( auto i ) { return i % 2 == 0 ? 3.0f : 0.0f; } );
		const auto h = simd::hypot( 4.0f, x );
		simd::vec<int, 4> e;
		const auto f = simd::frexp( h, &e );
		return simd::all_of( e == 3 ) && f[ 0 ] == 0.625f && f[ 1 ] == 0.5f;
	}

	bool lookup() {
		using V = simd::vec<uint8_t, 16>;
		const V table( []( auto i ) { return uint8_t( 32 + i ); } );
		const V index( []( auto i ) { return uint8_t( i < 8 ? 15 - i : 16 * ( i - 7 ) ); } );
		const auto actual = xstd::simd_lookup_bytes( table, index );
		return actual[ 0 ] == 47 && actual[ 7 ] == 40 && simd::none_of( xstd::simd_slice<8>( actual ) != uint8_t( 0 ) );
	}
}

int main() {
	static_assert( partial_transfers() );
	static_assert( rearrange() );
	using V                 = simd::vec<float, 4>;
	constexpr auto infinity = std::numeric_limits<float>::infinity();
	static_assert( simd::reduce_min( V( infinity ), V::mask_type( 0b0100u ) ) == infinity );
	static_assert( simd::reduce_min( V( infinity ), V::mask_type( false ) ) == std::numeric_limits<float>::max() );
	if ( !math() || !lookup() ) {
		std::fputs( "FAIL SIMD mixed math or out-of-range byte lookup\n", stderr );
		return 1;
	}
}
