#pragma once
#include <version>
#include "type_helpers.hpp"
#include <array>
#include <bit>
#include <complex>
#include <cstring>
#include <span>
#include "bitwise.hpp"
#include <type_traits>

#if ARM64_TARGET
	#if MS_COMPILER
		#include <arm64_neon.h>
	#else
		#include <arm_neon.h>
	#endif
#elif AMD64_TARGET
	#include <immintrin.h>
#endif

#if defined( __cpp_lib_simd )
	#include <simd>
namespace xstd {
	namespace simd = std::simd;
}
#else
	#include <algorithm>
	#include <bitset>
	#include <cmath>
	#include <functional>
	#include <iterator>
	#include <limits>
	#include <ranges>
	#include <tuple>
	#include <utility>

namespace xstd::simd {
	namespace detail {
		template<int N> struct abi {};
	#if AMD64_TARGET && defined( __AVX512F__ )
		inline constexpr int native_bytes = 64;
	#elif AMD64_TARGET && defined( __AVX2__ )
		inline constexpr int native_bytes = 32;
	#elif AMD64_TARGET || ARM64_TARGET
		inline constexpr int native_bytes = 16;
	#else
		inline constexpr int native_bytes = 0;
	#endif
		template<class T> inline constexpr size_t element_bytes = [] {
			if constexpr ( requires { sizeof( T ); } )
				return sizeof( T );
			else
				return size_t( 0 );
		}();
		template<class T> inline constexpr int native_size                  = std::max( 1, native_bytes / int( std::max( size_t( 1 ), element_bytes<T> ) ) );
		template<class T> inline constexpr bool is_complex                  = false;
		template<class T> inline constexpr bool is_complex<std::complex<T>> = std::floating_point<T>;
		template<class T> concept scalar                                    = std::is_arithmetic_v<T> && !std::same_as<T, long double> && !std::same_as<T, bool> && std::same_as<T, std::remove_cv_t<T>>;
		template<class T> concept element                                   = scalar<T> || is_complex<T>;
		template<class T, int N> inline constexpr bool native               = XSTD_VECTOR_EXT && scalar<T> && sizeof( T ) <= 8 && std::has_single_bit( unsigned( N ) );
		template<class T, int N, bool = native<T, N>> struct register_type {
			using type = std::array<T, N>;
		};
		template<class T, int N> struct register_type<T, N, true> {
			using type = native_vector<T, N>;
		};
		template<class T, int N> using register_t = typename register_type<T, N>::type;
		template<class T, int N> union lane_storage {
			using array         = std::array<T, N>;
			using register_type = register_t<T, N>;
			array lanes;
			register_type native;
			constexpr lane_storage() noexcept {}
			FORCE_INLINE constexpr explicit lane_storage( array a ) : lanes( a ) {}
			FORCE_INLINE explicit lane_storage( register_type r, std::in_place_t ) : native( r ) {}
			FORCE_INLINE constexpr T operator[]( int i ) const {
				if constexpr ( detail::native<T, N> )
					if ( !std::is_constant_evaluated() )
						return reg()[ i ];
				return lanes[ i ];
			}
			FORCE_INLINE constexpr array as_array() const {
				if constexpr ( detail::native<T, N> )
					if ( !std::is_constant_evaluated() )
						return xstd::bit_cast<array>( *this );
				return lanes;
			}
			FORCE_INLINE constexpr register_type reg() const {
				if constexpr ( detail::native<T, N> )
					return xstd::bit_cast<register_type>( *this );
				else
					return lanes;
			}
		};
		template<size_t B> using signed_lane = std::conditional_t<B == 1, int8_t, std::conditional_t<B == 2, int16_t, std::conditional_t<B == 4, int32_t, int64_t>>>;
		// Traits are spelled as consteval functions: NVCC's front end misevaluates
		// immediately-invoked lambdas in concept and variable template initializers.
		//
		template<class F, class T> consteval bool is_preserving() {
			if constexpr ( std::same_as<F, T> )
				return true;
			else if constexpr ( std::is_arithmetic_v<F> && std::is_arithmetic_v<T> ) {
				using A = std::numeric_limits<F>;
				using B = std::numeric_limits<T>;
				return A::digits <= B::digits && ( !A::is_signed || B::is_signed ) &&
					   ( A::is_integer ? B::is_integer || B::max_exponent > A::digits : !B::is_integer && A::max_exponent <= B::max_exponent && A::min_exponent >= B::min_exponent );
			} else
				return false;
		}
		template<class F, class T> inline constexpr bool preserves = is_preserving<F, T>();
		template<class U> concept constant_like                    = requires { typename std::integral_constant<std::remove_cv_t<decltype( U::value )>, U::value>; } && std::convertible_to<U, decltype( U::value )>;
		template<class U, class T> consteval bool is_broadcastable() {
			using F = std::remove_cvref_t<U>;
			if constexpr ( constant_like<F> )
				return requires { T{ F::value }; };
			else if constexpr ( std::is_arithmetic_v<F> )
				return preserves<F, T>;
			else
				return std::convertible_to<U, T>;
		}
		template<class U, class T> concept broadcasts = is_broadcastable<U, T>();
		template<class T, class F, size_t... I>
		FORCE_INLINE constexpr std::array<T, sizeof...( I )> generate( F&& f, std::index_sequence<I...> ) {
			return { static_cast<T>( f( std::integral_constant<int, int( I )>{} ) )... };
		}
		template<class V> class iterator {
			V* ptr = nullptr;
			int at = 0;
			template<class> friend class iterator;

		   public:
			using value_type        = typename V::value_type;
			using difference_type   = int;
			using iterator_category = std::input_iterator_tag;
			using iterator_concept  = std::random_access_iterator_tag;
			constexpr iterator()    = default;
			constexpr iterator( V& v, int i ) : ptr( &v ), at( i ) {}
			template<class U> requires ( std::is_const_v<V> && std::same_as<V, const U> )
			constexpr iterator( iterator<U> i ) : ptr( i.ptr ), at( i.at ) {}
			constexpr value_type operator*() const { return ( *ptr )[ at ]; }
			constexpr value_type operator[]( int n ) const { return ( *ptr )[ at + n ]; }
			constexpr iterator& operator++() {
				++at;
				return *this;
			}
			constexpr iterator& operator--() {
				--at;
				return *this;
			}
			constexpr iterator operator++( int ) {
				auto saved = *this;
				++*this;
				return saved;
			}
			constexpr iterator operator--( int ) {
				auto saved = *this;
				--*this;
				return saved;
			}
			constexpr iterator& operator+=( int n ) {
				at += n;
				return *this;
			}
			constexpr iterator& operator-=( int n ) {
				at -= n;
				return *this;
			}
			friend constexpr iterator operator+( iterator i, int n ) { return i += n; }
			friend constexpr iterator operator+( int n, iterator i ) { return i += n; }
			friend constexpr iterator operator-( iterator i, int n ) { return i -= n; }
			friend constexpr int operator-( iterator a, iterator b ) { return a.at - b.at; }
			friend constexpr bool operator==( iterator, iterator ) = default;
			friend constexpr auto operator<=>( iterator a, iterator b ) { return a.at <=> b.at; }
			friend constexpr bool operator==( iterator i, std::default_sentinel_t ) { return i.at == V::size(); }
			friend constexpr int operator-( std::default_sentinel_t, iterator i ) { return V::size() - i.at; }
			friend constexpr int operator-( iterator i, std::default_sentinel_t ) { return i.at - V::size(); }
		};
		struct convert_flag {};
		struct aligned_flag {};
		// Spells T[N] as a deducible alias; MSVC cannot parse T ( & )[ N ] in deduction guides.
		//
		template<class T, size_t N> using c_array = T[ N ];
		template<size_t N> struct overaligned_flag {};
		template<class T> constexpr bool is_overaligned                       = false;
		template<size_t N> constexpr bool is_overaligned<overaligned_flag<N>> = true;
		struct access {
			template<class V> FORCE_INLINE static constexpr auto lanes( const V& v ) { return v.data.as_array(); }
			template<class V> FORCE_INLINE static const void* bytes( const V& v ) { return &v.data; }
			template<class V> FORCE_INLINE static constexpr auto reg( const V& v ) { return v.reg(); }
			template<class V, class R> FORCE_INLINE static constexpr V from_reg( R r ) { return V( r, std::in_place ); }
		};
	}

	// Compile-time flags for data transfers.
	template<class... F> requires ( ( std::same_as<F, detail::convert_flag> || std::same_as<F, detail::aligned_flag> || detail::is_overaligned<F> ) && ... )
	struct flags {
		template<class... G> friend consteval auto operator|( flags, flags<G...> ) { return flags<F..., G...>{}; }
	};
	inline constexpr flags<> flag_default{};
	inline constexpr flags<detail::convert_flag> flag_convert{};
	inline constexpr flags<detail::aligned_flag> flag_aligned{};
	template<size_t N> requires ( std::has_single_bit( N ) )
	inline constexpr flags<detail::overaligned_flag<N>> flag_overaligned{};

	template<size_t Bytes, class Abi> class basic_mask {
	   public:
		using value_type                           = bool;
		using abi_type                             = Abi;
		basic_mask()                               = delete;
		~basic_mask()                              = delete;
		basic_mask( const basic_mask& )            = delete;
		basic_mask& operator=( const basic_mask& ) = delete;
	};
	template<class T, class Abi = detail::abi<detail::native_size<T>>> class basic_vec {
	   public:
		using value_type                         = T;
		using abi_type                           = Abi;
		using mask_type                          = basic_mask<detail::element_bytes<T>, Abi>;
		basic_vec()                              = delete;
		~basic_vec()                             = delete;
		basic_vec( const basic_vec& )            = delete;
		basic_vec& operator=( const basic_vec& ) = delete;
	};

	// A data-parallel value or predicate with a fixed number of lanes.
	template<class T, int N = detail::native_size<T>> using vec  = basic_vec<T, detail::abi<N>>;
	template<class T, int N = detail::native_size<T>> using mask = basic_mask<sizeof( T ), detail::abi<N>>;

	template<class T, class V> struct rebind {};
	template<detail::element T, class U, class Abi> requires requires { basic_vec<U, Abi>::size(); }
	struct rebind<T, basic_vec<U, Abi>> {
		using type = vec<T, basic_vec<U, Abi>::size()>;
	};
	template<detail::element T, size_t B, class Abi> requires requires { basic_mask<B, Abi>::size(); }
	struct rebind<T, basic_mask<B, Abi>> {
		using type = mask<T, basic_mask<B, Abi>::size()>;
	};
	template<class T, class V> using rebind_t = typename rebind<T, V>::type;
	template<int N, class V> struct resize {};
	template<int N, class T, class Abi> requires ( N >= 1 && N <= 64 && requires { basic_vec<T, Abi>::size(); } )
	struct resize<N, basic_vec<T, Abi>> {
		using type = vec<T, N>;
	};
	template<int N, size_t B, class Abi> requires ( N >= 1 && N <= 64 && requires { basic_mask<B, Abi>::size(); } )
	struct resize<N, basic_mask<B, Abi>> {
		using type = basic_mask<B, detail::abi<N>>;
	};
	template<int N, class V> using resize_t = typename resize<N, V>::type;

	namespace detail {
		template<class T> constexpr bool vector                                = false;
		template<class T, class A> constexpr bool vector<basic_vec<T, A>>      = std::is_default_constructible_v<basic_vec<T, A>>;
		template<class T> constexpr bool predicate                             = false;
		template<size_t B, class A> constexpr bool predicate<basic_mask<B, A>> = std::is_default_constructible_v<basic_mask<B, A>>;
		template<class V> concept data_parallel                                = vector<V> || predicate<V>;
		template<class V> concept integral_vector                              = vector<V> && std::integral<typename V::value_type>;
		template<class R> concept contiguous                                   = std::ranges::contiguous_range<R> && std::ranges::sized_range<R>;
		template<class F, class T> concept generator                           = requires( F& f ) { static_cast<T>( f( std::integral_constant<int, 0>{} ) ); };
		template<class F, class T> concept compatible_generator                = generator<F, T> && broadcasts<std::invoke_result_t<F&, std::integral_constant<int, 0>>, T>;
		template<class U, class T, class... F> concept transferable            = element<U> && requires( U x ) { static_cast<T>( x ); } && ( preserves<U, T> || ( std::same_as<F, convert_flag> || ... ) );
	}

	// A vector stores arithmetic values; comparisons produce its corresponding mask.
	template<detail::element T, int N> requires ( N >= 1 && N <= 64 )
	class basic_vec<T, detail::abi<N>> {
		using array         = std::array<T, N>;
		using register_type = detail::register_t<T, N>;
		using storage       = detail::lane_storage<T, N>;
		storage data;
		friend struct detail::access;
		template<class, class> friend class basic_vec;
		FORCE_INLINE constexpr register_type reg() const { return data.reg(); }
		FORCE_INLINE basic_vec( register_type v, std::in_place_t ) : data( v, std::in_place ) {}
		template<class F> FORCE_INLINE constexpr basic_vec map( F f ) const {
			return basic_vec( [ & ]( auto i ) { return T( f( data[ i ] ) ); } );
		}
		template<class F> FORCE_INLINE static constexpr basic_vec zip( const basic_vec& a, const basic_vec& b, F f ) {
			if constexpr ( detail::native<T, N> ) {
				if ( !std::is_constant_evaluated() )
					return basic_vec( f( a.reg(), b.reg() ), std::in_place );
			}
			return basic_vec( [ & ]( auto i ) { return T( f( a.data[ i ], b.data[ i ] ) ); } );
		}

