#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace xstd::impl::utf::tables {
	inline constexpr std::array<uint8_t, 16> EMPTY_SHUFFLE = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

	// Six decoded codepoints selected from up to twelve UTF-8 bytes.
	//
	struct utf8_one_two {
		std::array<uint8_t, 16> shuffle;
		uint8_t consumed;
	};
	inline constexpr utf8_one_two EMPTY_UTF8_ONE_TWO{ EMPTY_SHUFFLE, 0 };

	// Indexed by the low twelve end-of-codepoint bits; no lookahead is needed.
	//
	constexpr auto build_utf8_one_two() {
		std::array<utf8_one_two, 4096> table{};
		for ( size_t mask = 0; mask < table.size(); ++mask ) {
			auto row   = EMPTY_UTF8_ONE_TWO;
			size_t pos = 0, lane = 0;
			for ( ; lane < 6; ++lane ) {
				if ( ( mask >> pos ) & 1 ) {
					row.shuffle[ lane * 2 ] = uint8_t( pos++ );
				} else if ( ( mask >> ( pos + 1 ) ) & 1 ) {
					row.shuffle[ lane * 2 ]     = uint8_t( pos + 1 );
					row.shuffle[ lane * 2 + 1 ] = uint8_t( pos );
					pos += 2;
				} else {
					break;
				}
			}
			if ( lane == 6 )
				row.consumed = uint8_t( pos );
			table[ mask ] = row;
		}
		return table;
	}
	inline constexpr auto UTF8_ONE_TWO = build_utf8_one_two();

	// Up to twelve decoded codepoints, split into eight low and four high UTF-16 lanes.
	//
	struct utf8_one_two_wide {
		std::array<uint8_t, 16> lo;
		std::array<uint8_t, 16> hi;
		uint8_t written;
	};
	inline constexpr utf8_one_two_wide EMPTY_UTF8_ONE_TWO_WIDE{ EMPTY_SHUFFLE, EMPTY_SHUFFLE, 0 };

	// Decodes every complete one- or two-byte sequence in the twelve-bit window.
	// A wider sequence invalidates the row; a trailing partial sequence does not.
	//
	constexpr auto build_utf8_one_two_wide() {
		std::array<utf8_one_two_wide, 4096> table{};
		table[ 0 ] = EMPTY_UTF8_ONE_TWO_WIDE;
		for ( size_t mask = 1; mask < table.size(); ++mask ) {
			auto row   = EMPTY_UTF8_ONE_TWO_WIDE;
			size_t pos = 0, lane = 0;
			bool valid = true;
			while ( pos < 12 ) {
				size_t end = pos, start = 0xff;
				if ( !( ( mask >> pos ) & 1 ) ) {
					if ( pos + 1 == 12 )
						break;
					if ( !( ( mask >> ( pos + 1 ) ) & 1 ) ) {
						valid = false;
						break;
					}
					end   = pos + 1;
					start = pos;
				}
				auto& half                   = lane < 8 ? row.lo : row.hi;
				half[ ( lane & 7 ) * 2 ]     = uint8_t( end );
				half[ ( lane & 7 ) * 2 + 1 ] = uint8_t( start );
				pos                          = end + 1;
				++lane;
			}
			if ( valid )
				row.written = uint8_t( lane );
			table[ mask ] = row;
		}
		return table;
	}
	inline constexpr auto UTF8_ONE_TWO_WIDE = build_utf8_one_two_wide();

	// Eight UTF-16 lanes compacted to UTF-8 according to an ASCII-lane mask.
	//
	struct utf16_one_two {
		std::array<uint8_t, 16> shuffle;
		uint8_t written;
	};
	inline constexpr utf16_one_two EMPTY_UTF16_ONE_TWO{ EMPTY_SHUFFLE, 0 };

	constexpr auto build_utf16_one_two() {
		std::array<utf16_one_two, 256> table{};
		for ( size_t mask = 0; mask < table.size(); ++mask ) {
			auto row   = EMPTY_UTF16_ONE_TWO;
			size_t out = 0;
			for ( size_t lane = 0; lane < 8; ++lane ) {
				row.shuffle[ out++ ] = uint8_t( lane * 2 );
				if ( !( ( mask >> lane ) & 1 ) )
					row.shuffle[ out++ ] = uint8_t( lane * 2 + 1 );
			}
			row.written   = uint8_t( out );
			table[ mask ] = row;
		}
		return table;
	}
	inline constexpr auto UTF16_ONE_TWO = build_utf16_one_two();

	// Four decoded codepoints from mixed one/two/three-byte sequences, laid out
	// as little-endian lanes [last, mid, lead, zero]. Zero consumed rejects the row.
	//
	struct utf8_one_two_three {
		std::array<uint8_t, 16> shuffle;
		uint8_t consumed;
	};
	inline constexpr utf8_one_two_three EMPTY_UTF8_ONE_TWO_THREE{ EMPTY_SHUFFLE, 0 };

	constexpr auto build_utf8_one_two_three() {
		std::array<utf8_one_two_three, 4096> table{};
		for ( size_t mask = 0; mask < table.size(); ++mask ) {
			auto row   = EMPTY_UTF8_ONE_TWO_THREE;
			size_t pos = 0, lane = 0;
			for ( ; lane < 4; ++lane ) {
				const size_t ends  = mask >> pos;
				const size_t width = ends & 1 ? 1 : ends & 2 ? 2 : ends & 4 ? 3 : 0;
				if ( !width )
					break;
				for ( size_t byte = 0; byte < width; ++byte )
					row.shuffle[ lane * 4 + byte ] = uint8_t( pos + width - 1 - byte );
				pos += width;
			}
			if ( lane == 4 )
				row.consumed = uint8_t( pos );
			table[ mask ] = row;
		}
		return table;
	}
	inline constexpr auto UTF8_ONE_TWO_THREE = build_utf8_one_two_three();

	// Compacts four groups laid out [ascii, cont, lead3, lead2/mid].
	//
	struct utf8_one_two_three_pack {
		std::array<uint8_t, 16> shuffle;
		uint8_t written;
	};

	// Flags at bits 2k and 2k+1 mark one byte and at most two bytes, respectively.
	//
	constexpr auto build_utf8_one_two_three_pack() {
		std::array<utf8_one_two_three_pack, 256> table{};
		for ( size_t flags = 0; flags < table.size(); ++flags ) {
			utf8_one_two_three_pack row{ EMPTY_SHUFFLE, 0 };
			size_t out = 0;
			for ( size_t lane = 0; lane < 4; ++lane ) {
				const auto base = uint8_t( lane * 4 );
				if ( ( flags >> ( lane * 2 ) ) & 1 ) {
					row.shuffle[ out++ ] = base;
				} else {
					if ( !( ( flags >> ( lane * 2 + 1 ) ) & 1 ) )
						row.shuffle[ out++ ] = base + 2;
					row.shuffle[ out++ ] = base + 3;
					row.shuffle[ out++ ] = base + 1;
				}
			}
			row.written    = uint8_t( out );
			table[ flags ] = row;
		}
		return table;
	}
	inline constexpr auto UTF8_ONE_TWO_THREE_PACK = build_utf8_one_two_three_pack();

	// Four UTF-8 encodings compacted from four lane-aligned four-byte slots.
	//
	struct utf8_four {
		std::array<uint8_t, 16> shuffle;
		uint8_t written;
	};

	constexpr auto build_utf8_four() {
		std::array<utf8_four, 256> table{};
		for ( size_t widths = 0; widths < table.size(); ++widths ) {
			utf8_four row{ EMPTY_SHUFFLE, 0 };
			size_t out = 0;
			for ( size_t lane = 0; lane < 4; ++lane ) {
				const size_t width = ( ( widths >> ( lane * 2 ) ) & 3 ) + 1;
				for ( size_t byte = 0; byte < width; ++byte )
					row.shuffle[ out++ ] = uint8_t( lane * 4 + byte );
			}
			row.written     = uint8_t( out );
			table[ widths ] = row;
		}
		return table;
	}
	inline constexpr auto UTF8_FOUR = build_utf8_four();
};
