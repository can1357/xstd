#pragma once
#include "type_helpers.hpp"
#include <algorithm>
#include <bit>
#include <array>
#include <cstring>
#include <span>
#include "bitwise.hpp"

#if ARM64_TARGET
	#if MS_COMPILER
		#include <arm64_neon.h>
	#else
		#include <arm_neon.h>
	#endif
#elif AMD64_TARGET && MS_COMPILER
	#include <immintrin.h>
#endif

// [[Configuration]]
// XSTD_SIMD_WIDTH: Defines the default SIMD length for xstd::max_vec_t.
//
#ifndef XSTD_SIMD_WIDTH
	#if AMD64_TARGET
		#if __AVX512DQ__
			#define XSTD_SIMD_WIDTH ( 512 / 8 )
		#elif __AVX__
			#define XSTD_SIMD_WIDTH ( 256 / 8 )
		#else
			#define XSTD_SIMD_WIDTH ( 128 / 8 )
		#endif
	#else
		#define XSTD_SIMD_WIDTH ( 128 / 8 )
	#endif
#endif

// Declare helper to check vector builtins.
//
#if XSTD_VECTOR_EXT
	#define __has_vector_builtin( x )      __has_builtin( x )
	#define __has_ia32_vector_builtin( x ) AMD64_TARGET&& __has_builtin( x )
#else
	#define __has_vector_builtin( x )      0
	#define __has_ia32_vector_builtin( x ) 0
#endif

// Implements wrappers around Clang vector extensions with fallbacks for non-Clang compilers.
//
namespace xstd {
	namespace impl {
		// Comparison result helper.
		//
		template<typename T> struct comparison_unit;
		template<typename T> requires ( sizeof( T ) == 1 )
		struct comparison_unit<T> {
			using type = char;
		};
		template<typename T> requires ( sizeof( T ) == 2 )
		struct comparison_unit<T> {
			using type = int16_t;
		};
		template<typename T> requires ( sizeof( T ) == 4 )
		struct comparison_unit<T> {
			using type = int32_t;
		};
		template<typename T> requires ( sizeof( T ) == 8 )
		struct comparison_unit<T> {
			using type = int64_t;
		};
	};
	// Sequence helpers.
	//
	namespace impl {
		template<size_t I, size_t N1, size_t N2, int... Ix>
		FORCE_INLINE constexpr auto make_slice_sequence() {
			// If we reached the end, return it:
			if constexpr ( I == N2 )
				return std::integer_sequence<int, Ix...>{};
			// If we're at the current vector:
			else if constexpr ( I < N1 )
				return make_slice_sequence<I + 1, N1, N2, Ix..., int( I )>();
			// Pad with the first lane of the zero vector.
			else
				return make_slice_sequence<I + 1, N1, N2, Ix..., int( N1 )>();
		}
		template<size_t I, size_t N1, size_t N2, int... Ix>
		FORCE_INLINE constexpr auto make_combination_sequence() {
			// Extended max index.
			constexpr size_t NE = N1 >= N2 ? N1 : N2;

			// If we reached the end, return it:
			if constexpr ( I == ( N1 + N2 ) )
				return std::integer_sequence<int, Ix...>{};
			// If we're at the first vector:
			else if constexpr ( I < N1 )
				return make_combination_sequence<I + 1, N1, N2, Ix..., int( I )>();
			// If we're at the second vector:
			else
				return make_combination_sequence<I + 1, N1, N2, Ix..., int( NE + ( I - N1 ) )>();
		}
	};
	template<size_t N1, size_t N2> constexpr auto make_resize_sequence() { return impl::make_slice_sequence<0, N1, N2>(); }
	template<size_t N1, size_t N2> constexpr auto make_combination_sequence() { return impl::make_combination_sequence<0, N1, N2>(); }
	template<size_t N1, size_t Offset, size_t Count> constexpr auto make_slice_sequence() { return impl::make_slice_sequence<Offset, N1, ( Offset + Count )>(); }

	template<Arithmetic T, size_t N>
	union xvec {
		static constexpr size_t Length     = N;
		static constexpr size_t ByteLength = sizeof( T ) * N;
		using native_type                  = native_vector<T, N>;

		// Storage.
		//
		std::array<T, N> _data = {};
		native_vector<T, N> _nat;

		// Default copy.
		//
		constexpr xvec( const xvec& )            = default;
		constexpr xvec& operator=( const xvec& ) = default;

		// Construction by native vector.
		//
		FORCE_INLINE explicit constexpr xvec( std::in_place_t, native_vector<T, N> nat ) noexcept : _nat( nat ) {}

		// Construction by value.
		//
#if XSTD_VECTOR_EXT
		template<typename... Tx> requires ( Convertible<Tx, T> && ... )
		FORCE_INLINE constexpr xvec( Tx... values ) noexcept {
			if ( !std::is_constant_evaluated() )
				_nat = native_vector<T, N>{ T( values )... };
			else {
				T arr[] = { T( values )... };
				for ( size_t i = 0; i != sizeof...( values ); i++ )
					_data[ i ] = arr[ i ];
			}
		}
#else
		template<typename... Tx> requires ( Convertible<Tx, T> && ... )
		FORCE_INLINE constexpr xvec( Tx... values ) noexcept : _data{ T( values )... } {}
#endif