	   public:
		using value_type     = T;
		using abi_type       = detail::abi<N>;
		using mask_type      = mask<T, N>;
		using iterator       = detail::iterator<basic_vec>;
		using const_iterator = detail::iterator<const basic_vec>;
		static constexpr std::integral_constant<int, N> size{};
		constexpr iterator begin() noexcept { return { *this, 0 }; }
		constexpr const_iterator begin() const noexcept { return { *this, 0 }; }
		constexpr const_iterator cbegin() const noexcept { return begin(); }
		constexpr std::default_sentinel_t end() const noexcept { return {}; }
		constexpr std::default_sentinel_t cend() const noexcept { return {}; }
		constexpr basic_vec() noexcept : data( array{} ) {}

		template<class U> requires detail::broadcasts<U, T>
		FORCE_INLINE constexpr basic_vec( U&& u ) noexcept {
			const T value = static_cast<T>( std::forward<U>( u ) );
	#if CLANG_COMPILER && XSTD_VECTOR_EXT
			if constexpr ( detail::native<T, N> ) {
				if ( !std::is_constant_evaluated() ) {
					data = storage( register_type( value ), std::in_place );
					return;
				}
			}
	#endif
			array a;
			a.fill( value );
			data = storage( a );
		}
		template<class U, class A> requires ( basic_vec<U, A>::size() == N && requires( U x ) { static_cast<T>( x ); } )
		FORCE_INLINE constexpr explicit( !detail::preserves<U, T> ) basic_vec( const basic_vec<U, A>& v ) noexcept {
	#if __has_builtin( __builtin_convertvector )
			if constexpr ( detail::native<T, N> && detail::native<U, N> ) {
				if ( !std::is_constant_evaluated() ) {
					data = storage( __builtin_convertvector( v.reg(), register_type ), std::in_place );
					return;
				}
			}
	#endif
			data = storage( detail::generate<T>( [ & ]( auto i ) { return static_cast<T>( v[ i ] ); }, std::make_index_sequence<N>{} ) );
		}
		template<class G> requires detail::compatible_generator<G, T>
		FORCE_INLINE constexpr explicit basic_vec( G&& gen ) {
			const auto indices = std::make_index_sequence<N>{};
			if constexpr ( detail::native<T, N> ) {
				if ( !std::is_constant_evaluated() ) {
					data = storage( [ & ]<size_t... I>( std::index_sequence<I...> ) FORCE_INLINE { return register_type{ static_cast<T>( gen( std::integral_constant<int, int( I )>{} ) )... }; }( indices ), std::in_place );
					return;
				}
			}
			data = storage( detail::generate<T>( gen, indices ) );
		}
		template<detail::contiguous R, class... F> requires ( detail::preserves<std::ranges::range_value_t<R>, T> || ( std::same_as<F, detail::convert_flag> || ... ) )
		FORCE_INLINE constexpr basic_vec( R&& r, flags<F...> = {} ) {
			auto src = std::ranges::data( r );
			if constexpr ( std::same_as<std::ranges::range_value_t<R>, T> ) {
				if ( !std::is_constant_evaluated() ) {
					if constexpr ( detail::native<T, N> ) {
						register_type r;
						std::memcpy( &r, src, N * sizeof( T ) );
						data = storage( r, std::in_place );
					} else {
						array a;
						std::memcpy( a.data(), src, N * sizeof( T ) );
						data = storage( a );
					}
					return;
				}
			}
			data = storage( detail::generate<T>( [ & ]( auto i ) { return static_cast<T>( src[ i ] ); }, std::make_index_sequence<N>{} ) );
		}
		template<detail::contiguous R, class... F> requires ( detail::preserves<std::ranges::range_value_t<R>, T> || ( std::same_as<F, detail::convert_flag> || ... ) )
		FORCE_INLINE constexpr basic_vec( R&& r, const mask_type& k, flags<F...> = {} ) {
			auto src = std::ranges::data( r );
			data     = storage( detail::generate<T>( [ & ]( auto i ) { return k[ i ] ? static_cast<T>( src[ i ] ) : T{}; }, std::make_index_sequence<N>{} ) );
		}
		template<class U> requires ( detail::is_complex<T> && std::same_as<T, std::complex<U>> )
		constexpr basic_vec( const vec<U, N>& re, const vec<U, N>& im = {} ) noexcept : basic_vec( [ & ]( auto i ) { return T( re[ i ], im[ i ] ); } ) {}

		FORCE_INLINE constexpr T operator[]( int i ) const { return data[ i ]; }
		template<detail::integral_vector I> FORCE_INLINE constexpr auto operator[]( const I& indices ) const {
			return vec<T, I::size()>( [ & ]( auto i ) { return ( *this )[ indices[ i ] ]; } );
		}
		constexpr auto real() const noexcept requires detail::is_complex<T>
		{
			return vec<typename T::value_type, N>( [ & ]( auto i ) { return data[ i ].real(); } );
		}
		constexpr auto imag() const noexcept requires detail::is_complex<T>
		{
			return vec<typename T::value_type, N>( [ & ]( auto i ) { return data[ i ].imag(); } );
		}
		template<class U> requires ( detail::is_complex<T> && std::same_as<T, std::complex<U>> )
		constexpr void real( const vec<U, N>& v ) noexcept {
			for ( int i = 0; i < N; ++i )
				data.lanes[ i ].real( v[ i ] );
		}
		template<class U> requires ( detail::is_complex<T> && std::same_as<T, std::complex<U>> )
		constexpr void imag( const vec<U, N>& v ) noexcept {
			for ( int i = 0; i < N; ++i )
				data.lanes[ i ].imag( v[ i ] );
		}

		FORCE_INLINE constexpr basic_vec& operator++() noexcept requires detail::scalar<T>
		{
			return *this += basic_vec( T( 1 ) );
		}
		FORCE_INLINE constexpr basic_vec& operator--() noexcept requires detail::scalar<T>
		{
			return *this -= basic_vec( T( 1 ) );
		}
		FORCE_INLINE constexpr basic_vec operator++( int ) noexcept requires detail::scalar<T>
		{
			auto old = *this;
			++*this;
			return old;
		}
		FORCE_INLINE constexpr basic_vec operator--( int ) noexcept requires detail::scalar<T>
		{
			auto old = *this;
			--*this;
			return old;
		}
		FORCE_INLINE constexpr mask_type operator!() const noexcept requires detail::scalar<T>
		{
			return *this == basic_vec{};
		}
		FORCE_INLINE constexpr basic_vec operator+() const noexcept { return *this; }
		FORCE_INLINE constexpr basic_vec operator-() const noexcept {
			if constexpr ( detail::native<T, N> )
				if ( !std::is_constant_evaluated() )
					return basic_vec( -reg(), std::in_place );
			return map( []( T x ) { return -x; } );
		}
		FORCE_INLINE constexpr basic_vec operator~() const noexcept requires std::integral<T>
		{
			if constexpr ( detail::native<T, N> )
				if ( !std::is_constant_evaluated() )
					return basic_vec( ~reg(), std::in_place );
			return map( []( T x ) { return ~x; } );
		}
	#define XSTD_SIMD_BINARY( OP, ASSIGN, CONSTRAINT )                                                                                                                                                                                         \
		FORCE_INLINE friend constexpr basic_vec operator OP( const basic_vec& a, const basic_vec& b ) noexcept CONSTRAINT {                                                                                                                    \
			return zip( a, b, []( auto x, auto y ) FORCE_INLINE { return x OP y; } );                                                                                                                                                          \
		}                                                                                                                                                                                                                                      \
		FORCE_INLINE friend constexpr basic_vec& operator ASSIGN( basic_vec& a, const basic_vec& b ) noexcept CONSTRAINT { return a = a OP b; }
		XSTD_SIMD_BINARY( +, +=, )
		XSTD_SIMD_BINARY( -, -=, )
		XSTD_SIMD_BINARY( *, *=, )
		XSTD_SIMD_BINARY( /, /=, )
		XSTD_SIMD_BINARY( %, %=, requires std::integral<T> )
		XSTD_SIMD_BINARY( &, &=, requires std::integral<T> )
		XSTD_SIMD_BINARY( |, |=, requires std::integral<T> )
		XSTD_SIMD_BINARY( ^, ^=, requires std::integral<T> )
		XSTD_SIMD_BINARY( <<, <<=, requires std::integral<T> )
		XSTD_SIMD_BINARY( >>, >>=, requires std::integral<T> )
	#undef XSTD_SIMD_BINARY
	#define XSTD_SIMD_SHIFT( OP, ASSIGN )                                                                                                                                                                                                      \
		FORCE_INLINE friend constexpr basic_vec operator OP( const basic_vec& a, int b ) noexcept requires std::integral<T>                                                                                                                    \
		{                                                                                                                                                                                                                                      \
			if constexpr ( detail::native<T, N> )                                                                                                                                                                                              \
				if ( !std::is_constant_evaluated() )                                                                                                                                                                                           \
					return basic_vec( a.reg() OP b, std::in_place );                                                                                                                                                                           \
			return a.map( [ & ]( T x ) { return x OP b; } );                                                                                                                                                                                   \
		}                                                                                                                                                                                                                                      \
		FORCE_INLINE friend constexpr basic_vec& operator ASSIGN( basic_vec& a, int b ) noexcept requires std::integral<T>                                                                                                                     \
		{                                                                                                                                                                                                                                      \
			return a = a OP b;                                                                                                                                                                                                                 \
		}
		XSTD_SIMD_SHIFT( <<, <<= )
		XSTD_SIMD_SHIFT( >>, >>= )
	#undef XSTD_SIMD_SHIFT
	#define XSTD_SIMD_COMPARE( OP, CONSTRAINT )                                                                                                                                                                                                \
		FORCE_INLINE friend constexpr mask_type operator OP( const basic_vec& a, const basic_vec& b ) noexcept CONSTRAINT {                                                                                                                    \
			if constexpr ( detail::native<T, N> )                                                                                                                                                                                              \
				if ( !std::is_constant_evaluated() ) {                                                                                                                                                                                         \
					using S = detail::register_t<detail::signed_lane<sizeof( T )>, N>;                                                                                                                                                         \
					return detail::access::from_reg<mask_type>( xstd::bit_cast<S>( a.reg() OP b.reg() ) );                                                                                                                                     \
				}                                                                                                                                                                                                                              \
			return mask_type( [ & ]( auto i ) { return a.data[ i ] OP b.data[ i ]; } );                                                                                                                                                        \
		}
		XSTD_SIMD_COMPARE( ==, )
		XSTD_SIMD_COMPARE( !=, )
		XSTD_SIMD_COMPARE( <, requires detail::scalar<T> )
		XSTD_SIMD_COMPARE( <=, requires detail::scalar<T> )
		XSTD_SIMD_COMPARE( >, requires detail::scalar<T> )
		XSTD_SIMD_COMPARE( >=, requires detail::scalar<T> )
	#undef XSTD_SIMD_COMPARE
		FORCE_INLINE friend constexpr basic_vec select_impl( const mask_type& k, const basic_vec& a, const basic_vec& b ) noexcept {
			if constexpr ( detail::native<T, N> )
				if ( !std::is_constant_evaluated() ) {
					using S   = detail::register_t<detail::signed_lane<sizeof( T )>, N>;
					auto bits = detail::access::reg( k );
					auto as = xstd::bit_cast<S>( a.reg() ), bs = xstd::bit_cast<S>( b.reg() );
					return basic_vec( xstd::bit_cast<register_type>( ( as & bits ) | ( bs & ~bits ) ), std::in_place );
				}
			return basic_vec( [ & ]( auto i ) { return k[ i ] ? a[ i ] : b[ i ]; } );
		}
	};

	// Boolean lanes with an ABI matching vectors of the same element width.
	template<size_t B, int N> requires ( N >= 1 && N <= 64 && ( B == 1 || B == 2 || B == 4 || B == 8 || B == 16 ) )
	class basic_mask<B, detail::abi<N>> {
		using lane          = detail::signed_lane<B>;
		using register_type = detail::register_t<lane, N>;
		using array         = std::array<lane, N>;
		using storage       = detail::lane_storage<lane, N>;
		storage data;
		friend struct detail::access;
		FORCE_INLINE constexpr register_type reg() const { return data.reg(); }
		FORCE_INLINE basic_mask( register_type r, std::in_place_t ) : data( r, std::in_place ) {}

