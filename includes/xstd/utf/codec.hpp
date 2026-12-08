#pragma once
#include <bit>
#include <concepts>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include "../bitwise.hpp"
#include "../type_helpers.hpp"
#include "../simd.hpp"

namespace xstd::impl::utf::codec {
	// Encoding family; each has exactly one raw unit type.
	//
	enum class kind : uint8_t { utf8, utf16, utf32 };

	// The public C-typed adapters keep their own cursor type, so the scalar
	// codec can operate on character objects directly, including in constexpr.
	//
	template<typename U>
	FORCE_INLINE inline constexpr void drop_front( std::span<const U>& input, size_t n ) {
		input = input.subspan( n );
	}
	template<Char C>
	FORCE_INLINE inline constexpr void drop_front( std::basic_string_view<C>& input, size_t n ) {
		input.remove_prefix( n );
	}
	template<typename U>
	FORCE_INLINE inline constexpr void keep_front( std::span<const U>& input, size_t n ) {
		input = input.first( n );
	}
	template<Char C>
	FORCE_INLINE inline constexpr void keep_front( std::basic_string_view<C>& input, size_t n ) {
		input.remove_suffix( input.size() - n );
	}

	// `count` one-bits at `offset`.
	//
	FORCE_INLINE inline constexpr uint32_t fill_bits( uint32_t count, uint32_t offset ) { return ( ( uint32_t( 1 ) << count ) - 1 ) << offset; }

#if XSTD_HW_PDEP_PEXT
	// Codepoint scatter/gather masks, in lead-to-tail byte order.
	//
	inline constexpr uint32_t PDEP_MASKS[] = {
		0, 0, 0b00000000'00000000'00011111'00111111, 0b00000000'00001111'00111111'00111111, 0b00000111'00111111'00111111'00111111,
	};
#endif

	// Encodes an I-byte sequence, I in 2..=4.
	//
	template<size_t I, typename C>
	FORCE_INLINE inline constexpr size_t write( uint32_t cp, C* out ) {
#if XSTD_HW_PDEP_PEXT
		if ( !std::is_constant_evaluated() ) {
			uint32_t tmp = bit_pdep( cp, PDEP_MASKS[ 4 ] );
			tmp |= 0x80808080u | ( fill_bits( I, 8 - I ) << ( 8 * ( I - 1 ) ) );
			const uint32_t packed = bswapd( tmp );
			std::memcpy( out, reinterpret_cast<const uint8_t*>( &packed ) + 4 - I, I );
			return I;
		}
#endif
		for ( size_t i = 0; i != I; ++i ) {
			const uint32_t flag = i == 0 ? fill_bits( I, 8 - I ) : 0x80;
			const uint32_t bits = i == 0 ? 7 - I : 6;
			out[ i ]            = C( flag | ( ( cp >> ( 6 * ( I - 1 - i ) ) ) & fill_bits( bits, 0 ) ) );
		}
		return I;
	}

	// Decodes an I-byte sequence, I in 2..=4. A short sequence consumes
	// the remaining units and yields zero.
	//
	template<size_t I, typename Cursor>
	FORCE_INLINE inline constexpr uint32_t read( Cursor& input ) {
		const auto s = input;
		if ( s.size() < I ) [[unlikely]] {
			drop_front( input, s.size() );
			return 0;
		}
		drop_front( input, I );
#if XSTD_HW_PDEP_PEXT
		if ( !std::is_constant_evaluated() ) {
			// Assemble big-endian by hand to keep BSWAP off the PEXT dependency chain.
			//
			uint32_t tmp = 0;
			for ( size_t i = 0; i != I; ++i )
				tmp |= uint32_t( uint8_t( s[ i ] ) ) << ( 8 * ( I - 1 - i ) );
			return bit_pext( tmp, PDEP_MASKS[ I ] );
		}
#endif
		uint32_t cp = ( uint8_t( s[ 0 ] ) & fill_bits( 7 - I, 0 ) ) << ( 6 * ( I - 1 ) );
		for ( size_t i = 1; i != I; ++i )
			cp |= uint32_t( uint8_t( s[ i ] ) & 0x3f ) << ( 6 * ( I - 1 - i ) );
		return cp;
	}