		// Construction by load.
		//
		FORCE_INLINE constexpr static xvec load( const T* from ) noexcept {
			if ( !std::is_constant_evaluated() )
				return load( static_cast<const void*>( from ) );

			xvec result{};
			for ( size_t i = 0; i != N; i++ )
				result._data[ i ] = from[ i ];
			return result;
		}
		FORCE_INLINE static xvec load( const void* from ) noexcept {
			// The source need not contain native vector objects. Read its bytes
			// without imposing the vector type's alignment or aliasing rules.
			//
			native_type value{};
			std::memcpy( &value, from, ByteLength );
			return xvec( std::in_place_t{}, value );
		}

		// Construction by broadcast.
		//
		FORCE_INLINE constexpr static xvec broadcast( T value ) noexcept {
#if XSTD_VECTOR_EXT && CLANG_COMPILER
			if ( !std::is_constant_evaluated() )
				return xvec( std::in_place_t{}, native_vector<T, N>( value ) );
#endif
			return xvec{} + value;
		}

		// Indexing.
		//
		FORCE_INLINE constexpr T at( size_t n ) const noexcept {
			if ( !std::is_constant_evaluated() )
				return _nat[ n ];
			else
				return _data[ n ];
		}
		FORCE_INLINE constexpr void set( size_t n, T value ) noexcept {
			if ( !std::is_constant_evaluated() )
				_nat[ n ] = value;
			else
				_data[ n ] = value;
		}

		struct mut_proxy {
			xvec& ref;
			const size_t n;
			FORCE_INLINE constexpr operator T() const noexcept { return ref.at( n ); }
			FORCE_INLINE constexpr mut_proxy& operator=( T v ) noexcept {
				ref.set( n, v );
				return *this;
			}
		};
		FORCE_INLINE constexpr T operator[]( size_t n ) const noexcept { return at( n ); }
		FORCE_INLINE constexpr mut_proxy operator[]( size_t n ) noexcept { return { *this, n }; }

		// Traits.
		//
		FORCE_INLINE _CONSTEVAL size_t size() const noexcept { return N; }
		FORCE_INLINE _CONSTEVAL size_t capacity() const noexcept { return N; }

		// Implement each operator.
		//
#define __DECLARE_UNARY( Op, Req )                                                                                                                                                                                                             \
	FORCE_INLINE constexpr xvec operator Op() const Req {                                                                                                                                                                                      \
		if constexpr ( XSTD_VECTOR_EXT )                                                                                                                                                                                                       \
			if ( !std::is_constant_evaluated() )                                                                                                                                                                                               \
				return xvec( std::in_place_t{}, Op _nat );                                                                                                                                                                                     \
		xvec result = {};                                                                                                                                                                                                                      \
		for ( size_t i = 0; i != N; i++ )                                                                                                                                                                                                      \
			result._data[ i ] = Op _data[ i ];                                                                                                                                                                                                 \
		return result;                                                                                                                                                                                                                         \
	}

#define __DECLARE_BINARY( Op, Opa, Req )                                                                                                                                                                                                       \
	FORCE_INLINE constexpr xvec operator Op( const xvec& other ) const Req {                                                                                                                                                                   \
		if constexpr ( XSTD_VECTOR_EXT )                                                                                                                                                                                                       \
			if ( !std::is_constant_evaluated() )                                                                                                                                                                                               \
				return xvec( std::in_place_t{}, _nat Op other._nat );                                                                                                                                                                          \
		xvec result = {};                                                                                                                                                                                                                      \
		for ( size_t i = 0; i != N; i++ )                                                                                                                                                                                                      \
			result._data[ i ] = _data[ i ] Op other[ i ];                                                                                                                                                                                      \
		return result;                                                                                                                                                                                                                         \
	}                                                                                                                                                                                                                                          \
	FORCE_INLINE constexpr xvec operator Op( T other ) const Req {                                                                                                                                                                             \
		if constexpr ( XSTD_VECTOR_EXT )                                                                                                                                                                                                       \
			if ( !std::is_constant_evaluated() )                                                                                                                                                                                               \
				return xvec( std::in_place_t{}, _nat Op other );                                                                                                                                                                               \
		xvec result = {};                                                                                                                                                                                                                      \
		for ( size_t i = 0; i != N; i++ )                                                                                                                                                                                                      \
			result._data[ i ] = _data[ i ] Op other;                                                                                                                                                                                           \
		return result;                                                                                                                                                                                                                         \
	}                                                                                                                                                                                                                                          \
	FORCE_INLINE constexpr xvec& operator Opa( const xvec& other ) Req {                                                                                                                                                                       \
		if constexpr ( XSTD_VECTOR_EXT ) {                                                                                                                                                                                                     \
			if ( !std::is_constant_evaluated() ) {                                                                                                                                                                                             \
				_nat Opa other._nat;                                                                                                                                                                                                           \
				return *this;                                                                                                                                                                                                                  \
			}                                                                                                                                                                                                                                  \
		}                                                                                                                                                                                                                                      \
		for ( size_t i = 0; i != N; i++ )                                                                                                                                                                                                      \
			_data[ i ] Opa other[ i ];                                                                                                                                                                                                         \
		return *this;                                                                                                                                                                                                                          \
	}                                                                                                                                                                                                                                          \
	FORCE_INLINE constexpr xvec& operator Opa( T other ) Req {                                                                                                                                                                                 \
		if constexpr ( XSTD_VECTOR_EXT ) {                                                                                                                                                                                                     \
			if ( !std::is_constant_evaluated() ) {                                                                                                                                                                                             \
				_nat Opa other;                                                                                                                                                                                                                \
				return *this;                                                                                                                                                                                                                  \
			}                                                                                                                                                                                                                                  \
		}                                                                                                                                                                                                                                      \
		for ( size_t i = 0; i != N; i++ )                                                                                                                                                                                                      \
			_data[ i ] Opa other;                                                                                                                                                                                                              \
		return *this;                                                                                                                                                                                                                          \
	}