	   public:
		using value_type     = bool;
		using abi_type       = detail::abi<N>;
		using iterator       = detail::iterator<basic_mask>;
		using const_iterator = detail::iterator<const basic_mask>;
		static constexpr std::integral_constant<int, N> size{};
		constexpr iterator begin() noexcept { return { *this, 0 }; }
		constexpr const_iterator begin() const noexcept { return { *this, 0 }; }
		constexpr const_iterator cbegin() const noexcept { return begin(); }
		constexpr std::default_sentinel_t end() const noexcept { return {}; }
		constexpr std::default_sentinel_t cend() const noexcept { return {}; }
		constexpr basic_mask() noexcept : data( array{} ) {}
		FORCE_INLINE constexpr explicit basic_mask( std::same_as<bool> auto b ) noexcept {
			array a;
			a.fill( lane( -int( b ) ) );
			data = storage( a );
		}
		template<size_t Other, class A> requires ( basic_mask<Other, A>::size() == N )
		FORCE_INLINE constexpr explicit basic_mask( const basic_mask<Other, A>& k ) noexcept {
	#if __has_builtin( __builtin_convertvector )
			if constexpr ( detail::native<lane, N> )
				if ( !std::is_constant_evaluated() ) {
					data = storage( __builtin_convertvector( detail::access::reg( k ), register_type ), std::in_place );
					return;
				}
	#endif
			data = storage( detail::generate<lane>( [ & ]( auto i ) { return -int( k[ i ] ); }, std::make_index_sequence<N>{} ) );
		}
		template<class G> requires detail::generator<G, bool>
		FORCE_INLINE constexpr explicit basic_mask( G&& gen ) : data( detail::generate<lane>( [ & ]( auto i ) { return -int( bool( gen( i ) ) ); }, std::make_index_sequence<N>{} ) ) {}
		constexpr basic_mask( const std::bitset<N>& b ) noexcept : basic_mask( [ & ]( auto i ) { return b[ i ]; } ) {}
		template<std::unsigned_integral U> requires ( !std::same_as<U, bool> )
		constexpr explicit basic_mask( U bits ) noexcept
			: basic_mask( [ & ]( auto i ) {
				  if constexpr ( i < std::numeric_limits<U>::digits )
					  return ( ( bits >> i ) & 1 ) != 0;
				  else
					  return false;
			  } ) {}
		FORCE_INLINE constexpr bool operator[]( int i ) const { return data[ i ] != 0; }
		template<detail::integral_vector I> FORCE_INLINE constexpr auto operator[]( const I& indices ) const {
			return basic_mask<B, detail::abi<I::size()>>( [ & ]( auto i ) { return ( *this )[ indices[ i ] ]; } );
		}
		FORCE_INLINE constexpr basic_mask operator!() const noexcept {
			if constexpr ( detail::native<lane, N> )
				if ( !std::is_constant_evaluated() )
					return basic_mask( ~reg(), std::in_place );
			return basic_mask( [ & ]( auto i ) { return !operator[]( i ); } );
		}
		FORCE_INLINE constexpr auto operator+() const noexcept requires ( B <= 8 )
		{
			return -( -*this );
		}
		FORCE_INLINE constexpr auto operator-() const noexcept requires ( B <= 8 )
		{
			if constexpr ( detail::native<lane, N> )
				if ( !std::is_constant_evaluated() )
					return detail::access::from_reg<vec<lane, N>>( reg() );
			return vec<lane, N>( [ & ]( auto i ) { return data[ i ]; } );
		}
		FORCE_INLINE constexpr auto operator~() const noexcept requires ( B <= 8 )
		{
			return -( *this ) - vec<lane, N>( lane( 1 ) );
		}
		template<class U, class A> requires ( basic_vec<U, A>::size() == N )
		FORCE_INLINE constexpr explicit( sizeof( U ) != B ) operator basic_vec<U, A>() const noexcept {
			return basic_vec<U, A>( [ & ]( auto i ) { return U( operator[]( i ) ); } );
		}
		constexpr std::bitset<N> to_bitset() const noexcept { return std::bitset<N>( to_ullong() ); }
		constexpr unsigned long long to_ullong() const;
	#define XSTD_SIMD_MASK_OP( OP, ASSIGN )                                                                                                                                                                                                    \
		FORCE_INLINE friend constexpr basic_mask operator OP( const basic_mask& a, const basic_mask& b ) noexcept {                                                                                                                            \
			if constexpr ( detail::native<lane, N> )                                                                                                                                                                                           \
				if ( !std::is_constant_evaluated() )                                                                                                                                                                                           \
					return basic_mask( a.reg() OP b.reg(), std::in_place );                                                                                                                                                                    \
			return basic_mask( [ & ]( auto i ) { return ( a.data[ i ] OP b.data[ i ] ) != 0; } );                                                                                                                                              \
		}                                                                                                                                                                                                                                      \
		FORCE_INLINE friend constexpr basic_mask& operator ASSIGN( basic_mask& a, const basic_mask& b ) noexcept { return a = a OP b; }
		XSTD_SIMD_MASK_OP( &, &= )
		XSTD_SIMD_MASK_OP( |, |= )
		XSTD_SIMD_MASK_OP( ^, ^= )
	#undef XSTD_SIMD_MASK_OP
		FORCE_INLINE friend constexpr basic_mask operator&&( const basic_mask& a, const basic_mask& b ) noexcept { return a & b; }
		FORCE_INLINE friend constexpr basic_mask operator||( const basic_mask& a, const basic_mask& b ) noexcept { return a | b; }
		FORCE_INLINE friend constexpr basic_mask operator==( const basic_mask& a, const basic_mask& b ) noexcept { return !( a ^ b ); }
		FORCE_INLINE friend constexpr basic_mask operator!=( const basic_mask& a, const basic_mask& b ) noexcept { return a ^ b; }
		FORCE_INLINE friend constexpr basic_mask operator<( const basic_mask& a, const basic_mask& b ) noexcept { return !a & b; }
		FORCE_INLINE friend constexpr basic_mask operator>( const basic_mask& a, const basic_mask& b ) noexcept { return b < a; }
		FORCE_INLINE friend constexpr basic_mask operator<=( const basic_mask& a, const basic_mask& b ) noexcept { return !( b < a ); }
		FORCE_INLINE friend constexpr basic_mask operator>=( const basic_mask& a, const basic_mask& b ) noexcept { return !( a < b ); }
		FORCE_INLINE friend constexpr basic_mask select_impl( const basic_mask& k, const basic_mask& a, const basic_mask& b ) noexcept { return ( k & a ) | ( !k & b ); }
		FORCE_INLINE friend constexpr basic_mask select_impl( const basic_mask& k, std::same_as<bool> auto a, std::same_as<bool> auto b ) noexcept { return select_impl( k, basic_mask( a ), basic_mask( b ) ); }
		template<detail::element T> requires ( sizeof( T ) == B )
		FORCE_INLINE friend constexpr vec<T, N> select_impl( const basic_mask& k, const T& a, const T& b ) noexcept {
			return select_impl( k, vec<T, N>( a ), vec<T, N>( b ) );
		}
	};

	template<class T, class U = typename T::value_type> struct alignment;
	template<class T, class A, class U> struct alignment<basic_vec<T, A>, U> : std::integral_constant<size_t, std::bit_ceil( size_t( basic_vec<T, A>::size() ) * sizeof( U ) )> {};
	template<class T, class U = typename T::value_type> inline constexpr size_t alignment_v = alignment<T, U>::value;

	// Select corresponding lanes from either argument.
	template<class T, class U>
	constexpr auto select( bool k, const T& a, const U& b ) -> std::remove_cvref_t<decltype( k ? a : b )> {
		return k ? a : b;
	}
	template<size_t B, class A, class T, class U>
	FORCE_INLINE constexpr auto select( const basic_mask<B, A>& k, const T& a, const U& b ) noexcept -> decltype( select_impl( k, a, b ) ) {
		return select_impl( k, a, b );
	}

	namespace detail {
		template<class V, class T> using load_result            = std::conditional_t<std::same_as<V, void>, vec<T>, V>;
		template<class V, class T, class... F> concept loadable = vector<V> && transferable<T, typename V::value_type, F...>;
		template<class V, class R, class... F>
		concept storable = vector<V> && contiguous<R> && transferable<typename V::value_type, std::ranges::range_value_t<R>, F...> && std::assignable_from<std::ranges::range_reference_t<R>, std::ranges::range_value_t<R>>;
		// Spans `n` elements with the element type deduced from the pointer. Span CTAD names it
		// through remove_reference_t, which NVCC's host pass emits as a builtin trait that GCC
		// rejects in function signatures.
		//
		template<class T> FORCE_INLINE constexpr std::span<T> pointer_span( T* first, size_t n ) { return { first, n }; }
	}
	// Load from a contiguous range, filling unselected or missing lanes with zero.
	template<class V = void, detail::contiguous R, class... F, class W = detail::load_result<V, std::ranges::range_value_t<R>>>
	requires detail::loadable<W, std::ranges::range_value_t<R>, F...>
	FORCE_INLINE constexpr W partial_load( R&& r, const std::type_identity_t<typename W::mask_type>& mask, flags<F...> f = {} ) {
		auto n   = std::ranges::size( r );
		auto ptr = std::ranges::data( r );
		return W( [ & ]( auto i ) { return mask[ i ] && size_t( i ) < n ? static_cast<typename W::value_type>( ptr[ i ] ) : typename W::value_type{}; } );
	}
	template<class V = void, detail::contiguous R, class... F, class W = detail::load_result<V, std::ranges::range_value_t<R>>>
	requires detail::loadable<W, std::ranges::range_value_t<R>, F...>
	FORCE_INLINE constexpr W partial_load( R&& r, flags<F...> f = {} ) {
		if ( std::ranges::size( r ) >= size_t( W::size() ) )
			return W( r, f );
		return partial_load<W>( r, typename W::mask_type( true ), f );
	}
	template<class V = void, detail::contiguous R, class... F, class W = detail::load_result<V, std::ranges::range_value_t<R>>>
	requires detail::loadable<W, std::ranges::range_value_t<R>, F...>
	FORCE_INLINE constexpr W unchecked_load( R&& r, flags<F...> f = {} ) {
		return W( r, f );
	}
	template<class V = void, detail::contiguous R, class... F, class W = detail::load_result<V, std::ranges::range_value_t<R>>>
	requires detail::loadable<W, std::ranges::range_value_t<R>, F...>
	FORCE_INLINE constexpr W unchecked_load( R&& r, const std::type_identity_t<typename W::mask_type>& k, flags<F...> f = {} ) {
		return partial_load<W>( r, k, f );
	}
	#define XSTD_SIMD_LOAD_ITERATORS( LOAD )                                                                                                                                                                                                   \
		template<class V = void, std::contiguous_iterator I, class... F, class W = detail::load_result<V, std::iter_value_t<I>>>                                                                                                               \
		requires detail::loadable<W, std::iter_value_t<I>, F...>                                                                                                                                                                               \
		FORCE_INLINE constexpr W LOAD( I first, std::iter_difference_t<I> n, flags<F...> f = {} ) {                                                                                                                                            \
			return LOAD<W>( detail::pointer_span( std::to_address( first ), size_t( n ) ), f );                                                                                                                                                \
		}                                                                                                                                                                                                                                      \
		template<class V = void, std::contiguous_iterator I, class... F, class W = detail::load_result<V, std::iter_value_t<I>>>                                                                                                               \
		requires detail::loadable<W, std::iter_value_t<I>, F...>                                                                                                                                                                               \
		FORCE_INLINE constexpr W LOAD( I first, std::iter_difference_t<I> n, const std::type_identity_t<typename W::mask_type>& k, flags<F...> f = {} ) {                                                                                      \
			return LOAD<W>( detail::pointer_span( std::to_address( first ), size_t( n ) ), k, f );                                                                                                                                             \
		}                                                                                                                                                                                                                                      \
		template<class V = void, std::contiguous_iterator I, std::sized_sentinel_for<I> S, class... F, class W = detail::load_result<V, std::iter_value_t<I>>>                                                                                 \
		requires detail::loadable<W, std::iter_value_t<I>, F...>                                                                                                                                                                               \
		FORCE_INLINE constexpr W LOAD( I first, S last, flags<F...> f = {} ) {                                                                                                                                                                 \
			return LOAD<W>( detail::pointer_span( std::to_address( first ), size_t( last - first ) ), f );                                                                                                                                     \
		}                                                                                                                                                                                                                                      \
		template<class V = void, std::contiguous_iterator I, std::sized_sentinel_for<I> S, class... F, class W = detail::load_result<V, std::iter_value_t<I>>>                                                                                 \
		requires detail::loadable<W, std::iter_value_t<I>, F...>                                                                                                                                                                               \
		FORCE_INLINE constexpr W LOAD( I first, S last, const std::type_identity_t<typename W::mask_type>& k, flags<F...> f = {} ) {                                                                                                           \
			return LOAD<W>( detail::pointer_span( std::to_address( first ), size_t( last - first ) ), k, f );                                                                                                                                  \
		}
	XSTD_SIMD_LOAD_ITERATORS( unchecked_load )
	XSTD_SIMD_LOAD_ITERATORS( partial_load )
	#undef XSTD_SIMD_LOAD_ITERATORS

