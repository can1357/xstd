#pragma once
#include "grapheme.hpp"
#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace xstd::impl::utf::truncate {
	// Keep the plain scan bounded to one unit beyond the remaining budget.
	//
	inline size_t plain_window( size_t remaining, size_t budget ) { return budget < remaining ? budget + 1 : remaining; }

	template<typename E>
	inline std::pair<std::span<const typename E::unit>, size_t> truncate_measured( std::span<const typename E::unit> input, size_t max_width ) {
		size_t width = 0, pos = 0;
		while ( pos != input.size() ) {
			if constexpr ( !E::FOREIGN ) {
				const auto remaining = input.subspan( pos );
				const size_t budget  = max_width - width;
				const size_t run     = lane_ops::plain_prefix( remaining.first( plain_window( remaining.size(), budget ) ) );
				if ( run ) {
					if ( run == remaining.size() ) {
						const size_t take = std::min( run, budget );
						return { input.first( pos + take ), width + take };
					}
					// Hold back the last plain unit: the following codepoint may join it.
					pos += run - 1;
					width += run - 1;
				}
			}
			const auto scan = grapheme::next_cluster<E>( input.subspan( pos ) );
			if ( scan.width > max_width - width )
				return { input.first( pos ), width };
			pos += scan.units;
			width += scan.width;
		}
		return { input, width };
	}

	template<typename E>
	inline auto truncate( std::span<const typename E::unit> input, size_t max_width ) {
		return truncate_measured<E>( input, max_width ).first;
	}

	template<typename E>
	inline std::pair<std::span<const typename E::unit>, size_t> skip_columns( std::span<const typename E::unit> input, size_t columns ) {
		if ( !columns )
			return { input, 0 };
		size_t width = 0, pos = 0;
		while ( pos != input.size() ) {
			if ( width >= columns ) {
				const auto scan = grapheme::next_cluster<E>( input.subspan( pos ) );
				if ( scan.width )
					break;
				pos += scan.units;
				continue;
			}
			if constexpr ( !E::FOREIGN ) {
				const auto remaining = input.subspan( pos );
				const size_t budget  = columns - width;
				const size_t run     = lane_ops::plain_prefix( remaining.first( plain_window( remaining.size(), budget ) ) );
				if ( run ) {
					const size_t safe = run - ( run < remaining.size() );
					const size_t take = std::min( safe, budget );
					pos += take;
					width += take;
					if ( take < safe || pos == input.size() )
						break;
					if ( width >= columns )
						continue;
				}
			}
			const auto scan = grapheme::next_cluster<E>( input.subspan( pos ) );
			pos += scan.units;
			width += scan.width;
		}
		return { input.subspan( pos ), width };
	}
}

namespace xstd::impl::utf::wrap {
	template<typename E>
	FORCE_INLINE inline typename E::unit unit_of( uint8_t ascii ) {
		auto u = unit::from_u32<typename E::unit>( ascii );
		if constexpr ( E::FOREIGN )
			return unit::swap_bytes( u );
		return u;
	}

	// The last ASCII unit before non-ASCII may start a multi-unit cluster.
	//
	template<typename E>
	FORCE_INLINE inline std::optional<uint32_t> plain_ascii( std::span<const typename E::unit> input, size_t pos ) {
		const auto native = []( auto u ) {
			if constexpr ( E::FOREIGN )
				u = unit::swap_bytes( u );
			return unit::to_u32( u );
		};
		const auto u = native( input[ pos ] );
		if ( u < 0x80 && ( pos + 1 == input.size() || native( input[ pos + 1 ] ) < 0x80 ) )
			return u;
		return std::nullopt;
	}

	template<typename E>
	FORCE_INLINE inline size_t skip_breaking_spaces( std::span<const typename E::unit> input, size_t pos, typename E::unit space ) {
		while ( pos < input.size() ) {
			if ( plain_ascii<E>( input, pos ) != ' ' ) {
				const auto scan = grapheme::next_cluster<E>( input.subspan( pos ) );
				if ( scan.units != 1 || input[ pos ] != space )
					break;
			}
			++pos;
		}
		return pos;
	}

	template<typename E>
	struct wrapped_line {
		std::span<const typename E::unit> units;
		size_t at;
		size_t width;
	};

