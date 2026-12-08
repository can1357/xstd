#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include "utf/codec.hpp"
#include "utf/kernel.hpp"
#include "utf/props_data.hpp"
#include "utf/simd.hpp"

namespace xstd::impl::utf::grapheme {
	using namespace props;

	// Code units consumed and terminal cells occupied by one scanned cluster.
	//
	struct cluster_scan {
		size_t units;
		size_t width;
	};

	FORCE_INLINE inline constexpr size_t width_value( uint8_t p ) { return ( p >> WIDTH_SHIFT ) & 3; }

	// Incremental UAX #29 state. The first codepoint supplies the cell width;
	// presentation selectors and Thai/Lao AM can change it.
	//
	struct cluster_state {
		size_t width;
		// The previous resulting width, or zero after a selector that changed nothing.
		size_t last_width;
		uint8_t prev;
		uint32_t prev_cp;
		uint8_t epic;
		uint8_t incb;
		bool ri_odd;

		FORCE_INLINE inline static cluster_state start( uint32_t cp0, uint8_t p0 ) {
			auto c0 = uint8_t( p0 & CB_MASK );
			auto w  = width_value( p0 );
			return { w, w, c0, cp0, uint8_t( ( p0 & EPIC_BIT ) != 0 ), uint8_t( c0 == CB_OTHER_INCB_CONSONANT ), c0 == CB_RI };
		}

		// Only Prepend can absorb printable ASCII (GB9b).
		//
		FORCE_INLINE inline constexpr bool joins_plain() const { return prev == CB_PREPEND; }

		FORCE_INLINE inline bool try_join( uint32_t cp, uint8_t p ) {
			auto c = uint8_t( p & CB_MASK );
			if ( prev == CB_CR || prev == CB_LF || prev == CB_CONTROL ) {
				// GB3/GB4: controls break except CR before LF.
				if ( prev != CB_CR || c != CB_LF )
					return false;
			} else {
				bool join;
				switch ( c ) {
					case CB_CR:
					case CB_LF:
					case CB_CONTROL: join = false; break;
					case CB_EXTEND:
					case CB_EXTEND_INCB_LINKER:
					case CB_ZWJ:
					case CB_SPACING_MARK: join = true; break;
					case CB_L:
					case CB_LV:
					case CB_LVT: join = prev == CB_PREPEND || prev == CB_L; break;
					case CB_V: join = prev == CB_PREPEND || prev == CB_L || prev == CB_LV || prev == CB_V; break;
					case CB_T: join = prev == CB_PREPEND || prev == CB_LV || prev == CB_V || prev == CB_LVT || prev == CB_T; break;
					case CB_RI: join = prev == CB_PREPEND || ( prev == CB_RI && ri_odd ); break;
					case CB_OTHER_INCB_CONSONANT: join = prev == CB_PREPEND || incb == 2; break;                       // GB9c
					default: join = prev == CB_PREPEND || ( prev == CB_ZWJ && epic == 2 && ( p & EPIC_BIT ) ); break;  // GB11
				}
				if ( !join )
					return false;
			}

			if ( c == CB_EXTEND || c == CB_EXTEND_INCB_LINKER ) {
				if ( epic != 1 )
					epic = 0;
			} else if ( c == CB_ZWJ ) {
				epic = epic == 1 ? 2 : 0;
			} else {
				epic = ( p & EPIC_BIT ) != 0;
			}
			if ( c == CB_OTHER_INCB_CONSONANT )
				incb = 1;
			else if ( c == CB_EXTEND_INCB_LINKER )
				incb = incb ? 2 : 0;
			else if ( !( p & INCB_EXTEND_BIT ) )
				incb = 0;
			ri_odd = c == CB_RI && !ri_odd;

			// last_width is either width or zero, so these changes stay within two cells.
			switch ( cp ) {
				case 0xfe0f:
					if ( last_width == 1 && props::is_emoji_presentation_base( prev_cp ) ) {
						++width;
						last_width = 2;
					} else
						last_width = 0;
					break;
				case 0xfe0e:
					if ( last_width == 2 && props::is_emoji_presentation_base( prev_cp ) ) {
						--width;
						last_width = 1;
					} else
						last_width = 0;
					break;
				default:
					if ( c == CB_SPACING_MARK && width_value( p ) && last_width == 1 ) {
						++width;
						last_width = 2;
					}
					break;
			}
			prev_cp = cp;
			prev    = c;
			return true;
		}

