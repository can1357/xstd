#pragma once
#include "utf/props_data.hpp"

// Select the General_Category and Script tables build-wide. The default
// matches Unicode 16 consumers; grapheme and width properties track the
// newer release independently.
//
#ifndef XSTD_UCD_VERSION
	#define XSTD_UCD_VERSION 16
#endif
#if XSTD_UCD_VERSION == 16
	#include "utf/ucd16_data.hpp"
#elif XSTD_UCD_VERSION == 17
	#include "utf/ucd17_data.hpp"
#else
	#error "XSTD_UCD_VERSION must be 16 or 17"
#endif

namespace xstd::impl::utf::ucd {
#if XSTD_UCD_VERSION == 16
	namespace data = v16;
#else
	namespace data = v17;
#endif
}

namespace xstd {
	// Versions of the grapheme/width and General_Category/Script tables.
	//
	inline constexpr auto unicode_version = impl::utf::props::UNICODE_VERSION;
	inline constexpr auto ucd_version     = impl::utf::ucd::data::UCD_VERSION;

	// General_Category values in UAX #44 order. The generator writes these
	// discriminants into the low five bits of each UCD word.
	//
	enum class unicode_category : uint8_t {
		uppercase_letter      = 0,   // Lu
		lowercase_letter      = 1,   // Ll
		titlecase_letter      = 2,   // Lt
		modifier_letter       = 3,   // Lm
		other_letter          = 4,   // Lo
		nonspacing_mark       = 5,   // Mn
		spacing_mark          = 6,   // Mc
		enclosing_mark        = 7,   // Me
		decimal_number        = 8,   // Nd
		letter_number         = 9,   // Nl
		other_number          = 10,  // No
		connector_punctuation = 11,  // Pc
		dash_punctuation      = 12,  // Pd
		open_punctuation      = 13,  // Ps
		close_punctuation     = 14,  // Pe
		initial_punctuation   = 15,  // Pi
		final_punctuation     = 16,  // Pf
		other_punctuation     = 17,  // Po
		math_symbol           = 18,  // Sm
		currency_symbol       = 19,  // Sc
		modifier_symbol       = 20,  // Sk
		other_symbol          = 21,  // So
		space_separator       = 22,  // Zs
		line_separator        = 23,  // Zl
		paragraph_separator   = 24,  // Zp
		control               = 25,  // Cc
		format                = 26,  // Cf
		surrogate             = 27,  // Cs
		private_use           = 28,  // Co
		unassigned            = 29,  // Cn
	};

	// The seven General_Category groups: L, M, N, P, S, Z and C.
	//
	enum class unicode_category_group : uint8_t { letter, mark, number, punctuation, symbol, separator, other };

	// Script property values (UAX #24) in the selected UCD release.
	//
	using unicode_script = impl::utf::ucd::data::script;
}

namespace xstd::impl::utf::ucd {
	// Category of each five-bit UCD word index, including two Cn pads.
	//
	inline constexpr unicode_category GC_BY_INDEX[ 32 ] = {
		unicode_category::uppercase_letter,    unicode_category::lowercase_letter,  unicode_category::titlecase_letter,
		unicode_category::modifier_letter,     unicode_category::other_letter,      unicode_category::nonspacing_mark,
		unicode_category::spacing_mark,        unicode_category::enclosing_mark,    unicode_category::decimal_number,
		unicode_category::letter_number,       unicode_category::other_number,      unicode_category::connector_punctuation,
		unicode_category::dash_punctuation,    unicode_category::open_punctuation,  unicode_category::close_punctuation,
		unicode_category::initial_punctuation, unicode_category::final_punctuation, unicode_category::other_punctuation,
		unicode_category::math_symbol,         unicode_category::currency_symbol,   unicode_category::modifier_symbol,
		unicode_category::other_symbol,        unicode_category::space_separator,   unicode_category::line_separator,
		unicode_category::paragraph_separator, unicode_category::control,           unicode_category::format,
		unicode_category::surrogate,           unicode_category::private_use,       unicode_category::unassigned,
		unicode_category::unassigned,          unicode_category::unassigned,
	};
}

namespace xstd {
	// General_Category of a codepoint. Surrogates retain their category;
	// values above U+10FFFF report unassigned.
	//
	constexpr unicode_category category_of( uint32_t cp ) noexcept {
		using namespace impl::utf::ucd;
		return GC_BY_INDEX[ data::word( cp ) & 31 ];
	}

	// Major class of a category, the first letter of its UAX #44 abbreviation.
	//
	constexpr unicode_category_group category_group_of( unicode_category category ) noexcept {
		using C = unicode_category;
		using G = unicode_category_group;
		if ( category <= C::other_letter )
			return G::letter;
		if ( category <= C::enclosing_mark )
			return G::mark;
		if ( category <= C::other_number )
			return G::number;
		if ( category <= C::other_punctuation )
			return G::punctuation;
		if ( category <= C::other_symbol )
			return G::symbol;
		if ( category <= C::paragraph_separator )
			return G::separator;
		return G::other;
	}

	// General_Category of a codepoint reduced to its major class.
	//
	constexpr unicode_category_group category_group_of( uint32_t cp ) noexcept { return category_group_of( category_of( cp ) ); }

	// Script of a codepoint. Unassigned, surrogate and out-of-range values
	// report unknown; inherited marks report inherited.
	//
	constexpr unicode_script script_of( uint32_t cp ) noexcept {
		using namespace impl::utf::ucd;
		return data::SCRIPT_BY_INDEX[ uint8_t( data::word( cp ) >> data::SCRIPT_SHIFT ) ];
	}
}