	template<typename Cursor>
	class line_iterator {
		using item = typename decltype( std::declval<Cursor&>().next() )::value_type;
		Cursor cursor;
		std::optional<item> current;

	   public:
		using value_type       = item;
		using difference_type  = ptrdiff_t;
		using iterator_concept = std::input_iterator_tag;

		explicit line_iterator( Cursor state ) : cursor( state ), current( cursor.next() ) {}
		const item& operator*() const { return *current; }
		line_iterator& operator++() {
			current = cursor.next();
			return *this;
		}
		void operator++( int ) { ++*this; }
		bool operator==( std::default_sentinel_t ) const { return !current; }
	};

	template<typename E>
	struct wrapped_measured {
		std::span<const typename E::unit> rest;
		size_t max_width;
		size_t at = 0;
		bool done = false;

		std::optional<wrapped_line<E>> next() {
			if ( done )
				return std::nullopt;
			const auto s        = rest;
			const auto start_at = at;
			const auto space = unit_of<E>( ' ' ), lf = unit_of<E>( '\n' ), cr = unit_of<E>( '\r' );
			size_t pos = 0, width = 0;
			// Track trailing spaces by cluster boundary, not by inspecting the last unit.
			std::optional<std::pair<size_t, size_t>> candidate, trail;
			const auto emit = [ & ]( size_t end, size_t line_width, size_t consumed ) {
				rest = s.subspan( consumed );
				at += consumed;
				return wrapped_line<E>{ s.first( end ), start_at, line_width };
			};
			const auto soft_break = [ & ] {
				const auto [ cut, line_width ] = *candidate;
				return emit( cut, line_width, skip_breaking_spaces<E>( s, cut, space ) );
			};
			const auto hard_break = [ & ]( size_t consumed ) {
				const auto [ end, line_width ] = trail.value_or( std::pair{ pos, width } );
				return emit( end, line_width, consumed );
			};
			const auto sat_add        = []( size_t a, size_t b ) { return a + std::min( b, std::numeric_limits<size_t>::max() - a ); };
			const auto printable_word = []( auto ascii ) { return ascii >= 0x21 && ascii <= 0x7e; };
			for ( ;; ) {
				if ( pos == s.size() ) {
					done                           = true;
					const auto [ end, line_width ] = trail.value_or( std::pair{ pos, width } );
					return wrapped_line<E>{ s.first( end ), at, line_width };
				}
				if ( const auto ascii = plain_ascii<E>( s, pos ) ) {
					if ( *ascii == '\n' || *ascii == '\r' )
						return hard_break( pos + ( *ascii == '\r' && pos + 1 < s.size() && s[ pos + 1 ] == lf ? 2 : 1 ) );
					if ( *ascii == ' ' ) {
						const size_t start = pos;
						do {
							++pos;
						} while ( pos < s.size() && plain_ascii<E>( s, pos ) == ' ' );
						const size_t cells = pos - start;
						if ( !trail )
							candidate = trail = std::pair{ start, width };
						if ( sat_add( width, cells ) > max_width && ( start > 0 || cells > 1 ) )
							return soft_break();
						width = sat_add( width, cells );
						continue;
					}
					trail.reset();
					if ( printable_word( *ascii ) ) {
						const size_t start = pos;
						do {
							++pos;
						} while ( pos < s.size() && printable_word( plain_ascii<E>( s, pos ).value_or( 0 ) ) );
						const size_t cells = pos - start;
						if ( sat_add( width, cells ) > max_width ) {
							const size_t budget = max_width - std::min( max_width, width );
							if ( start > 0 ) {
								if ( candidate )
									return soft_break();
								return emit( start + budget, width + budget, start + budget );
							}
							const size_t take = std::max<size_t>( budget, 1 );
							if ( take < cells )
								return emit( start + take, sat_add( width, take ), start + take );
						}
						width = sat_add( width, cells );
						continue;
					}
					// Other ASCII controls and DEL occupy zero cells.
					while ( ++pos < s.size() ) {
						const auto u = plain_ascii<E>( s, pos );
						if ( !u || *u == ' ' || *u == '\n' || *u == '\r' || printable_word( *u ) )
							break;
					}
					continue;
				}

				const auto scan  = grapheme::next_cluster<E>( s.subspan( pos ) );
				const auto first = s[ pos ];
				if ( first == lf || first == cr )
					return hard_break( pos + scan.units );
				if ( scan.units == 1 && first == space ) {
					if ( !trail )
						candidate = trail = std::pair{ pos, width };
				} else {
					trail.reset();
				}
				if ( sat_add( width, scan.width ) > max_width && pos > 0 ) {
					if ( candidate )
						return soft_break();
					return emit( pos, width, pos );
				}
				pos += scan.units;
				width = sat_add( width, scan.width );
			}
		}