		FORCE_INLINE inline constexpr size_t finish() const { return width; }
	};

	// Scan the cluster at the head of a nonempty encoded slice. Inlining lets
	// counting callers drop width tracking and the unused result field.
	//
	template<codec::encoding E>
	FORCE_INLINE inline cluster_scan next_cluster( std::span<const typename E::unit> input ) {
		if constexpr ( !E::FOREIGN ) {
			uint32_t u0 = input.front();
			if ( u0 < 0x80 ) {
				if ( u0 == 0x0d )
					return { input.size() > 1 && input[ 1 ] == 0x0a ? 2u : 1u, 0 };
				if ( input.size() == 1 || input[ 1 ] < 0x80 )
					return { 1, size_t( u0 >= 0x20 && u0 <= 0x7e ) };
			}
		}
		auto rest  = input;
		auto cp0   = E::decode( rest );
		auto state = cluster_state::start( cp0, props::props( cp0 ) );
		while ( !rest.empty() ) {
			auto peek = rest;
			auto cp   = E::decode( peek );
			if ( !state.try_join( cp, props::props( cp ) ) )
				break;
			rest = peek;
		}
		return { input.size() - rest.size(), state.finish() };
	}

	// A false result proves a boundary regardless of earlier context.
	//
	FORCE_INLINE inline constexpr bool may_join( uint8_t a, uint8_t b ) {
		auto ca = a & CB_MASK;
		auto cb = b & CB_MASK;
		if ( ca == CB_CR || ca == CB_LF || ca == CB_CONTROL )
			return ca == CB_CR && cb == CB_LF;
		if ( cb == CB_CR || cb == CB_LF || cb == CB_CONTROL )
			return false;
		if ( cb == CB_EXTEND || cb == CB_EXTEND_INCB_LINKER || cb == CB_ZWJ || cb == CB_SPACING_MARK || ca == CB_PREPEND )
			return true;
		switch ( cb ) {
			case CB_L:
			case CB_LV:
			case CB_LVT: return ca == CB_L;
			case CB_V: return ca == CB_L || ca == CB_LV || ca == CB_V;
			case CB_T: return ca == CB_LV || ca == CB_V || ca == CB_LVT || ca == CB_T;
			case CB_RI: return ca == CB_RI;
			// GB9c requires the preceding codepoint to keep a linker chain open.
			case CB_OTHER_INCB_CONSONANT: return ca == CB_EXTEND_INCB_LINKER || ( ( a & INCB_EXTEND_BIT ) && ca != CB_OTHER_INCB_CONSONANT );
			default: return ca == CB_ZWJ && ( b & EPIC_BIT );
		}
	}

	// Scan backwards to a provable boundary and replay the forward scanner.
	// Malformed input may cut differently in the two directions.
	//
	template<codec::encoding E>
	inline cluster_scan prev_cluster( std::span<const typename E::unit> input ) {
		if constexpr ( !E::FOREIGN ) {
			uint32_t last = input.back();
			if ( last < 0x80 ) {
				uint32_t prev = input.size() > 1 ? input[ input.size() - 2 ] : 0x80;
				if ( last == 0x0a && prev == 0x0d )
					return { 2, 0 };
				if ( input.size() == 1 || prev < 0x80 )
					return { 1, size_t( last >= 0x20 && last <= 0x7e ) };
			}
		}
		auto back  = input;
		auto after = props::props( E::decode_back( back ) );
		while ( !back.empty() ) {
			auto peek = back;
			auto p    = props::props( E::decode_back( peek ) );
			if ( !may_join( p, after ) )
				break;
			back  = peek;
			after = p;
		}
		for ( size_t at = back.size();; ) {
			auto scan = next_cluster<E>( input.subspan( at ) );
			at += scan.units;
			if ( at == input.size() )
				return scan;
		}
	}

