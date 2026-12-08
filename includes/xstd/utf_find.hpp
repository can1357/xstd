#pragma once
#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include "utf/codec.hpp"
#include "utf/simd.hpp"

// Muła's SIMD filter probes the first unit and the last unit distinct from it,
// then verifies only the surviving positions. Each mask covers 64 starts.
// Matching neither decodes nor normalizes the input: even a partial sequence
// can match if the units agree. Caseless search folds only ASCII letters.
// Time is O(n + c*m) for n haystack units, m needle units and c candidates.
//
namespace xstd::impl::utf::find {
	using lane_ops::BLOCK;

	// Per-width operations for the two-probe SIMD filter.
	//
	template<unit::code_unit L>
	struct lane {
		template<bool Fold>
		FORCE_INLINE static inline uint64_t pair_bits( xstd::simd::vec<L, BLOCK> x, std::array<L, 2> a, xstd::simd::vec<L, BLOCK> y, std::array<L, 2> b, bool single ) {
			// A distance is zero exactly when its lane matches either alternative.
			//
			auto distance = []( xstd::simd::vec<L, BLOCK> v, std::array<L, 2> units ) {
				auto d = v ^ units[ 0 ];
				if constexpr ( Fold )
					return xstd::simd::min( d, v ^ units[ 1 ] );
				else
					return d;
			};
			auto misses = distance( x, a );
			if ( !single )
				misses |= distance( y, b );
			return lane_ops::bits64( misses, []( auto v ) { return v == L{ 0 }; } );
		}

		template<typename Abi>
		FORCE_INLINE static inline xstd::simd::basic_vec<L, Abi> swap_lanes( xstd::simd::basic_vec<L, Abi> v ) {
			return unit::swap_bytes( v );
		}
	};

	// The two filter probes, in raw (possibly foreign) byte order.
	//
	struct probe {
		size_t k;
		std::array<uint32_t, 2> a, b;
		bool exact;
	};

	template<typename L, bool Foreign>
	FORCE_INLINE inline uint32_t value( L u ) {
		if constexpr ( Foreign )
			u = unit::swap_bytes( u );
		return unit::to_u32( u );
	}

	template<typename L, bool Foreign, bool Fold>
	FORCE_INLINE inline std::array<uint32_t, 2> alternatives( L u ) {
		if constexpr ( !Fold ) {
			return { unit::to_u32( u ), unit::to_u32( u ) };
		} else {
			const auto v = value<L, Foreign>( u );
			auto raw     = []( uint32_t x ) { return value<L, Foreign>( unit::from_u32<L>( x ) ); };
			return { raw( unit::fold_case_scalar( v, 'A' ) ), raw( unit::fold_case_scalar( v, 'a' ) ) };
		}
	}

	template<typename L, bool Foreign, bool Fold>
	FORCE_INLINE inline struct probe probe( std::span<const L> needle ) {
		auto key = []( L u ) {
			if constexpr ( Fold )
				return unit::fold_case_scalar( value<L, Foreign>( u ), 'A' );
			else
				return unit::to_u32( u );
		};
		const auto first = key( needle.front() );
		// Prefer the last unit that differs from the first; distinct probes reject more candidates.
		//
		size_t k = needle.size() - 1;
		while ( k != 0 && key( needle[ k ] ) == first )
			--k;
		if ( k == 0 )
			k = needle.size() - 1;
		return { k, alternatives<L, Foreign, Fold>( needle.front() ), alternatives<L, Foreign, Fold>( needle[ k ] ), needle.size() <= 2 };
	}

	template<typename L>
	FORCE_INLINE inline std::array<L, 2> lanes( std::array<uint32_t, 2> raw ) {
		return { unit::from_u32<L>( raw[ 0 ] ), unit::from_u32<L>( raw[ 1 ] ) };
	}

	// Both unaligned reads are in bounds: at + p.k + BLOCK <= hay.size().
	//
	template<typename L, bool Fold>
	FORCE_INLINE inline uint64_t block( std::span<const L> hay, const struct probe& p, size_t at ) {
		const auto x = xstd::simd::unchecked_load<xstd::simd::vec<L, BLOCK>>( hay.data() + at, BLOCK );
		const auto y = p.k == 0 ? x : xstd::simd::unchecked_load<xstd::simd::vec<L, BLOCK>>( hay.data() + at + p.k, BLOCK );
		return lane<L>::template pair_bits<Fold>( x, lanes<L>( p.a ), y, lanes<L>( p.b ), p.k == 0 );
	}

	template<typename L>
	FORCE_INLINE inline xstd::simd::vec<L, BLOCK> padded( std::span<const L> hay, size_t at ) {
		const auto count = std::min( hay.size() - at, BLOCK );
		std::array<L, BLOCK> data{};
		std::memcpy( data.data(), hay.data() + at, count * sizeof( L ) );
		return xstd::simd::unchecked_load<xstd::simd::vec<L, BLOCK>>( data );
	}