		constexpr std::pair<size_t, std::optional<size_t>> size_hint() const { return { !done, rest.size() + 1 }; }
		auto begin() const { return line_iterator{ *this }; }
		std::default_sentinel_t end() const { return {}; }
	};

	template<typename E>
	struct wrapped {
		wrapped_measured<E> inner;
		std::optional<std::span<const typename E::unit>> next() {
			if ( auto line = inner.next() )
				return line->units;
			return std::nullopt;
		}
		constexpr auto size_hint() const { return inner.size_hint(); }
		auto begin() const { return line_iterator{ *this }; }
		std::default_sentinel_t end() const { return {}; }
	};

	template<typename E>
	constexpr wrapped_measured<E> wrap_measured( std::span<const typename E::unit> input, size_t max_width ) {
		return { input, max_width };
	}

	template<typename E>
	constexpr wrapped<E> wrap( std::span<const typename E::unit> input, size_t max_width ) {
		return { wrap_measured<E>( input, max_width ) };
	}
}

namespace xstd::impl::utf::strip {
	inline constexpr uint32_t ESC = 0x1b, BEL = 0x07, DCS = 0x90, SOS = 0x98, CSI = 0x9b, ST = 0x9c, OSC = 0x9d, PM = 0x9e, APC = 0x9f;

	FORCE_INLINE inline constexpr bool is_introducer( uint32_t c ) { return c == ESC || c == DCS || c == SOS || c == CSI || c == OSC || c == PM || c == APC; }

	template<typename U, size_t N, typename Locate, typename Candidate>
	FORCE_INLINE inline size_t find_vectorized( std::span<const U> input, size_t at, Locate locate, Candidate is_candidate ) {
		using V = xstd::simd::vec<U, N>;
		while ( input.size() - at >= N * 4 ) {
			if ( auto found = locate( xstd::simd::unchecked_load<V>( input.data() + at, V::size() ) ) )
				return at + *found;
			if ( auto found = locate( xstd::simd::unchecked_load<V>( input.data() + at + N, V::size() ) ) )
				return at + N + *found;
			if ( auto found = locate( xstd::simd::unchecked_load<V>( input.data() + at + N * 2, V::size() ) ) )
				return at + N * 2 + *found;
			if ( auto found = locate( xstd::simd::unchecked_load<V>( input.data() + at + N * 3, V::size() ) ) )
				return at + N * 3 + *found;
			at += N * 4;
		}
		while ( input.size() - at >= N ) {
			if ( auto found = locate( xstd::simd::unchecked_load<V>( input.data() + at, V::size() ) ) )
				return at + *found;
			at += N;
		}
		while ( at < input.size() && !is_candidate( input[ at ] ) )
			++at;
		return at;
	}

	template<typename Abi>
	FORCE_INLINE inline std::optional<size_t> escape_mask_u8( xstd::simd::basic_vec<uint8_t, Abi> chunk ) {
		// The scalar state machine refines C2 false positives from the SIMD scan.
		//
		const auto matches = ( chunk == uint8_t( ESC ) ) | ( chunk == uint8_t( 0xc2 ) );
		if ( xstd::simd::none_of( matches ) )
			return std::nullopt;
		return lsb( matches.to_ullong() );
	}

	template<bool Foreign, typename U, typename Abi>
	FORCE_INLINE inline std::optional<size_t> escape_mask( xstd::simd::basic_vec<U, Abi> chunk ) {
		if constexpr ( Foreign )
			chunk = unit::swap_bytes( chunk );
		// Cheap broad comparison before checking the exact introducers.
		if ( xstd::simd::none_of( ( ( chunk & U( ~0x8f ) ) == U( 0x10 ) ) ) )
			return std::nullopt;
		const auto exact = ( chunk == U( ESC ) ) | ( chunk == U( DCS ) ) | ( chunk == U( SOS ) ) | ( chunk == U( CSI ) ) | ( chunk == U( OSC ) ) | ( chunk == U( PM ) ) | ( chunk == U( APC ) );
		const auto bits  = exact.to_ullong();
		if ( bits )
			return lsb( bits );
		return std::nullopt;
	}