	// Count clusters, skipping printable ASCII runs in bulk.
	//
	template<codec::encoding E>
	NO_INLINE inline size_t cluster_count( std::span<const typename E::unit> rest ) {
		size_t count = 0;
		while ( !rest.empty() ) {
			if constexpr ( !E::FOREIGN ) {
				if ( uint32_t( rest.front() ) - 0x20u <= 0x5e ) {
					auto run = lane_ops::plain_prefix( rest );
					if ( run == rest.size() )
						return count + run;
					// The last unit may start a multi-codepoint cluster (e.g. a keycap).
					count += run - 1;
					rest = rest.subspan( run - 1 );
				}
			}
			auto scan = next_cluster<E>( rest );
			++count;
			rest = rest.subspan( scan.units );
		}
		return count;
	}

	template<typename E, typename C>
	FORCE_INLINE inline std::span<const typename E::unit> encoded_units( std::basic_string_view<C> view ) {
		return unit::as_units<typename E::unit>( std::span<const C>{ view.data(), view.size() } );
	}
}

namespace xstd::impl::utf::width {
	using namespace props;
	using grapheme::cluster_state;
	using grapheme::width_value;

	// Adjacent simple codepoints always break: GB9c needs a linker and GB11 a ZWJ.
	// What follows a simple run joins as if the last codepoint stood alone.
	//
	FORCE_INLINE inline constexpr size_t simple_cells( uint8_t p ) {
		switch ( p & CB_MASK ) {
			case CB_OTHER:
			case CB_OTHER_INCB_CONSONANT:
			case CB_LV:
			case CB_LVT: return width_value( p );
			default: return 0;
		}
	}

	template<bool Bounded>
	FORCE_INLINE inline bool commit_width( size_t& measured, size_t width, size_t max_width ) {
		if constexpr ( Bounded ) {
			if ( width > max_width - measured )
				return false;
		}
		measured += width;
		return true;
	}

	// Shared full and bounded scanner. Retain the rejected boundary codepoint
	// as the next base instead of decoding and loading its properties twice.
	//
	template<codec::encoding E, bool Bounded>
	inline std::optional<size_t> measure_width( std::span<const typename E::unit> rest, size_t max_width ) {
		size_t measured = 0;
	bulk:
		if constexpr ( !E::FOREIGN ) {
			auto window = rest.size();
			if constexpr ( Bounded ) {
				auto budget = max_width - measured;
				// Inspect at most budget + 1 plain units, without overflowing.
				if ( budget < window )
					window = budget + 1;
			}
			auto run = lane_ops::plain_prefix( rest.first( window ) );
			if ( run ) {
				// A non-ASCII successor may change the last ASCII unit's width.
				auto take = run - size_t( run < rest.size() && rest[ run ] >= 0x80 );
				if ( !commit_width<Bounded>( measured, take, max_width ) )
					return {};
				rest = rest.subspan( take );
			}
		}
		if ( rest.empty() )
			return measured;

		auto cp = E::decode( rest );
		auto p  = props::props( cp );
		cluster_state state;
		size_t cells = simple_cells( p );
		if ( !cells ) {
			state = cluster_state::start( cp, p );
			goto join;
		}
	simple_run:
		// The held codepoint is already simple. Its successor confirms the
		// boundary before we commit its width.
		for ( ;; ) {
			if ( rest.empty() ) {
				if ( !commit_width<Bounded>( measured, cells, max_width ) )
					return {};
				return measured;
			}
			auto peek = rest;
			auto next = E::decode( peek );
			if ( !E::FOREIGN && next - 0x20u <= 0x5e ) {
				if ( !commit_width<Bounded>( measured, cells, max_width ) )
					return {};
				goto bulk;
			}
			auto np         = props::props( next );
			auto next_cells = simple_cells( np );
			if ( !next_cells ) {
				state = cluster_state::start( cp, p );
				rest  = peek;
				if ( !state.try_join( next, np ) ) {
					if ( !commit_width<Bounded>( measured, state.finish(), max_width ) )
						return {};
					state = cluster_state::start( next, np );
				}
				break;
			}
			if ( !commit_width<Bounded>( measured, cells, max_width ) )
				return {};
			cp    = next;
			p     = np;
			cells = next_cells;
			rest  = peek;
		}
	join:
		for ( ;; ) {
			if ( rest.empty() ) {
				if ( !commit_width<Bounded>( measured, state.finish(), max_width ) )
					return {};
				return measured;
			}
			auto peek = rest;
			auto next = E::decode( peek );
			if ( !E::FOREIGN && next - 0x20u <= 0x5e && !state.joins_plain() ) {
				if ( !commit_width<Bounded>( measured, state.finish(), max_width ) )
					return {};
				goto bulk;
			}
			auto np = props::props( next );
			if ( state.try_join( next, np ) ) {
				rest = peek;
				continue;
			}
			if ( !commit_width<Bounded>( measured, state.finish(), max_width ) )
				return {};
			rest  = peek;
			cells = simple_cells( np );
			if ( cells ) {
				cp = next;
				p  = np;
				goto simple_run;
			}
			state = cluster_state::start( next, np );
		}
	}

