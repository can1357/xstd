// Packed terminal properties and permissive Unicode category/script lookups.
//
#include <xstd/unicode.hpp>

#include <cstddef>
#include <cstdio>
#include <initializer_list>

namespace {
	namespace packed_props = xstd::impl::utf::props;
	namespace ucd          = xstd::impl::utf::ucd::data;
	using gc               = xstd::unicode_category;
	using group            = xstd::unicode_category_group;
	using script           = xstd::unicode_script;

	size_t failures = 0;

	void check( bool ok, uint32_t cp, const char* what ) {
		if ( !ok ) {
			std::fprintf( stderr, "FAIL U+%04lX: %s\n", static_cast<unsigned long>( cp ), what );
			++failures;
		}
	}

	void widths_follow_kittys_rule_order() {
		const struct {
			uint32_t cp;
			uint8_t width;
			const char* description;
		} cases[] = {
			{ 0x1f1e6, 2, "regional indicator, East Asian Width N" },
			{ 0x4e2d, 2, "CJK ideograph" },
			{ 0x2fffd, 2, "unassigned CJK, wide by the EAW @missing default" },
			{ 0xff21, 2, "fullwidth A" },
			{ 0x1f600, 2, "emoji presentation" },
			{ 0x261d, 2, "text-default emoji modifier base" },
			{ 0x302a, 2, "wide nonspacing mark: wide wins over zero" },
			{ 0x3164, 2, "wide default-ignorable Hangul filler" },
			{ 0x115f, 2, "wide Hangul choseong filler" },
			{ 0x0301, 0, "nonspacing mark" },
			{ 0x093e, 0, "spacing mark" },
			{ 0x20dd, 0, "enclosing mark" },
			{ 0x00ad, 0, "soft hyphen" },
			{ 0x0600, 0, "prepended concatenation mark" },
			{ 0x1160, 0, "other default-ignorable letter" },
			{ 0x0000, 0, "NUL" },
			{ 0x007f, 0, "control" },
			{ 0xd800, 0, "surrogate" },
			{ 0xfdd0, 0, "noncharacter" },
			{ 0x1fffe, 0, "plane-end noncharacter" },
			{ 0x10ffff, 0, "last codepoint, a noncharacter" },
			{ 0x1161, 1, "conjoining jungseong" },
			{ 0x0d4e, 1, "Prepend letter" },
			{ 0x0e33, 1, "Thai SARA AM, a spacing mark of class Lo" },
			{ 0x2764, 1, "text-default emoji" },
			{ 0x00b1, 1, "ambiguous" },
			{ 0xe000, 1, "private use" },
			{ 0x0378, 1, "unassigned" },
			{ 0xfffd, 1, "replacement character" },
			{ 0x110000, 1, "out of range (permissive)" },
		};
		for ( const auto& [ cp, width, description ] : cases )
			check( ( ( packed_props::props( cp ) >> packed_props::WIDTH_SHIFT ) & 3 ) == width, cp, description );
	}

	void emoji_presentation_bases() {
		for ( uint32_t cp : { 0x23, 0x2a, 0x30, 0x39, 0xa9, 0x2764, 0x3030, 0x1f600, 0x1f1e6, 0x261d, 0x1f3fb, 0x1faf8 } )
			check( packed_props::is_emoji_presentation_base( cp ), cp, "emoji presentation base" );
		for ( uint32_t cp : { 0x00, 0x22, 0x61, 0x4e2d, 0x2123, 0x1f1e5, 0x1f200, 0x1faf9, 0x10ffff, 0x110000 } )
			check( !packed_props::is_emoji_presentation_base( cp ), cp, "not an emoji presentation base" );

		uint32_t next = 0;
		for ( const auto& [ lo, hi ] : packed_props::EMOJI_PRESENTATION_BASE ) {
			check( lo > next && lo <= hi, lo, "inclusive emoji range is sorted and disjoint" );
			check( packed_props::is_emoji_presentation_base( lo ), lo, "first emoji base in range" );
			check( packed_props::is_emoji_presentation_base( hi ), hi, "last emoji base in range" );
			check( !packed_props::is_emoji_presentation_base( hi + 1 ), hi + 1, "point after emoji base range" );
			next = hi + 1;
		}
	}