	// Store selected lanes that fit the range, leaving other elements unchanged.
	template<class T, class A, detail::contiguous R, class... F> requires detail::storable<basic_vec<T, A>, R, F...>
	FORCE_INLINE constexpr void partial_store( const basic_vec<T, A>& v, R&& r, const std::type_identity_t<typename basic_vec<T, A>::mask_type>& k, flags<F...> = {} ) {
		const auto n = std::min<size_t>( v.size(), std::ranges::size( r ) );
		auto ptr     = std::ranges::data( r );
		for ( size_t i = 0; i < n; ++i )
			if ( k[ i ] )
				ptr[ i ] = static_cast<std::ranges::range_value_t<R>>( v[ i ] );
	}
	template<class T, class A, detail::contiguous R, class... F> requires detail::storable<basic_vec<T, A>, R, F...>
	FORCE_INLINE constexpr void unchecked_store( const basic_vec<T, A>& v, R&& r, flags<F...> = {} ) {
		auto ptr = std::ranges::data( r );
		if constexpr ( std::same_as<T, std::ranges::range_value_t<R>> )
			if ( !std::is_constant_evaluated() ) {
				if constexpr ( detail::native<T, basic_vec<T, A>::size()> ) {
					const auto reg = detail::access::reg( v );
					std::memcpy( ptr, &reg, sizeof( T ) * v.size() );
				} else {
					std::memcpy( ptr, detail::access::bytes( v ), sizeof( T ) * v.size() );
				}
				return;
			}
		for ( int i = 0; i < v.size(); ++i )
			ptr[ i ] = static_cast<std::ranges::range_value_t<R>>( v[ i ] );
	}
	template<class T, class A, detail::contiguous R, class... F> requires detail::storable<basic_vec<T, A>, R, F...>
	FORCE_INLINE constexpr void partial_store( const basic_vec<T, A>& v, R&& r, flags<F...> f = {} ) {
		if ( std::ranges::size( r ) >= size_t( v.size() ) )
			unchecked_store( v, r, f );
		else
			partial_store( v, r, typename basic_vec<T, A>::mask_type( true ), f );
	}
	template<class T, class A, detail::contiguous R, class... F> requires detail::storable<basic_vec<T, A>, R, F...>
	FORCE_INLINE constexpr void unchecked_store( const basic_vec<T, A>& v, R&& r, const std::type_identity_t<typename basic_vec<T, A>::mask_type>& k, flags<F...> f = {} ) {
		partial_store( v, r, k, f );
	}
	#define XSTD_SIMD_STORE_ITERATORS( STORE )                                                                                                                                                                                                 \
		template<class T, class A, std::contiguous_iterator I, class... F>                                                                                                                                                                     \
		FORCE_INLINE constexpr void STORE( const basic_vec<T, A>& v, I first, std::iter_difference_t<I> n, flags<F...> f = {} ) {                                                                                                              \
			STORE( v, detail::pointer_span( std::to_address( first ), size_t( n ) ), f );                                                                                                                                                      \
		}                                                                                                                                                                                                                                      \
		template<class T, class A, std::contiguous_iterator I, class... F>                                                                                                                                                                     \
		FORCE_INLINE constexpr void STORE( const basic_vec<T, A>& v, I first, std::iter_difference_t<I> n, const std::type_identity_t<typename basic_vec<T, A>::mask_type>& k, flags<F...> f = {} ) {                                          \
			STORE( v, detail::pointer_span( std::to_address( first ), size_t( n ) ), k, f );                                                                                                                                                   \
		}                                                                                                                                                                                                                                      \
		template<class T, class A, std::contiguous_iterator I, std::sized_sentinel_for<I> S, class... F>                                                                                                                                       \
		FORCE_INLINE constexpr void STORE( const basic_vec<T, A>& v, I first, S last, flags<F...> f = {} ) {                                                                                                                                   \
			STORE( v, detail::pointer_span( std::to_address( first ), size_t( last - first ) ), f );                                                                                                                                           \
		}                                                                                                                                                                                                                                      \
		template<class T, class A, std::contiguous_iterator I, std::sized_sentinel_for<I> S, class... F>                                                                                                                                       \
		FORCE_INLINE constexpr void STORE( const basic_vec<T, A>& v, I first, S last, const std::type_identity_t<typename basic_vec<T, A>::mask_type>& k, flags<F...> f = {} ) {                                                               \
			STORE( v, detail::pointer_span( std::to_address( first ), size_t( last - first ) ), k, f );                                                                                                                                        \
		}
	XSTD_SIMD_STORE_ITERATORS( unchecked_store )
	XSTD_SIMD_STORE_ITERATORS( partial_store )
	#undef XSTD_SIMD_STORE_ITERATORS

	template<detail::contiguous R, class... F>
	basic_vec( R&&, flags<F...> = {} ) -> basic_vec<std::ranges::range_value_t<R>, detail::abi<detail::native_size<std::ranges::range_value_t<R>>>>;
	template<class T, size_t N, class... F>
	basic_vec( std::span<T, N>, flags<F...> = {} ) -> basic_vec<std::remove_cv_t<T>, detail::abi<N == std::dynamic_extent ? detail::native_size<T> : int( N )>>;
	template<class T, size_t N, class... F>
	basic_vec( detail::c_array<T, N>&, flags<F...> = {} ) -> basic_vec<std::remove_cv_t<T>, detail::abi<int( N )>>;
	template<class T, size_t N, class... F>
	basic_vec( const std::array<T, N>&, flags<F...> = {} ) -> basic_vec<T, detail::abi<int( N )>>;
	template<class T, size_t N, class... F>
	basic_vec( std::array<T, N>&, flags<F...> = {} ) -> basic_vec<T, detail::abi<int( N )>>;
	template<class T, size_t N, class... F>
	basic_vec( std::array<T, N>&&, flags<F...> = {} ) -> basic_vec<T, detail::abi<int( N )>>;
	template<size_t B, class A> basic_vec( basic_mask<B, A> ) -> basic_vec<detail::signed_lane<B>, A>;

	// Special lane indices for compile-time permutation.
	inline constexpr int zero_element   = -1;
	inline constexpr int uninit_element = -2;
	namespace detail {
		template<class M, class V>
		consteval int index_of( int i ) {
			if constexpr ( std::regular_invocable<M&, int, int> )
				return M{}( i, V::size() );
			else
				return M{}( i );
		}
		template<size_t B, int N> inline constexpr bool native_mask                  = native<signed_lane<B>, N>;
		template<class V> constexpr bool has_register                                = false;
		template<class T, int N> constexpr bool has_register<vec<T, N>>              = native<T, N>;
		template<size_t B, int N> constexpr bool has_register<basic_mask<B, abi<N>>> = native_mask<B, N>;
		template<int N, class V, class M, size_t... I>
		FORCE_INLINE constexpr auto permute_impl( const V& v, std::index_sequence<I...> ) {
			using Out = resize_t<N, V>;
			static_assert( ( ( index_of<M, V>( I ) >= uninit_element && index_of<M, V>( I ) < V::size() ) && ... ) );
	#if !defined( __NVCC__ ) && __has_builtin( __builtin_shufflevector )
			if constexpr ( has_register<V> && has_register<Out> )
				if ( !std::is_constant_evaluated() ) {
					const auto reg = access::reg( v );
					return access::from_reg<Out>( __builtin_shufflevector( reg, decltype( reg ){}, ( index_of<M, V>( I ) == zero_element ? V::size() : index_of<M, V>( I ) == uninit_element ? -1 : index_of<M, V>( I ) )... ) );
				}
	#endif
			return Out( [ & ]( auto i ) {
				constexpr auto from = index_of<M, V>( i );
				if constexpr ( from >= 0 )
					return v[ from ];
				else
					return typename V::value_type{};
			} );
		}
	}
	// Permute statically with an index mapping or dynamically with an index vector.
	template<int N = 0, detail::data_parallel V, class M> requires ( std::regular_invocable<M&, int> || std::regular_invocable<M&, int, int> )
	FORCE_INLINE constexpr auto permute( const V& v, M&& ) {
		constexpr int width = N == 0 ? V::size() : N;
		return detail::permute_impl<width, V, std::remove_cvref_t<M>>( v, std::make_index_sequence<width>{} );
	}
	template<detail::data_parallel V, detail::integral_vector I>
	FORCE_INLINE constexpr resize_t<I::size(), V> permute( const V& v, const I& indices ) {
		return v[ indices ];
	}

	namespace detail {
		template<int Offset, class X, class... Rest>
		FORCE_INLINE constexpr auto cat_lane( int index, const X& x, const Rest&... rest ) {
			if constexpr ( sizeof...( Rest ) == 0 )
				return x[ index - Offset ];
			else if ( index < Offset + X::size() )
				return x[ index - Offset ];
			else
				return cat_lane<Offset + X::size()>( index, rest... );
		}
		template<class V, size_t... I>
		FORCE_INLINE constexpr auto cat_two( const V& a, const V& b, std::index_sequence<I...> ) {
			using R = resize_t<2 * V::size(), V>;
	#if !defined( __NVCC__ ) && __has_builtin( __builtin_shufflevector )
			if constexpr ( has_register<V> && has_register<R> )
				if ( !std::is_constant_evaluated() )
					return access::from_reg<R>( __builtin_shufflevector( access::reg( a ), access::reg( b ), int( I )... ) );
	#endif
			return R( [ & ]( auto i ) { return cat_lane<0>( i, a, b ); } );
		}
		template<class X, class... Rest>
		FORCE_INLINE constexpr auto cat_impl( const X& x, const Rest&... rest ) {
			if constexpr ( sizeof...( Rest ) == 1 && ( std::same_as<X, Rest> && ... ) )
				return cat_two( x, rest..., std::make_index_sequence<2 * X::size()>{} );
			else {
				using R = resize_t<( X::size() + ... + Rest::size() ), X>;
				return R( [ & ]( auto i ) { return cat_lane<0>( i, x, rest... ); } );
			}
		}
		template<class T, class V, size_t... I>
		FORCE_INLINE constexpr auto chunk_impl( const V& v, std::index_sequence<I...> ) noexcept {
			constexpr int rem = V::size() % T::size();
			if constexpr ( rem == 0 )
				return std::array<T, sizeof...( I )>{ T( permute<T::size()>( v, []( int i ) { return i + int( I ) * T::size(); } ) )... };
			else
				return std::tuple{ T( permute<T::size()>( v, []( int i ) { return i + int( I ) * T::size(); } ) )..., permute<rem>( v, []( int i ) { return i + ( V::size() - rem ); } ) };
		}
	}
	// Split lanes into equal chunks, with a shorter trailing chunk when needed.
	template<class T, detail::data_parallel V> requires detail::data_parallel<T>
	FORCE_INLINE constexpr auto chunk( const V& v ) noexcept {
		return detail::chunk_impl<T>( v, std::make_index_sequence<V::size() / T::size()>{} );
	}
	template<int N, detail::data_parallel V>
	FORCE_INLINE constexpr auto chunk( const V& v ) noexcept {
		return chunk<resize_t<N, V>>( v );
	}
	// Concatenate vectors or masks with the same element type.
	template<class T, class A, class... ABIs>
	FORCE_INLINE constexpr auto cat( const basic_vec<T, A>& v, const basic_vec<T, ABIs>&... rest ) noexcept {
		return detail::cat_impl( v, rest... );
	}
	template<size_t B, class A, class... ABIs>
	FORCE_INLINE constexpr auto cat( const basic_mask<B, A>& v, const basic_mask<B, ABIs>&... rest ) noexcept {
		return detail::cat_impl( v, rest... );
	}
	template<class T> inline constexpr T iota = [] {
		if constexpr ( detail::vector<T> )
			return T( []( auto i ) { return typename T::value_type( i ); } );
		else
			return T{};
	}();

	// Element-wise minimum, maximum, or clamp.
	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr basic_vec<T, A>( min )( const basic_vec<T, A>& a, const basic_vec<T, A>& b ) noexcept {
	#if __has_builtin( __builtin_elementwise_min )
		if constexpr ( std::integral<T> && detail::has_register<basic_vec<T, A>> )
			if ( !std::is_constant_evaluated() )
				return detail::access::from_reg<basic_vec<T, A>>( __builtin_elementwise_min( detail::access::reg( a ), detail::access::reg( b ) ) );
	#endif
		return select( b < a, b, a );
	}
	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr basic_vec<T, A>( max )( const basic_vec<T, A>& a, const basic_vec<T, A>& b ) noexcept {
	#if __has_builtin( __builtin_elementwise_max )
		if constexpr ( std::integral<T> && detail::has_register<basic_vec<T, A>> )
			if ( !std::is_constant_evaluated() )
				return detail::access::from_reg<basic_vec<T, A>>( __builtin_elementwise_max( detail::access::reg( a ), detail::access::reg( b ) ) );
	#endif
		return select( a < b, b, a );
	}
	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr auto minmax( const basic_vec<T, A>& a, const basic_vec<T, A>& b ) noexcept {
		return std::pair{ ( min ) ( a, b ), ( max ) ( a, b ) };
	}
	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr basic_vec<T, A> clamp( const basic_vec<T, A>& v, const basic_vec<T, A>& lo, const basic_vec<T, A>& hi ) {
		return ( min ) ( ( max ) ( v, lo ), hi );
	}