	// For very short windows the scalar loop costs less than padding two blocks.
	//
	inline constexpr size_t SCALAR_POSITIONS = 32;
	template<typename L, bool Fold>
	NO_INLINE inline uint64_t short_window( std::span<const L> hay, size_t npos, const struct probe& p, size_t at ) {
		const auto count      = npos - at;
		const auto [ a0, a1 ] = lanes<L>( p.a );
		const auto [ b0, b1 ] = lanes<L>( p.b );
		if ( count <= SCALAR_POSITIONS ) {
			const auto* xs = hay.data() + at;
			const auto* ys = xs + p.k;
			uint64_t bits  = 0;
			for ( size_t i = 0; i != count; ++i ) {
				const auto x = xs[ i ], y = ys[ i ];
				const bool hit = ( ( x == a0 ) | ( Fold & ( x == a1 ) ) ) & ( ( y == b0 ) | ( Fold & ( y == b1 ) ) );
				bits |= uint64_t( hit ) << i;
			}
			return bits;
		}
		const auto x = padded( hay, at );
		const auto y = p.k == 0 ? x : padded( hay, at + p.k );
		// Zero padding can match a NUL probe; clip to real positions.
		//
		return lane<L>::template pair_bits<Fold>( x, { a0, a1 }, y, { b0, b1 }, p.k == 0 ) & lane_ops::low_bits( count );
	}

	// Candidate bits clipped to valid start positions. Bit i is position at + i.
	//
	template<typename L, bool Fold>
	FORCE_INLINE inline uint64_t window( std::span<const L> hay, size_t npos, const struct probe& p, size_t at ) {
		if ( npos - at >= BLOCK )
			return block<L, Fold>( hay, p, at );
		if ( npos >= BLOCK ) {
			const auto base = npos - BLOCK;
			return block<L, Fold>( hay, p, base ) >> ( at - base );
		}
		return short_window<L, Fold>( hay, npos, p, at );
	}

	// ASCII-caseless equality of two same-length unit runs.
	//
	template<typename L, bool Foreign>
	FORCE_INLINE inline bool eq_fold( std::span<const L> a, std::span<const L> b ) {
		constexpr size_t N = 16;
		if constexpr ( !Foreign ) {
			return lane_ops::raw_eq_ignore_ascii_case<L, N>( a, b );
		} else {
			const auto len = a.size();
			if ( len < N ) {
				return std::equal( a.begin(), a.end(), b.begin(), []( L x, L y ) { return unit::fold_case_scalar( value<L, true>( x ), 'A' ) == unit::fold_case_scalar( value<L, true>( y ), 'A' ); } );
			}
			auto fold = []( const L* p ) { return unit::fold_case( lane<L>::swap_lanes( xstd::simd::unchecked_load<xstd::simd::vec<L, N>>( p, N ) ), 'A' ); };
			size_t i  = 0;
			for ( ;; ) {
				if ( !xstd::simd::all_of( fold( a.data() + i ) == fold( b.data() + i ) ) )
					return false;
				i += N;
				if ( len - i < N ) {
					if ( i == len )
						return true;
					i = len - N;  // Overlapped tail window.
				}
			}
		}
	}

	inline constexpr size_t SHORT_NEEDLE = 16;
	template<typename L, bool Foreign, bool Fold>
	FORCE_INLINE inline bool verify( std::span<const L> hay, std::span<const L> needle, const struct probe& p, size_t pos ) {
		if ( p.exact )
			return true;
		const auto at = hay.subspan( pos, needle.size() );
		if constexpr ( Fold ) {
			return eq_fold<L, Foreign>( at, needle );
		} else {
			// Short candidates usually fail within their first few units.
			//
			if ( needle.size() <= SHORT_NEEDLE ) {
				for ( size_t i = 0; i != needle.size(); ++i ) {
					if ( at[ i ] != needle[ i ] )
						return false;
				}
				return true;
			}
			// Match Rust's integer-slice equality: use the platform byte comparison.
			//
			return std::memcmp( at.data(), needle.data(), needle.size_bytes() ) == 0;
		}
	}

	FORCE_INLINE inline constexpr size_t positions( size_t len, size_t m ) { return m > len ? 0 : len - m + 1; }