	template<codec::encoding E>
	inline size_t width( std::span<const typename E::unit> input ) {
		return *measure_width<E, false>( input, 0 );
	}

	template<codec::encoding E>
	inline std::optional<size_t> width_within( std::span<const typename E::unit> input, size_t max_width ) {
		return measure_width<E, true>( input, max_width );
	}

	inline size_t width_char( uint32_t cp ) { return width_value( props::props( cp ) ); }

	inline size_t simple_width( uint32_t cp ) { return simple_cells( props::props( cp ) ); }

	inline bool is_emoji_presentation_base( uint32_t cp ) { return props::is_emoji_presentation_base( cp ); }

	inline constexpr size_t WIDE_RUN = 16;
	// Every codepoint in these ranges is simple and two cells wide.
	inline constexpr std::pair<uint16_t, uint16_t> WIDE_RANGES[] = {
		{ 0x3000, 0x3029 }, { 0x3400, 0x4dbf }, { 0x4e00, 0x9fff }, { 0xac00, 0xd7a3 }, { 0xff01, 0xff60 },
	};

	FORCE_INLINE inline size_t wide_run_48( const uint8_t* bytes, uint16_t ( &points )[ WIDE_RUN ] ) {
		auto [ leads, middles, tails ] = kernel::load_utf8_3x16( bytes );
		auto continuation              = []( xstd::simd::vec<uint8_t, WIDE_RUN> v ) { return ( v & uint8_t( 0xc0 ) ) == uint8_t( 0x80 ); };
		auto shaped                    = ( ( leads & uint8_t( 0xf0 ) ) == uint8_t( 0xe0 ) ) & continuation( middles ) & continuation( tails );
		auto decoded                   = kernel::decode_utf8_3x16( leads, middles, tails );
		xstd::simd::unchecked_store( decoded, points, decltype( decoded )::size() );
		using lanes = xstd::simd::vec<uint16_t, WIDE_RUN>;
		auto known  = lanes::mask_type{};
		for ( auto [ first, last ] : WIDE_RANGES )
			known = known | ( ( decoded - first ) <= uint16_t( last - first ) );
		auto unshaped = ( !shaped ).to_ullong();
		size_t run    = unshaped ? size_t( lsb( unshaped ) ) : WIDE_RUN;
		auto unknown  = ( !known ).to_ullong() & ( ( uint32_t( 1 ) << run ) - 1 );
		while ( unknown ) {
			auto lane = size_t( lsb( unknown ) );
			auto cp   = points[ lane ];
			if ( ( cp >= 0xd800 && cp <= 0xdfff ) || simple_width( cp ) != 2 )
				return lane;
			unknown &= unknown - 1;
		}
		return run;
	}

	NO_INLINE inline size_t wide_run_short( std::span<const uint8_t> bytes, uint16_t ( &points )[ WIDE_RUN ] ) {
		uint8_t padded[ 3 * WIDE_RUN ] = {};
		if ( !bytes.empty() )
			std::memcpy( padded, bytes.data(), bytes.size() );
		return wide_run_48( padded, points );
	}

