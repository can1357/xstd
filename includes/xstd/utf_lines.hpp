#pragma once
#include <array>
#include <bit>
#include <iterator>
#include <optional>
#include <utility>
#include "utf/codec.hpp"
#include "utf/simd.hpp"

namespace xstd {
	// LF (with CRLF), universal newlines (also lone CR), or Unicode
	// splitlines (also VT, FF, FS, GS, RS, NEL, LS and PS).
	//
	enum class line_ends { lf, universal, unicode };

	// One line, its terminator, and its starting offset in code units.
	//
	template<typename C>
	class utf_line {
		std::basic_string_view<C> full;
		size_t text_len;
		size_t offset;

	   public:
		constexpr utf_line( std::basic_string_view<C> line, size_t text_size, size_t at ) : full( line ), text_len( text_size ), offset( at ) {}

		constexpr std::basic_string_view<C> text() const { return full.substr( 0, text_len ); }

		// An empty terminator marks an incomplete final line that a stream
		// reader can keep until more input arrives.
		//
		constexpr std::basic_string_view<C> end() const { return full.substr( text_len ); }
		constexpr std::basic_string_view<C> with_end() const { return full; }
		constexpr size_t at() const { return offset; }
		constexpr bool unterminated() const { return text_len == full.size(); }
		constexpr bool operator==( const utf_line& ) const = default;
	};
}

namespace xstd::impl::utf::lines {
	inline constexpr uint32_t LF = 0x0a;
	inline constexpr uint32_t CR = 0x0d;

	// Native value of a raw unit.
	//
	template<typename E>
	FORCE_INLINE inline uint32_t value( typename E::unit u ) {
		if constexpr ( E::FOREIGN )
			u = unit::swap_bytes( u );
		return unit::to_u32( u );
	}

	// Wide terminators occupy one unit, swapping foreign lanes before comparing.
	//
	template<typename U, bool Foreign>
	FORCE_INLINE inline uint64_t classify_wide( const lane_ops::window_view<U>& w, line_ends ends ) {
		const auto native = []( xstd::simd::vec<U, 16> q ) {
			if constexpr ( Foreign )
				return unit::swap_bytes( q );
			else
				return q;
		};
		if ( ends == line_ends::lf )
			return w.bits( [ = ]( auto q ) { return native( q ) == U( LF ); } );
		if ( ends == line_ends::universal )
			return w.bits( [ = ]( auto q ) {
				const auto v = native( q );
				return ( v == U( LF ) ) | ( v == U( CR ) );
			} );
		return w.bits( [ = ]( auto q ) {
			const auto v = native( q );
			return ( ( v - U( 0x0a ) ) <= U( 3 ) ) | ( ( v - U( 0x1c ) ) <= U( 2 ) ) | ( v == U( 0x85 ) ) | ( ( v - U( 0x2028 ) ) <= U( 1 ) );
		} );
	}

	// Mark NEL, LS and PS on their last byte. The previous two bytes
	// complete terminators that start before the window.
	//
	FORCE_INLINE inline uint64_t unicode_u8( const lane_ops::window_view<uint8_t>& w, std::span<const uint8_t> input, size_t origin ) {
		const uint64_t ascii = w.bits( []( auto v ) { return ( ( v - uint8_t( 0x0a ) ) <= uint8_t( 3 ) ) | ( ( v - uint8_t( 0x1c ) ) <= uint8_t( 2 ) ); } );
		if ( !w.any( []( auto v ) { return v >= uint8_t( 0x80 ); } ) )
			return ascii;
		const auto equal  = [ & ]( uint8_t x ) { return w.bits( [ = ]( auto v ) { return v == x; } ); };
		const uint64_t c2 = equal( 0xc2 ), e2 = equal( 0xe2 ), x80 = equal( 0x80 ), x85 = equal( 0x85 );
		const uint64_t a8_a9 = w.bits( []( auto v ) { return ( v & uint8_t( 0xfe ) ) == uint8_t( 0xa8 ); } );
		const uint8_t b1     = origin >= 1 ? input[ origin - 1 ] : 0;
		const uint8_t b2     = origin >= 2 ? input[ origin - 2 ] : 0;
		const uint64_t e2_80 = ( ( e2 << 1 ) | uint64_t( b1 == 0xe2 ) ) & x80;
		const uint64_t nel   = ( ( c2 << 1 ) | uint64_t( b1 == 0xc2 ) ) & x85;
		const uint64_t ls_ps = ( ( e2_80 << 1 ) | uint64_t( b2 == 0xe2 && b1 == 0x80 ) ) & a8_a9;
		return ascii | nel | ls_ps;
	}