		using cmpu_t = typename impl::comparison_unit<T>::type;
		using cmp_t  = xvec<cmpu_t, N>;
#define __DECLARE_COMPARISON( Op, Req )                                                                                                                                                                                                        \
	FORCE_INLINE constexpr cmp_t operator Op( const xvec& other ) const Req {                                                                                                                                                                  \
		if constexpr ( XSTD_VECTOR_EXT )                                                                                                                                                                                                       \
			if ( !std::is_constant_evaluated() )                                                                                                                                                                                               \
				return cmp_t( std::in_place_t{}, _nat Op other._nat );                                                                                                                                                                         \
		cmp_t result = {};                                                                                                                                                                                                                     \
		for ( size_t i = 0; i != N; i++ )                                                                                                                                                                                                      \
			result._data[ i ] = ( _data[ i ] Op other[ i ] ) ? cmpu_t( -1 ) : cmpu_t( 0 );                                                                                                                                                     \
		return result;                                                                                                                                                                                                                         \
	}                                                                                                                                                                                                                                          \
	FORCE_INLINE constexpr cmp_t operator Op( T other ) const Req {                                                                                                                                                                            \
		if constexpr ( XSTD_VECTOR_EXT )                                                                                                                                                                                                       \
			if ( !std::is_constant_evaluated() )                                                                                                                                                                                               \
				return cmp_t( std::in_place_t{}, _nat Op other );                                                                                                                                                                              \
		cmp_t result = {};                                                                                                                                                                                                                     \
		for ( size_t i = 0; i != N; i++ )                                                                                                                                                                                                      \
			result._data[ i ] = ( _data[ i ] Op other ) ? cmpu_t( -1 ) : cmpu_t( 0 );                                                                                                                                                          \
		return result;                                                                                                                                                                                                                         \
	}

		// Arithmetic.
		__DECLARE_BINARY( +, +=, noexcept );
		__DECLARE_BINARY( -, -=, noexcept );
		__DECLARE_BINARY( *, *=, noexcept );
		__DECLARE_BINARY( /, /=, noexcept );
		__DECLARE_BINARY( %, %=, noexcept );
		__DECLARE_UNARY( -, noexcept );

		// Binary.
		__DECLARE_BINARY( &, &=, noexcept requires Integral<T> );
		__DECLARE_BINARY( |, |=, noexcept requires Integral<T> );
		__DECLARE_BINARY( ^, ^=, noexcept requires Integral<T> );
		__DECLARE_BINARY( >>, >>=, noexcept requires Integral<T> );
		__DECLARE_BINARY( <<, <<=, noexcept requires Integral<T> );
		__DECLARE_UNARY( ~, noexcept requires Integral<T> );

		// Comparison.
		__DECLARE_COMPARISON( ==, noexcept );
		__DECLARE_COMPARISON( !=, noexcept );
		__DECLARE_COMPARISON( <=, noexcept );
		__DECLARE_COMPARISON( >=, noexcept );
		__DECLARE_COMPARISON( <, noexcept );
		__DECLARE_COMPARISON( >, noexcept );
#undef __DECLARE_UNARY
#undef __DECLARE_BINARY
#undef __DECLARE_COMPARISON

		// Cast to same-size vector.
		//
		template<typename Ty>
		[[nodiscard]] FORCE_INLINE constexpr xvec<Ty, ByteLength / sizeof( Ty )> reinterpret() const noexcept {
			if constexpr ( Same<Ty, T> )
				return *this;
			constexpr size_t N2 = ByteLength / sizeof( Ty );
			if constexpr ( XSTD_VECTOR_EXT )
				if ( !std::is_constant_evaluated() )
					return xvec<Ty, N2>( std::in_place_t{}, ( native_vector<Ty, N2> ) _nat );

			xvec<Ty, N2> result = {};
			result._data        = xstd::bit_cast<std::array<Ty, N2>>( _data );
			return result;
		}
		template<typename Ty, size_t N2> requires ( N2 == ( ByteLength / sizeof( T ) ) )
		FORCE_INLINE constexpr operator xvec<Ty, N2>() const noexcept {
			return reinterpret<Ty>();
		}
		FORCE_INLINE constexpr xvec<char, ByteLength> bytes() const noexcept { return reinterpret<char>(); }

		// Cast to same-length vector.
		//
		template<typename Ty>
		[[nodiscard]] FORCE_INLINE constexpr xvec<Ty, N> cast() const noexcept {
			if constexpr ( Same<Ty, T> )
				return *this;
			if constexpr ( sizeof( T ) == sizeof( Ty ) && Integral<T> && Integral<Ty> )
				return reinterpret<Ty>();

#if __has_vector_builtin( __builtin_convertvector )
			if ( !std::is_constant_evaluated() )
				return xvec<Ty, N>( std::in_place_t{}, __builtin_convertvector( _nat, native_vector<Ty, N> ) );
#endif
			xvec<Ty, N> result = {};
			for ( size_t i = 0; i != N; i++ )
				result._data[ i ] = ( Ty ) _data[ i ];
			return result;
		}