	// Pass the address separately so GCC 14's AArch64 ld3 lowering doesn't
	// use a subregister of the packed span as the memory operand.
	inline size_t wide_run( const uint8_t* bytes, size_t size, uint16_t ( &points )[ WIDE_RUN ] ) {
		if ( size >= 3 * WIDE_RUN )
			return wide_run_48( bytes, points );
		return wide_run_short( { bytes, size }, points );
	}
}

namespace xstd {
	// A borrowed extended grapheme cluster and its terminal cell width.
	//
	template<typename C>
	struct grapheme {
		std::basic_string_view<C> units;  // Code units belonging to this cluster.
		size_t width = 0;                 // Terminal cells occupied.

		constexpr grapheme() = default;
		constexpr grapheme( std::basic_string_view<C> units, size_t width, bool foreign = false ) : units( units ), width( width ), foreign_( foreign ) {}

		// CRLF is one control cluster. Formats and combining marks are not
		// controls even when their width is zero.
		//
		bool is_control() const {
			if ( units.empty() )
				return false;
			auto rest = units;
			uint32_t cp;
			if constexpr ( sizeof( C ) == 1 )
				cp = codepoint_cvt<C>::decode( rest );
			else
				cp = foreign_ ? codepoint_cvt<C, true>::decode( rest ) : codepoint_cvt<C>::decode( rest );
			return cp <= 0x1f || ( cp >= 0x7f && cp <= 0x9f );
		}

	   private:
		bool foreign_ = false;
	};

	namespace impl::utf::grapheme {
		// The iterator holds a cursor copy, so range-for does not consume the range.
		//
		template<typename C, codec::encoding E, bool Indexed>
		class grapheme_range {
			using view_type = std::basic_string_view<C>;
			view_type rest_;
			struct no_offset {};
			[[no_unique_address]] std::conditional_t<Indexed, size_t, no_offset> offset_{};

		   public:
			using value_type = std::conditional_t<Indexed, std::pair<size_t, xstd::grapheme<C>>, xstd::grapheme<C>>;
			constexpr explicit grapheme_range( view_type text ) : rest_( text ) {}

			std::optional<value_type> next() {
				if ( rest_.empty() )
					return {};
				auto scan = next_cluster<E>( encoded_units<E>( rest_ ) );
				xstd::grapheme<C> item{ rest_.substr( 0, scan.units ), scan.width, E::FOREIGN };
				rest_.remove_prefix( scan.units );
				if constexpr ( Indexed ) {
					auto at = offset_;
					offset_ += scan.units;
					return value_type{ at, item };
				} else
					return item;
			}

			std::optional<value_type> next_back() {
				if ( rest_.empty() )
					return {};
				auto scan = prev_cluster<E>( encoded_units<E>( rest_ ) );
				auto at   = rest_.size() - scan.units;
				xstd::grapheme<C> item{ rest_.substr( at ), scan.width, E::FOREIGN };
				rest_.remove_suffix( scan.units );
				if constexpr ( Indexed )
					return value_type{ offset_ + at, item };
				else
					return item;
			}

			// The exact remaining length requires a counting scan.
			size_t size() const { return cluster_count<E>( encoded_units<E>( rest_ ) ); }
			size_t count() const { return size(); }
			std::pair<size_t, std::optional<size_t>> size_hint() const {
				auto len = size();
				return { len, len };
			}
			std::optional<value_type> last() const {
				auto copy = *this;
				return copy.next_back();
			}

			class iterator;
			iterator begin() const;
			constexpr std::default_sentinel_t end() const { return {}; }
		};

		template<typename C, codec::encoding E, bool Indexed>
		class grapheme_range<C, E, Indexed>::iterator {
			grapheme_range cursor_;
			std::optional<typename grapheme_range::value_type> current_;

		   public:
			using iterator_concept  = std::input_iterator_tag;
			using iterator_category = std::input_iterator_tag;
			using difference_type   = std::ptrdiff_t;
			using value_type        = typename grapheme_range::value_type;

