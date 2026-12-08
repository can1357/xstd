#pragma once
#include <numeric>
#include <string>
#include <string_view>
#include <algorithm>
#include "simd.hpp"
#include "type_helpers.hpp"

// Implements a simple hex dump.
//
namespace xstd::fmt {
	struct hex_dump_config {
		char delimiter    = ' ';
		bool ascii        = false;
		size_t row_length = std::string::npos;
		bool uppercase    = true;
	};

	// Prints a singular hexadecimal digit to the buffer given.
	//
	template<Iterator C>
	FORCE_INLINE inline constexpr auto print_hex_digit( C out, uint8_t value, bool uppercase = false ) {
		auto print = [ base = ( uppercase ? 'A' : 'a' ) ]( uint8_t digit ) FORCE_INLINE { return digit >= 10 ? ( base + digit - 10 ) : digit + '0'; };
		*out++     = ( iterator_val_t<C> ) print( value >> 4 );
		*out++     = ( iterator_val_t<C> ) print( value & 0xF );
		return out;
	}

	namespace impl {
		// Encode one power-of-two block of bytes to two hex digits per byte.
		template<bool Uppercase, class C, size_t N>
		FORCE_INLINE constexpr auto print_hex_block( std::span<const uint8_t, N> data ) {
			using Digit              = convert_uint_t<C>;
			using Pair               = std::conditional_t<sizeof( C ) == 1, uint16_t, uint32_t>;
			constexpr auto shift     = sizeof( Digit ) * 8 + 4;
			constexpr auto pair_mask = Pair( ( Pair( 15 ) << ( sizeof( Digit ) * 8 ) ) | 15 );
			constexpr auto letter    = Digit( ( Uppercase ? 'A' : 'a' ) - '0' - 10 );
			auto pairs               = xstd::simd_cast<Pair>( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, N>>( data ) );
			pairs                    = ( ( pairs | ( pairs << shift ) ) >> 4 ) & pair_mask;
			auto digits              = xstd::simd_bit_cast<Digit>( pairs ) + Digit( '0' );
			digits += xstd::simd::select( digits > Digit( '9' ), decltype( digits )( letter ), decltype( digits ){} );
			return xstd::simd_to_native<std::array<C, 2 * N>>( digits );
		}

		template<bool Uppercase, class C, size_t N>
		FORCE_INLINE constexpr std::array<C, 2 * N> print_hex_units( std::span<const uint8_t, N> data ) {
			constexpr size_t block_size = 32;
			if constexpr ( N > 0 && N <= block_size && std::has_single_bit( N ) ) {
				return print_hex_block<Uppercase, C>( data );
			} else {
				std::array<C, 2 * N> out{};
				size_t i = 0;
				for ( ; N - i >= block_size; i += block_size ) {
					const auto block = print_hex_block<Uppercase, C>( std::span<const uint8_t, block_size>( data.data() + i, block_size ) );
					std::copy( block.begin(), block.end(), out.begin() + 2 * i );
				}
				const auto digit = []( uint8_t n ) { return C( n < 10 ? '0' + n : ( Uppercase ? 'A' : 'a' ) + n - 10 ); };
				for ( ; i != N; ++i ) {
					out[ 2 * i ]     = digit( data[ i ] >> 4 );
					out[ 2 * i + 1 ] = digit( data[ i ] & 15 );
				}
				return out;
			}
		}
	}

	// Optimized hexdump for constant-size input with no configuration.
	template<bool Uppercase, size_t N>
	FORCE_INLINE inline constexpr std::array<char, 2 * N> print_hex( const std::array<uint8_t, N>& data ) {
		return impl::print_hex_units<Uppercase, char>( std::span{ data } );
	}
	template<bool Uppercase, size_t N>
	FORCE_INLINE inline constexpr std::array<char16_t, 2 * N> print_hex16( const std::array<uint8_t, N>& data ) {
		return impl::print_hex_units<Uppercase, char16_t>( std::span{ data } );
	}
	template<bool Uppercase, typename T>
	FORCE_INLINE inline constexpr std::array<char, 2 * sizeof( T )> print_hex( const T& data ) {
		if ( std::is_constant_evaluated() )
			if constexpr ( Bitcastable<T> )
				return print_hex<Uppercase, sizeof( T )>( to_bytes<T>( data ) );
		return print_hex<Uppercase, sizeof( T )>( as_bytes<T>( data ) );
	}
	template<bool Uppercase, typename T>
	FORCE_INLINE inline constexpr std::array<char16_t, 2 * sizeof( T )> print_hex16( const T& data ) {
		if ( std::is_constant_evaluated() )
			if constexpr ( Bitcastable<T> )
				return print_hex16<Uppercase, sizeof( T )>( to_bytes<T>( data ) );
		return print_hex16<Uppercase, sizeof( T )>( as_bytes<T>( data ) );
	}
	template<typename T>
	FORCE_INLINE inline constexpr std::array<char, 2 * sizeof( T )> as_hex_array( const T& value ) {
		return print_hex<true>( value );
	}
	template<typename T>
	FORCE_INLINE inline std::string as_hex_string( const T& value ) {
		std::string out( sizeof( T ) * 2, '\0' );
		store_misaligned( out.data(), print_hex<true>( value ) );
		return out;
	}

	// Returns the hexdump of the given range according to the configuration.
	//
	template<Iterable C> requires ( sizeof( iterable_val_t<C> ) == 1 )
	inline std::string hex_dump( C&& container, hex_dump_config cfg = {} ) {
		// Calculate container limits and normalize row length.
		//
		auto it        = std::begin( container );
		auto end       = std::end( container );
		size_t length  = end - it;
		cfg.row_length = std::min<size_t>( length, cfg.row_length );

		// Allocate storage and reserve an approximate size.
		//
		std::string result = {};
		result.reserve( length * ( 2ull + ( cfg.delimiter != 0 ) + ( cfg.ascii ) ) );

		// Print row by low:
		//
		auto add_delimiter = [ & ]( char c, size_t n ) {
			if ( c )
				result.insert( result.end(), n, c );
		};
		for ( size_t n = 0; n < length; n += cfg.row_length ) {
			auto it2 = it;
			for ( size_t j = 0; j != cfg.row_length; j++ ) {
				if ( it2 == end ) {
					add_delimiter( cfg.delimiter, 2 );
				} else {
					size_t t = result.size();
					result.resize( t + 2 );
					print_hex_digit( &result[ t ], *it2++, cfg.uppercase );
				}
				if ( j != ( cfg.row_length - 1 ) )
					add_delimiter( cfg.delimiter, 1 );
			}

			if ( cfg.ascii ) {
				add_delimiter( cfg.delimiter, 4 );

				it2 = it;
				for ( size_t j = 0; j != cfg.row_length; j++ ) {
					if ( it2 == end ) {
						add_delimiter( cfg.delimiter, 1 );
					} else {
						char c = char( *it2++ );
						result += isprint( c ) ? c : '.';
					}
					if ( j != ( cfg.row_length - 1 ) )
						add_delimiter( cfg.delimiter, 1 );
				}
			}
			it = it2;

			if ( ( n + cfg.row_length ) < length )
				add_delimiter( '\n', 1 );
		}
		return result;
	}
	inline std::string hex_dump( any_ptr p, size_t n, hex_dump_config cfg = {} ) { return hex_dump( std::string_view{ ( const char* ) p, n }, cfg ); }
};