	// UTF-8 is byte-oriented and has no foreign-endianness variant.
	//
	struct utf8 {
		using unit                        = uint8_t;
		static constexpr kind KIND        = kind::utf8;
		static constexpr bool FOREIGN     = false;
		static constexpr size_t MAX_UNITS = 4;

		FORCE_INLINE inline static constexpr size_t run_length( unit front ) {
			size_t n = ( front >> 7 ) + 1;
			n += front >= 0xe0;
			n += front >= 0xf0;
			assume( 1 <= n && n <= MAX_UNITS );
			return n;
		}
		FORCE_INLINE inline static constexpr size_t encoded_length( uint32_t cp ) {
			size_t n = 1;
			n += cp >> 7 != 0;
			n += cp >> 11 != 0;
			n += cp >> 16 != 0;
			assume( 1 <= n && n <= MAX_UNITS );
			return n;
		}
		FORCE_INLINE inline static constexpr size_t encode( uint32_t cp, unit* out ) { return encode_to( cp, out ); }
		FORCE_INLINE inline static constexpr uint32_t decode( std::span<const unit>& input ) { return decode_from( input ); }
		FORCE_INLINE inline static constexpr uint32_t decode_back( std::span<const unit>& input ) { return decode_back_from( input ); }

		template<typename C>
		FORCE_INLINE inline static constexpr size_t encode_to( uint32_t cp, C* out ) {
			if ( cp <= 0x7f ) [[likely]] {
				out[ 0 ] = C( cp );
				return 1;
			}
			if ( ( cp >> 6 ) <= fill_bits( 5, 0 ) ) [[likely]]
				return write<2>( cp, out );
			if ( ( cp >> 12 ) <= fill_bits( 4, 0 ) ) [[likely]]
				return write<3>( cp, out );
			return write<4>( cp, out );
		}
		template<typename Cursor>
		FORCE_INLINE inline static constexpr uint32_t decode_from( Cursor& input ) {
			const unit front = unit( input[ 0 ] );
			if ( front < 0x80 ) [[likely]] {
				drop_front( input, 1 );
				return front;
			}
			if ( front < 0xe0 ) [[likely]]
				return read<2>( input );
			if ( front < 0xf0 ) [[likely]]
				return read<3>( input );
			return read<4>( input );
		}
		template<typename Cursor>
		FORCE_INLINE inline static constexpr uint32_t decode_back_from( Cursor& input ) {
			const size_t last = input.size() - 1;
			const unit tail   = unit( input[ last ] );
			if ( tail < 0x80 ) [[likely]] {
				keep_front( input, last );
				return tail;
			}

			// Walk back over at most three continuation bytes to a lead byte.
			//
			const size_t floor = input.size() > MAX_UNITS ? input.size() - MAX_UNITS : 0;
			size_t start       = last;
			while ( start > floor && ( unit( input[ start ] ) & 0xc0 ) == 0x80 )
				--start;
			const unit lead = unit( input[ start ] );
			if ( lead >= 0xc0 && run_length( lead ) == input.size() - start ) {
				auto units = input;
				drop_front( units, start );
				const uint32_t cp = decode_from( units );
				keep_front( input, start );
				return cp;
			}

			// A malformed tail consumes its last unit and passes it through.
			//
			keep_front( input, last );
			return tail;
		}
	};

	// UTF-16, optionally in byte order opposite to native.
	//
	template<bool Foreign = false>
	struct utf16 {
		using unit                        = uint16_t;
		static constexpr kind KIND        = kind::utf16;
		static constexpr bool FOREIGN     = Foreign;
		static constexpr size_t MAX_UNITS = 2;