		// Array conversion.
		//
		FORCE_INLINE constexpr operator std::array<T, N>() const noexcept { return _data; }
		FORCE_INLINE constexpr std::array<T, N> to_array() const noexcept { return _data; }

		// Vector shuffle. Use -1 only for lanes whose values do not matter.
		//
		template<int... Ix>
		FORCE_INLINE constexpr xvec<T, sizeof...( Ix )> shuffle( const xvec& other, std::integer_sequence<int, Ix...> seq = {} ) const noexcept {
			// NVCC cannot expand index packs in this builtin; use the unrolled fallback.
#if !defined( __NVCC__ ) && __has_vector_builtin( __builtin_shufflevector )
			if ( !std::is_constant_evaluated() )
				return xvec<T, sizeof...( Ix )>( std::in_place_t{}, __builtin_shufflevector( _nat, other._nat, Ix... ) );
#endif

			xvec<T, sizeof...( Ix )> out = {};
			auto emplace                 = [ & ]<int Current, int... Rest>( auto&& self, std::integer_sequence<int, Current, Rest...> ) FORCE_INLINE {
				constexpr size_t I = sizeof...( Ix ) - ( sizeof...( Rest ) + 1 );
				if constexpr ( Current >= 0 ) {
					if constexpr ( Current < N )
						out._data[ I ] = _data[ Current ];
					else
						out._data[ I ] = other._data[ Current - N ];
				} else {
					if ( std::is_constant_evaluated() )
						out._data[ I ] = 0;
				}

				if constexpr ( sizeof...( Rest ) != 0 )
					self( self, std::integer_sequence<int, Rest...>{} );
			};
			emplace( emplace, seq );
			return out;
		}

		// Vector slicing and resizing zero-fill lanes past the input.
		//
		template<size_t Offset, size_t _Count = std::string::npos> requires ( Offset < N )
		[[nodiscard]] FORCE_INLINE constexpr auto slice() const noexcept {
			constexpr size_t Count = _Count == std::string::npos ? ( N - Offset ) : _Count;
			if constexpr ( Count <= N - Offset )
				return shuffle( *this, make_slice_sequence<N, Offset, Count>() );
			else
				return shuffle( xvec{}, make_slice_sequence<N, Offset, Count>() );
		}
		template<size_t N2>
		[[nodiscard]] FORCE_INLINE constexpr xvec<T, N2> resize() const noexcept {
			if constexpr ( N2 == N )
				return *this;
			else
				return slice<0, N2>();
		}

		// Vector combine.
		//
		template<size_t N2>
		[[nodiscard]] FORCE_INLINE constexpr xvec<T, N + N2> combine( const xvec<T, N2>& other ) const noexcept {
			constexpr size_t NE = N >= N2 ? N : N2;
			auto a              = resize<NE>();
			auto b              = other.template resize<NE>();
			return a.shuffle( b, make_combination_sequence<N, N2>() );
		}
		[[nodiscard]] FORCE_INLINE constexpr xvec<T, N + 1> combine( T value ) const noexcept {
			auto result = resize<N + 1>();
			result.set( N, value );
			return result;
		}

		// Vector zero comparison.
		//
		FORCE_INLINE constexpr bool is_zero() const noexcept {
			// Fix odd sizes.
			//
			auto vec_bytes = bytes();
			if constexpr ( ByteLength != std::bit_ceil( ByteLength ) ) {
				return vec_bytes.template resize<std::bit_ceil( ByteLength )>().is_zero();
			}
			// Handle integral sizes.
			//
			else if constexpr ( ByteLength <= 8 ) {
				using U = convert_uint_t<decltype( vec_bytes._data )>;
				return xstd::bit_cast<U>( vec_bytes._data ) == 0;
			}

			// Handle hardware accelerated sizes.
			//
			if ( !std::is_constant_evaluated() ) {
#if AMD64_TARGET
	#if MS_COMPILER
		#if defined( __SSE4_2__ ) || defined( __AVX__ )
				if constexpr ( ByteLength == 16 )
					return ( bool ) _mm_testz_si128( bit_cast<__m128i>( vec_bytes._nat ), bit_cast<__m128i>( vec_bytes._nat ) );
		#endif
		#if defined( __AVX__ )
				if constexpr ( ByteLength == 32 )
					return ( bool ) _mm256_testz_si256( bit_cast<__m256i>( vec_bytes._nat ), bit_cast<__m256i>( vec_bytes._nat ) );
		#endif
	#else
		#if __has_ia32_vector_builtin( __builtin_ia32_ptestz128 )
				if constexpr ( ByteLength == 16 )
					return ( bool ) __builtin_ia32_ptestz128( bit_cast<native_vector<long long, 2>>( vec_bytes._nat ), bit_cast<native_vector<long long, 2>>( vec_bytes._nat ) );
		#endif
		#if __has_ia32_vector_builtin( __builtin_ia32_ptestz256 )
				if constexpr ( ByteLength == 32 )
					return ( bool ) __builtin_ia32_ptestz256( bit_cast<native_vector<long long, 4>>( vec_bytes._nat ), bit_cast<native_vector<long long, 4>>( vec_bytes._nat ) );
		#endif
	#endif
#endif

				// Handle extended sizes.
				//
				if constexpr ( ByteLength > 32 ) {
					if constexpr ( !( ByteLength % 2 ) ) {
						constexpr size_t HalfLength = ByteLength / 2;
						auto vtmp                   = vec_bytes.template resize<HalfLength>();
						vtmp |= vec_bytes.template slice<HalfLength, HalfLength>();
						return vtmp.is_zero();
					} else {
						return vec_bytes.template resize<32>().is_zero() & vec_bytes.template slice<32>().is_zero();
					}
				}
			}

			// Handle constexpr.
			//
			uint8_t result = 0;
			for ( size_t i = 0; i != ByteLength; i++ )
				result |= vec_bytes._data[ i ];
			return result == 0;
		}

