#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>
#include "logger.hpp"
#include "utf/codec.hpp"
#include "utf/simd.hpp"

namespace xstd::impl::utf::set {
	inline constexpr size_t MAX          = 8;
	inline constexpr size_t SCALAR_BELOW = 16;
	inline constexpr size_t PROBE        = 4;
	inline constexpr size_t TRIM_SCALAR  = 8;

	using byte_mask = xstd::simd::vec<uint8_t, 16>::mask_type;

	// Wide lanes narrow after clamping, but can never match above Latin-1.
	//
	template<typename U>
	struct wide;

	template<typename U>
	struct impl_wide {
		using lanes = xstd::simd::vec<U, 16>;

		static FORCE_INLINE inline lanes swap( lanes q ) { return unit::swap_bytes( q ); }
		static FORCE_INLINE inline xstd::simd::vec<uint8_t, 16> saturate( lanes q ) { return xstd::simd_cast<uint8_t>( ( xstd::simd::min ) ( q, lanes{ static_cast<typename lanes::value_type>( 0xff ) } ) ); }
		static FORCE_INLINE inline byte_mask above_byte( lanes q ) { return byte_mask( q > U( 0xff ) ); }
	};

	template<> struct wide<uint16_t> : impl_wide<uint16_t> {};
	template<> struct wide<uint32_t> : impl_wide<uint32_t> {};

	FORCE_INLINE inline constexpr size_t top( uint64_t bits ) { return 63 - std::countl_zero( bits ); }
}

namespace xstd {
	template<typename C, typename E = typename utf_encoding<C>::encoding>
	class unit_set_fields;

	// A set of Latin-1 code-unit values. UTF-8 is scanned as raw bytes;
	// UTF-16 and UTF-32 units above 0xff are never members.
	//
	class unit_set {
		using bitmap = std::array<uint64_t, 4>;
		bitmap map{};
		std::array<uint8_t, impl::utf::set::MAX> lo{}, span{};
		uint8_t len = 0;

		template<typename C, typename E> friend class unit_set_fields;

		constexpr void from_bitmap( bitmap members ) {
			map = members;
			for ( uint32_t b = 0; b < 256; ) {
				if ( !contains( b ) ) {
					++b;
					continue;
				}
				const uint32_t start = b;
				while ( contains( ++b ) ) {
				}
				if ( len == max_ranges ) {
#if XSTD_NO_EXCEPTIONS
					error( "unit_set exceeds max_ranges (8) disjoint ranges" );
#else
					throw std::length_error( "unit_set exceeds max_ranges (8) disjoint ranges" );
#endif
				}
				lo[ len ]   = uint8_t( start );
				span[ len ] = uint8_t( b - 1 - start );
				++len;
			}
		}

		template<typename E>
		FORCE_INLINE inline bool has( typename E::unit u ) const {
			if constexpr ( E::FOREIGN )
				u = impl::utf::unit::swap_bytes( u );
			return contains( impl::utf::unit::to_u32( u ) );
		}

		FORCE_INLINE inline impl::utf::set::byte_mask hits( xstd::simd::vec<uint8_t, 16> q ) const {
			impl::utf::set::byte_mask hit{};
			for ( size_t i = 0; i < len; ++i )
				hit |= ( q - lo[ i ] ) <= span[ i ];
			return hit;
		}

		template<typename U, bool Foreign>
		FORCE_INLINE inline impl::utf::set::byte_mask hits_wide( xstd::simd::vec<U, 16> q ) const {
			using W = impl::utf::set::wide<U>;
			if constexpr ( Foreign )
				q = W::swap( q );
			auto hit = hits( W::saturate( q ) );
			if ( contains( 0xff ) )
				hit &= !W::above_byte( q );
			return hit;
		}

		// Member bits of the block at `at`; lanes past the end are clear.
		//
		template<typename E>
		FORCE_INLINE inline uint64_t bits( std::span<const typename E::unit> data, size_t at ) const {
			const auto [ w, origin ] = impl::utf::lane_ops::window( data, at );
			return w.bits( [ this ]( auto q ) {
				if constexpr ( E::KIND == impl::utf::codec::kind::utf8 )
					return hits( q );
				else
					return hits_wide<typename E::unit, E::FOREIGN>( q );
			} ) >> ( at - origin );
		}

		template<typename E, bool Not>
		FORCE_INLINE inline uint64_t select( std::span<const typename E::unit> data, size_t at ) const {
			const uint64_t hit = bits<E>( data, at );
			if constexpr ( Not )
				return ~hit & impl::utf::lane_ops::low_bits( data.size() - at );
			else
				return hit;
		}

