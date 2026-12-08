#include <xstd/serialization.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
	struct padded {
		char tag;
		uint32_t count;
		bool operator==( const padded& ) const = default;
	};
	struct nested {
		padded item;
		char tail;
		bool operator==( const nested& ) const = default;
	};
	struct array_member {
		padded items[ 2 ];
		bool operator==( const array_member& ) const = default;
	};
	struct bits {
		uint8_t first : 3;
		uint8_t : 2;
		uint8_t last : 2;
		uint8_t next;
		bool operator==( const bits& ) const = default;
	};
	union payload {
		padded item;
		uint8_t tag;
	};
	struct union_member {
		payload data;
		char tail;
		bool operator==( const union_member& other ) const { return data.tag == other.data.tag && tail == other.tail; }
	};
	struct floats {
		float x, y;
		bool operator==( const floats& ) const = default;
	};

	template<typename T>
	struct capture {
		std::array<uint8_t, sizeof( T )> data{};

		void add_bytes( const T& value ) { add_bytes( reinterpret_cast<const uint8_t*>( &value ), sizeof( T ) ); }
		void add_bytes( const uint8_t* bytes, size_t count ) {
			if ( count == data.size() )
				std::memcpy( data.data(), bytes, count );
		}
	};

	template<typename T>
	bool check( const char* name, const T& value, const std::array<uint8_t, sizeof( T )>& mask ) {
		std::array<uint8_t, sizeof( T )> raw;
		std::memcpy( raw.data(), &value, raw.size() );
		auto canonical = raw;
		for ( size_t i = 0; i != raw.size(); ++i )
			canonical[ i ] &= mask[ i ];
#if HAS_REFLECTION
		const auto& expected = canonical;
#else
		const auto& expected = raw;
#endif
		const auto serialized = xstd::serialize( value, true );
		capture<T> hasher;
		xstd::basic_hasher<capture<T>, T>::extend( hasher, value );
		if ( serialized != std::vector<uint8_t>( expected.begin(), expected.end() ) || hasher.data != expected ) {
			std::fprintf( stderr, "%s byte mismatch\n", name );
			return false;
		}

		// Both producer layouts must deserialize in either build.
		//
		if ( !( xstd::deserialize<T>( xstd::serialization{ raw, true } ) == value ) || !( xstd::deserialize<T>( xstd::serialization{ canonical, true } ) == value ) ) {
			std::fprintf( stderr, "%s round-trip mismatch\n", name );
			return false;
		}
		return true;
	}

	constexpr auto padded_mask = [] {
		std::array<uint8_t, sizeof( padded )> mask{};
		mask[ offsetof( padded, tag ) ] = UINT8_MAX;
		std::fill_n( mask.begin() + offsetof( padded, count ), sizeof( padded::count ), UINT8_MAX );
		return mask;
	}();
}

int main() {
	bool ok = true;
	padded p;
	std::memset( &p, 0xAA, sizeof( p ) );
	p.tag   = 'P';
	p.count = 0x12345678;
	ok &= check( "padded", p, padded_mask );

	nested n;
	std::memset( &n, 0xAA, sizeof( n ) );
	n.item.tag   = 'N';
	n.item.count = 0x11223344;
	n.tail       = 'T';
	std::array<uint8_t, sizeof( n )> nested_mask{};
	std::copy( padded_mask.begin(), padded_mask.end(), nested_mask.begin() + offsetof( nested, item ) );
	nested_mask[ offsetof( nested, tail ) ] = UINT8_MAX;
	ok &= check( "nested", n, nested_mask );

	array_member a;
	std::memset( &a, 0xAA, sizeof( a ) );
	std::array<uint8_t, sizeof( a )> array_mask{};
	for ( size_t i = 0; i != 2; ++i ) {
		a.items[ i ].tag   = char( 'A' + i );
		a.items[ i ].count = uint32_t( 42 + i );
		std::copy( padded_mask.begin(), padded_mask.end(), array_mask.begin() + offsetof( array_member, items ) + i * sizeof( padded ) );
	}
	ok &= check( "array member", a, array_mask );

	bits b;
	std::memset( &b, 0xAA, sizeof( b ) );
	b.first = 5;
	b.last  = 3;
	b.next  = 42;
	std::array<uint8_t, sizeof( b )> bits_mask{};
	bits_mask[ 0 ]                      = std::endian::native == std::endian::big ? 0xE6 : 0x67;
	bits_mask[ offsetof( bits, next ) ] = UINT8_MAX;
	ok &= check( "bit-fields", b, bits_mask );

	union_member u;
	std::memset( &u, 0xAA, sizeof( u ) );
	u.data.tag = 5;
	u.tail     = 'U';
	std::array<uint8_t, sizeof( u )> union_mask{};
	std::fill_n( union_mask.begin() + offsetof( union_member, data ), sizeof( payload ), UINT8_MAX );
	union_mask[ offsetof( union_member, tail ) ] = UINT8_MAX;
	ok &= check( "union member", u, union_mask );

	floats f;
	std::memset( &f, 0xAA, sizeof( f ) );
	f.x = -0.f;
	f.y = 1.5f;
	std::array<uint8_t, sizeof( f )> floats_mask;
	floats_mask.fill( UINT8_MAX );
	ok &= check( "padding-free floats", f, floats_mask );
	return !ok;
}