		// Creates a mask made up of the most significant bit of each byte.
		//
		FORCE_INLINE constexpr auto bmask() const noexcept requires ( ByteLength <= 64 )
		{
#if ARM64_TARGET
			if constexpr ( ByteLength == 16 || ByteLength == 32 || ByteLength == 64 ) {
				if ( !std::is_constant_evaluated() ) {
					// Expand each byte's sign bit, mask it with its bit position,
					// then pairwise-add the disjoint bits across registers.
					//
					const auto positions = vreinterpretq_u8_u64( vdupq_n_u64( 0x8040201008040201ull ) );
					auto byte_vec        = bytes();
					auto chunk           = [ & ]<size_t I>() {
						auto lanes = byte_vec.template slice<I, 16>();
						auto signs = vcltq_s8( xstd::bit_cast<int8x16_t>( lanes._nat ), vdupq_n_s8( 0 ) );
						return vandq_u8( signs, positions );
					};
					const auto m0 = chunk.template operator()<0>();
					if constexpr ( ByteLength == 16 ) {
						const auto s0 = vpaddq_u8( m0, m0 );
						const auto s1 = vpaddq_u8( s0, s0 );
						return uint32_t( vgetq_lane_u16( vreinterpretq_u16_u8( vpaddq_u8( s1, s1 ) ), 0 ) );
					} else {
						const auto s0 = vpaddq_u8( m0, chunk.template operator()<16>() );
						if constexpr ( ByteLength == 32 ) {
							const auto s1 = vpaddq_u8( s0, s0 );
							return vgetq_lane_u32( vreinterpretq_u32_u8( vpaddq_u8( s1, s1 ) ), 0 );
						} else {
							const auto s1 = vpaddq_u8( chunk.template operator()<32>(), chunk.template operator()<48>() );
							const auto s2 = vpaddq_u8( s0, s1 );
							return vgetq_lane_u64( vreinterpretq_u64_u8( vpaddq_u8( s2, s2 ) ), 0 );
						}
					}
				}
			}
#endif
#if AMD64_TARGET && CLANG_COMPILER
			if constexpr ( ByteLength == 64 ) {
				if ( !std::is_constant_evaluated() ) {
					// Let LLVM pick the movemask for the enclosing function's
					// target, including function-local AVX-512 multiversioning.
					//
					using packed_mask = bool __attribute__( ( ext_vector_type( 64 ) ) );
					const auto signs  = reinterpret<int8_t>()._nat < int8_t( 0 );
					return xstd::bit_cast<uint64_t>( __builtin_convertvector( signs, packed_mask ) );
				}
			}
#endif
			if constexpr ( 32 < ByteLength ) {
				auto byte_vec = bytes();
				uint32_t low  = byte_vec.template slice<0, 32>().bmask();
				uint32_t high = byte_vec.template slice<32, 32>().bmask();
				return low | ( uint64_t( high ) << 32 );
			} else {
				auto byte_vec = bytes();

				// Fix odd sizes.
				//
				if constexpr ( ByteLength != std::bit_ceil( ByteLength ) )
					return byte_vec.template resize<std::bit_ceil( ByteLength )>().bmask();

				// Handle hardware accelerated sizes.
				//
				if ( !std::is_constant_evaluated() ) {
#if AMD64_TARGET
	#if MS_COMPILER
					if constexpr ( ByteLength == 16 )
						return ( uint32_t ) _mm_movemask_epi8( bit_cast<__m128i>( byte_vec._nat ) );
		#if defined( __AVX2__ )
					if constexpr ( ByteLength == 32 )
						return ( uint32_t ) _mm256_movemask_epi8( bit_cast<__m256i>( byte_vec._nat ) );
		#endif
	#else
		#if __has_ia32_vector_builtin( __builtin_ia32_pmovmskb128 )
					if constexpr ( ByteLength == 16 )
						return ( uint32_t ) __builtin_ia32_pmovmskb128( byte_vec._nat );
		#endif
		#if __has_ia32_vector_builtin( __builtin_ia32_pmovmskb256 )
					if constexpr ( ByteLength == 32 )
						return ( uint32_t ) __builtin_ia32_pmovmskb256( byte_vec._nat );
		#endif
	#endif
#endif
					// Handle shrinked sizes.
					//
					if constexpr ( ByteLength != 1 && ByteLength <= 8 )
						return byte_vec.template resize<16>().bmask();
				}

				// Handle constexpr.
				//
				uint32_t result = 0;
				for ( size_t i = 0; i != ByteLength; i++ )
					result |= ( ( byte_vec.at( i ) >> 7 ) & 1 ) << i;
				return result;
			}
		}