		FORCE_INLINE inline static constexpr size_t run_length( unit front ) {
			const size_t n = 1 + ( ( native( front ) >> 10 ) == 0x36 );
			assume( 1 <= n && n <= MAX_UNITS );
			return n;
		}
		FORCE_INLINE inline static constexpr size_t encoded_length( uint32_t cp ) { return 1 + ( cp >> 16 != 0 ); }
		FORCE_INLINE inline static constexpr size_t encode( uint32_t cp, unit* out ) { return encode_to( cp, out ); }
		FORCE_INLINE inline static constexpr uint32_t decode( std::span<const unit>& input ) { return decode_from( input ); }
		FORCE_INLINE inline static constexpr uint32_t decode_back( std::span<const unit>& input ) { return decode_back_from( input ); }

		template<typename C>
		FORCE_INLINE inline static constexpr size_t encode_to( uint32_t cp, C* out ) {
			const unit word     = unit( cp );
			const bool has_high = cp != word;
			const uint32_t adj  = cp - 0x10000u;
			unit lo             = 0xd800 | unit( adj >> 10 );
			const unit hi       = 0xdc00 | ( unit( adj ) & 0x3ff );
			if ( !has_high )
				lo = word;

			// Write the low surrogate first; for BMP values the next store overwrites it.
			//
			out[ has_high ] = C( native( hi ) );
			out[ 0 ]        = C( native( lo ) );
			return 1 + has_high;
		}
		template<typename Cursor>
		FORCE_INLINE inline static constexpr uint32_t decode_from( Cursor& input ) {
			const unit lo       = native( unit( input[ 0 ] ) );
			const bool has_high = ( lo & 0xfc00 ) == 0xd800 && input.size() != 1;
			const unit hi       = native( unit( input[ has_high ] ) );
			const uint32_t cp   = has_high ? decode_pair( lo, hi ) : hi;
			drop_front( input, 1 + has_high );
			return cp;
		}
		template<typename Cursor>
		FORCE_INLINE inline static constexpr uint32_t decode_back_from( Cursor& input ) {
			const size_t last = input.size() - 1;
			const unit hi     = native( unit( input[ last ] ) );
			if ( ( hi & 0xfc00 ) == 0xdc00 && last != 0 ) {
				const unit lo = native( unit( input[ last - 1 ] ) );
				if ( ( lo & 0xfc00 ) == 0xd800 ) {
					keep_front( input, last - 1 );
					return decode_pair( lo, hi );
				}
			}
			keep_front( input, last );
			return hi;
		}

	   private:
		FORCE_INLINE inline static constexpr unit native( unit v ) {
			if constexpr ( FOREIGN )
				return bswapw( v );
			return v;
		}
		FORCE_INLINE inline static constexpr uint32_t decode_pair( unit lo, unit hi ) { return uint32_t( hi ) - 0xdc00u + 0x10000u - ( 0xd800u << 10 ) + ( uint32_t( lo ) << 10 ); }
	};

	// UTF-32, optionally in byte order opposite to native.
	//
	template<bool Foreign = false>
	struct utf32 {
		using unit                        = uint32_t;
		static constexpr kind KIND        = kind::utf32;
		static constexpr bool FOREIGN     = Foreign;
		static constexpr size_t MAX_UNITS = 1;

		FORCE_INLINE inline static constexpr size_t run_length( unit ) { return 1; }
		FORCE_INLINE inline static constexpr size_t encoded_length( uint32_t ) { return 1; }
		FORCE_INLINE inline static constexpr size_t encode( uint32_t cp, unit* out ) { return encode_to( cp, out ); }
		FORCE_INLINE inline static constexpr uint32_t decode( std::span<const unit>& input ) { return decode_from( input ); }
		FORCE_INLINE inline static constexpr uint32_t decode_back( std::span<const unit>& input ) { return decode_back_from( input ); }