	// Candidates of the block at `at`, with lanes past the end clear.
	//
	template<typename E>
	FORCE_INLINE inline uint64_t classify( std::span<const typename E::unit> input, size_t at, line_ends ends ) {
		const auto [ w, origin ] = lane_ops::window( input, at );
		uint64_t bits;
		if constexpr ( E::KIND == codec::kind::utf8 ) {
			if ( ends == line_ends::lf )
				bits = w.bits( []( auto v ) { return v == uint8_t( LF ); } );
			else if ( ends == line_ends::universal )
				bits = w.bits( []( auto v ) { return ( v == uint8_t( LF ) ) | ( v == uint8_t( CR ) ); } );
			else
				bits = unicode_u8( w, input, origin );
		} else {
			bits = classify_wide<typename E::unit, E::FOREIGN>( w, ends );
		}
		return bits >> ( at - origin );
	}

	// Count LF (plus lone CR in universal mode) by accumulating byte-lane
	// comparison masks. Widen every 255 blocks, before a lane can overflow.
	inline size_t count_ends_u8( std::span<const uint8_t> data, bool universal ) {
		using lanes       = xstd::simd::vec<uint8_t, 16>;
		constexpr auto lf = uint8_t( LF ), cr = uint8_t( CR );
		// CRLF detection needs one byte of lookahead.
		const size_t reach = lane_ops::BLOCK + universal;
		size_t total = 0, at = 0;
		while ( data.size() - at >= reach ) {
			std::array<lanes, 4> sums{};
			size_t blocks = 0;
			while ( blocks < 255 && data.size() - at >= reach ) {
				for ( size_t k = 0; k < sums.size(); ++k ) {
					const auto p = data.data() + at + k * 16;
					const auto v = xstd::simd::unchecked_load<lanes>( p, lanes::size() );
					auto ends    = v == lf;
					if ( universal ) {
						const auto after = xstd::simd::unchecked_load<lanes>( p + 1, lanes::size() );
						const auto crlf  = ( v == cr ) & ( after == lf );
						ends |= ( v == cr ) & !crlf;
					}
					sums[ k ] += static_cast<lanes>( ends );
				}
				at += lane_ops::BLOCK;
				++blocks;
			}
			for ( const auto& sum : sums )
				total += xstd::simd::reduce( xstd::simd_cast<uint16_t>( sum ) );
		}
		if ( at == data.size() )
			return total;
		const auto [ w, origin ] = lane_ops::window( data, at );
		const size_t shift       = at - origin;
		const uint64_t lfs       = w.bits( [ = ]( auto v ) { return v == lf; } ) >> shift;
		if ( !universal )
			return total + std::popcount( lfs );
		const uint64_t crs = w.bits( [ = ]( auto v ) { return v == cr; } ) >> shift;
		return total + std::popcount( lfs | ( crs & ~( lfs >> 1 ) ) );
	}

	template<typename C, codec::encoding E>
	class lines {
		using view_type = std::basic_string_view<C>;
		using unit_span = std::span<const typename E::unit>;
		view_type input;
		line_ends ends;
		size_t start = 0, base = 0;
		uint64_t bits = 0;

		unit_span units() const { return unit::as_units<typename E::unit>( std::span<const C>{ input.data(), input.size() } ); }

