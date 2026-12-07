#include <xstd/unicode_normalize.hpp>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
	int failures = 0;

	void check( bool condition, const char* what ) {
		if ( !condition ) {
			std::fprintf( stderr, "FAIL %s\n", what );
			++failures;
		}
	}

	using namespace xstd;
	using form = normalization_form;

	struct fixture {
		std::string_view input, composed, decomposed;
	};

	constexpr fixture canonical_examples[] = {
		{ "ASCII stays byte-for-byte stable", "ASCII stays byte-for-byte stable", "ASCII stays byte-for-byte stable" },
		{ "A\u030a \u212b \u03a9 \u2126", "\u00c5 \u00c5 \u03a9 \u03a9", "A\u030a A\u030a \u03a9 \u03a9" },
		{ "q\u0307\u0323", "q\u0323\u0307", "q\u0323\u0307" },
		{ "\u1e0b\u0323", "\u1e0d\u0307", "d\u0323\u0307" },
		{ "\u0344\u0f73\u0f75\u0f81", "\u0f71\u0f71\u0f71\u0f72\u0f80\u0f74\u0308\u0301", "\u0f71\u0f71\u0f71\u0f72\u0f80\u0f74\u0308\u0301" },
		{ "\u1100\u1161\u11a8 \uac01 \ud55c\uae00", "\uac01 \uac01 \ud55c\uae00", "\u1100\u1161\u11a8 \u1100\u1161\u11a8 \u1112\u1161\u11ab\u1100\u1173\u11af" },
		{ "\uac00\u302e\u0301 caf\u00e9 nai\u0308ve", "\uac00\u302e\u0301 caf\u00e9 na\u00efve", "\u1100\u1161\u302e\u0301 cafe\u0301 nai\u0308ve" },
		{ "\u1100\u1161\u11a8\u1102\u1161", "\uac01\ub098", "\u1100\u1161\u11a8\u1102\u1161" },
	};

	constexpr fixture compatibility_examples[] = {
		{ "\ufb01 \ufb02 \ufb00 \ufb01 \ufb01", "fi fl ff fi fi", "fi fl ff fi fi" },
		{ "\uff21\uff22\uff23\uff41\uff42\uff43\uff10\uff11\uff12", "ABCabc012", "ABCabc012" },
		{ "\u00b2 \u00b3 \u00b5 \u00c5 \u212b \u2460 \u2461", "2 3 \u03bc \u00c5 \u00c5 1 2", "2 3 \u03bc A\u030a A\u030a 1 2" },
		{ "\u2122 \u00a9 \u00ae \u2120 \u32e1 \uff8a\uff9d\uff78\uff9e\uff99", "TM \u00a9 \u00ae SM \u30c4 \u30cf\u30f3\u30b0\u30eb", "TM \u00a9 \u00ae SM \u30c4 \u30cf\u30f3\u30af\u3099\u30eb" },
		{ "\u212b A\u030a \u212b", "\u00c5 \u00c5 \u00c5", "A\u030a A\u030a A\u030a" },
		{ "\u1e0b\u0323 q\u0307\u0323", "\u1e0d\u0307 q\u0323\u0307", "d\u0323\u0307 q\u0323\u0307" },
		{ "\u0344 \u0f73\u0f81", "\u0308\u0301 \u0f71\u0f71\u0f72\u0f80", "\u0308\u0301 \u0f71\u0f71\u0f72\u0f80" },
		{ "\u1100\u1161\u11a8 \uac01 \u3131\u314f", "\uac01 \uac01 \uac00", "\u1100\u1161\u11a8 \u1100\u1161\u11a8 \u1100\u1161" },
		{ "\ufb01x A\u030a \u1100\u1161\u11a8 \u2460", "fix \u00c5 \uac01 1", "fix A\u030a \u1100\u1161\u11a8 1" },
	};

	void examples() {
		for ( auto [ input, composed, decomposed ] : canonical_examples ) {
			check( unicode_normalize( input, form::nfc ) == composed, "canonical composition" );
			check( unicode_normalize( input, form::nfd ) == decomposed, "canonical decomposition" );
		}
		for ( auto [ input, composed, decomposed ] : compatibility_examples ) {
			check( unicode_normalize( input, form::nfkc ) == composed, "compatibility composition" );
			check( unicode_normalize( input, form::nfkd ) == decomposed, "compatibility decomposition" );
		}
		check( unicode_normalize( "\ufb01", form::nfkc ) == "fi", "NFKC ligature" );
		check( unicode_normalize( "\ufb01", form::nfkd ) == "fi", "NFKD ligature" );
		check( unicode_normalize( "\uff21", form::nfkc ) == "A", "NFKC fullwidth" );
		check( unicode_normalize( "\u00b2", form::nfkc ) == "2", "NFKC superscript" );
		check( unicode_normalize( "\u00b5", form::nfkc ) == "\u03bc", "NFKC micro sign" );
		check( unicode_normalize( "\u212b", form::nfkc ) == "\u00c5", "NFKC angstrom sign" );
		check( unicode_normalize( "\u2460", form::nfkd ) == "1", "NFKD circled digit" );
	}

	void capacity() {
		constexpr std::string_view source        = "\u212b A\u030a q\u0307\u0323 \uac01 \u0344";
		constexpr std::string_view nfc           = "\u00c5 \u00c5 q\u0323\u0307 \uac01 \u0308\u0301";
		constexpr std::string_view nfd           = "A\u030a A\u030a q\u0323\u0307 \u1100\u1161\u11a8 \u0308\u0301";
		constexpr std::string_view compat_source = "\ufb01 \uff21 \u00b2 \u00b5 \u2460";
		constexpr std::string_view compat_result = "fi A 2 \u03bc 1";
		struct sample {
			form kind;
			std::string_view input, expected;
		};
		for ( auto [ kind, input, expected ] : { sample{ form::nfc, source, nfc }, sample{ form::nfd, source, nfd }, sample{ form::nfkc, compat_source, compat_result }, sample{ form::nfkd, compat_source, compat_result } } ) {
			std::string value( input );
			value.reserve( 3 * input.size() + 64 );
			const auto* pointer = value.data();
			const auto reserved = value.capacity();
			check( !unicode_normalize_in_place( value, kind ) && value == expected, "in-place normalization" );
			check( value.data() == pointer && value.capacity() == reserved, "in-place retains allocation" );
		}

		for ( auto [ kind, input, expected ] :
			  { sample{ form::nfd, "A\u030a q\u0307\u0323 \u0344 \uac01", "A\u030a q\u0323\u0307 \u0308\u0301 \u1100\u1161\u11a8" }, sample{ form::nfc, "A\u030a d\u0323\u0307 \u1100\u1161\u11a8", "\u00c5 \u1e0d\u0307 \uac01" },
				sample{ form::nfkc, "\ufb01 \uff21 \u00b2", "fi A 2" }, sample{ form::nfkd, compat_source, compat_result } } ) {
			// A move can retain a heap allocation, not an inline SSO buffer.
			//
			std::string value;
			value.reserve( 64 );
			value.append( input );
			const auto* pointer = value.data();
			const auto reserved = value.capacity();
			auto owned          = unicode_normalize( std::move( value ), kind );
			check( owned == expected, "consuming normalization" );
			check( owned.data() == pointer && owned.capacity() == reserved, "consuming reuses allocation" );
		}

		struct expansion {
			form kind;
			std::string_view input, expected;
			size_t workspace_per_copy;
		};
		for ( auto [ kind, input, output, workspace_per_copy ] : { expansion{ form::nfd, "\u0344", "\u0308\u0301", 4 }, expansion{ form::nfkc, "\ufb01\uac01", "fi\uac01", 11 } } ) {
			std::string source, expected;
			for ( int i = 0; i < 32; ++i ) {
				source += input;
				expected += output;
			}
			const size_t required = 32 * workspace_per_copy;
			std::string value( source );
			const auto* pointer = value.data();
			const auto reserved = value.capacity();
			const auto error    = unicode_normalize_in_place( value, kind );
			check( error && error->required_capacity == required, "reports full decomposition workspace" );
			check( value == source && value.data() == pointer && value.capacity() == reserved, "failed in-place leaves input intact" );
			value.reserve( required );
			check( !unicode_normalize_in_place( value, kind ) && value == expected, "retry at reported capacity" );
			check( unicode_normalize( std::string( source ), kind ) == expected, "consuming grows insufficient allocation" );
		}
	}

	std::optional<uint32_t> reference_composition( uint32_t starter, uint32_t next ) {
		using namespace xstd::impl::utf::normalize;
		if ( L_BASE <= starter && starter < L_BASE + L_COUNT && V_BASE <= next && next < V_BASE + V_COUNT ) {
			return S_BASE + ( ( starter - L_BASE ) * V_COUNT + next - V_BASE ) * T_COUNT;
		}
		if ( S_BASE <= starter && starter < S_BASE + S_COUNT && ( starter - S_BASE ) % T_COUNT == 0 && T_BASE < next && next < T_BASE + T_COUNT ) {
			return starter + ( next - T_BASE );
		}
		const auto group = ( normalization_word( starter ) >> COMPOSITION_SHIFT ) & COMPOSITION_MASK;
		if ( group != 0 ) {
			for ( size_t i = COMPOSITION_OFFSETS[ group ]; i < COMPOSITION_OFFSETS[ group + 1 ]; ++i ) {
				const auto pair = COMPOSITION_PAIRS[ i ];
				if ( ( pair >> 21 ) == next )
					return uint32_t( pair & CODEPOINT_MASK );
			}
		}
		return std::nullopt;
	}

	std::string reference_utf8( const std::vector<uint32_t>& codepoints, size_t reserve ) {
		std::string text;
		text.reserve( reserve );
		for ( auto cp : codepoints ) {
			char buffer[ 4 ];
			char* end = buffer;
			codepoint_cvt<char>::encode( cp, end );
			text.append( buffer, size_t( end - buffer ) );
		}
		return text;
	}

	// Reference normalization stages whole codepoints rather than rewriting the
	// source, and always decomposes and orders instead of using quick-check flags.
	//
	std::pair<std::string, std::string> reference_forms( std::string_view text, bool compat ) {
		using namespace xstd::impl::utf::normalize;
		std::vector<uint32_t> parts;
		parts.reserve( text.size() / 2 );
		const auto append_ordered = [ & ]( uint32_t cp ) {
			const auto ccc = canonical_combining_class( cp );
			parts.push_back( cp );
			if ( ccc == 0 )
				return;
			size_t at = parts.size() - 1;
			while ( at != 0 && canonical_combining_class( parts[ at - 1 ] ) > ccc ) {
				parts[ at ] = parts[ at - 1 ];
				--at;
			}
			parts[ at ] = cp;
		};
		for ( auto cp : utf_codepoints( text ) ) {
			if ( S_BASE <= cp && cp < S_BASE + S_COUNT ) {
				const auto lv = ( cp - S_BASE ) / T_COUNT;
				const auto t  = ( cp - S_BASE ) % T_COUNT;
				append_ordered( L_BASE + lv / V_COUNT );
				append_ordered( V_BASE + lv % V_COUNT );
				if ( t != 0 )
					append_ordered( T_BASE + t );
			} else {
				const auto word    = normalization_word( cp );
				const auto mapping = compat ? nfkd_decomposition( word ) : decomposition( word );
				if ( mapping.empty() )
					append_ordered( cp );
				else
					for ( auto part : mapping )
						append_ordered( part );
			}
		}
		auto decomposed = reference_utf8( parts, text.size() );
		size_t write = 0, starter = parts.size();
		uint8_t last_ccc = 0;
		for ( auto cp : parts ) {
			const auto ccc = canonical_combining_class( cp );
			if ( starter != parts.size() && ( last_ccc == 0 || last_ccc < ccc ) ) {
				if ( const auto composed = reference_composition( parts[ starter ], cp ) ) {
					parts[ starter ] = *composed;
					continue;
				}
			}
			if ( ccc == 0 )
				starter = write;
			parts[ write++ ] = cp;
			last_ccc         = ccc;
		}
		parts.resize( write );
		return { reference_utf8( parts, text.size() ), std::move( decomposed ) };
	}

	void corpus_matches_reference( std::string_view text, bool separated ) {
		for ( const bool compat : { false, true } ) {
			const auto [ composed, decomposed ] = reference_forms( text, compat );
			const auto compose_form             = compat ? form::nfkc : form::nfc;
			const auto decompose_form           = compat ? form::nfkd : form::nfd;
			check( unicode_normalize( text, compose_form ) == composed, compat ? "corpus NFKC" : "corpus NFC" );
			check( unicode_normalize( text, decompose_form ) == decomposed, compat ? "corpus NFKD" : "corpus NFD" );
			if ( separated ) {
				check( unicode_normalize( decomposed, compose_form ) == composed, compat ? "NFKC after NFKD" : "NFC after NFD" );
			}
		}
	}

	void every_scalar() {
		std::string separated, dense;
		separated.reserve( 0x550000 );
		dense.reserve( 0x440000 );
		for ( uint32_t cp = 0; cp <= 0x10ffff; ++cp ) {
			if ( 0xd800 <= cp && cp <= 0xdfff )
				continue;
			char buffer[ 4 ];
			char* end = buffer;
			codepoint_cvt<char>::encode( cp, end );
			const auto size = size_t( end - buffer );
			separated.append( buffer, size ).push_back( ' ' );
			dense.append( buffer, size );
		}
		corpus_matches_reference( separated, true );
		corpus_matches_reference( dense, false );
	}

	void quick_checks() {
		for ( auto text : { "plain ascii", "fi AB 2", "caf\u00e9 r\u00e9sum\u00e9", "\ud55c\uad6d\uc5b4 \u30c6\u30b9\u30c8" } ) {
			check( is_nfc( text ) && is_nfkc( text ), "composed text quick check" );
		}
		for ( auto text : { "cafe\u0301", "a\u0316\u0301b", "a\u0301\u0316b", "q\u0301" } ) {
			check( !is_nfc( text ) && !is_nfkc( text ), "Maybe and unordered text quick check" );
		}
		for ( auto text : { "\ufb01", "\uff21", "\u00b5" } ) {
			check( is_nfc( text ) && !is_nfkc( text ), "compatibility differs from canonical quick check" );
		}
		for ( auto text : { "plain ascii", "fi AB 2", "\ufb01 \uff21 \u00b2 \u00b5 \u2460", "caf\u00e9 r\u00e9sum\u00e9", "cafe\u0301", "\ud55c\uad6d\uc5b4", "\u1100\u1161", "a\u0301\u0316b", "\ufb01x A\u030a \u1100\u1161\u11a8 \u2460",
							"\U0001f468\u200d\U0001f469\u200d\U0001f467\u200d\U0001f466 \U0001f1f9\U0001f1f7", "\u4e2d\u6587English\u4e2d\u6587" } ) {
			check( is_nfc_codepoints( utf_codepoints( std::string_view( text ) ) ) == is_nfc( text ), "NFC raw and UTF-8 agreement" );
			check( is_nfkc_codepoints( utf_codepoints( std::string_view( text ) ) ) == is_nfkc( text ), "NFKC raw and UTF-8 agreement" );
		}
		constexpr std::array<uint32_t, 3> inert{ 0x41, 0xd800, 0x42 };
		check( is_nfc_codepoints( inert ) && is_nfkc_codepoints( inert ), "lone surrogate is inert" );
		for ( uint32_t cp : { 0xd800, 0x110000 } ) {
			const std::array<uint32_t, 3> separated{ 0x0315, cp, 0x0316 };
			check( is_nfc_codepoints( separated ) && is_nfkc_codepoints( separated ), "invalid scalar resets CCC ordering" );
		}
		check( canonical_combining_class( 'a' ) == 0, "starter CCC" );
		check( canonical_combining_class( 0x0301 ) == 230, "acute CCC" );
		check( canonical_combining_class( 0x0316 ) == 220, "grave below CCC" );
		check( canonical_combining_class( 0x3099 ) == 8, "kana voicing CCC" );
		check( canonical_combining_class( 0x110000 ) == 0, "out-of-range CCC" );
	}

	void simd_boundaries() {
		for ( size_t prefix : { 15, 16, 79, 80, 143, 144, 207, 208, 271, 272 } ) {
			const std::string ascii( prefix, 'x' );
			const std::string tail( 145, 'y' );
			check( is_nfc( ascii + tail ), "ASCII quick-check at SIMD boundaries" );
			check( !is_nfc( ascii + "A\u030a" + tail ), "SIMD prefix stops at decomposed input" );
			check( unicode_normalize( ascii + "\uac01" + tail, form::nfd ) == ascii + "\u1100\u1161\u11a8" + tail, "backward SIMD suffix preserves decomposition boundary" );
		}
		std::string unordered = "q", ordered = "q";
		for ( int i = 0; i < 20; ++i ) {
			unordered += "\u0307\u0323";
			ordered += "\u0323";
		}
		for ( int i = 0; i < 20; ++i )
			ordered += "\u0307";
		check( unicode_normalize( unordered, form::nfc ) == ordered, "ordering beyond stack capacity" );
	}
}

int main() {
	examples();
	capacity();
	every_scalar();
	quick_checks();
	simd_boundaries();
	return failures != 0;
}