		template<typename C>
		FORCE_INLINE inline static constexpr size_t encode_to( uint32_t cp, C* out ) {
			out[ 0 ] = C( native( cp ) );
			return 1;
		}
		template<typename Cursor>
		FORCE_INLINE inline static constexpr uint32_t decode_from( Cursor& input ) {
			const uint32_t cp = uint32_t( input[ 0 ] );
			drop_front( input, 1 );
			return native( cp );
		}
		template<typename Cursor>
		FORCE_INLINE inline static constexpr uint32_t decode_back_from( Cursor& input ) {
			const uint32_t cp = uint32_t( input.back() );
			keep_front( input, input.size() - 1 );
			return native( cp );
		}

	   private:
		FORCE_INLINE inline static constexpr unit native( unit v ) {
			if constexpr ( FOREIGN )
				return bswapd( v );
			return v;
		}
	};

	// A sealed, permissive codepoint codec. Decoding requires a nonempty
	// cursor but never validates its contents or fails on malformed input.
	// Reverse and forward boundaries may differ on malformed input.
	//
	template<typename E> concept encoding = std::same_as<E, utf8> || std::same_as<E, utf16<false>> || std::same_as<E, utf16<true>> || std::same_as<E, utf32<false>> || std::same_as<E, utf32<true>>;

	// True for byte-for-byte identical encodings.
	//
	template<encoding A, encoding B>
	FORCE_INLINE inline constexpr bool same_encoding() {
		return A::KIND == B::KIND && A::FOREIGN == B::FOREIGN;
	}

	// Byte-identical encodings and UTF-32 across byte orders preserve unit
	// counts. UTF-16 across byte orders can collapse a malformed pair.
	//
	template<encoding A, encoding B>
	FORCE_INLINE inline constexpr bool unit_preserving() {
		return sizeof( typename A::unit ) == sizeof( typename B::unit ) && ( same_encoding<A, B>() || A::KIND != kind::utf16 );
	}

	template<encoding E, bool Scalars = false, typename Cursor = std::span<const typename E::unit>>
	class codepoints_view {
		Cursor rest;

		template<bool Back>
		static constexpr std::optional<uint32_t> step( Cursor& input ) {
			if ( input.empty() )
				return std::nullopt;
			uint32_t cp;
			if constexpr ( Back )
				cp = E::decode_back_from( input );
			else
				cp = E::decode_from( input );
			if constexpr ( Scalars )
				if ( cp > 0x10ffff || ( cp - 0xd800u ) < 0x800 )
					cp = 0xfffd;
			return cp;
		}

	   public:
		constexpr explicit codepoints_view( Cursor input ) : rest( input ) {}
		constexpr std::optional<uint32_t> next() { return step<false>( rest ); }
		constexpr std::optional<uint32_t> next_back() { return step<true>( rest ); }

		// Each codepoint consumes between one and MAX_UNITS units.
		//
		constexpr std::pair<size_t, std::optional<size_t>> size_hint() const {
			const size_t n = rest.size();
			return { n / E::MAX_UNITS + ( n % E::MAX_UNITS != 0 ), n };
		}

		class iterator {
			Cursor rest{};
			std::optional<uint32_t> current;

		   public:
			using iterator_concept = std::input_iterator_tag;
			using value_type       = uint32_t;
			using difference_type  = std::ptrdiff_t;

			constexpr iterator() = default;
			constexpr explicit iterator( Cursor input ) : rest( input ), current( step<false>( rest ) ) {}
			constexpr uint32_t operator*() const { return *current; }
			constexpr iterator& operator++() {
				current = step<false>( rest );
				return *this;
			}
			constexpr void operator++( int ) { ++*this; }
			constexpr bool operator==( std::default_sentinel_t ) const { return !current; }
		};

		constexpr iterator begin() const { return iterator( rest ); }
		constexpr std::default_sentinel_t end() const { return {}; }
	};