	namespace detail {
		template<std::integral T, int N>
		FORCE_INLINE constexpr uint64_t register_sign_bits( const std::array<T, N>& lanes ) {
			uint64_t bits = 0;
			for ( int i = 0; i < N; ++i )
				bits |= uint64_t( lanes[ i ] < 0 ) << i;
			return bits;
		}
		template<int N, std::signed_integral T> requires ( native<T, N> )
		FORCE_INLINE inline uint64_t register_sign_bits( register_t<T, N> input ) {
			if constexpr ( sizeof( T ) != 1 ) {
	#if __has_builtin( __builtin_convertvector )
				using bytes = register_t<int8_t, N>;
				return register_sign_bits<N, int8_t>( __builtin_convertvector( input >> ( sizeof( T ) * 8 - 1 ), bytes ) );
	#endif
			} else {
				// Widen short registers so the 128-bit paths apply; the added lanes are zero. NEON handles 8 lanes natively.
				//
	#if XSTD_VECTOR_EXT && ( ARM64_TARGET || AMD64_TARGET )
				if constexpr ( N != 1 && N <= 8 && !( ARM64_TARGET && N == 8 ) ) {
					register_t<int8_t, 16> wide = {};
					std::memcpy( &wide, &input, N );
					return register_sign_bits<16, int8_t>( wide );
				}
	#endif
	#if ARM64_TARGET
				if constexpr ( N == 8 ) {
					const auto positions = vreinterpret_u8_u64( vcreate_u64( 0x8040201008040201ull ) );
					const auto sign      = vclt_s8( xstd::bit_cast<int8x8_t>( input ), vdup_n_s8( 0 ) );
					return vaddv_u8( vand_u8( sign, positions ) );
				} else if constexpr ( N >= 16 ) {
					const auto positions = vreinterpretq_u8_u64( vdupq_n_u64( 0x8040201008040201ull ) );
					auto get             = [ & ]( int offset ) {
						const auto part = vld1q_s8( reinterpret_cast<const int8_t*>( &input ) + offset );
						return vandq_u8( vcltq_s8( part, vdupq_n_s8( 0 ) ), positions );
					};
					const auto a = get( 0 );
					if constexpr ( N == 16 ) {
						const auto b = vpaddq_u8( a, a ), c = vpaddq_u8( b, b );
						return vgetq_lane_u16( vreinterpretq_u16_u8( vpaddq_u8( c, c ) ), 0 );
					} else if constexpr ( N == 32 ) {
						const auto b = vpaddq_u8( a, get( 16 ) ), c = vpaddq_u8( b, b );
						return vgetq_lane_u32( vreinterpretq_u32_u8( vpaddq_u8( c, c ) ), 0 );
					} else if constexpr ( N == 64 ) {
						const auto b = vpaddq_u8( a, get( 16 ) ), c = vpaddq_u8( get( 32 ), get( 48 ) );
						const auto d = vpaddq_u8( b, c );
						return vgetq_lane_u64( vreinterpretq_u64_u8( vpaddq_u8( d, d ) ), 0 );
					}
				}
	#elif AMD64_TARGET
		#if MS_COMPILER
				if constexpr ( N == 16 )
					return uint16_t( _mm_movemask_epi8( xstd::bit_cast<__m128i>( input ) ) );
			#if defined( __AVX2__ )
				if constexpr ( N == 32 )
					return uint32_t( _mm256_movemask_epi8( xstd::bit_cast<__m256i>( input ) ) );
			#endif
		#else
			#if __has_builtin( __builtin_ia32_pmovmskb128 )
				if constexpr ( N == 16 )
					return uint16_t( __builtin_ia32_pmovmskb128( xstd::bit_cast<__v16qi>( input ) ) );
			#endif
			#if defined( __AVX2__ ) && __has_builtin( __builtin_ia32_pmovmskb256 )
				if constexpr ( N == 32 )
					return uint32_t( __builtin_ia32_pmovmskb256( xstd::bit_cast<__v32qi>( input ) ) );
			#endif
		#endif
		#if CLANG_COMPILER
				if constexpr ( N >= 8 ) {
					using packed_mask = bool __attribute__( ( ext_vector_type( N ) ) );
					using bits_type   = convert_uint_t<std::array<char, N / 8>>;
					return xstd::bit_cast<bits_type>( __builtin_convertvector( input < T( 0 ), packed_mask ) );
				}
		#endif
	#endif
			}
			return register_sign_bits<T, N>( xstd::bit_cast<std::array<T, N>>( input ) );
		}
		template<class Op, class T> concept reduction_op = requires( const Op& op, const vec<T, 1>& x ) {
			{ op( x, x ) } -> std::same_as<vec<T, 1>>;
		};
		template<class T, class Op>
		FORCE_INLINE constexpr T combine_lanes( T a, T b, const Op& op ) {
			if constexpr ( std::invocable<const Op&, T, T> )
				return static_cast<T>( op( a, b ) );
			else
				return op( vec<T, 1>( a ), vec<T, 1>( b ) )[ 0 ];
		}
		template<class V, class Op>
		FORCE_INLINE constexpr auto reduce_lanes( const V& x, const Op& op ) {
			using T  = typename V::value_type;
			T result = x[ 0 ];
			for ( int i = 1; i < V::size(); ++i )
				result = combine_lanes( result, x[ i ], op );
			return result;
		}
		template<class T, class Op>
		constexpr T identity() {
			if constexpr ( std::same_as<Op, std::multiplies<>> || std::same_as<Op, std::multiplies<T>> )
				return T( 1 );
			else if constexpr ( std::same_as<Op, std::bit_and<>> || std::same_as<Op, std::bit_and<T>> )
				return T( ~T( 0 ) );
			else
				return T{};
		}
	}

	template<size_t B, int N> requires ( N >= 1 && N <= 64 && ( B == 1 || B == 2 || B == 4 || B == 8 || B == 16 ) )
	FORCE_INLINE constexpr unsigned long long basic_mask<B, detail::abi<N>>::to_ullong() const {
		if constexpr ( detail::native<lane, N> )
			if ( !std::is_constant_evaluated() )
				return detail::register_sign_bits<N, lane>( reg() );
		return detail::register_sign_bits<lane, N>( data.as_array() );
	}
	// Test or count selected lanes, or return the index of the first/last selected lane.
	template<size_t B, class A>
	FORCE_INLINE constexpr bool none_of( const basic_mask<B, A>& k ) noexcept {
		using K = basic_mask<B, A>;
		using S = detail::signed_lane<B>;
		if ( !std::is_constant_evaluated() ) {
	#if __has_builtin( __builtin_reduce_or )
			if constexpr ( detail::has_register<K> )
				return __builtin_reduce_or( detail::access::reg( k ) ) == 0;
	#elif ARM64_TARGET
			if constexpr ( detail::has_register<K> && sizeof( S ) * K::size() >= 16 ) {
				if constexpr ( sizeof( S ) * K::size() == 16 )
					return vmaxvq_u8( xstd::bit_cast<uint8x16_t>( detail::access::reg( k ) ) ) == 0;
				else {
					constexpr auto half = K::size() / 2;
					return none_of( permute<half>( k, []( int i ) { return i; } ) | permute<half>( k, []( int i ) { return i + half; } ) );
				}
			}
	#endif
		}
		return std::ranges::none_of( detail::access::lanes( k ), []( S x ) { return x != 0; } );
	}
	template<size_t B, class A> FORCE_INLINE constexpr bool any_of( const basic_mask<B, A>& k ) noexcept { return !none_of( k ); }
	template<size_t B, class A> FORCE_INLINE constexpr bool all_of( const basic_mask<B, A>& k ) noexcept { return none_of( !k ); }
	template<size_t B, class A> FORCE_INLINE constexpr int reduce_count( const basic_mask<B, A>& k ) noexcept { return std::popcount( k.to_ullong() ); }
	template<size_t B, class A> FORCE_INLINE constexpr int reduce_min_index( const basic_mask<B, A>& k ) { return std::countr_zero( k.to_ullong() ); }
	template<size_t B, class A> FORCE_INLINE constexpr int reduce_max_index( const basic_mask<B, A>& k ) { return std::bit_width( k.to_ullong() ) - 1; }
	constexpr bool none_of( std::same_as<bool> auto b ) noexcept { return !b; }
	constexpr bool any_of( std::same_as<bool> auto b ) noexcept { return b; }
	constexpr bool all_of( std::same_as<bool> auto b ) noexcept { return b; }
	constexpr int reduce_count( std::same_as<bool> auto b ) noexcept { return b; }
	constexpr int reduce_min_index( std::same_as<bool> auto ) { return 0; }
	constexpr int reduce_max_index( std::same_as<bool> auto ) { return 0; }

	// Reduce lanes with a commutative binary operation.
	template<class T, class A, class Op = std::plus<>> requires detail::reduction_op<Op, T>
	FORCE_INLINE constexpr T reduce( const basic_vec<T, A>& v, Op op = {} ) {
	#if CLANG_COMPILER && XSTD_VECTOR_EXT
		if constexpr ( std::integral<T> && detail::has_register<basic_vec<T, A>> )
			if ( !std::is_constant_evaluated() ) {
				const auto r = detail::access::reg( v );
				if constexpr ( std::same_as<Op, std::plus<>> || std::same_as<Op, std::plus<T>> )
					return __builtin_reduce_add( r );
				if constexpr ( std::same_as<Op, std::multiplies<>> || std::same_as<Op, std::multiplies<T>> )
					return __builtin_reduce_mul( r );
				if constexpr ( std::same_as<Op, std::bit_and<>> || std::same_as<Op, std::bit_and<T>> )
					return __builtin_reduce_and( r );
				if constexpr ( std::same_as<Op, std::bit_or<>> || std::same_as<Op, std::bit_or<T>> )
					return __builtin_reduce_or( r );
				if constexpr ( std::same_as<Op, std::bit_xor<>> || std::same_as<Op, std::bit_xor<T>> )
					return __builtin_reduce_xor( r );
			}
	#endif
		if constexpr ( basic_vec<T, A>::size() == 4 )
			return detail::combine_lanes( detail::combine_lanes( v[ 0 ], v[ 1 ], op ), detail::combine_lanes( v[ 2 ], v[ 3 ], op ), op );
		else
			return detail::reduce_lanes( v, op );
	}
	template<class T, class A, class Op = std::plus<>> requires detail::reduction_op<Op, T>
	FORCE_INLINE constexpr T reduce( const basic_vec<T, A>& v, const typename basic_vec<T, A>::mask_type& k, Op op = {}, std::type_identity_t<T> identity = detail::identity<T, Op>() ) {
		return reduce( select( k, v, basic_vec<T, A>( identity ) ), op );
	}
	template<class T, class Op = std::plus<>> requires detail::element<T>
	constexpr T reduce( const T& x, Op = {} ) {
		return x;
	}
	template<class T, class Op = std::plus<>> requires detail::element<T>
	constexpr T reduce( const T& x, std::same_as<bool> auto mask, Op = {}, std::type_identity_t<T> identity = detail::identity<T, Op>() ) {
		return mask ? x : identity;
	}

	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr T reduce_min( const basic_vec<T, A>& v ) noexcept {
	#if __has_builtin( __builtin_reduce_min )
		if constexpr ( std::integral<T> && detail::has_register<basic_vec<T, A>> )
			if ( !std::is_constant_evaluated() )
				return __builtin_reduce_min( detail::access::reg( v ) );
	#elif ARM64_TARGET
		if constexpr ( detail::has_register<basic_vec<T, A>> && std::same_as<T, uint16_t> && basic_vec<T, A>::size() == 8 )
			if ( !std::is_constant_evaluated() )
				return vminvq_u16( xstd::bit_cast<uint16x8_t>( detail::access::reg( v ) ) );
	#endif
		return detail::reduce_lanes( v, []( T a, T b ) { return ( std::min ) ( a, b ); } );
	}
	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr T reduce_max( const basic_vec<T, A>& v ) noexcept {
	#if __has_builtin( __builtin_reduce_max )
		if constexpr ( std::integral<T> && detail::has_register<basic_vec<T, A>> )
			if ( !std::is_constant_evaluated() )
				return __builtin_reduce_max( detail::access::reg( v ) );
	#elif ARM64_TARGET
		if constexpr ( detail::has_register<basic_vec<T, A>> && sizeof( T ) * basic_vec<T, A>::size() == 16 ) {
			if ( !std::is_constant_evaluated() ) {
				const auto reg = detail::access::reg( v );
				if constexpr ( std::same_as<T, uint8_t> )
					return vmaxvq_u8( xstd::bit_cast<uint8x16_t>( reg ) );
				if constexpr ( std::same_as<T, uint16_t> )
					return vmaxvq_u16( xstd::bit_cast<uint16x8_t>( reg ) );
				if constexpr ( std::same_as<T, uint32_t> )
					return vmaxvq_u32( xstd::bit_cast<uint32x4_t>( reg ) );
			}
		}
	#endif
		return detail::reduce_lanes( v, []( T a, T b ) { return ( std::max ) ( a, b ); } );
	}
	namespace detail {
		template<class V, class Compare>
		constexpr auto selected_extreme( const V& x, const typename V::mask_type& k, typename V::value_type empty, Compare less ) noexcept {
			auto bits = k.to_ullong();
			if ( bits == 0 )
				return empty;
			auto out = x[ std::countr_zero( bits ) ];
			while ( bits &= bits - 1 ) {
				const auto v = x[ std::countr_zero( bits ) ];
				if ( less( v, out ) )
					out = v;
			}
			return out;
		}
	}
	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr T reduce_min( const basic_vec<T, A>& v, const typename basic_vec<T, A>::mask_type& k ) noexcept {
		return detail::selected_extreme( v, k, std::numeric_limits<T>::max(), std::less<>{} );
	}
	template<class T, class A> requires std::totally_ordered<T>
	FORCE_INLINE constexpr T reduce_max( const basic_vec<T, A>& v, const typename basic_vec<T, A>::mask_type& k ) noexcept {
		return detail::selected_extreme( v, k, std::numeric_limits<T>::lowest(), std::greater<>{} );
	}
	template<detail::scalar T> constexpr T reduce_min( const T& x ) noexcept { return x; }
	template<detail::scalar T> constexpr T reduce_max( const T& x ) noexcept { return x; }
	template<detail::scalar T> constexpr T reduce_min( const T& x, std::same_as<bool> auto k ) noexcept { return k ? x : std::numeric_limits<T>::max(); }
	template<detail::scalar T> constexpr T reduce_max( const T& x, std::same_as<bool> auto k ) noexcept { return k ? x : std::numeric_limits<T>::lowest(); }