	FORCE_INLINE inline size_t find_u8( std::span<const uint8_t> input, size_t start ) {
		if ( input.size() - start >= 16 ) {
			if ( auto found = escape_mask_u8( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 16>>( input.data() + start, 16 ) ) )
				return start + *found;
			start += 16;
		}
		return find_vectorized<uint8_t, 64>( input, start, []( auto q ) { return escape_mask_u8( q ); }, []( uint8_t c ) { return c == ESC || c == 0xc2; } );
	}

	template<bool Foreign>
	FORCE_INLINE inline size_t find_u16( std::span<const uint16_t> input, size_t start ) {
		if ( input.size() - start >= 8 ) {
			if ( auto found = escape_mask<Foreign>( xstd::simd::unchecked_load<xstd::simd::vec<uint16_t, 8>>( input.data() + start, 8 ) ) )
				return start + *found;
			start += 8;
		}
		return find_vectorized<uint16_t, 32>(
			input, start, []( auto q ) { return escape_mask<Foreign>( q ); },
			[]( uint16_t c ) {
				if constexpr ( Foreign )
					c = unit::swap_bytes( c );
				return is_introducer( c );
			} );
	}

	template<bool Foreign>
	FORCE_INLINE inline size_t find_u32( std::span<const uint32_t> input, size_t start ) {
		if ( input.size() - start >= 4 ) {
			if ( auto found = escape_mask<Foreign>( xstd::simd::unchecked_load<xstd::simd::vec<uint32_t, 4>>( input.data() + start, 4 ) ) )
				return start + *found;
			start += 4;
		}
		return find_vectorized<uint32_t, 16>(
			input, start, []( auto q ) { return escape_mask<Foreign>( q ); },
			[]( uint32_t c ) {
				if constexpr ( Foreign )
					c = unit::swap_bytes( c );
				return is_introducer( c );
			} );
	}

	template<typename E>
	FORCE_INLINE inline size_t find_escape( std::span<const typename E::unit> input, size_t start ) {
		if constexpr ( E::KIND == codec::kind::utf8 )
			return find_u8( input, start );
		else if constexpr ( E::KIND == codec::kind::utf16 )
			return find_u16<E::FOREIGN>( input, start );
		else
			return find_u32<E::FOREIGN>( input, start );
	}

	enum class state { start, got_esc, ignore_next, csi, osc, osc_got_esc, need_st, need_st_got_esc };

	template<typename E>
	FORCE_INLINE inline std::pair<uint32_t, size_t> decode_at( std::span<const typename E::unit> input, size_t at ) {
		auto rest         = input.subspan( at );
		const uint32_t cp = E::decode( rest );
		return { cp, input.size() - rest.size() };
	}

	template<typename E>
	FORCE_INLINE inline uint32_t unit_value( typename E::unit u ) {
		if constexpr ( E::FOREIGN )
			u = unit::swap_bytes( u );
		return unit::to_u32( u );
	}

	template<typename E>
	FORCE_INLINE inline std::optional<size_t> consume_csi( std::span<const typename E::unit> input, size_t start ) {
		if ( unit_value<E>( input[ start ] ) != ESC )
			return std::nullopt;
		if ( start + 1 == input.size() )
			return input.size();
		if ( unit_value<E>( input[ start + 1 ] ) != '[' )
			return std::nullopt;
		for ( size_t at = start + 2; at < input.size(); ++at ) {
			const uint32_t c = unit_value<E>( input[ at ] );
			if ( c >= 0x40 && c <= 0x7e )
				return at + 1;
		}
		return input.size();
	}