		FORCE_INLINE inline bool advance() {
			const size_t next = base + lane_ops::BLOCK;
			if ( next >= input.size() )
				return false;
			base = next;
			bits = classify<E>( units(), next, ends );
			return true;
		}

		// A CR before LF is resolved when the LF candidate is visited.
		//
		FORCE_INLINE inline std::optional<std::pair<size_t, size_t>> resolve( size_t at ) const {
			const auto data  = units();
			const uint32_t v = value<E>( data[ at ] );
			size_t text_end  = at;
			if ( v == LF && at > start && value<E>( data[ at - 1 ] ) == CR )
				text_end = at - 1;
			else if ( v == CR && at + 1 < data.size() && value<E>( data[ at + 1 ] ) == LF )
				return std::nullopt;
			if constexpr ( E::KIND == codec::kind::utf8 ) {
				if ( v == 0x85 )
					text_end = at - 1;
				else if ( v == 0xa8 || v == 0xa9 )
					text_end = at - 2;
			}
			return std::pair{ text_end, at + 1 };
		}

		std::optional<utf_line<C>> finish() {
			const size_t n = input.size();
			if ( start == n )
				return std::nullopt;
			utf_line<C> line{ input.substr( start ), n - start, start };
			start = n;
			return line;
		}

	   public:
		using value_type = utf_line<C>;

		lines( view_type v, line_ends e ) : input( v ), ends( e ) {
			if ( !input.empty() )
				bits = classify<E>( units(), 0, ends );
		}

		std::optional<value_type> next() {
			for ( ;; ) {
				while ( bits == 0 )
					if ( !advance() )
						return finish();
				const size_t at = base + std::countr_zero( bits );
				bits &= bits - 1;
				if ( const auto resolved = resolve( at ) ) {
					const auto [ text_end, next ] = *resolved;
					value_type line{ input.substr( start, next - start ), text_end - start, start };
					start = next;
					return line;
				}
			}
		}

		std::pair<size_t, std::optional<size_t>> size_hint() const {
			const size_t rest = input.size() - start;
			return { size_t( rest != 0 ), rest };
		}

		// Count the remaining lines, without constructing slices or consuming this range.
		//
		size_t count() const {
			if constexpr ( E::KIND == codec::kind::utf8 ) {
				if ( ends != line_ends::unicode ) {
					const auto rest       = units().subspan( start );
					const bool universal  = ends == line_ends::universal;
					const bool terminated = rest.empty() || rest.back() == LF || ( universal && rest.back() == CR );
					return count_ends_u8( rest, universal ) + !terminated;
				}
			}
			auto cursor  = *this;
			size_t total = 0, last = start;
			do {
				if ( cursor.bits == 0 )
					continue;
				if ( ends == line_ends::lf ) {
					total += std::popcount( cursor.bits );
					last = cursor.base + ( lane_ops::BLOCK - std::countl_zero( cursor.bits ) );
				} else {
					while ( cursor.bits != 0 ) {
						const size_t at = cursor.base + std::countr_zero( cursor.bits );
						cursor.bits &= cursor.bits - 1;
						if ( const auto resolved = cursor.resolve( at ) ) {
							++total;
							last = resolved->second;
						}
					}
				}
			} while ( cursor.advance() );
			return total + ( last < input.size() );
		}

		struct iterator;
		iterator begin() const { return iterator{ *this }; }
		constexpr std::default_sentinel_t end() const { return {}; }
	};

	template<typename C, codec::encoding E>
	struct lines<C, E>::iterator {
		using value_type       = utf_line<C>;
		using difference_type  = std::ptrdiff_t;
		using iterator_concept = std::input_iterator_tag;

		lines cursor;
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

namespace xstd {
	// Split raw encoded text, consuming CRLF as one terminator and never
	// adding an empty line after a trailing terminator. Offsets are in units.
	//
	template<typename Enc = void, String S>
	auto utf_lines( S&& input, line_ends ends ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		return impl::utf::lines::lines<string_unit_t<S>, E>{ string_view_t<S>{ input }, ends };
	}
}