		// Creates a mask made up of the most significant bit of each element(!).
		//
		FORCE_INLINE constexpr auto mask() const noexcept requires ( Length <= 64 && Arithmetic<T> )
		{
			if constexpr ( sizeof( T ) == 1 ) {
				return bmask();
			} else if constexpr ( ByteLength > 64 ) {
#if !AMD64_TARGET && !MS_COMPILER
				if ( !std::is_constant_evaluated() )
					return uint64_t( narrow_bmask() );
#endif
				// Wide vectors cannot use a single byte mask before compression.
				//
				constexpr size_t half = Length / 2;
				return uint64_t( slice<0, half>().mask() ) | ( uint64_t( slice<half>().mask() ) << half );
			} else if constexpr ( sizeof( T ) == 2 ) {
#if !AMD64_TARGET && !MS_COMPILER
				if ( !std::is_constant_evaluated() )
					return uint64_t( narrow_bmask() );
#endif
				return bit_pext<uint64_t>( bmask(), 0xAAAAAAAAAAAAAAAAull );
			} else if constexpr ( sizeof( T ) == 4 ) {
				// Handle hardware accelerated sizes.
				//
				if ( !std::is_constant_evaluated() ) {
#if AMD64_TARGET
	#if MS_COMPILER
					if constexpr ( ByteLength == 16 )
						return ( uint32_t ) _mm_movemask_ps( bit_cast<__m128>( _nat ) );
		#if defined( __AVX__ )
					if constexpr ( ByteLength == 32 )
						return ( uint32_t ) _mm256_movemask_ps( bit_cast<__m256>( _nat ) );
		#endif
	#else
		#if __has_ia32_vector_builtin( __builtin_ia32_movmskps )
					if constexpr ( ByteLength == 16 )
						return ( uint32_t ) __builtin_ia32_movmskps( bit_cast<native_vector<float, 4>>( _nat ) );
		#endif
		#if __has_ia32_vector_builtin( __builtin_ia32_movmskps256 )
					if constexpr ( ByteLength == 32 )
						return ( uint32_t ) __builtin_ia32_movmskps256( bit_cast<native_vector<float, 8>>( _nat ) );
		#endif
	#endif
#endif
				}
#if !AMD64_TARGET && !MS_COMPILER
				if ( !std::is_constant_evaluated() )
					return uint32_t( narrow_bmask() );
#endif
				return ( uint32_t ) bit_pext<uint64_t>( bmask(), 0x8888888888888888ull );
			} else if constexpr ( sizeof( T ) == 8 ) {
				// Handle hardware accelerated sizes.
				//
				if ( !std::is_constant_evaluated() ) {
#if AMD64_TARGET
	#if MS_COMPILER
					if constexpr ( ByteLength == 16 )
						return ( uint32_t ) _mm_movemask_pd( bit_cast<__m128d>( _nat ) );
		#if defined( __AVX__ )
					if constexpr ( ByteLength == 32 )
						return ( uint32_t ) _mm256_movemask_pd( bit_cast<__m256d>( _nat ) );
		#endif
	#else
		#if __has_ia32_vector_builtin( __builtin_ia32_movmskpd )
					if constexpr ( ByteLength == 16 )
						return ( uint32_t ) __builtin_ia32_movmskpd( bit_cast<native_vector<double, 2>>( _nat ) );
		#endif
		#if __has_ia32_vector_builtin( __builtin_ia32_movmskpd256 )
					if constexpr ( ByteLength == 32 )
						return ( uint32_t ) __builtin_ia32_movmskpd256( bit_cast<native_vector<double, 4>>( _nat ) );
		#endif
	#endif
#endif
				}
#if !AMD64_TARGET && !MS_COMPILER
				if ( !std::is_constant_evaluated() )
					return uint32_t( narrow_bmask() );
#endif
				return ( uint32_t ) bit_pext<uint64_t>( bmask(), 0x8080808080808080ull );
			} else {
				static_assert( sizeof( T ) == -1, "Invalid size for mask()" );
			}
		}

#if !AMD64_TARGET && !MS_COMPILER
	   private:
		FORCE_INLINE uint64_t narrow_bmask() const noexcept {
			// Shift the high byte into place before narrowing: mask() works
			// for arbitrary values, not just all-ones/zero comparisons.
			//
			using S = convert_int_t<T>;
			auto hi = reinterpret<S>() >> S( ( sizeof( T ) - 1 ) * 8 );
			return hi.template cast<uint8_t>().bmask();
		}

	   public:
#endif

		// Vector equal comparison.
		//
		FORCE_INLINE constexpr bool equals( xvec<T, N> other ) const noexcept { return ( bytes() ^ other.bytes() ).is_zero(); }

		// Tie for hashing and string conversion.
		//
		FORCE_INLINE constexpr auto tie() noexcept { return std::tie( _data ); }
	};

	// Deduction guide.
	//
	template<typename T, typename... Tx>
	xvec( T, Tx... ) -> xvec<T, sizeof...( Tx ) + 1>;