	namespace detail {
		template<class V> using element_t        = typename V::value_type;
		template<class V> concept fp_vector      = vector<V> && std::floating_point<element_t<V>>;
		template<class V> concept complex_vector = vector<V> && is_complex<element_t<V>>;
		template<class V> concept unsigned_vector =
			integral_vector<V> && std::unsigned_integral<element_t<V>> &&
			( std::same_as<element_t<V>, unsigned char> || std::same_as<element_t<V>, unsigned short> || std::same_as<element_t<V>, unsigned> || std::same_as<element_t<V>, unsigned long> || std::same_as<element_t<V>, unsigned long long> );
		template<class V> using complex_real = rebind_t<typename element_t<V>::value_type, V>;
		template<class V, class = void> struct selector {
			using type = V;
		};
		template<class V> struct selector<V, std::void_t<typename V::mask_type>> {
			using type = typename V::mask_type;
		};
		template<class V> using selector_t = typename selector<V>::type;
		template<class V, class R = V, class F, class... X>
		FORCE_INLINE constexpr R map( F f, const V& v, const X&... x ) {
			return R( [ & ]( auto i ) { return static_cast<typename R::value_type>( f( v[ i ], x[ i ]... ) ); } );
		}
	}

	// Pack selected lanes in order, or expand packed lanes into selected positions.
	template<detail::data_parallel V>
	constexpr V compress( const V& v, const detail::selector_t<V>& k, const typename V::value_type& fill = {} ) {
		std::array<typename V::value_type, V::size()> lanes;
		int n = 0;
		for ( int i = 0; i < V::size(); ++i )
			if ( k[ i ] )
				lanes[ n++ ] = v[ i ];
		for ( ; n < V::size(); ++n )
			lanes[ n ] = fill;
		return V( [ & ]( auto i ) { return lanes[ i ]; } );
	}
	template<detail::data_parallel V>
	constexpr V expand( const V& v, const detail::selector_t<V>& k, const V& original = {} ) {
		int n = 0;
		return V( [ & ]( auto i ) { return k[ i ] ? v[ n++ ] : original[ i ]; } );
	}

	namespace detail {
		template<class V, class R, class I>
		using gather_result = std::conditional_t<std::same_as<V, void>, vec<std::ranges::range_value_t<R>, I::size()>, V>;
		template<class J>
		constexpr bool in_range( J i, size_t n ) {
			return i >= 0 && static_cast<std::make_unsigned_t<J>>( i ) < n;
		}
	}
	// Transfer selected lanes to or from their corresponding indices in a range.
	// Partial transfers ignore indices outside the range.
	template<class V = void, detail::contiguous R, detail::integral_vector I, class... F, class W = detail::gather_result<V, R, I>>
	requires ( detail::loadable<W, std::ranges::range_value_t<R>, F...> && W::size() == I::size() )
	constexpr W partial_gather_from( R&& in, const typename I::mask_type& k, const I& indices, flags<F...> = {} ) {
		using T       = typename W::value_type;
		const auto* p = std::ranges::data( in );
		const auto n  = std::ranges::size( in );
		return W( [ & ]( auto i ) {
			const auto j = indices[ i ];
			return k[ i ] && detail::in_range( j, n ) ? static_cast<T>( p[ j ] ) : T{};
		} );
	}
	template<class V = void, detail::contiguous R, detail::integral_vector I, class... F>
	constexpr auto partial_gather_from( R&& in, const I& indices, flags<F...> f = {} ) {
		return partial_gather_from<V>( in, typename I::mask_type( true ), indices, f );
	}
	template<class V = void, detail::contiguous R, detail::integral_vector I, class... F>
	constexpr auto unchecked_gather_from( R&& in, const typename I::mask_type& k, const I& indices, flags<F...> f = {} ) {
		return partial_gather_from<V>( in, k, indices, f );
	}
	template<class V = void, detail::contiguous R, detail::integral_vector I, class... F>
	constexpr auto unchecked_gather_from( R&& in, const I& indices, flags<F...> f = {} ) {
		return partial_gather_from<V>( in, indices, f );
	}
	template<class V, detail::contiguous R, detail::integral_vector I, class... F>
	requires ( detail::storable<V, R, F...> && V::size() == I::size() )
	constexpr void partial_scatter_to( const V& v, R&& out, const typename I::mask_type& k, const I& indices, flags<F...> = {} ) {
		auto* p      = std::ranges::data( out );
		const auto n = std::ranges::size( out );
		for ( int i = 0; i < V::size(); ++i ) {
			const auto j = indices[ i ];
			if ( k[ i ] && detail::in_range( j, n ) )
				p[ j ] = static_cast<std::ranges::range_value_t<R>>( v[ i ] );
		}
	}
	template<class V, detail::contiguous R, detail::integral_vector I, class... F>
	constexpr void partial_scatter_to( const V& v, R&& out, const I& indices, flags<F...> f = {} ) {
		partial_scatter_to( v, out, typename I::mask_type( true ), indices, f );
	}
	template<class V, detail::contiguous R, detail::integral_vector I, class... F>
	constexpr void unchecked_scatter_to( const V& v, R&& out, const typename I::mask_type& k, const I& indices, flags<F...> f = {} ) {
		partial_scatter_to( v, out, k, indices, f );
	}
	template<class V, detail::contiguous R, detail::integral_vector I, class... F>
	constexpr void unchecked_scatter_to( const V& v, R&& out, const I& indices, flags<F...> f = {} ) {
		partial_scatter_to( v, out, indices, f );
	}

	// Apply the corresponding scalar bit operation to each lane.
	template<detail::integral_vector V> FORCE_INLINE constexpr V byteswap( const V& v ) noexcept {
		using T = typename V::value_type;
		if constexpr ( sizeof( T ) == 1 )
			return v;
	#if !defined( __NVCC__ ) && __has_builtin( __builtin_shufflevector )
		if constexpr ( detail::has_register<V> ) {
			if ( !std::is_constant_evaluated() ) {
				using R          = detail::register_t<T, V::size()>;
				using Bytes      = detail::register_t<uint8_t, V::size() * sizeof( T )>;
				const auto bytes = xstd::bit_cast<Bytes>( detail::access::reg( v ) );
				const auto swap  = [ & ]<size_t... I>( std::index_sequence<I...> ) FORCE_INLINE { return detail::access::from_reg<V>( xstd::bit_cast<R>( __builtin_shufflevector( bytes, bytes, int( I ^ ( sizeof( T ) - 1 ) )... ) ) ); };
				return swap( std::make_index_sequence<V::size() * sizeof( T )>{} );
			}
		}
	#endif
		return detail::map( []( auto x ) { return ::bswap( x ); }, v );
	}
	template<detail::unsigned_vector V> FORCE_INLINE constexpr V bit_reverse( const V& v ) noexcept {
		return detail::map( []( auto x ) { return xstd::bit_reverse( x ); }, v );
	}
	template<detail::unsigned_vector V> constexpr V bit_ceil( const V& v ) {
		return detail::map( []( auto x ) { return std::bit_ceil( x ); }, v );
	}
	template<detail::unsigned_vector V> constexpr V bit_floor( const V& v ) noexcept {
		return detail::map( []( auto x ) { return std::bit_floor( x ); }, v );
	}
	template<detail::unsigned_vector V> constexpr typename V::mask_type has_single_bit( const V& v ) noexcept {
		return detail::map<V, typename V::mask_type>( []( auto x ) { return std::has_single_bit( x ); }, v );
	}
	#define XSTD_SIMD_BIT_COUNT( NAME )                                                                                                                                                                                                        \
		template<detail::unsigned_vector V>                                                                                                                                                                                                    \
		constexpr auto NAME( const V& v ) noexcept {                                                                                                                                                                                           \
			using R = rebind_t<std::make_signed_t<detail::element_t<V>>, V>;                                                                                                                                                                   \
			return detail::map<V, R>( []( auto x ) { return std::NAME( x ); }, v );                                                                                                                                                            \
		}
	XSTD_SIMD_BIT_COUNT( bit_width )
	XSTD_SIMD_BIT_COUNT( countl_zero )
	XSTD_SIMD_BIT_COUNT( countl_one )
	XSTD_SIMD_BIT_COUNT( countr_zero )
	XSTD_SIMD_BIT_COUNT( countr_one )
	XSTD_SIMD_BIT_COUNT( popcount )
	#undef XSTD_SIMD_BIT_COUNT
	#define XSTD_SIMD_ROTATE( NAME )                                                                                                                                                                                                           \
		template<detail::unsigned_vector V, detail::integral_vector S> requires ( V::size() == S::size() && sizeof( detail::element_t<V> ) == sizeof( detail::element_t<S> ) )                                                                 \
		constexpr V NAME( const V& v, const S& s ) noexcept {                                                                                                                                                                                  \
			return detail::map( []( auto x, auto n ) { return std::NAME( x, int( n ) ); }, v, s );                                                                                                                                             \
		}                                                                                                                                                                                                                                      \
		template<detail::unsigned_vector V>                                                                                                                                                                                                    \
		constexpr V NAME( const V& v, int s ) noexcept {                                                                                                                                                                                       \
			return detail::map( [ & ]( auto x ) { return std::NAME( x, s ); }, v );                                                                                                                                                            \
		}
	XSTD_SIMD_ROTATE( rotl )
	XSTD_SIMD_ROTATE( rotr )
	#undef XSTD_SIMD_ROTATE
	namespace detail {
		template<std::integral T, std::integral S> constexpr T shift_left( T x, S s ) noexcept;
		template<std::integral T, std::integral S> constexpr T shift_right( T x, S s ) noexcept {
			constexpr auto width = std::numeric_limits<std::make_unsigned_t<T>>::digits;
			if ( s < 0 ) {
				using U = std::make_unsigned_t<S>;
				return shift_left( x, U( U( 0 ) - U( s ) ) );
			}
			if ( s >= width )
				return x < 0 ? T( -1 ) : T( 0 );
			return static_cast<T>( x >> s );
		}
		template<std::integral T, std::integral S> constexpr T shift_left( T x, S s ) noexcept {
			constexpr auto width = std::numeric_limits<std::make_unsigned_t<T>>::digits;
			if ( s < 0 ) {
				using U = std::make_unsigned_t<S>;
				return shift_right( x, U( U( 0 ) - U( s ) ) );
			}
			if ( s >= width )
				return T( 0 );
			return static_cast<T>( std::make_unsigned_t<T>( x ) << s );
		}
		template<std::integral T> constexpr T repeat_bits( T v, int n ) {
			using U             = std::make_unsigned_t<T>;
			constexpr int width = std::numeric_limits<U>::digits;
			if ( n >= width )
				return v;
			const U pattern = U( v ) & ( ( U( 1 ) << n ) - 1 );
			U out           = 0;
			for ( int i = 0; i < width; i += n )
				out |= U( pattern << i );
			return T( out );
		}
	}
	#define XSTD_SIMD_SHIFT_DEFINED( NAME, FUNCTION )                                                                                                                                                                                          \
		template<detail::integral_vector V, detail::integral_vector S> requires ( V::size() == S::size() && sizeof( detail::element_t<V> ) == sizeof( detail::element_t<S> ) )                                                                 \
		constexpr V NAME( const V& v, const S& s ) noexcept {                                                                                                                                                                                  \
			return detail::map( []( auto x, auto n ) { return detail::FUNCTION( x, n ); }, v, s );                                                                                                                                             \
		}                                                                                                                                                                                                                                      \
		template<detail::integral_vector V, std::integral S>                                                                                                                                                                                   \
		constexpr V NAME( const V& v, S s ) noexcept {                                                                                                                                                                                         \
			return detail::map( [ & ]( auto x ) { return detail::FUNCTION( x, s ); }, v );                                                                                                                                                     \
		}
	XSTD_SIMD_SHIFT_DEFINED( shl, shift_left )
	XSTD_SIMD_SHIFT_DEFINED( shr, shift_right )
	#undef XSTD_SIMD_SHIFT_DEFINED
	template<detail::unsigned_vector V, detail::integral_vector S> requires ( V::size() == S::size() && sizeof( detail::element_t<V> ) == sizeof( detail::element_t<S> ) )
	constexpr V bit_repeat( const V& v, const S& s ) {
		return detail::map( []( auto x, auto n ) { return detail::repeat_bits( x, int( n ) ); }, v, s );
	}
	template<detail::unsigned_vector V>
	constexpr V bit_repeat( const V& v, int s ) {
		return detail::map( [ & ]( auto x ) { return detail::repeat_bits( x, s ); }, v );
	}
	#define XSTD_SIMD_BIT_SELECT( NAME, FUNCTION )                                                                                                                                                                                             \
		template<detail::integral_vector V>                                                                                                                                                                                                    \
		constexpr V NAME( const V& v, const V& m ) noexcept {                                                                                                                                                                                  \
			return detail::map(                                                                                                                                                                                                                \
				[]( auto x, auto k ) {                                                                                                                                                                                                         \
					using U = std::make_unsigned_t<decltype( x )>;                                                                                                                                                                             \
					return xstd::FUNCTION( U( x ), U( k ) );                                                                                                                                                                                   \
				},                                                                                                                                                                                                                             \
				v, m );                                                                                                                                                                                                                        \
		}                                                                                                                                                                                                                                      \
		template<detail::integral_vector V>                                                                                                                                                                                                    \
		constexpr V NAME( const V& v, typename V::value_type m ) noexcept {                                                                                                                                                                    \
			return NAME( v, V( m ) );                                                                                                                                                                                                          \
		}
	XSTD_SIMD_BIT_SELECT( bit_compress, bit_pext )
	XSTD_SIMD_BIT_SELECT( bit_expand, bit_pdep )
	#undef XSTD_SIMD_BIT_SELECT