	// Iterates raw, unvalidated codepoints.
	//
	template<encoding E, typename Cursor = std::span<const typename E::unit>>
	inline constexpr auto codepoints( Cursor input ) {
		return codepoints_view<E, false, Cursor>( input );
	}

	// Iterates Unicode scalars, replacing invalid values with U+FFFD.
	//
	template<encoding E, typename Cursor = std::span<const typename E::unit>>
	inline constexpr auto chars( Cursor input ) {
		return codepoints_view<E, true, Cursor>( input );
	}
}

namespace xstd::impl::utf::unit {
	template<typename U> concept code_unit = std::same_as<U, uint8_t> || std::same_as<U, uint16_t> || std::same_as<U, uint32_t>;

	template<code_unit U>
	using native_t = std::conditional_t<sizeof( U ) == 1, codec::utf8, std::conditional_t<sizeof( U ) == 2, codec::utf16<>, codec::utf32<>>>;

	template<code_unit U>
	FORCE_INLINE inline constexpr uint32_t to_u32( U u ) {
		return uint32_t( u );
	}
	template<code_unit U>
	FORCE_INLINE inline constexpr U from_u32( uint32_t v ) {
		return U( v );
	}
	template<code_unit U>
	FORCE_INLINE inline constexpr U swap_bytes( U u ) {
		return bswap( u );
	}
	template<code_unit U, typename Abi>
	FORCE_INLINE inline constexpr xstd::simd::basic_vec<U, Abi> swap_bytes( xstd::simd::basic_vec<U, Abi> v ) {
		if constexpr ( sizeof( U ) == 1 )
			return v;
		else
			return xstd::simd::byteswap( v );
	}

	template<code_unit V, code_unit U, typename Abi>
	FORCE_INLINE inline constexpr xstd::simd::rebind_t<V, xstd::simd::basic_vec<U, Abi>> cast( xstd::simd::basic_vec<U, Abi> v ) {
		return xstd::simd_cast<V>( v );
	}
	template<code_unit U, typename Abi>
	FORCE_INLINE inline constexpr xstd::simd::rebind_t<uint32_t, xstd::simd::basic_vec<U, Abi>> widen( xstd::simd::basic_vec<U, Abi> v ) {
		return cast<uint32_t>( v );
	}
	template<code_unit U, typename Abi>
	FORCE_INLINE inline constexpr xstd::simd::rebind_t<U, xstd::simd::basic_vec<uint32_t, Abi>> narrow( xstd::simd::basic_vec<uint32_t, Abi> v ) {
		return cast<U>( v );
	}

	// First lane above ASCII.
	//
	template<code_unit U, typename Abi>
	FORCE_INLINE inline constexpr std::optional<size_t> non_ascii_index( xstd::simd::basic_vec<U, Abi> v ) {
		const auto bits = ( v > U( 0x7f ) ).to_ullong();
		if ( bits )
			return size_t( lsb( bits ) );
		return std::nullopt;
	}

	// First lane outside the printable one-cell ASCII interval.
	//
	template<code_unit U, typename Abi>
	FORCE_INLINE inline constexpr std::optional<size_t> non_plain_index( xstd::simd::basic_vec<U, Abi> v ) {
		const auto bits = ( ( v - U( 0x20 ) ) > U( 0x5e ) ).to_ullong();
		if ( bits )
			return size_t( lsb( bits ) );
		return std::nullopt;
	}

	// XOR 0x20 into lanes in base..=base+25 ('A' to lowercase, 'a' to uppercase).
	//
	template<code_unit U, typename Abi>
	FORCE_INLINE inline constexpr xstd::simd::basic_vec<U, Abi> fold_case( xstd::simd::basic_vec<U, Abi> v, uint32_t base ) {
		return xstd::simd::select( ( v - U( base ) ) <= U( 25 ), v ^ U( 0x20 ), v );
	}