		template<typename E, bool Not>
		size_t first( std::span<const typename E::unit> data ) const {
			using namespace impl::utf;
			const size_t n = data.size();
			// A scanner restarting after a hit will often find the next one
			// in the first few units, before a whole block would pay off.
			const size_t probes = n < set::SCALAR_BELOW ? n : set::PROBE;
			for ( size_t i = 0; i < probes; ++i )
				if ( has<E>( data[ i ] ) != Not )
					return i;
			if ( n >= set::SCALAR_BELOW ) {
				if ( const auto head = select<E, Not>( data.first( 16 ), 0 ) )
					return std::countr_zero( head );
				for ( size_t at = 16; at < n; at += lane_ops::BLOCK )
					if ( const auto hit = select<E, Not>( data, at ) )
						return at + std::countr_zero( hit );
			}
			return npos;
		}

		template<typename E, bool Not>
		size_t last( std::span<const typename E::unit> data ) const {
			using namespace impl::utf;
			const size_t n = data.size();
			if ( n < set::SCALAR_BELOW ) {
				for ( size_t i = n; i != 0; --i )
					if ( has<E>( data[ i - 1 ] ) != Not )
						return i - 1;
			} else {
				if ( const auto tail = select<E, Not>( data, n - 16 ) )
					return n - 16 + set::top( tail );
				for ( size_t end = n - 16; end != 0; ) {
					const size_t at = end > lane_ops::BLOCK ? end - lane_ops::BLOCK : 0;
					if ( const auto hit = select<E, Not>( data.first( end ), at ) )
						return at + set::top( hit );
					end = at;
				}
			}
			return npos;
		}

		template<typename E>
		size_t leading( std::span<const typename E::unit> data ) const {
			const size_t head = ( std::min ) ( data.size(), impl::utf::set::TRIM_SCALAR );
			for ( size_t i = 0; i < head; ++i )
				if ( !has<E>( data[ i ] ) )
					return i;
			if ( head == data.size() )
				return head;
			const size_t i = first<E, true>( data.subspan( head ) );
			return i == npos ? data.size() : head + i;
		}

		template<typename E>
		size_t trailing( std::span<const typename E::unit> data ) const {
			const size_t n    = data.size();
			const size_t body = n - ( std::min ) ( n, impl::utf::set::TRIM_SCALAR );
			for ( size_t i = n; i != body; --i )
				if ( !has<E>( data[ i - 1 ] ) )
					return n - i;
			if ( body == 0 )
				return n;
			const size_t i = last<E, true>( data.first( body ) );
			return i == npos ? n : n - i - 1;
		}

		template<typename E, typename C>
		static auto units( std::basic_string_view<C> v ) {
			return impl::utf::unit::as_units<typename E::unit>( std::span<const C>{ v.data(), v.size() } );
		}

	   public:
		static constexpr size_t max_ranges = impl::utf::set::MAX;
		static constexpr size_t npos       = std::string_view::npos;
		// C isspace and Python bytes.isspace, including vertical tab.
		//
		static const unit_set ascii_whitespace;

		// Values are merged into ranges. More than max_ranges disjoint ranges is an error.
		//
		constexpr explicit unit_set( std::string_view members ) {
			bitmap bits{};
			for ( uint8_t b : members )
				bits[ b >> 6 ] |= uint64_t( 1 ) << ( b & 63 );
			from_bitmap( bits );
		}

		// Overlapping and adjacent ranges merge; reversed ranges are ignored.
		//
		constexpr unit_set( std::initializer_list<std::pair<uint8_t, uint8_t>> ranges ) {
			bitmap bits{};
			for ( const auto [ low, high ] : ranges )
				for ( uint32_t b = low; b <= high; ++b )
					bits[ b >> 6 ] |= uint64_t( 1 ) << ( b & 63 );
			from_bitmap( bits );
		}

		constexpr bool operator==( const unit_set& ) const = default;

		// Membership of a native-order unit value.
		//
		constexpr bool contains( uint32_t u ) const { return u < 256 && ( ( map[ u >> 6 ] >> ( u & 63 ) ) & 1 ) != 0; }

		// An ASCII-only set preserves UTF-8 character boundaries when splitting.
		//
		constexpr bool is_ascii() const { return map[ 2 ] == 0 && map[ 3 ] == 0; }

		template<typename Enc = void, String S>
		size_t find( S&& input ) const {
			using E = typename utf_encoding_for<Enc, S>::encoding;
			return first<E, false>( units<E>( string_view_t<S>{ input } ) );
		}
		template<typename Enc = void, String S>
		size_t find_not( S&& input ) const {
			using E = typename utf_encoding_for<Enc, S>::encoding;
			return first<E, true>( units<E>( string_view_t<S>{ input } ) );
		}
		template<typename Enc = void, String S>
		size_t rfind( S&& input ) const {
			using E = typename utf_encoding_for<Enc, S>::encoding;
			return last<E, false>( units<E>( string_view_t<S>{ input } ) );
		}
		template<typename Enc = void, String S>
		size_t rfind_not( S&& input ) const {
			using E = typename utf_encoding_for<Enc, S>::encoding;
			return last<E, true>( units<E>( string_view_t<S>{ input } ) );
		}