	template<typename L, bool Foreign, bool Fold>
	inline std::optional<size_t> find_impl( std::span<const L> hay, std::span<const L> needle ) {
		if ( needle.empty() )
			return 0;
		const auto npos = positions( hay.size(), needle.size() );
		const auto p    = probe<L, Foreign, Fold>( needle );
		for ( size_t at = 0; at < npos; at += BLOCK ) {
			for ( auto bits = window<L, Fold>( hay, npos, p, at ); bits != 0; bits &= bits - 1 ) {
				const auto pos = at + lsb( bits );
				if ( verify<L, Foreign, Fold>( hay, needle, p, pos ) )
					return pos;
			}
		}
		return std::nullopt;
	}

	template<typename L, bool Foreign, bool Fold>
	inline std::optional<size_t> rfind_impl( std::span<const L> hay, std::span<const L> needle ) {
		if ( needle.empty() )
			return hay.size();
		const auto npos = positions( hay.size(), needle.size() );
		const auto p    = probe<L, Foreign, Fold>( needle );
		for ( size_t hi = npos; hi != 0; ) {
			const auto base = hi > BLOCK ? hi - BLOCK : 0;
			auto bits       = window<L, Fold>( hay, npos, p, base ) & lane_ops::low_bits( hi - base );
			while ( bits != 0 ) {
				const auto top = msb( bits );
				const auto pos = base + top;
				if ( verify<L, Foreign, Fold>( hay, needle, p, pos ) )
					return pos;
				bits ^= uint64_t{ 1 } << top;
			}
			hi = base;
		}
		return std::nullopt;
	}

	template<codec::encoding E>
	FORCE_INLINE inline constexpr bool swapped( bool fold ) {
		return fold && E::FOREIGN;
	}

	// Descriptors already carry the concrete unit type, so no kind switch is needed.
	//
	template<codec::encoding E>
	using unit_span = std::span<const typename E::unit>;

	template<codec::encoding E>
	inline auto find( unit_span<E> hay, unit_span<E> needle ) {
		return find_impl<typename E::unit, swapped<E>( false ), false>( hay, needle );
	}
	template<codec::encoding E>
	inline auto rfind( unit_span<E> hay, unit_span<E> needle ) {
		return rfind_impl<typename E::unit, swapped<E>( false ), false>( hay, needle );
	}
	template<codec::encoding E>
	inline auto find_ignore_ascii_case( unit_span<E> hay, unit_span<E> needle ) {
		return find_impl<typename E::unit, swapped<E>( true ), true>( hay, needle );
	}
	template<codec::encoding E>
	inline auto rfind_ignore_ascii_case( unit_span<E> hay, unit_span<E> needle ) {
		return rfind_impl<typename E::unit, swapped<E>( true ), true>( hay, needle );
	}

	// Probe selection in the common haystack/needle calling shape.
	//
	template<typename L, bool Foreign, bool Fold>
	FORCE_INLINE inline struct probe probe_of( std::span<const L>, std::span<const L> needle ) {
		return probe<L, Foreign, Fold>( needle );
	}

	struct cursor {
		struct probe probe;
		size_t npos;
		size_t block  = 0;
		uint64_t bits = 0;
		size_t next   = 0;
	};

	template<typename L, bool Foreign, bool Fold>
	FORCE_INLINE inline std::optional<size_t> iter_next( std::span<const L> hay, std::span<const L> needle, cursor& c ) {
		for ( ;; ) {
			while ( c.bits != 0 ) {
				const auto pos = c.block + lsb( c.bits );
				c.bits &= c.bits - 1;
				if ( verify<L, Foreign, Fold>( hay, needle, c.probe, pos ) ) {
					// Skip candidates inside the match, including unscanned positions.
					//
					const auto skip = pos + needle.size() - c.block;
					if ( skip >= BLOCK ) {
						c.bits = 0;
						c.next = pos + needle.size();
					} else {
						c.bits &= ~uint64_t{ 0 } << skip;
					}
					return pos;
				}
			}
			if ( c.next >= c.npos )
				return std::nullopt;
			c.block = c.next;
			c.bits  = window<L, Fold>( hay, c.npos, c.probe, c.next );
			c.next += BLOCK;
		}
	}

	// A borrowed, copyable scan. Each call resumes from the remaining candidates in its block.
	//
	template<codec::encoding E>
	class find_iter {
		using L = typename E::unit;
		unit_span<E> haystack, needle;
		bool fold;
		struct cursor cursor;
		using probe_type = struct probe;

	   public:
		find_iter( unit_span<E> hay, unit_span<E> needle, bool fold )
			: haystack( hay ),
			  needle( needle ),
			  fold( fold ),
			  cursor{ needle.empty() ? probe_type{ 0, {}, {}, true }
					  : fold         ? probe_of<L, swapped<E>( true ), true>( hay, needle )
									 : probe_of<L, false, false>( hay, needle ),
					  positions( hay.size(), needle.size() ) } {}