	// Consume one or more adjacent sequences up to the first retained unit.
	// An unterminated recognized sequence consumes the remainder of the input.
	//
	template<typename E>
	inline size_t consume_ansi( std::span<const typename E::unit> input, size_t at ) {
		if ( auto end = consume_csi<E>( input, at ) )
			return *end;
		auto s = state::start;
		while ( at < input.size() ) {
			const auto [ c, next ] = decode_at<E>( input, at );
			switch ( s ) {
				case state::start:
					switch ( c ) {
						case ESC: s = state::got_esc; break;
						case CSI: s = state::csi; break;
						case OSC: s = state::osc; break;
						case DCS:
						case SOS:
						case PM:
						case APC: s = state::need_st; break;
						default: return at;
					}
					break;
				case state::got_esc:
					switch ( c ) {
						case '[': s = state::csi; break;
						case ' ':
						case '#':
						case '%':
						case '(':
						case ')':
						case '*':
						case '+':
						case '.':
						case '/': s = state::ignore_next; break;
						case ']': s = state::osc; break;
						case 'P':
						case 'X':
						case '^':
						case '_': s = state::need_st; break;
						default: s = state::start; break;
					}
					break;
				case state::ignore_next: s = state::start; break;
				case state::csi:
					if ( c >= 0x40 && c <= 0x7e )
						s = state::start;
					break;
				case state::osc:
					if ( c == ESC )
						s = state::osc_got_esc;
					else if ( c == ST || c == BEL )
						s = state::start;
					break;
				case state::osc_got_esc: s = c == '\\' ? state::start : state::osc; break;
				case state::need_st:
					if ( c == ESC )
						s = state::need_st_got_esc;
					else if ( c == ST )
						s = state::start;
					break;
				case state::need_st_got_esc: s = c == '\\' ? state::start : state::need_st; break;
			}
			at = next;
		}
		return input.size();
	}

	template<typename U, size_t N>
	FORCE_INLINE inline void move_forward_n( std::span<U> input, size_t source, size_t destination, size_t end ) {
		assume( destination <= source && source <= end && end <= input.size() );
		if ( destination == source )
			return;
		while ( end - source >= N ) {
			const auto chunk = xstd::simd::unchecked_load<xstd::simd::vec<U, N>>( input.data() + source, N );
			xstd::simd::unchecked_store( chunk, input.data() + destination, decltype( chunk )::size() );
			source += N;
			destination += N;
		}
		while ( source < end )
			input[ destination++ ] = input[ source++ ];
	}

	template<typename U>
	FORCE_INLINE inline void move_forward( std::span<U> input, size_t source, size_t destination, size_t end ) {
		move_forward_n<U, 64 / sizeof( U )>( input, source, destination, end );
	}

	template<typename E>
	FORCE_INLINE inline size_t strip_len_from( std::span<typename E::unit> input, size_t candidate ) {
		size_t source;
		for ( ;; ) {
			if ( candidate == input.size() )
				return input.size();
			source = consume_ansi<E>( input, candidate );
			if ( source != candidate )
				break;
			candidate = find_escape<E>( input, candidate + 1 );
		}
		size_t write = candidate;
		for ( ;; ) {
			candidate = find_escape<E>( input, source );
			move_forward( input, source, write, candidate );
			write += candidate - source;
			if ( candidate == input.size() )
				return write;
			const size_t after = consume_ansi<E>( input, candidate );
			if ( after == candidate ) {
				move_forward( input, candidate, write, candidate + 1 );
				++write;
				source = candidate + 1;
			} else {
				source = after;
			}
		}
	}

	template<typename E>
	inline size_t strip_len( std::span<typename E::unit> input ) {
		return strip_len_from<E>( input, find_escape<E>( input, 0 ) );
	}

	inline size_t copy_find_u8( std::span<const uint8_t> input, uint8_t* output ) {
		using V              = xstd::simd::vec<uint8_t, 64>;
		const auto copy_tail = [ & ]( size_t at ) {
			if ( at != input.size() )
				std::memcpy( output + at, input.data() + at, input.size() - at );
		};
		size_t at = 0;
		while ( input.size() - at >= 256 ) {
			const auto a = xstd::simd::unchecked_load<V>( input.data() + at, V::size() ), b = xstd::simd::unchecked_load<V>( input.data() + at + 64, V::size() );
			const auto c = xstd::simd::unchecked_load<V>( input.data() + at + 128, V::size() ), d = xstd::simd::unchecked_load<V>( input.data() + at + 192, V::size() );
			xstd::simd::unchecked_store( a, output + at, decltype( a )::size() );
			xstd::simd::unchecked_store( b, output + at + 64, decltype( b )::size() );
			xstd::simd::unchecked_store( c, output + at + 128, decltype( c )::size() );
			xstd::simd::unchecked_store( d, output + at + 192, decltype( d )::size() );
			auto found = escape_mask_u8( a );
			if ( !found ) {
				if ( auto n = escape_mask_u8( b ) )
					found = 64 + *n;
			}
			if ( !found ) {
				if ( auto n = escape_mask_u8( c ) )
					found = 128 + *n;
			}
			if ( !found ) {
				if ( auto n = escape_mask_u8( d ) )
					found = 192 + *n;
			}
			if ( found ) {
				copy_tail( at + 256 );
				return at + *found;
			}
			at += 256;
		}
		while ( input.size() - at >= 64 ) {
			const auto chunk = xstd::simd::unchecked_load<V>( input.data() + at, V::size() );
			xstd::simd::unchecked_store( chunk, output + at, decltype( chunk )::size() );
			if ( auto found = escape_mask_u8( chunk ) ) {
				copy_tail( at + 64 );
				return at + *found;
			}
			at += 64;
		}
		copy_tail( at );
		while ( at < input.size() && input[ at ] != ESC && input[ at ] != 0xc2 )
			++at;
		return at;
	}