	// Evaluate the scalar mathematical function independently in each lane.
	#define XSTD_SIMD_UNARY_MATH( NAME, CV )                                                                                                                                                                                                   \
		template<detail::fp_vector V> CV V NAME( const V& x ) {                                                                                                                                                                                \
			return detail::map( []( auto a ) { return std::NAME( a ); }, x );                                                                                                                                                                  \
		}
	#define XSTD_SIMD_NATIVE_MATH( NAME, BUILTIN )                                                                                                                                                                                             \
		template<detail::fp_vector V> FORCE_INLINE constexpr V NAME( const V& x ) {                                                                                                                                                            \
			if constexpr ( detail::has_register<V> )                                                                                                                                                                                           \
				if ( !std::is_constant_evaluated() )                                                                                                                                                                                           \
					return detail::access::from_reg<V>( BUILTIN( detail::access::reg( x ) ) );                                                                                                                                                 \
			return detail::map( []( auto a ) { return std::NAME( a ); }, x );                                                                                                                                                                  \
		}
	XSTD_SIMD_UNARY_MATH( acos, constexpr )
	XSTD_SIMD_UNARY_MATH( asin, constexpr )
	XSTD_SIMD_UNARY_MATH( atan, constexpr )
	XSTD_SIMD_UNARY_MATH( cos, constexpr )
	XSTD_SIMD_UNARY_MATH( sin, constexpr )
	XSTD_SIMD_UNARY_MATH( tan, constexpr )
	XSTD_SIMD_UNARY_MATH( acosh, constexpr )
	XSTD_SIMD_UNARY_MATH( asinh, constexpr )
	XSTD_SIMD_UNARY_MATH( atanh, constexpr )
	XSTD_SIMD_UNARY_MATH( cosh, constexpr )
	XSTD_SIMD_UNARY_MATH( sinh, constexpr )
	XSTD_SIMD_UNARY_MATH( tanh, constexpr )
	XSTD_SIMD_UNARY_MATH( exp, constexpr )
	XSTD_SIMD_UNARY_MATH( exp2, constexpr )
	XSTD_SIMD_UNARY_MATH( expm1, constexpr )
	XSTD_SIMD_UNARY_MATH( log, constexpr )
	XSTD_SIMD_UNARY_MATH( log10, constexpr )
	XSTD_SIMD_UNARY_MATH( log1p, constexpr )
	XSTD_SIMD_UNARY_MATH( log2, constexpr )
	XSTD_SIMD_UNARY_MATH( logb, constexpr )
	XSTD_SIMD_UNARY_MATH( cbrt, constexpr )
	#if __has_builtin( __builtin_elementwise_abs )
	XSTD_SIMD_NATIVE_MATH( abs, __builtin_elementwise_abs )
	#else
	XSTD_SIMD_UNARY_MATH( abs, constexpr )
	#endif
	XSTD_SIMD_UNARY_MATH( fabs, constexpr )
	#if __has_builtin( __builtin_elementwise_sqrt )
	XSTD_SIMD_NATIVE_MATH( sqrt, __builtin_elementwise_sqrt )
	#else
	XSTD_SIMD_UNARY_MATH( sqrt, constexpr )
	#endif
	XSTD_SIMD_UNARY_MATH( erf, constexpr )
	XSTD_SIMD_UNARY_MATH( erfc, constexpr )
	XSTD_SIMD_UNARY_MATH( lgamma, constexpr )
	XSTD_SIMD_UNARY_MATH( tgamma, constexpr )
	#if __has_builtin( __builtin_elementwise_ceil )
	XSTD_SIMD_NATIVE_MATH( ceil, __builtin_elementwise_ceil )
	#else
	XSTD_SIMD_UNARY_MATH( ceil, constexpr )
	#endif
	#if __has_builtin( __builtin_elementwise_floor )
	XSTD_SIMD_NATIVE_MATH( floor, __builtin_elementwise_floor )
	#else
	XSTD_SIMD_UNARY_MATH( floor, constexpr )
	#endif
	XSTD_SIMD_UNARY_MATH( nearbyint, )
	XSTD_SIMD_UNARY_MATH( rint, )
	XSTD_SIMD_UNARY_MATH( round, constexpr )
	#if __has_builtin( __builtin_elementwise_trunc )
	XSTD_SIMD_NATIVE_MATH( trunc, __builtin_elementwise_trunc )
	#else
	XSTD_SIMD_UNARY_MATH( trunc, constexpr )
	#endif

	template<std::signed_integral T, class A>
	constexpr basic_vec<T, A> abs( const basic_vec<T, A>& x ) {
		return detail::map( []( T a ) { return a < 0 ? -a : a; }, x );
	}

	#define XSTD_SIMD_RESULT_MATH( NAME, CV, ... )                                                                                                                                                                                             \
		template<detail::fp_vector V> CV auto NAME( const V& x ) {                                                                                                                                                                             \
			using R = __VA_ARGS__;                                                                                                                                                                                                             \
			return detail::map<V, R>( []( auto a ) { return std::NAME( a ); }, x );                                                                                                                                                            \
		}
	XSTD_SIMD_RESULT_MATH( ilogb, constexpr, rebind_t<int, V> )
	XSTD_SIMD_RESULT_MATH( lrint, , rebind_t<long, V> )
	XSTD_SIMD_RESULT_MATH( llrint, , rebind_t<long long, V> )
	XSTD_SIMD_RESULT_MATH( lround, constexpr, rebind_t<long, V> )
	XSTD_SIMD_RESULT_MATH( llround, constexpr, rebind_t<long long, V> )
	XSTD_SIMD_RESULT_MATH( fpclassify, constexpr, rebind_t<int, V> )
	XSTD_SIMD_RESULT_MATH( isfinite, constexpr, typename V::mask_type )
	XSTD_SIMD_RESULT_MATH( isinf, constexpr, typename V::mask_type )
	XSTD_SIMD_RESULT_MATH( isnan, constexpr, typename V::mask_type )
	XSTD_SIMD_RESULT_MATH( isnormal, constexpr, typename V::mask_type )
	XSTD_SIMD_RESULT_MATH( signbit, constexpr, typename V::mask_type )
	#undef XSTD_SIMD_RESULT_MATH
	#define XSTD_SIMD_BINARY_MATH( NAME, CV, RESULT )                                                                                                                                                                                          \
		template<detail::fp_vector V> CV RESULT NAME( const V& x, const V& y ) {                                                                                                                                                               \
			return detail::map<V, RESULT>( []( auto a, auto b ) { return std::NAME( a, b ); }, x, y );                                                                                                                                         \
		}                                                                                                                                                                                                                                      \
		template<detail::fp_vector V> CV RESULT NAME( const V& x, const std::type_identity_t<V>& y ) { return NAME<V>( x, y ); }                                                                                                               \
		template<detail::fp_vector V> CV RESULT NAME( const std::type_identity_t<V>& x, const V& y ) { return NAME<V>( x, y ); }
	XSTD_SIMD_BINARY_MATH( atan2, constexpr, V )
	XSTD_SIMD_BINARY_MATH( hypot, constexpr, V )
	XSTD_SIMD_BINARY_MATH( pow, constexpr, V )
	XSTD_SIMD_BINARY_MATH( fmod, constexpr, V )
	XSTD_SIMD_BINARY_MATH( remainder, constexpr, V )
	XSTD_SIMD_BINARY_MATH( copysign, constexpr, V )
	XSTD_SIMD_BINARY_MATH( nextafter, constexpr, V )
	XSTD_SIMD_BINARY_MATH( fdim, constexpr, V )
	XSTD_SIMD_BINARY_MATH( fmax, constexpr, V )
	XSTD_SIMD_BINARY_MATH( fmin, constexpr, V )
	XSTD_SIMD_BINARY_MATH( isgreater, constexpr, typename V::mask_type )
	XSTD_SIMD_BINARY_MATH( isgreaterequal, constexpr, typename V::mask_type )
	XSTD_SIMD_BINARY_MATH( isless, constexpr, typename V::mask_type )
	XSTD_SIMD_BINARY_MATH( islessequal, constexpr, typename V::mask_type )
	XSTD_SIMD_BINARY_MATH( islessgreater, constexpr, typename V::mask_type )
	XSTD_SIMD_BINARY_MATH( isunordered, constexpr, typename V::mask_type )
	#define XSTD_SIMD_TERNARY_MATH( NAME, CV, EXCEPTION )                                                                                                                                                                                      \
		template<detail::fp_vector V> CV V NAME( const V& x, const V& y, const V& z ) EXCEPTION {                                                                                                                                              \
			return detail::map( []( auto a, auto b, auto c ) { return std::NAME( a, b, c ); }, x, y, z );                                                                                                                                      \
		}                                                                                                                                                                                                                                      \
		template<detail::fp_vector V> CV V NAME( const std::type_identity_t<V>& x, const V& y, const V& z ) { return NAME<V>( x, y, z ); }                                                                                                     \
		template<detail::fp_vector V> CV V NAME( const V& x, const std::type_identity_t<V>& y, const V& z ) { return NAME<V>( x, y, z ); }                                                                                                     \
		template<detail::fp_vector V> CV V NAME( const V& x, const V& y, const std::type_identity_t<V>& z ) { return NAME<V>( x, y, z ); }                                                                                                     \
		template<detail::fp_vector V> CV V NAME( const V& x, const std::type_identity_t<V>& y, const std::type_identity_t<V>& z ) { return NAME<V>( x, y, z ); }                                                                               \
		template<detail::fp_vector V> CV V NAME( const std::type_identity_t<V>& x, const V& y, const std::type_identity_t<V>& z ) { return NAME<V>( x, y, z ); }                                                                               \
		template<detail::fp_vector V> CV V NAME( const std::type_identity_t<V>& x, const std::type_identity_t<V>& y, const V& z ) { return NAME<V>( x, y, z ); }
	XSTD_SIMD_TERNARY_MATH( hypot, constexpr, )
	XSTD_SIMD_TERNARY_MATH( fma, constexpr, )
	XSTD_SIMD_TERNARY_MATH( lerp, constexpr, noexcept )

	template<detail::fp_vector V> constexpr V ldexp( const V& v, const rebind_t<int, V>& exp ) {
		return detail::map( []( auto x, int e ) { return std::ldexp( x, e ); }, v, exp );
	}
	template<detail::fp_vector V> constexpr V scalbn( const V& v, const rebind_t<int, V>& exp ) {
		return detail::map( []( auto x, int e ) { return std::scalbn( x, e ); }, v, exp );
	}
	template<detail::fp_vector V> constexpr V scalbln( const V& v, const rebind_t<long, V>& exp ) {
		return detail::map( []( auto x, long e ) { return std::scalbln( x, e ); }, v, exp );
	}
	template<detail::fp_vector V> constexpr V frexp( const V& v, rebind_t<int, V>* exp ) {
		std::array<int, V::size()> out;
		const V result( [ & ]( auto i ) { return std::frexp( v[ i ], &out[ i ] ); } );
		*exp = unchecked_load<rebind_t<int, V>>( out );
		return result;
	}
	template<class T, class A> requires std::floating_point<T>
	constexpr basic_vec<T, A> modf( const std::type_identity_t<basic_vec<T, A>>& v, basic_vec<T, A>* intpart ) {
		using V = basic_vec<T, A>;
		std::array<T, V::size()> out;
		const V result( [ & ]( auto i ) { return std::modf( v[ i ], &out[ i ] ); } );
		*intpart = unchecked_load<V>( out );
		return result;
	}
	template<detail::fp_vector V> constexpr V remquo( const V& x, const V& y, rebind_t<int, V>* quo ) {
		std::array<int, V::size()> out;
		const V result( [ & ]( auto i ) { return std::remquo( x[ i ], y[ i ], &out[ i ] ); } );
		*quo = unchecked_load<rebind_t<int, V>>( out );
		return result;
	}
	template<detail::fp_vector V> constexpr V remquo( const V& x, const std::type_identity_t<V>& y, rebind_t<int, V>* quo ) { return remquo<V>( x, y, quo ); }
	template<detail::fp_vector V> constexpr V remquo( const std::type_identity_t<V>& x, const V& y, rebind_t<int, V>* quo ) { return remquo<V>( x, y, quo ); }