	// Reinterpret a unit slice for dispatch or for viewing character storage
	// as the same-width unsigned units.
	//
	template<code_unit U, typename T>
	FORCE_INLINE inline std::span<const U> as_units( std::span<const T> input ) {
		static_assert( sizeof( T ) == sizeof( U ) );
		return { reinterpret_cast<const U*>( input.data() ), input.size() };
	}

	// Scalar ASCII case fold, mirroring fold_case lane by lane.
	//
	FORCE_INLINE inline constexpr uint32_t fold_case_scalar( uint32_t v, uint32_t base ) { return v - base <= 25 ? v ^ 0x20u : v; }
}

namespace xstd {
	struct foreign_endianness_t {};

	template<typename C, bool ForeignEndianness = false>
	struct codepoint_cvt;

	template<Char C, bool ForeignEndianness>
	struct codepoint_cvt<C, ForeignEndianness> {
		using unit_type                 = C;
		using encoding                  = std::conditional_t<Char8<C>, impl::utf::codec::utf8, std::conditional_t<Char16<C>, impl::utf::codec::utf16<ForeignEndianness>, impl::utf::codec::utf32<ForeignEndianness>>>;
		static constexpr size_t max_out = encoding::MAX_UNITS;

		FORCE_INLINE inline static constexpr uint8_t rlength( C front ) { return uint8_t( encoding::run_length( static_cast<typename encoding::unit>( front ) ) ); }
		FORCE_INLINE inline static constexpr uint8_t length( uint32_t cp ) { return uint8_t( encoding::encoded_length( cp ) ); }
		FORCE_INLINE inline static constexpr void encode( uint32_t cp, C*& out ) { out += encoding::encode_to( cp, out ); }
		FORCE_INLINE inline static constexpr uint32_t decode( std::basic_string_view<C>& in ) { return encoding::decode_from( in ); }
		FORCE_INLINE inline static constexpr uint32_t decode( const C*& in, size_t limit = max_out ) {
			std::basic_string_view<C> tmp{ in, limit };
			const uint32_t cp = decode( tmp );
			in += limit - tmp.size();
			return cp;
		}
		FORCE_INLINE inline static constexpr uint32_t decode_back( std::basic_string_view<C>& in ) { return encoding::decode_back_from( in ); }
	};

	using utf16le_t = codepoint_cvt<char16_t, std::endian::native != std::endian::little>;
	using utf16be_t = codepoint_cvt<char16_t, std::endian::native != std::endian::big>;
	using utf32le_t = codepoint_cvt<char32_t, std::endian::native != std::endian::little>;
	using utf32be_t = codepoint_cvt<char32_t, std::endian::native != std::endian::big>;

	template<typename X>
	struct utf_encoding;
	template<Char C>
	struct utf_encoding<C> : codepoint_cvt<C> {};
	template<Char C, bool ForeignEndianness>
	struct utf_encoding<codepoint_cvt<C, ForeignEndianness>> : codepoint_cvt<C, ForeignEndianness> {};

	template<typename Enc, String S>
	using utf_encoding_for = utf_encoding<std::conditional_t<std::is_void_v<Enc>, string_unit_t<S>, Enc>>;

	// Iterates the raw codepoints of text, without validation.
	//
	template<typename Enc = void, String S>
	inline constexpr auto utf_codepoints( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		static_assert( sizeof( typename E::unit ) == sizeof( string_unit_t<S> ) );
		return impl::utf::codec::codepoints<E>( string_view_t<S>{ text } );
	}

	// Iterates the codepoints of text, replacing non-scalars with U+FFFD.
	//
	template<typename Enc = void, String S>
	inline constexpr auto utf_scalars( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		static_assert( sizeof( typename E::unit ) == sizeof( string_unit_t<S> ) );
		return impl::utf::codec::chars<E>( string_view_t<S>{ text } );
	}
}