	// Byte vector.
	//
	template<size_t N>
	using bvec = xvec<char, N>;

	// Common SIMD sizes.
	//
	template<typename T = char>
	using vec128_t = xvec<T, 16 / sizeof( T )>;
	template<typename T = char>
	using vec256_t = xvec<T, 32 / sizeof( T )>;
	template<typename T = char>
	using vec512_t = xvec<T, 64 / sizeof( T )>;
	template<typename T = char>
	using max_vec_t = xvec<T, XSTD_SIMD_WIDTH / sizeof( T )>;

	// Vector traits.
	//
	template<typename T>
	struct vector_traits;
	template<typename T, size_t N>
	struct vector_traits<xvec<T, N>> {
		using value_type             = T;
		static constexpr size_t size = N;
	};
	template<typename T> struct vector_traits<T&> : vector_traits<T> {};
	template<typename T> struct vector_traits<const T> : vector_traits<T> {};

	template<typename T>
	using vector_element_t = typename vector_traits<T>::value_type;
	template<typename T>
	static constexpr size_t vector_size_v = vector_traits<T>::size;
	template<typename T> concept Vector   = requires { typename vector_traits<T>::element_type; };

	// Vector operations.
	//
	namespace vec {
		// Syntax sugars.
		//
		template<typename Tn, typename T, size_t N>
		FORCE_INLINE inline constexpr xvec<Tn, N> cast( xvec<T, N> vec ) noexcept {
			return vec.template cast<Tn>();
		}
		template<typename T, size_t N>
		FORCE_INLINE inline constexpr bvec<sizeof( T[ N ] )> bytes( xvec<T, N> x ) noexcept {
			return x.bytes();
		}

		// Select per lane with an all-ones or all-zero mask.
		//
		template<typename M, typename T, size_t N> requires ( sizeof( M ) == sizeof( T ) )
		FORCE_INLINE inline constexpr xvec<T, N> select( const xvec<M, N>& mask, const xvec<T, N>& yes, const xvec<T, N>& no ) noexcept {
			using U = convert_uint_t<T>;
			auto m  = mask.template reinterpret<U>();
			return ( ( yes.template reinterpret<U>() & m ) | ( no.template reinterpret<U>() & ~m ) ).template reinterpret<T>();
		}

		// Vector broadcast.
		//
		template<Arithmetic T, size_t N>
		FORCE_INLINE inline constexpr xvec<T, N> broadcast( T value ) {
			return xvec<T, N>::broadcast( value );
		}
		template<Arithmetic T, size_t N> inline constexpr xvec<T, N> zero    = broadcast<T, N>( T( 0 ) );
		template<Arithmetic T, size_t N> inline constexpr xvec<T, N> inverse = broadcast<T, N>( ~T() );

		// Vector from varargs.
		//
		template<size_t N, Arithmetic T, Arithmetic... Tx> requires ( ( sizeof...( Tx ) + 1 ) <= N )
		FORCE_INLINE inline constexpr xvec<T, N> from_n( T value, Tx... rest ) {
			return xvec<T, N>( value, rest... );
		}
		template<Arithmetic T, Arithmetic... Tx>
		FORCE_INLINE inline constexpr xvec<T, ( sizeof...( Tx ) + 1 )> from( T value, Tx... rest ) {
			return xvec<T, ( sizeof...( Tx ) + 1 )>( value, rest... );
		}

		// Vector from array.
		//
		template<Arithmetic T, size_t N>
		FORCE_INLINE inline constexpr xvec<T, N> from( std::array<T, N> arr ) {
			xvec<T, N> vec = {};
			vec._data      = arr;
			return vec;
		}

		// Vector from constant span.
		//
		template<Arithmetic T, size_t N> requires ( N != std::dynamic_extent )
		FORCE_INLINE inline constexpr xvec<T, N> from( std::span<T, N> span ) {
			xvec<T, N> vec = {};
			for ( size_t n = 0; n != N; n++ )
				vec._data[ n ] = span[ n ];
			return vec;
		}

		// Element-wise operations.
		//
		template<typename T, size_t N>
		FORCE_INLINE inline constexpr xvec<T, N>( max )( xvec<T, N> x, xvec<T, N> y ) noexcept {
#if __has_vector_builtin( __builtin_elementwise_max )
			if ( !std::is_constant_evaluated() )
				return xvec<T, N>( std::in_place_t{}, __builtin_elementwise_max( x._nat, y._nat ) );
#endif
			for ( size_t i = 0; i != N; i++ )
				x[ i ] = std::max<T>( x[ i ], y[ i ] );
			return x;
		}
		template<typename T, size_t N>
		FORCE_INLINE inline constexpr xvec<T, N>( min )( xvec<T, N> x, xvec<T, N> y ) noexcept {
#if __has_vector_builtin( __builtin_elementwise_min )
			if ( !std::is_constant_evaluated() )
				return xvec<T, N>( std::in_place_t{}, __builtin_elementwise_min( x._nat, y._nat ) );
#endif
			for ( size_t i = 0; i != N; i++ )
				x[ i ] = std::min<T>( x[ i ], y[ i ] );
			return x;
		}