	template<typename C>
	inline std::pair<std::basic_string<C>, size_t> clone_utf8( std::basic_string_view<C> input ) {
		std::basic_string<C> output;
		uninitialized_resize( output, input.size() );
		const auto candidate = copy_find_u8( unit::as_units<uint8_t>( std::span{ input } ), reinterpret_cast<uint8_t*>( output.data() ) );
		return { std::move( output ), candidate };
	}

	// ANSI sequences are grapheme boundaries even though they have no width.
	//
	template<typename E>
	inline size_t width_ansi( std::span<const typename E::unit> input ) {
		size_t measured = 0, text_start = 0;
		for ( ;; ) {
			size_t search_start = text_start;
			for ( ;; ) {
				const size_t escape = find_escape<E>( input, search_start );
				if ( escape == input.size() )
					return measured + width::width<E>( input.subspan( text_start ) );
				const size_t after = consume_ansi<E>( input, escape );
				if ( after != escape ) {
					measured += width::width<E>( input.subspan( text_start, escape - text_start ) );
					text_start = after;
					break;
				}
				search_start = escape + 1;
			}
		}
	}

	template<typename E, typename C>
	inline std::basic_string<C> strip_string( std::basic_string<C> input ) {
		using U = typename E::unit;
		static_assert( sizeof( U ) == sizeof( C ) );
		const size_t retained = strip_len<E>( { reinterpret_cast<U*>( input.data() ), input.size() } );
		if ( retained != input.size() )
			shrink_resize( input, retained );
		return input;
	}
}

namespace xstd {
	// Longest prefix within the cell budget, retaining following zero-width clusters.
	//
	template<typename Enc = void, String S>
	inline auto utf_truncate_measured( S&& text, size_t max_width ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		const string_view_t<S> view( text );
		const auto [ prefix, cells ] = impl::utf::truncate::truncate_measured<E>( impl::utf::unit::as_units<typename E::unit>( std::span{ view } ), max_width );
		return std::pair{ view.substr( 0, prefix.size() ), cells };
	}

	template<typename Enc = void, String S>
	inline auto utf_truncate( S&& text, size_t max_width ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		const string_view_t<S> view( text );
		const auto prefix = impl::utf::truncate::truncate<E>( impl::utf::unit::as_units<typename E::unit>( std::span{ view } ), max_width );
		return view.substr( 0, prefix.size() );
	}

	// Drop whole grapheme clusters covering at least the requested columns.
	//
	template<typename Enc = void, String S>
	inline auto utf_skip_columns( S&& text, size_t columns ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		const string_view_t<S> view( text );
		const auto [ tail, cells ] = impl::utf::truncate::skip_columns<E>( impl::utf::unit::as_units<typename E::unit>( std::span{ view } ), columns );
		return std::pair{ view.substr( view.size() - tail.size() ), cells };
	}

	// A borrowed line, its trimmed width, and its original code-unit offset.
	//
	template<typename C>
	struct wrapped_line {
		std::basic_string_view<C> text;
		size_t width;
		size_t at;

		constexpr std::basic_string_view<C> as_str() const requires Char8<C>
		{
			return text;
		}
	};
}