		std::optional<size_t> next() {
			if ( needle.empty() ) {
				if ( cursor.next >= cursor.npos )
					return std::nullopt;
				return cursor.next++;
			}
			if ( fold )
				return iter_next<L, swapped<E>( true ), true>( haystack, needle, cursor );
			return iter_next<L, false, false>( haystack, needle, cursor );
		}

		std::pair<size_t, std::optional<size_t>> size_hint() const {
			const auto rest = cursor.npos > cursor.next ? cursor.npos - cursor.next : 0;
			if ( needle.empty() )
				return { rest, rest };
			return { 0, rest + popcnt( cursor.bits ) };
		}

		class iterator {
			find_iter* scan = nullptr;
			std::optional<size_t> current;

		   public:
			using value_type       = size_t;
			using difference_type  = std::ptrdiff_t;
			using iterator_concept = std::input_iterator_tag;

			iterator() = default;
			explicit iterator( find_iter& scan ) : scan( &scan ), current( scan.next() ) {}
			size_t operator*() const { return *current; }
			iterator& operator++() {
				current = scan->next();
				return *this;
			}
			void operator++( int ) { ++*this; }
			bool operator==( std::default_sentinel_t ) const { return !current; }
		};

		iterator begin() { return iterator{ *this }; }
		std::default_sentinel_t end() const { return {}; }
	};

	template<codec::encoding E>
	inline auto find_iter_ignore_ascii_case( unit_span<E> hay, unit_span<E> needle ) {
		return find_iter<E>{ hay, needle, true };
	}

	template<codec::encoding E, String S>
	FORCE_INLINE inline unit_span<E> view_units( S&& text ) {
		static_assert( sizeof( string_unit_t<S> ) == sizeof( typename E::unit ), "substring search requires matching code-unit widths" );
		const string_view_t<S> view{ text };
		return unit::as_units<typename E::unit>( std::span{ view.data(), view.size() } );
	}
}

namespace xstd {
	// First raw code-unit match, or npos. An empty needle matches at zero.
	//
	template<typename Enc = void, String S1, String S2>
	inline size_t utf_find( S1&& haystack, S2&& needle ) {
		namespace f = impl::utf::find;
		using E     = typename utf_encoding_for<Enc, S1>::encoding;
		return f::find<E>( f::view_units<E>( haystack ), f::view_units<E>( needle ) ).value_or( std::string::npos );
	}

	// Last raw code-unit match, or npos. An empty needle matches at haystack.size().
	//
	template<typename Enc = void, String S1, String S2>
	inline size_t utf_rfind( S1&& haystack, S2&& needle ) {
		namespace f = impl::utf::find;
		using E     = typename utf_encoding_for<Enc, S1>::encoding;
		return f::rfind<E>( f::view_units<E>( haystack ), f::view_units<E>( needle ) ).value_or( std::string::npos );
	}

	// First match after folding ASCII letters on both sides. Every other unit compares exactly.
	// Foreign-endian units are interpreted in native order for the fold.
	//
	template<typename Enc = void, String S1, String S2>
	inline size_t utf_ifind( S1&& haystack, S2&& needle ) {
		namespace f = impl::utf::find;
		using E     = typename utf_encoding_for<Enc, S1>::encoding;
		return f::find_ignore_ascii_case<E>( f::view_units<E>( haystack ), f::view_units<E>( needle ) ).value_or( std::string::npos );
	}

	// Last match under the same ASCII-only fold as utf_ifind.
	//
	template<typename Enc = void, String S1, String S2>
	inline size_t utf_irfind( S1&& haystack, S2&& needle ) {
		namespace f = impl::utf::find;
		using E     = typename utf_encoding_for<Enc, S1>::encoding;
		return f::rfind_ignore_ascii_case<E>( f::view_units<E>( haystack ), f::view_units<E>( needle ) ).value_or( std::string::npos );
	}

	// Borrows both strings; yields non-overlapping offsets left to right.
	// Resumes from the current block's candidates rather than scanning them again.
	// An empty needle yields every offset from zero through haystack.size().
	//
	template<typename Enc = void, String S1, String S2>
	inline auto utf_find_all( S1&& haystack, S2&& needle ) {
		namespace f = impl::utf::find;
		using E     = typename utf_encoding_for<Enc, S1>::encoding;
		return f::find_iter<E>{ f::view_units<E>( haystack ), f::view_units<E>( needle ), false };
	}

	// Like utf_find_all, but folds ASCII case without copying either input.
	//
	template<typename Enc = void, String S1, String S2>
	inline auto utf_ifind_all( S1&& haystack, S2&& needle ) {
		namespace f = impl::utf::find;
		using E     = typename utf_encoding_for<Enc, S1>::encoding;
		return f::find_iter_ignore_ascii_case<E>( f::view_units<E>( haystack ), f::view_units<E>( needle ) );
	}
}
