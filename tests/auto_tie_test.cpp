#include <xstd/formatting.hpp>
#include <xstd/hashable.hpp>
#include <xstd/serialization.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <tuple>

namespace {
	struct raw_record {
		uint8_t kind;
		uint32_t id;
	};

	struct partial_record {
		std::string value;
		int ignored = 7;

		auto tie() { return std::tie( value ); }
	};

	struct record {
		std::string name;
		int id;
	};

	struct empty_record {};
	struct derived_record : record {};
	struct record_with_base : empty_record {
		std::string name;
	};
	struct mixed_record : record {
		int extra;
	};
	struct array_record {
		int items[ 2 ];
	};
	struct bit_record {
		unsigned bits : 2;
	};
	struct reference_record {
		int& value;
	};
	struct anonymous_union_record {
		std::string name;
		union {
			int value;
		};
	};
	union union_record {
		int value;
	};

	static_assert( xstd::Tiable<partial_record> && !xstd::AutoTiable<partial_record> );
	static_assert( !xstd::AutoTiable<mixed_record> );
	static_assert( !xstd::AutoTiable<decltype( array_record::items )> && !xstd::AutoTiable<array_record> );
	static_assert( !xstd::AutoTiable<bit_record> && !xstd::AutoTiable<reference_record> );
	static_assert( !xstd::AutoTiable<union_record> );
#if HAS_REFLECTION
	static_assert( !xstd::AutoTiable<anonymous_union_record> );
#endif

	int failures = 0;
	void expect( bool ok, const char* message ) {
		if ( !ok ) {
			std::fprintf( stderr, "%s\n", message );
			++failures;
		}
	}

	void print_hex( const auto& bytes ) {
		for ( auto b : bytes )
			std::printf( "%02x", unsigned( b ) );
		std::putchar( '\n' );
	}
}

int main() {
	const partial_record partial{ "kept", 42 };
	const partial_record same{ "kept", -1 };
	const auto partial_bytes     = xstd::serialize( partial, true );
	const auto partial_hash      = xstd::make_hash( partial );
	const auto partial_roundtrip = xstd::deserialize<partial_record>( xstd::serialization{ partial_bytes, true } );
	expect( xstd::tie_equal_to{}( partial, same ) && !xstd::tie_less_than{}( same, partial ), "explicit comparisons must ignore untied members" );
	expect( partial_hash == xstd::make_hash( same.value ), "explicit hash must hash only the tied member" );
	expect( partial_bytes == xstd::serialize( same.value, true ) && partial_roundtrip.value == "kept" && partial_roundtrip.ignored == 7, "explicit serialization must omit the untied member" );
	expect( xstd::fmt::as_string( partial ) == xstd::fmt::as_string( std::tie( partial.value ) ), "explicit formatting must remain tuple formatting" );

	raw_record raw;
	std::memset( &raw, 0, sizeof( raw ) );
	raw.kind = 0x7f;
	raw.id   = 0x12345678;
	std::array<uint8_t, sizeof( raw )> raw_bytes{};
	std::memcpy( raw_bytes.data() + offsetof( raw_record, kind ), &raw.kind, sizeof( raw.kind ) );
	std::memcpy( raw_bytes.data() + offsetof( raw_record, id ), &raw.id, sizeof( raw.id ) );
	const auto serialized = xstd::serialize( raw, true );
	const auto hash       = xstd::make_hash( raw );
	auto expected_hash    = xstd::hash_t{};
	expected_hash.add_bytes( raw_bytes.data(), raw_bytes.size() );
	expect( std::ranges::equal( serialized, raw_bytes ), "trivial serialization must retain the raw memory layout" );
	expect( hash == expected_hash, "trivial hashing must retain the raw memory layout" );
	const auto raw_roundtrip = xstd::deserialize<raw_record>( xstd::serialization{ serialized, true } );
	expect( raw_roundtrip.kind == raw.kind && raw_roundtrip.id == raw.id, "trivial serialization must round-trip" );
	print_hex( serialized );
	std::puts( hash.to_string().c_str() );
	print_hex( partial_bytes );
	std::puts( partial_hash.to_string().c_str() );

#if HAS_REFLECTION || HAS_STRUCTURED_BINDING_PACKS
	static_assert( xstd::AutoTiable<record> && xstd::AutoTiable<empty_record> );
	expect( xstd::fmt::as_string( empty_record{} ) == "{}", "empty member ties must format with empty braces" );
	static_assert( !std::is_trivially_copyable_v<record> );
	const record a{ "alpha", 1 }, b{ "alpha", 2 };
	const auto bytes    = xstd::serialize( a );
	const auto restored = xstd::deserialize<record>( bytes );
	expect( restored.name == a.name && restored.id == a.id, "both aggregate members must round-trip" );
	expect( xstd::make_hash( a ) == xstd::make_hash( a.name, a.id ), "aggregate hashing must hash all members in order" );
	expect( xstd::tie_equal_to{}( a, restored ) && !xstd::tie_equal_to{}( a, b ), "aggregate equality must include both members" );
	expect( xstd::tie_less_than{}( a, b ) && !xstd::tie_less_than{}( b, a ), "aggregate ordering must include both members" );
	const derived_record inherited{ a };
	expect( xstd::tie_members( inherited ) == std::tie( a.name, a.id ), "inherited members must bind in declaration order" );
	const record_with_base empty_base{ {}, "base" };
	expect( xstd::tie_members( empty_base ) == std::tie( empty_base.name ), "empty bases must not appear in the member tie" );
	const auto text = xstd::fmt::as_string( a );
	#if HAS_REFLECTION
	expect( text == "{name: alpha, id: 1}", "reflection must label members" );
	#else
	expect( text == "{alpha, 1}", "structured bindings must print like a tuple" );
	#endif
#else
	static_assert( !xstd::AutoTiable<record> && !xstd::AutoTiable<empty_record> );
#endif

	return failures != 0;
}