namespace xstd::impl::utf::wrap {
	template<typename E, typename C, bool Measured>
	class line_range {
		using view_type   = std::basic_string_view<C>;
		using cursor_type = std::conditional_t<Measured, wrapped_measured<E>, wrapped<E>>;
		using item        = std::conditional_t<Measured, xstd::wrapped_line<C>, view_type>;
		view_type input;
		cursor_type cursor;

		static cursor_type make_cursor( view_type text, size_t max_width ) {
			const auto units = unit::as_units<typename E::unit>( std::span{ text } );
			if constexpr ( Measured )
				return wrap_measured<E>( units, max_width );
			else
				return wrap<E>( units, max_width );
		}

	   public:
		line_range( view_type text, size_t max_width ) : input( text ), cursor( make_cursor( text, max_width ) ) {}

		std::optional<item> next() {
			if constexpr ( Measured ) {
				if ( auto line = cursor.next() )
					return item{ input.substr( line->at, line->units.size() ), line->width, line->at };
			} else {
				const auto at = cursor.inner.at;
				if ( auto line = cursor.next() )
					return input.substr( at, line->size() );
			}
			return std::nullopt;
		}

		constexpr auto size_hint() const { return cursor.size_hint(); }
		auto begin() const { return line_iterator{ *this }; }
		std::default_sentinel_t end() const { return {}; }
	};
}

namespace xstd {
	// Greedy wrapping on spaces and hard newlines, splitting long words only at
	// cluster boundaries. Trailing spaces are removed from each borrowed line.
	//
	template<typename Enc = void, String S>
	inline auto utf_wrap( S&& text, size_t max_width ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		return impl::utf::wrap::line_range<E, string_unit_t<S>, false>{ string_view_t<S>( text ), max_width };
	}

	// Also report each trimmed line's exact terminal-cell width and source offset.
	//
	template<typename Enc = void, String S>
	inline auto utf_wrap_measured( S&& text, size_t max_width ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		return impl::utf::wrap::line_range<E, string_unit_t<S>, true>{ string_view_t<S>( text ), max_width };
	}

	// Measure visible cells, treating ANSI/VT sequences as grapheme boundaries.
	//
	template<typename Enc = void, String S>
	inline size_t utf_width_ansi( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		const string_view_t<S> view( text );
		return impl::utf::strip::width_ansi<E>( impl::utf::unit::as_units<typename E::unit>( std::span{ view } ) );
	}

	// Compact a mutable span in place and return the retained length.
	//
	template<typename Enc = void, Char C, size_t Extent>
	inline size_t ansi_strip_in_place( std::span<C, Extent> input ) {
		using E = typename utf_encoding_for<Enc, std::basic_string_view<C>>::encoding;
		using U = typename E::unit;
		static_assert( sizeof( U ) == sizeof( C ) );
		return impl::utf::strip::strip_len<E>( { reinterpret_cast<U*>( input.data() ), input.size() } );
	}

	template<typename Enc = void, Char C>
	inline void ansi_strip_in_place( std::basic_string<C>& input ) {
		const size_t retained = ansi_strip_in_place<Enc>( std::span{ input } );
		if ( retained != input.size() )
			shrink_resize( input, retained );
	}

	// Copy borrowed text once, then compact the copy.
	//
	template<typename Enc = void, String S>
	inline auto ansi_strip( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		using U = typename E::unit;
		using C = string_unit_t<S>;
		static_assert( sizeof( U ) == sizeof( C ) );
		const string_view_t<S> view( text );
		if constexpr ( E::KIND == impl::utf::codec::kind::utf8 ) {
			auto clone            = impl::utf::strip::clone_utf8( view );
			auto& output          = clone.first;
			const size_t retained = impl::utf::strip::strip_len_from<E>( { reinterpret_cast<U*>( output.data() ), output.size() }, clone.second );
			if ( retained != output.size() )
				shrink_resize( output, retained );
			return std::move( clone.first );
		} else {
			return impl::utf::strip::strip_string<E>( std::basic_string<C>( view ) );
		}
	}

	// Preserve an owned string's buffer by compacting it in place.
	//
	template<typename Enc = void, Char C>
	inline std::basic_string<C> ansi_strip( std::basic_string<C>&& text ) {
		using E = typename utf_encoding_for<Enc, std::basic_string<C>>::encoding;
		return impl::utf::strip::strip_string<E>( std::move( text ) );
	}
}