		// Counts member units, not decoded code points.
		//
		template<typename Enc = void, String S>
		size_t count( S&& input ) const {
			using namespace impl::utf;
			using E         = typename utf_encoding_for<Enc, S>::encoding;
			const auto data = units<E>( string_view_t<S>{ input } );
			size_t total    = 0;
			if ( data.size() < set::SCALAR_BELOW ) {
				for ( const auto u : data )
					total += has<E>( u );
			} else {
				for ( size_t at = 0; at < data.size(); at += lane_ops::BLOCK )
					total += std::popcount( bits<E>( data, at ) );
			}
			return total;
		}

		template<typename Enc = void, String S>
		string_view_t<S> trim( S&& input ) const {
			return trim_end<Enc>( trim_start<Enc>( input ) );
		}

		template<typename Enc = void, String S>
		string_view_t<S> trim_start( S&& input ) const {
			using E = typename utf_encoding_for<Enc, S>::encoding;
			const string_view_t<S> v{ input };
			return v.substr( leading<E>( units<E>( v ) ) );
		}

		template<typename Enc = void, String S>
		string_view_t<S> trim_end( S&& input ) const {
			using E = typename utf_encoding_for<Enc, S>::encoding;
			const string_view_t<S> v{ input };
			return v.substr( 0, v.size() - trailing<E>( units<E>( v ) ) );
		}

		// Maximal non-member runs, paired with their offsets in code units.
		//
		template<typename Enc = void, String S>
		constexpr auto fields( S&& input ) const {
			using E = typename utf_encoding_for<Enc, S>::encoding;
			return unit_set_fields<string_unit_t<S>, E>{ *this, string_view_t<S>{ input } };
		}

		// Trim UTF-8 text without splitting a character. A non-ASCII set is an error.
		//
		template<String S> requires Char8<string_unit_t<S>>
		string_view_t<S> trim_str( S&& input ) const {
			if ( !is_ascii() ) {
#if XSTD_NO_EXCEPTIONS
				error( "unit_set::trim_str needs an ASCII-only set" );
#else
				throw std::invalid_argument( "unit_set::trim_str needs an ASCII-only set" );
#endif
			}
			return trim( input );
		}

		// Split UTF-8 text on character boundaries, yielding byte offsets.
		// A non-ASCII set is an error.
		//
		template<String S> requires Char8<string_unit_t<S>>
		constexpr auto fields_str( S&& input ) const {
			if ( !is_ascii() ) {
#if XSTD_NO_EXCEPTIONS
				error( "unit_set::fields_str needs an ASCII-only set" );
#else
				throw std::invalid_argument( "unit_set::fields_str needs an ASCII-only set" );
#endif
			}
			return fields( input );
		}
	};

	inline constexpr unit_set unit_set::ascii_whitespace{ "\t\n\v\f\r " };

	template<typename C, typename E>
	class unit_set_fields {
	   public:
		using value_type = std::pair<size_t, std::basic_string_view<C>>;

	   private:
		unit_set set;
		std::basic_string_view<C> input;
		size_t next_at = 0, base = 0;
		uint64_t starts = 0, ends = 0, carry = 0;

		// Mask transitions mark the field boundaries. Carry the last lane
		// across blocks; padding in a partial block closes any ongoing field.
		//
		FORCE_INLINE inline bool advance() {
			using namespace impl::utf;
			const size_t at = next_at;
			if ( at >= input.size() )
				return false;
			const uint64_t field  = ~set.bits<E>( unit_set::units<E>( input ), at ) & lane_ops::low_bits( input.size() - at );
			const uint64_t before = ( field << 1 ) | carry;
			starts                = field & ~before;
			ends                  = ~field & before;
			carry                 = field >> 63;
			base                  = at;
			next_at               = at + lane_ops::BLOCK;
			return true;
		}

	   public:
		constexpr unit_set_fields( unit_set s, std::basic_string_view<C> v ) : set( s ), input( v ) {}

		std::optional<value_type> next() {
			while ( starts == 0 )
				if ( !advance() )
					return std::nullopt;
			const size_t start = base + std::countr_zero( starts );
			starts &= starts - 1;
			while ( ends == 0 )
				if ( !advance() )
					return value_type{ start, input.substr( start ) };
			const size_t end = base + std::countr_zero( ends );
			ends &= ends - 1;
			return value_type{ start, input.substr( start, end - start ) };
		}

		struct iterator;
		iterator begin() const { return iterator{ *this }; }
		constexpr std::default_sentinel_t end() const { return {}; }
	};

	template<typename C, typename E>
	struct unit_set_fields<C, E>::iterator {
		using value_type       = typename unit_set_fields::value_type;
		using difference_type  = std::ptrdiff_t;
		using iterator_concept = std::input_iterator_tag;

		unit_set_fields cursor;
		std::optional<value_type> item = cursor.next();

		const value_type& operator*() const { return *item; }
		iterator& operator++() {
			item = cursor.next();
			return *this;
		}
		void operator++( int ) { ++*this; }
		bool operator==( std::default_sentinel_t ) const { return !item; }
	};
}