	#if defined( __cpp_lib_math_special_functions )
	XSTD_SIMD_UNARY_MATH( comp_ellint_1, )
	XSTD_SIMD_UNARY_MATH( comp_ellint_2, )
	XSTD_SIMD_UNARY_MATH( expint, )
	XSTD_SIMD_UNARY_MATH( riemann_zeta, )
	XSTD_SIMD_BINARY_MATH( beta, , V )
	XSTD_SIMD_BINARY_MATH( comp_ellint_3, , V )
	XSTD_SIMD_BINARY_MATH( cyl_bessel_i, , V )
	XSTD_SIMD_BINARY_MATH( cyl_bessel_j, , V )
	XSTD_SIMD_BINARY_MATH( cyl_bessel_k, , V )
	XSTD_SIMD_BINARY_MATH( cyl_neumann, , V )
	XSTD_SIMD_BINARY_MATH( ellint_1, , V )
	XSTD_SIMD_BINARY_MATH( ellint_2, , V )
	XSTD_SIMD_TERNARY_MATH( ellint_3, , )
		#define XSTD_SIMD_SPECIAL_1( NAME )                                                                                                                                                                                                    \
			template<detail::fp_vector V> V NAME( const rebind_t<unsigned, V>& n, const V& x ) {                                                                                                                                               \
				return detail::map( []( auto value, unsigned degree ) { return std::NAME( degree, value ); }, x, n );                                                                                                                          \
			}
		#define XSTD_SIMD_SPECIAL_2( NAME )                                                                                                                                                                                                    \
			template<detail::fp_vector V> V NAME( const rebind_t<unsigned, V>& n, const rebind_t<unsigned, V>& m, const V& x ) {                                                                                                               \
				return detail::map( []( auto value, unsigned degree, unsigned order ) { return std::NAME( degree, order, value ); }, x, n, m );                                                                                                \
			}
	XSTD_SIMD_SPECIAL_1( hermite )
	XSTD_SIMD_SPECIAL_1( laguerre )
	XSTD_SIMD_SPECIAL_1( legendre )
	XSTD_SIMD_SPECIAL_1( sph_bessel )
	XSTD_SIMD_SPECIAL_1( sph_neumann )
	XSTD_SIMD_SPECIAL_2( assoc_laguerre )
	XSTD_SIMD_SPECIAL_2( assoc_legendre )
	XSTD_SIMD_SPECIAL_2( sph_legendre )
		#undef XSTD_SIMD_SPECIAL_1
		#undef XSTD_SIMD_SPECIAL_2
	#endif
	#undef XSTD_SIMD_NATIVE_MATH
	#undef XSTD_SIMD_UNARY_MATH
	#undef XSTD_SIMD_BINARY_MATH
	#undef XSTD_SIMD_TERNARY_MATH

	// Evaluate the corresponding scalar complex function in each lane.
	template<detail::complex_vector V> constexpr auto real( const V& v ) noexcept { return v.real(); }
	template<detail::complex_vector V> constexpr auto imag( const V& v ) noexcept { return v.imag(); }
	#define XSTD_SIMD_COMPLEX_MATH( NAME, RESULT )                                                                                                                                                                                             \
		template<detail::complex_vector V> constexpr RESULT NAME( const V& v ) {                                                                                                                                                               \
			return detail::map<V, RESULT>( []( auto a ) { return std::NAME( a ); }, v );                                                                                                                                                       \
		}
	XSTD_SIMD_COMPLEX_MATH( abs, detail::complex_real<V> )
	XSTD_SIMD_COMPLEX_MATH( arg, detail::complex_real<V> )
	XSTD_SIMD_COMPLEX_MATH( norm, detail::complex_real<V> )
	XSTD_SIMD_COMPLEX_MATH( conj, V )
	XSTD_SIMD_COMPLEX_MATH( proj, V )
	XSTD_SIMD_COMPLEX_MATH( exp, V )
	XSTD_SIMD_COMPLEX_MATH( log, V )
	XSTD_SIMD_COMPLEX_MATH( log10, V )
	XSTD_SIMD_COMPLEX_MATH( sqrt, V )
	XSTD_SIMD_COMPLEX_MATH( sin, V )
	XSTD_SIMD_COMPLEX_MATH( asin, V )
	XSTD_SIMD_COMPLEX_MATH( cos, V )
	XSTD_SIMD_COMPLEX_MATH( acos, V )
	XSTD_SIMD_COMPLEX_MATH( tan, V )
	XSTD_SIMD_COMPLEX_MATH( atan, V )
	XSTD_SIMD_COMPLEX_MATH( sinh, V )
	XSTD_SIMD_COMPLEX_MATH( asinh, V )
	XSTD_SIMD_COMPLEX_MATH( cosh, V )
	XSTD_SIMD_COMPLEX_MATH( acosh, V )
	XSTD_SIMD_COMPLEX_MATH( tanh, V )
	XSTD_SIMD_COMPLEX_MATH( atanh, V )
	#undef XSTD_SIMD_COMPLEX_MATH
	template<detail::complex_vector V> constexpr V pow( const V& x, const V& y ) {
		return detail::map( []( auto a, auto b ) { return std::pow( a, b ); }, x, y );
	}
	template<detail::fp_vector V> auto polar( const V& x, const V& y = {} ) {
		return detail::map<V, rebind_t<std::complex<detail::element_t<V>>, V>>( []( auto a, auto b ) { return std::polar( a, b ); }, x, y );
	}
}
#endif

namespace xstd {
	// Copy the lane representation to a compiler-defined native register.
	//
	template<class R, class V>
	requires ( sizeof( R ) == sizeof( typename V::value_type ) * V::size() )
	FORCE_INLINE constexpr R simd_to_native( const V& v ) noexcept {
#if !defined( __cpp_lib_simd )
		if constexpr ( simd::detail::has_register<V> )
			if ( !std::is_constant_evaluated() )
				return xstd::bit_cast<R>( simd::detail::access::reg( v ) );
		return xstd::bit_cast<R>( simd::detail::access::lanes( v ) );
#else
		std::array<typename V::value_type, V::size()> lanes;
		simd::unchecked_store( v, lanes );
		return xstd::bit_cast<R>( lanes );
#endif
	}

	// Construct lanes from a compiler-defined native register of the same size.
	//
	template<class V, class R>
	requires ( sizeof( R ) == sizeof( typename V::value_type ) * V::size() )
	FORCE_INLINE constexpr V simd_from_native( const R& r ) noexcept {
		using lanes = std::array<typename V::value_type, V::size()>;
#if !defined( __cpp_lib_simd )
		if constexpr ( simd::detail::has_register<V> ) {
			if ( !std::is_constant_evaluated() ) {
				using reg = simd::detail::register_t<typename V::value_type, V::size()>;
				return simd::detail::access::from_reg<V>( xstd::bit_cast<reg>( r ) );
			}
		}
#endif
		return simd::unchecked_load<V>( xstd::bit_cast<lanes>( r ) );
	}

	// Reinterpret the lane bytes without changing their order or representation.
	//
	template<class T, class V>
	requires ( sizeof( typename V::value_type ) * V::size() % sizeof( T ) == 0 )
	FORCE_INLINE constexpr auto simd_bit_cast( const V& v ) noexcept {
		constexpr auto bytes = sizeof( typename V::value_type ) * V::size();
		using Out            = simd::vec<T, bytes / sizeof( T )>;
		if constexpr ( std::same_as<V, Out> )
			return v;
		else
			return simd_from_native<Out>( simd_to_native<std::array<std::byte, bytes>>( v ) );
	}

	// Convert lanes to another element type, retaining the width.
	//
	template<class T, class V>
	FORCE_INLINE constexpr auto simd_cast( const V& v ) noexcept {
		return simd::rebind_t<T, V>( v );
	}

	// Extract the high bit of each lane, placing lane zero in bit zero.
	//
	template<class V> requires ( V::size() <= 64 && sizeof( typename V::value_type ) <= 8 )
	FORCE_INLINE constexpr uint64_t simd_sign_bits( const V& v ) noexcept {
		using S = convert_int_t<typename V::value_type>;
		return ( simd_bit_cast<S>( v ) < S( 0 ) ).to_ullong();
	}

	namespace impl {
		// Lane `i` of a constant index sequence. NVCC's host pass drops pack
		// expansions nested in lambdas, so lambdas index the sequence type instead.
		//
		template<int... I> constexpr int sequence_lane( std::integer_sequence<int, I...>, int i ) { return std::array<int, sizeof...( I )>{ I... }[ i ]; }
	}

	// Select constant lanes from the concatenation of two equal-width vectors.
	// An index of -1 denotes a lane whose value is unspecified.
	//
	template<int... I, class V>
	FORCE_INLINE constexpr auto simd_shuffle( const V& a, const V& b, std::integer_sequence<int, I...> lanes = {} ) noexcept {
		constexpr auto n = V::size();
		constexpr auto m = sizeof...( I );
		static_assert( ( ( I >= -1 && I < 2 * n ) && ... ) );
		using T   = typename V::value_type;
		using Out = simd::resize_t<m, V>;
#if XSTD_VECTOR_EXT && !defined( __NVCC__ ) && __has_builtin( __builtin_shufflevector )
		if constexpr ( std::is_arithmetic_v<T> && sizeof( T ) <= 8 && std::has_single_bit( unsigned( n ) ) && std::has_single_bit( m ) ) {
			if ( !std::is_constant_evaluated() ) {
				using R = native_vector<T, n>;
				return simd_from_native<Out>( __builtin_shufflevector( simd_to_native<R>( a ), simd_to_native<R>( b ), I... ) );
			}
		}
#endif
		return Out( [ & ]( auto i ) {
			constexpr auto from = impl::sequence_lane( decltype( lanes ){}, i );
			if constexpr ( from < 0 )
				return T{};
			else if constexpr ( from < n )
				return a[ from ];
			else
				return b[ from - n ];
		} );
	}

	// Extract consecutive lanes, padding any missing lanes with zero.
	//
	template<size_t Offset, size_t Count = std::dynamic_extent, class V>
	FORCE_INLINE constexpr auto simd_slice( const V& v ) noexcept {
		static_assert( Offset < size_t( V::size() ) );
		constexpr auto n = Count == std::dynamic_extent ? V::size() - Offset : Count;
		return simd::permute<n>( v, []( int i ) {
			const auto from = int( Offset ) + i;
			return from < V::size() ? from : xstd::simd::zero_element;
		} );
	}

	// Return whether every bit of every lane is zero.
	//
	template<class V>
	FORCE_INLINE constexpr bool simd_zero_bits( const V& v ) noexcept {
		using T         = typename V::value_type;
		using U         = convert_uint_t<T>;
		const auto bits = simd_bit_cast<U>( v );
#if ARM64_TARGET
		constexpr auto bytes = sizeof( T ) * V::size();
		if ( !std::is_constant_evaluated() ) {
			if constexpr ( bytes == 16 )
				return vmaxvq_u8( simd_to_native<uint8x16_t>( bits ) ) == 0;
			else if constexpr ( std::has_single_bit( size_t( V::size() ) ) && bytes > 16 ) {
				constexpr auto n = V::size() / 2;
				return simd_zero_bits( simd_slice<0, n>( bits ) | simd_slice<n, n>( bits ) );
			}
		}
#endif
		return simd::none_of( bits != U( 0 ) );
	}

	// Lookup a byte in a sixteen-lane table; indices outside the table yield zero.
	//
	FORCE_INLINE inline constexpr auto simd_lookup_bytes( simd::vec<uint8_t, 16> table, simd::vec<uint8_t, 16> index ) noexcept {
		using V = simd::vec<uint8_t, 16>;
		if ( !std::is_constant_evaluated() ) {
#if ARM64_TARGET
			return simd_from_native<V>( vqtbl1q_u8( simd_to_native<uint8x16_t>( table ), simd_to_native<uint8x16_t>( index ) ) );
#elif AMD64_TARGET && defined( __SSSE3__ )
			return simd_from_native<V>( _mm_shuffle_epi8( simd_to_native<__m128i>( table ), simd_to_native<__m128i>( simd::select( index < uint8_t( 16 ), index, V( uint8_t( 0x80 ) ) ) ) ) );
#endif
		}
		return V( [ & ]( auto i ) { return index[ i ] < 16 ? table[ index[ i ] ] : uint8_t{}; } );
	}
}