			explicit iterator( grapheme_range cursor ) : cursor_( cursor ), current_( cursor_.next() ) {}
			const value_type& operator*() const { return *current_; }
			const value_type* operator->() const { return &*current_; }
			iterator& operator++() {
				current_ = cursor_.next();
				return *this;
			}
			void operator++( int ) { ++*this; }
			bool operator==( std::default_sentinel_t ) const { return !current_; }
		};

		template<typename C, codec::encoding E, bool Indexed>
		auto grapheme_range<C, E, Indexed>::begin() const -> iterator {
			return iterator{ *this };
		}
	}

	// Borrow the extended grapheme clusters of an encoded string without allocating.
	//
	template<typename Enc = void, String S>
	FORCE_INLINE inline constexpr auto utf_graphemes( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		return impl::utf::grapheme::grapheme_range<string_unit_t<S>, E, false>{ string_view_t<S>{ text } };
	}

	// As above, with offsets in the original input's code units.
	//
	template<typename Enc = void, String S>
	FORCE_INLINE inline constexpr auto utf_grapheme_indices( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		return impl::utf::grapheme::grapheme_range<string_unit_t<S>, E, true>{ string_view_t<S>{ text } };
	}

	// An incremental cluster for inputs that cannot be rescanned.
	//
	class grapheme_cluster {
		impl::utf::grapheme::cluster_state state_;

	   public:
		explicit grapheme_cluster( uint32_t cp ) : state_( impl::utf::grapheme::cluster_state::start( cp, impl::utf::props::props( cp ) ) ) {}

		// Rejecting a codepoint leaves this cluster unchanged.
		bool push( uint32_t cp ) { return state_.try_join( cp, impl::utf::props::props( cp ) ); }

		// Whether any simple character could still join: Prepend, Hangul L,
		// an open InCB linker chain or an emoji ZWJ chain.
		constexpr bool joins_simple() const {
			using namespace impl::utf::props;
			return state_.prev == CB_PREPEND || state_.prev == CB_L || state_.incb == 2 || ( state_.prev == CB_ZWJ && state_.epic == 2 );
		}

		constexpr size_t width() const { return state_.finish(); }
	};

	// Visible width in terminal cells without ANSI interpretation. Controls
	// (including tabs) take no cells; expand tabs first if tab stops matter.
	//
	template<typename Enc = void, String S>
	inline size_t utf_width( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		return impl::utf::width::width<E>( impl::utf::grapheme::encoded_units<E>( string_view_t<S>{ text } ) );
	}

	// Stops when the first cluster proves the width exceeds the limit.
	// Zero-width clusters are still scanned at the limit.
	//
	template<typename Enc = void, String S>
	inline std::optional<size_t> utf_width_within( S&& text, size_t max_width ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		return impl::utf::width::width_within<E>( impl::utf::grapheme::encoded_units<E>( string_view_t<S>{ text } ), max_width );
	}

	// Standalone cell width, before grapheme presentation adjustments. Wide
	// and fullwidth characters, emoji with emoji presentation, and regional
	// indicators take two cells. Marks, controls, formats, default-ignorables,
	// surrogates, and noncharacters take zero; everything else takes one.
	//
	inline size_t char_width( uint32_t cp ) { return impl::utf::width::width_char( cp ); }

	// Width when the codepoint takes cells and always breaks between simple
	// neighbors; zero otherwise (such as marks, controls, or regional indicators).
	inline size_t simple_width( uint32_t cp ) { return impl::utf::width::simple_width( cp ); }

	// Whether a variation selector switches this base between text and emoji.
	inline bool is_emoji_presentation_base( uint32_t cp ) { return impl::utf::width::is_emoji_presentation_base( cp ); }

	inline constexpr size_t utf8_wide_run_max = impl::utf::width::WIDE_RUN;

	// Decode the leading simple two-cell, three-byte characters into points.
	// A malformed sequence or any other character ends the run.
	FORCE_INLINE inline size_t utf8_wide_run( std::span<const uint8_t> bytes, uint16_t ( &points )[ utf8_wide_run_max ] ) { return impl::utf::width::wide_run( bytes.data(), bytes.size(), points ); }
}