		// Permutation.
		//
		FORCE_INLINE inline constexpr xvec<int32_t, 8> perm8x32( xvec<int32_t, 8> vec, xvec<int32_t, 8> offsets ) {
#if __has_ia32_vector_builtin( __builtin_ia32_permvarsi256 )
			if ( !std::is_constant_evaluated() )
				return xvec<int32_t, 8>( std::in_place_t{}, __builtin_ia32_permvarsi256( vec._nat, offsets._nat ) );
#endif
			xvec<int32_t, 8> result = {};
			for ( size_t i = 0; i != 8; i++ )
				result[ i ] = ( int32_t ) vec[ offsets[ i ] % 8 ];
			return result;
		}

		// Vector reduction.
		//
		template<typename T, auto N>
		FORCE_INLINE inline constexpr T reduce_or( xvec<T, N> vec ) {
#if CLANG_COMPILER && !defined( __INTELLISENSE__ )
			if constexpr ( sizeof( vec._nat ) == sizeof( vec._data ) && N >= 4 )
				if ( !std::is_constant_evaluated() )
					return __builtin_reduce_or( vec._nat );
#endif
			T result = vec[ 0 ];
			for ( size_t i = 1; i != N; i++ )
				result |= vec[ i ];
			return result;
		}
		template<typename T, auto N>
		FORCE_INLINE inline constexpr T reduce_and( xvec<T, N> vec ) {
#if CLANG_COMPILER && !defined( __INTELLISENSE__ )
			if constexpr ( sizeof( vec._nat ) == sizeof( vec._data ) && N >= 4 )
				if ( !std::is_constant_evaluated() )
					return __builtin_reduce_and( vec._nat );
#endif
			T result = vec[ 0 ];
			for ( size_t i = 1; i != N; i++ )
				result &= vec[ i ];
			return result;
		}
		template<typename T, auto N>
		FORCE_INLINE inline constexpr T reduce_xor( xvec<T, N> vec ) {
#if CLANG_COMPILER && !defined( __INTELLISENSE__ )
			if constexpr ( sizeof( vec._nat ) == sizeof( vec._data ) && N >= 4 )
				if ( !std::is_constant_evaluated() )
					return __builtin_reduce_xor( vec._nat );
#endif
			T result = vec[ 0 ];
			for ( size_t i = 1; i != N; i++ )
				result ^= vec[ i ];
			return result;
		}
		template<typename T, auto N>
		FORCE_INLINE inline constexpr T reduce_add( xvec<T, N> vec ) {
#if CLANG_COMPILER && !defined( __INTELLISENSE__ )
			if constexpr ( sizeof( vec._nat ) == sizeof( vec._data ) && N >= 4 ) {
				if ( !std::is_constant_evaluated() ) {
					if constexpr ( !FloatingPoint<T> )
						return __builtin_reduce_add( vec._nat );
				}
			}
#endif
			if constexpr ( N == 4 ) {
				T lo = vec[ 0 ] + vec[ 1 ];
				T hi = vec[ 2 ] + vec[ 3 ];
				return lo + hi;
			} else {
				T result = vec[ 0 ];
				for ( size_t i = 1; i != N; i++ )
					result += vec[ i ];
				return result;
			}
		}
		template<typename T, auto N>
		FORCE_INLINE inline constexpr T reduce_mul( xvec<T, N> vec ) {
#if CLANG_COMPILER && !defined( __INTELLISENSE__ )
			if constexpr ( sizeof( vec._nat ) == sizeof( vec._data ) && N >= 4 ) {
				if ( !std::is_constant_evaluated() ) {
					if constexpr ( !FloatingPoint<T> )
						return __builtin_reduce_mul( vec._nat );
				}
			}
#endif
			T result = vec[ 0 ];
			for ( size_t i = 1; i != N; i++ )
				result *= vec[ i ];
			return result;
		}

		template<typename T, auto N>
		FORCE_INLINE inline constexpr T reduce_max( xvec<T, N> vec ) {
#if CLANG_COMPILER && !defined( __INTELLISENSE__ )
			if constexpr ( sizeof( vec._nat ) == sizeof( vec._data ) && N >= 4 ) {
				if ( !std::is_constant_evaluated() )
					return __builtin_reduce_max( vec._nat );
			}
#endif
			T result = vec[ 0 ];
			for ( size_t i = 1; i != N; i++ ) {
				T v    = vec[ i ];
				result = result < v ? v : result;
			}
			return result;
		}

		template<typename T, auto N>
		FORCE_INLINE inline constexpr T reduce_min( xvec<T, N> vec ) {
#if CLANG_COMPILER && !defined( __INTELLISENSE__ )
			if constexpr ( sizeof( vec._nat ) == sizeof( vec._data ) && N >= 4 ) {
				if ( !std::is_constant_evaluated() )
					return __builtin_reduce_min( vec._nat );
			}
#endif
			T result = vec[ 0 ];
			for ( size_t i = 1; i != N; i++ ) {
				T v    = vec[ i ];
				result = v < result ? v : result;
			}
			return result;
		}

		// Load/Store non-temporal wrappers.
		//
		template<typename T>
		FORCE_INLINE inline T load_nontemporal( const void* p ) {
			return T( std::in_place_t{}, xstd::load_nontemporal( ( const typename T::native_type* ) p ) );
		}
		template<typename T>
		FORCE_INLINE inline void store_nontemporal( void* p, T value ) {
			xstd::store_nontemporal( ( typename T::native_type* ) p, value._nat );
		}
	};
};