	void break_classes_and_flags() {
		using namespace xstd::impl::utf::props;
		const struct {
			uint32_t cp;
			uint8_t cls;
		} classes[] = {
			{ 0x0d, CB_CR },
			{ 0x0a, CB_LF },
			{ 0x09, CB_CONTROL },
			{ 0x7f, CB_CONTROL },
			{ 0x200d, CB_ZWJ },
			{ 0x0300, CB_EXTEND },
			{ 0xfe0f, CB_EXTEND },
			{ 0x20e3, CB_EXTEND },
			{ 0x1f3fb, CB_EXTEND },
			{ 0xe0067, CB_EXTEND },
			{ 0x1f1e6, CB_RI },
			{ 0x0600, CB_PREPEND },
			{ 0x0903, CB_SPACING_MARK },
			{ 0x1100, CB_L },
			{ 0x1160, CB_V },
			{ 0x11a8, CB_T },
			{ 0xac00, CB_LV },
			{ 0xac01, CB_LVT },
			{ 0x094d, CB_EXTEND_INCB_LINKER },
			{ 0x0915, CB_OTHER_INCB_CONSONANT },
			{ 'a', CB_OTHER },
			{ UINT32_MAX, CB_OTHER },
		};
		for ( const auto& [ cp, cls ] : classes )
			check( ( packed_props::props( cp ) & CB_MASK ) == cls, cp, "grapheme break class" );

		// Extended_Pictographic drives GB11; InCB=Extend drives GB9c.
		for ( uint32_t cp : { 0x26a0, 0x1f600 } )
			check( ( packed_props::props( cp ) & EPIC_BIT ) != 0, cp, "extended pictographic" );
		for ( uint32_t cp : { 0x30, 0x1f1e6 } )
			check( ( packed_props::props( cp ) & EPIC_BIT ) == 0, cp, "not extended pictographic" );
		for ( uint32_t cp : { 0x0300, 0x200d } )
			check( ( packed_props::props( cp ) & INCB_EXTEND_BIT ) != 0, cp, "InCB Extend" );
	}

	void category_and_group() {
		// One independent UCD example for each category, covering every group.
		const struct {
			uint32_t cp;
			gc category;
			group major;
		} cases[] = {
			{ 'A', gc::uppercase_letter, group::letter },
			{ 'a', gc::lowercase_letter, group::letter },
			{ 0x01c5, gc::titlecase_letter, group::letter },
			{ 0x3005, gc::modifier_letter, group::letter },
			{ 0x4e2d, gc::other_letter, group::letter },
			{ 0x0300, gc::nonspacing_mark, group::mark },
			{ 0x0903, gc::spacing_mark, group::mark },
			{ 0x20dd, gc::enclosing_mark, group::mark },
			{ '0', gc::decimal_number, group::number },
			{ 0x0660, gc::decimal_number, group::number },
			{ 0x3007, gc::letter_number, group::number },
			{ 0x00bd, gc::other_number, group::number },
			{ '_', gc::connector_punctuation, group::punctuation },
			{ '-', gc::dash_punctuation, group::punctuation },
			{ '(', gc::open_punctuation, group::punctuation },
			{ ')', gc::close_punctuation, group::punctuation },
			{ 0x00ab, gc::initial_punctuation, group::punctuation },
			{ 0x00bb, gc::final_punctuation, group::punctuation },
			{ '!', gc::other_punctuation, group::punctuation },
			{ '+', gc::math_symbol, group::symbol },
			{ '$', gc::currency_symbol, group::symbol },
			{ '^', gc::modifier_symbol, group::symbol },
			{ 0x1f600, gc::other_symbol, group::symbol },
			{ ' ', gc::space_separator, group::separator },
			{ 0x2028, gc::line_separator, group::separator },
			{ 0x2029, gc::paragraph_separator, group::separator },
			{ '\t', gc::control, group::other },
			{ 0x00ad, gc::format, group::other },
			{ 0xd800, gc::surrogate, group::other },
			{ 0xdfff, gc::surrogate, group::other },
			{ 0xe000, gc::private_use, group::other },
			{ 0x0378, gc::unassigned, group::other },
			{ 0xffff, gc::unassigned, group::other },
			{ 0x10000, gc::other_letter, group::letter },
			{ 0xf0000, gc::private_use, group::other },
			{ 0x10ffff, gc::unassigned, group::other },
			{ 0x110000, gc::unassigned, group::other },
			{ UINT32_MAX, gc::unassigned, group::other },
		};
		for ( const auto& [ cp, category, major ] : cases ) {
			check( xstd::category_of( cp ) == category, cp, "category" );
			check( xstd::category_group_of( category ) == major, cp, "category group of enum" );
			check( xstd::category_group_of( cp ) == major, cp, "category group of codepoint" );
		}
	}

	void script_and_version() {
		const struct {
			uint32_t cp;
			script expected;
		} cases[] = {
			{ 0x4e2d, script::han },  { 0x3007, script::han },     { 0x3005, script::han },       { 'a', script::latin },        { 0x0300, script::inherited },
			{ ' ', script::common },  { 0x0660, script::arabic },  { 0xffff, script::unknown },   { 0x10000, script::linear_b }, { 0x1f600, script::common },
			{ 0x20000, script::han }, { 0xd800, script::unknown }, { 0x10ffff, script::unknown }, { 0x110000, script::unknown }, { UINT32_MAX, script::unknown },
		};
		for ( const auto& [ cp, expected ] : cases )
			check( xstd::script_of( cp ) == expected, cp, "script" );

		// UCD 17 introduced Sidetic and reclassified the Latin letter U+0295.
#if XSTD_UCD_VERSION == 17
		check( xstd::script_of( 0x10940 ) == script::sidetic, 0x10940, "UCD 17 script assignment" );
		check( xstd::category_of( 0x10940 ) == gc::other_letter, 0x10940, "UCD 17 category assignment" );
		check( xstd::category_of( 0x0295 ) == gc::other_letter, 0x0295, "UCD 17 revised category" );
#else
		check( xstd::script_of( 0x10940 ) == script::unknown, 0x10940, "not yet assigned in UCD 16" );
		check( xstd::category_of( 0x10940 ) == gc::unassigned, 0x10940, "UCD 16 category remains unassigned" );
		check( xstd::category_of( 0x0295 ) == gc::lowercase_letter, 0x0295, "UCD 16 original category" );
#endif
		static_assert( xstd::ucd_version == std::array<uint8_t, 3>{ XSTD_UCD_VERSION, 0, 0 } );
		static_assert( xstd::unicode_version == std::array<uint8_t, 3>{ 17, 0, 0 } );
	}

	void category_and_script_match_rust() {
		// FNV-1a over the enum discriminants for U+0000 through U+10FFFF.
		// Reference digests come from xutf's corresponding versioned UCD
		// tables, independently of the generated C++ data.
		//
		constexpr uint64_t basis = 14695981039346656037ull;
		constexpr uint64_t prime = 1099511628211ull;
		uint64_t category = basis, script = basis;
		for ( uint32_t cp = 0; cp < 0x110000; ++cp ) {
			category = ( category ^ uint8_t( xstd::category_of( cp ) ) ) * prime;
			script   = ( script ^ uint8_t( xstd::script_of( cp ) ) ) * prime;
		}

		constexpr bool ucd17                 = XSTD_UCD_VERSION == 17;
		constexpr uint64_t expected_category = ucd17 ? 0xf0c4d5d2118c83f1ull : 0x2f09aaee28c9eb71ull;
		constexpr uint64_t expected_script   = ucd17 ? 0x0ca7993077315700ull : 0x430e904366f5353eull;
		if ( category != expected_category || script != expected_script ) {
			std::fprintf( stderr, "FAIL UCD %d category/script digests: got %016llx/%016llx, expected %016llx/%016llx\n", XSTD_UCD_VERSION, static_cast<unsigned long long>( category ), static_cast<unsigned long long>( script ),
						  static_cast<unsigned long long>( expected_category ), static_cast<unsigned long long>( expected_script ) );
			++failures;
		}
	}

	template<typename Index, size_t N, typename Leaf, size_t M>
	void trie_covers_astral_planes( const Index ( &stage )[ N ], const Leaf ( & )[ M ], const char* description ) {
		constexpr size_t astral_size = 0x100000;
		static_assert( astral_size % N == 0 );
		constexpr size_t block_size = astral_size / N;
		static_assert( M % block_size == 0 );
		for ( size_t i = 0; i != N; ++i )
			check( stage[ i ] < M / block_size, uint32_t( 0x10000 + i * block_size ), description );
	}
}

int main() {
	widths_follow_kittys_rule_order();
	emoji_presentation_bases();
	break_classes_and_flags();
	category_and_group();
	script_and_version();
	trie_covers_astral_planes( packed_props::STAGE1, packed_props::LEAVES, "properties trie block is in bounds" );
	trie_covers_astral_planes( ucd::STAGE1, ucd::LEAVES, "UCD trie block is in bounds" );
	category_and_script_match_rust();
	if ( failures ) {
		std::fprintf( stderr, "%zu Unicode check(s) failed\n", failures );
		return 1;
	}
	return 0;
}
