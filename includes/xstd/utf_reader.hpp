#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#include "utf_stream.hpp"

namespace xstd {
	// An empty buffer denotes EOF. A nonempty span remains usable until the
	// next reader operation. consume() advances within the last supplied buffer.
	// Report I/O failures from fill_buf() by throwing std::system_error.
	// Char readers retry interrupted fills; the UTF-8 chunk decoder reports
	// them like any other I/O failure.
	//
	template<typename R>
	concept buffered_reader = requires( R& reader, size_t count ) {
		{ reader.fill_buf() } -> std::same_as<std::span<const uint8_t>>;
		{ reader.consume( count ) } -> std::same_as<void>;
	};

	// Borrows a stream buffer. Existing get areas are exposed directly; a
	// buffer with no get area is accessed one byte at a time through sgetc().
	//
	class streambuf_reader {
		// Form pointers to the protected members in a derived context. They
		// still point to members of std::streambuf, so no downcast is needed.
		//
		struct get_area : std::streambuf {
			static constexpr auto current = &get_area::gptr;
			static constexpr auto end     = &get_area::egptr;
			static constexpr auto bump    = &get_area::gbump;
		};

		std::streambuf& buffer;
		uint8_t byte = 0;
		bool single  = false;

	   public:
		explicit streambuf_reader( std::streambuf& buffer ) : buffer( buffer ) {}

		std::span<const uint8_t> fill_buf() {
			single     = false;
			auto first = ( buffer.*get_area::current )();
			auto last  = ( buffer.*get_area::end )();
			if ( first == last ) {
				using traits = std::streambuf::traits_type;
				const auto c = buffer.sgetc();
				if ( traits::eq_int_type( c, traits::eof() ) )
					return {};
				first = ( buffer.*get_area::current )();
				last  = ( buffer.*get_area::end )();
				if ( first == last ) {
					byte   = static_cast<uint8_t>( traits::to_char_type( c ) );
					single = true;
					return { &byte, 1 };
				}
			}
			return { reinterpret_cast<const uint8_t*>( first ), size_t( last - first ) };
		}

		void consume( size_t count ) {
			if ( count == 0 )
				return;
			if ( single ) {
				buffer.sbumpc();
				single = false;
				return;
			}
			constexpr size_t max_bump = std::numeric_limits<int>::max();
			while ( count > max_bump ) {
				( buffer.*get_area::bump )( int( max_bump ) );
				count -= max_bump;
			}
			( buffer.*get_area::bump )( int( count ) );
		}
	};

	// A malformed scalar, a sequence cut short by EOF, or an I/O failure.
	// Holds the bytes already consumed for that sequence in stream order.
	//
	class read_char_error {
	   public:
		enum class kind_t : uint8_t { invalid_data = 1, unexpected_eof, io };
		class io_error;

	   private:
		struct error_category : std::error_category {
			const char* name() const noexcept override { return "UTF reader"; }
			std::string message( int code ) const override { return code == int( kind_t::unexpected_eof ) ? "unexpected EOF" : "invalid byte sequence"; }
			std::error_condition default_error_condition( int code ) const noexcept override {
				if ( code == int( kind_t::invalid_data ) )
					return std::make_error_condition( std::errc::illegal_byte_sequence );
				return std::error_category::default_error_condition( code );
			}
		};

		std::array<uint8_t, 4> bytes{};
		uint8_t len;
		std::variant<kind_t, std::system_error> classification;

	   public:
		// The sequence must contain at most four bytes.
		//
		read_char_error( std::span<const uint8_t> bytes, kind_t kind ) noexcept : len( uint8_t( bytes.size() ) ), classification( kind ) { std::copy( bytes.begin(), bytes.end(), this->bytes.begin() ); }
		read_char_error( std::span<const uint8_t> bytes, const std::system_error& error ) noexcept : len( uint8_t( bytes.size() ) ), classification( error ) { std::copy( bytes.begin(), bytes.end(), this->bytes.begin() ); }

		std::span<const uint8_t> as_bytes() const noexcept { return { bytes.data(), len }; }
		kind_t kind() const noexcept {
			if ( const auto* kind = std::get_if<kind_t>( &classification ) )
				return *kind;
			return kind_t::io;
		}

		std::error_code as_io_error() const noexcept {
			if ( const auto* error = std::get_if<std::system_error>( &classification ) )
				return error->code();
			static const error_category category;
			return { int( kind() ), category };
		}

		std::string message() const {
			constexpr char hex[]    = "0123456789ABCDEF";
			constexpr char prefix[] = "invalid byte sequence";
			constexpr char suffix[] = " read";
			char text[ sizeof( prefix ) - 1 + 3 * 4 + sizeof( suffix ) ];
			char* out = std::copy_n( prefix, sizeof( prefix ) - 1, text );
			for ( uint8_t byte : as_bytes() ) {
				*out++ = ' ';
				*out++ = hex[ byte >> 4 ];
				*out++ = hex[ byte & 15 ];
			}
			out = std::copy_n( suffix, sizeof( suffix ) - 1, out );
			std::string message{ text, out };
			if ( const auto* error = std::get_if<std::system_error>( &classification ) ) {
				message += " (";
				message += error->what();
				message += ')';
			} else if ( kind() == kind_t::unexpected_eof ) {
				message += " (unexpected EOF)";
			}
			return message;
		}

		io_error into_io_error() const;
	};

	// The I/O-compatible form retains the raw error as its source whenever
	// bytes were consumed. With no byte context, keep the reader's error.
	//
	class read_char_error::io_error : public std::system_error {
		friend class read_char_error;
		read_char_error context;

		explicit io_error( const read_char_error& error )
			: std::system_error( error.as_bytes().empty() && error.kind() == kind_t::io ? std::get<std::system_error>( error.classification ) : std::system_error{ error.as_io_error(), error.message() } ), context( error ) {}

	   public:
		const read_char_error* source() const noexcept { return context.as_bytes().empty() ? nullptr : &context; }
	};

	inline read_char_error::io_error read_char_error::into_io_error() const { return io_error{ *this }; }
}

namespace xstd::impl::utf::read {
	// Decoded-char lookahead per fill_buf() call. Queued bytes are not
	// consumed until their chars are handed out. Pending bytes are already
	// consumed: their code unit (or surrogate pair) straddled the buffer.
	//
	inline constexpr size_t QUEUE = 64;
	struct state {
		std::array<std::pair<uint32_t, uint8_t>, QUEUE> queue{};
		uint8_t head = 0;
		uint8_t tail = 0;
		std::array<uint8_t, 4> pending{};
		uint8_t pending_len = 0;

		FORCE_INLINE std::optional<std::pair<uint32_t, uint8_t>> pop() {
			if ( head == tail ) {
				head = tail = 0;
				return std::nullopt;
			}
			return queue[ head++ ];
		}
		FORCE_INLINE void push( uint32_t cp, uint8_t debt ) { queue[ tail++ ] = { cp, debt }; }
		FORCE_INLINE size_t queued() const { return tail - head; }

		void drop_pending( size_t n ) {
			pending_len -= uint8_t( n );
			std::memmove( pending.data(), pending.data() + n, pending_len );
		}
		std::span<const uint8_t> take_pending() { return { pending.data(), std::exchange( pending_len, 0 ) }; }
	};

	struct decide {
		enum class kind_t : uint8_t { queued, error, slow };
		kind_t kind;
		// For an error, the reported bytes are also the bytes to consume.
		std::span<const uint8_t> bytes{};
	};

	using raw_item = std::variant<uint32_t, read_char_error>;
	using io_item  = std::variant<uint32_t, read_char_error::io_error>;

	inline io_item as_io_item( const raw_item& item ) {
		if ( const auto* cp = std::get_if<uint32_t>( &item ) )
			return *cp;
		return std::get<read_char_error>( item ).into_io_error();
	}

	template<bool Retry = false, buffered_reader R>
	std::variant<std::span<const uint8_t>, std::system_error> fill( R& reader ) {
		for ( ;; ) {
			try {
				return reader.fill_buf();
			} catch ( const std::system_error& error ) {
				if constexpr ( Retry ) {
					if ( error.code() == std::errc::interrupted )
						continue;
				}
				return error;
			}
		}
	}

	// Inspects one byte without consuming it.
	//
	template<buffered_reader R>
	std::variant<std::optional<uint8_t>, std::system_error> peek_byte( R& reader ) {
		const auto result = fill<true>( reader );
		if ( const auto* error = std::get_if<std::system_error>( &result ) )
			return *error;
		const auto buf = std::get<std::span<const uint8_t>>( result );
		if ( buf.empty() )
			return std::optional<uint8_t>{};
		return std::optional{ buf.front() };
	}

	// An I/O failure or partial unit at EOF takes the pending bytes into
	// the error; EOF with no pending bytes ends input.
	//
	template<buffered_reader R>
	std::variant<bool, read_char_error> fill_pending( R& reader, state& st, size_t target ) {
		while ( st.pending_len < target ) {
			const auto result = peek_byte( reader );
			if ( const auto* error = std::get_if<std::system_error>( &result ) )
				return read_char_error{ st.take_pending(), *error };
			const auto byte = std::get<std::optional<uint8_t>>( result );
			if ( !byte ) {
				if ( st.pending_len == 0 )
					return false;
				return read_char_error{ st.take_pending(), read_char_error::kind_t::unexpected_eof };
			}
			st.pending[ st.pending_len++ ] = *byte;
			reader.consume( 1 );
		}
		return true;
	}

	// Minimum codepoint for a UTF-8 sequence of the indexed length.
	//
	inline constexpr std::array<uint32_t, 5> UTF8_MIN{ 0, 0, 0x80, 0x800, 0x10000 };

	FORCE_INLINE inline constexpr bool is_scalar( uint32_t cp ) { return cp <= 0x10ffff && !( 0xd800 <= cp && cp < 0xe000 ); }
	FORCE_INLINE inline constexpr bool is_low( uint32_t unit ) { return 0xdc00 <= unit && unit < 0xe000; }

	inline raw_item utf8_finish( std::span<const uint8_t> bytes ) {
		const size_t need = bytes.size();
		uint32_t cp       = bytes[ 0 ] & ( 0x7f >> need );
		for ( uint8_t tail : bytes.subspan( 1 ) )
			cp = ( cp << 6 ) | ( tail & 0x3f );
		if ( cp < UTF8_MIN[ need ] || !is_scalar( cp ) )
			return read_char_error{ bytes, read_char_error::kind_t::invalid_data };
		return cp;
	}

	// Exact UTF-8 decode: an invalid continuation stays in the stream.
	//
	template<buffered_reader R>
	std::optional<raw_item> utf8_step( R& reader ) {
		const auto result = fill<true>( reader );
		if ( const auto* error = std::get_if<std::system_error>( &result ) )
			return read_char_error{ {}, *error };
		const auto buf = std::get<std::span<const uint8_t>>( result );
		if ( buf.empty() )
			return std::nullopt;
		const size_t avail = std::min<size_t>( buf.size(), 4 );
		std::array<uint8_t, 4> bytes;
		std::memcpy( bytes.data(), buf.data(), avail );
		const uint8_t lead = bytes[ 0 ];
		if ( lead < 0x80 ) {
			reader.consume( 1 );
			return uint32_t( lead );
		}
		const size_t need = std::countl_one( lead );
		const std::span<const uint8_t> chunk{ bytes };
		if ( need < 2 || need > 4 ) {
			reader.consume( 1 );
			return read_char_error{ chunk.first( 1 ), read_char_error::kind_t::invalid_data };
		}
		if ( avail >= need ) {
			for ( size_t i = 1; i < need; ++i ) {
				if ( ( bytes[ i ] & 0xc0 ) != 0x80 ) {
					reader.consume( i );
					return read_char_error{ chunk.first( i ), read_char_error::kind_t::invalid_data };
				}
			}
			reader.consume( need );
			return utf8_finish( chunk.first( need ) );
		}
		// Straddling sequence: validate before consuming each continuation.
		//
		reader.consume( 1 );
		for ( size_t len = 1; len < need; ++len ) {
			const auto result = peek_byte( reader );
			if ( const auto* error = std::get_if<std::system_error>( &result ) )
				return read_char_error{ chunk.first( len ), *error };
			const auto tail = std::get<std::optional<uint8_t>>( result );
			if ( !tail )
				return read_char_error{ chunk.first( len ), read_char_error::kind_t::unexpected_eof };
			if ( ( *tail & 0xc0 ) != 0x80 )
				return read_char_error{ chunk.first( len ), read_char_error::kind_t::invalid_data };
			bytes[ len ] = *tail;
			reader.consume( 1 );
		}
		return utf8_finish( chunk.first( need ) );
	}

	template<bool Foreign>
	FORCE_INLINE inline uint32_t unit16( const uint8_t* bytes ) {
		uint16_t value;
		std::memcpy( &value, bytes, sizeof( value ) );
		if constexpr ( Foreign )
			value = unit::swap_bytes( value );
		return value;
	}
	template<bool Foreign>
	FORCE_INLINE inline uint32_t unit32( const uint8_t* bytes ) {
		uint32_t value;
		std::memcpy( &value, bytes, sizeof( value ) );
		if constexpr ( Foreign )
			value = unit::swap_bytes( value );
		return value;
	}

	// Strict byte-stream decoding for each encoding descriptor.
	//
	template<codec::encoding E>
	struct stream_decode;

	template<>
	struct stream_decode<codec::utf8> {
		// One non-ASCII sequence within the buffered slice.
		//
		struct seq {
			enum class kind_t : uint8_t { character, bad, incomplete };
			kind_t kind;
			uint8_t len = 0;
			uint32_t cp = 0;
		};
		FORCE_INLINE static seq sequence( std::span<const uint8_t> buf ) {
			const uint8_t lead = buf.front();
			const size_t need  = std::countl_one( lead );
			if ( need < 2 || need > 4 )
				return { seq::kind_t::bad, 1 };
			uint32_t cp        = lead & ( 0x7f >> need );
			const size_t avail = std::min( need, buf.size() );
			for ( size_t k = 1; k < avail; ++k ) {
				const uint8_t tail = buf[ k ];
				if ( ( tail & 0xc0 ) != 0x80 )
					return { seq::kind_t::bad, uint8_t( k ) };
				cp = ( cp << 6 ) | ( tail & 0x3f );
			}
			if ( avail < need )
				return { seq::kind_t::incomplete };
			if ( cp < UTF8_MIN[ need ] || !is_scalar( cp ) )
				return { seq::kind_t::bad, uint8_t( need ) };
			return { seq::kind_t::character, uint8_t( need ), cp };
		}

		static read::decide decide( std::span<const uint8_t> buf, state& st ) {
			using kind     = read::decide::kind_t;
			const size_t n = buf.size();
			size_t i       = 0;
			while ( i < n && st.tail < QUEUE ) {
				const uint8_t lead = buf[ i ];
				if ( lead < 0x80 ) {
					// Gulp eight ASCII bytes at a time.
					if ( n - i >= 8 && st.tail + 8 <= int( QUEUE ) ) {
						uint64_t word;
						std::memcpy( &word, buf.data() + i, sizeof( word ) );
						if ( ( word & 0x8080808080808080ull ) == 0 ) {
							for ( size_t k = 0; k < 8; ++k )
								st.push( buf[ i + k ], 1 );
							i += 8;
							continue;
						}
					}
					st.push( lead, 1 );
					++i;
					continue;
				}
				const auto item = sequence( buf.subspan( i ) );
				if ( item.kind == seq::kind_t::incomplete )
					break;
				if ( item.kind == seq::kind_t::bad ) {
					// A queued character is yielded before a following error,
					// which will be re-derived at the front of the buffer.
					if ( st.queued() == 0 )
						return { kind::error, buf.subspan( i, item.len ) };
					return { kind::queued };
				}
				st.push( item.cp, item.len );
				i += item.len;
			}
			return { st.queued() ? kind::queued : kind::slow };
		}

		template<buffered_reader R>
		static std::optional<raw_item> step( R& reader, state& ) {
			return utf8_step( reader );
		}
	};

	template<bool Foreign>
	struct stream_decode<codec::utf16<Foreign>> {
		static read::decide decide( std::span<const uint8_t> buf, state& st, size_t limit = QUEUE ) {
			using kind     = read::decide::kind_t;
			const size_t n = buf.size();
			size_t i       = 0;
			while ( n - i >= 2 && st.tail < limit ) {
				const uint32_t unit = unit16<Foreign>( buf.data() + i );
				if ( unit < 0xd800 || unit >= 0xe000 ) {
					st.push( unit, 2 );
					i += 2;
				} else if ( unit < 0xdc00 && n - i >= 4 ) {
					const uint32_t low = unit16<Foreign>( buf.data() + i + 2 );
					if ( !is_low( low ) )
						break;
					st.push( 0x10000 + ( ( unit - 0xd800 ) << 10 ) + ( low - 0xdc00 ), 4 );
					i += 4;
				} else {
					break;
				}
			}
			if ( st.queued() != 0 )
				return { kind::queued };
			if ( n < 2 )
				return { kind::slow };
			const uint32_t unit = unit16<Foreign>( buf.data() );
			if ( unit < 0xdc00 && n < 4 )
				return { kind::slow };
			// Lone low surrogate, or high surrogate followed by a non-low
			// unit that remains in the buffer for the next char.
			return { kind::error, buf.first( 2 ) };
		}

		template<buffered_reader R>
		static std::optional<raw_item> step( R& reader, state& st ) {
			const auto first = fill_pending( reader, st, 2 );
			if ( const auto* error = std::get_if<read_char_error>( &first ) )
				return *error;
			if ( !std::get<bool>( first ) )
				return std::nullopt;
			const uint32_t unit = unit16<Foreign>( st.pending.data() );
			if ( unit < 0xd800 || unit >= 0xe000 ) {
				st.drop_pending( 2 );
				return unit;
			}
			if ( unit < 0xdc00 ) {
				const auto pair = fill_pending( reader, st, 4 );
				if ( const auto* error = std::get_if<read_char_error>( &pair ) )
					return *error;
				const uint32_t low = unit16<Foreign>( st.pending.data() + 2 );
				if ( is_low( low ) ) {
					st.drop_pending( 4 );
					return 0x10000u + ( ( unit - 0xd800 ) << 10 ) + ( low - 0xdc00 );
				}
			}
			// If consumed while straddling a buffer, a non-low follower
			// remains in pending as lookahead for the next char.
			const read_char_error error{ std::span{ st.pending }.first( 2 ), read_char_error::kind_t::invalid_data };
			st.drop_pending( 2 );
			return error;
		}
	};

	template<bool Foreign>
	struct stream_decode<codec::utf32<Foreign>> {
		static read::decide decide( std::span<const uint8_t> buf, state& st, size_t limit = QUEUE ) {
			using kind     = read::decide::kind_t;
			const size_t n = buf.size();
			size_t i       = 0;
			while ( n - i >= 4 && st.tail < limit ) {
				const uint32_t unit = unit32<Foreign>( buf.data() + i );
				if ( !is_scalar( unit ) )
					break;
				st.push( unit, 4 );
				i += 4;
			}
			if ( st.queued() != 0 )
				return { kind::queued };
			if ( n < 4 )
				return { kind::slow };
			return { kind::error, buf.first( 4 ) };
		}

		template<buffered_reader R>
		static std::optional<raw_item> step( R& reader, state& st ) {
			const auto filled = fill_pending( reader, st, 4 );
			if ( const auto* error = std::get_if<read_char_error>( &filled ) )
				return *error;
			if ( !std::get<bool>( filled ) )
				return std::nullopt;
			const uint32_t unit = unit32<Foreign>( st.pending.data() );
			const auto bytes    = st.take_pending();
			if ( !is_scalar( unit ) )
				return read_char_error{ bytes, read_char_error::kind_t::invalid_data };
			return unit;
		}
	};

	// Batch-decode when at a char boundary; otherwise finish the straddler.
	//
	template<codec::encoding E, bool Single = false, buffered_reader R>
	std::optional<raw_item> pump( R& reader, state& st ) {
		// A drained batch can still have both indices at capacity.
		st.head = st.tail = 0;
		if ( st.pending_len != 0 )
			return stream_decode<E>::step( reader, st );
		const auto result = fill<true>( reader );
		if ( const auto* error = std::get_if<std::system_error>( &result ) )
			return read_char_error{ {}, *error };
		const auto buf = std::get<std::span<const uint8_t>>( result );
		if ( buf.empty() )
			return std::nullopt;
		const auto decision = [ & ] {
			if constexpr ( Single )
				return stream_decode<E>::decide( buf, st, 1 );
			else
				return stream_decode<E>::decide( buf, st );
		}();
		switch ( decision.kind ) {
			case decide::kind_t::queued: {
				const auto [ cp, debt ] = *st.pop();
				reader.consume( debt );
				return cp;
			}
			case decide::kind_t::error: {
				const read_char_error error{ decision.bytes, read_char_error::kind_t::invalid_data };
				reader.consume( decision.bytes.size() );
				return error;
			}
			case decide::kind_t::slow: return stream_decode<E>::step( reader, st );
		}
		unreachable();
	}

	// Fold callbacks run over the queue before their byte debt is settled.
	// Charge the current item before invoking user code, so it remains
	// consumed if that invocation throws.
	//
	template<buffered_reader R>
	struct debt {
		R& reader;
		size_t owed = 0;
		~debt() noexcept( noexcept( reader.consume( owed ) ) ) { reader.consume( owed ); }
	};

	template<typename Range>
	class iterator {
		Range* range;
		std::optional<typename Range::value_type> current;

	   public:
		using iterator_concept  = std::input_iterator_tag;
		using iterator_category = std::input_iterator_tag;
		using difference_type   = std::ptrdiff_t;
		using value_type        = typename Range::value_type;

		explicit iterator( Range& range ) : range( &range ), current( range.next() ) {}
		const value_type& operator*() const { return *current; }
		iterator& operator++() {
			current = range->next();
			return *this;
		}
		void operator++( int ) { ++*this; }
		bool operator==( std::default_sentinel_t ) const { return !current; }
	};

	template<buffered_reader R, typename Enc, bool Raw>
	class chars {
		using E = typename utf_encoding<Enc>::encoding;
		R& reader;
		state st;

		std::optional<raw_item> next_raw() {
			if ( const auto item = st.pop() ) {
				reader.consume( item->second );
				return item->first;
			}
			return pump<E>( reader, st );
		}

	   public:
		using value_type = std::conditional_t<Raw, raw_item, io_item>;

		explicit chars( R& reader ) : reader( reader ) {}
		chars( const chars& )            = delete;
		chars& operator=( const chars& ) = delete;
		chars( chars&& )                 = default;

		std::optional<value_type> next() {
			if constexpr ( Raw ) {
				return next_raw();
			} else {
				if ( const auto item = next_raw() )
					return as_io_item( *item );
				return std::nullopt;
			}
		}

		// Drain each queued batch with one consume, even when the callback
		// takes ownership of the accumulator or exits by throwing.
		//
		template<typename B, typename F>
		B fold( B acc, F&& f ) {
			for ( ;; ) {
				if ( st.queued() != 0 ) {
					debt<R> pending{ reader };
					while ( const auto item = st.pop() ) {
						pending.owed += item->second;
						acc = f( std::move( acc ), value_type{ item->first } );
					}
				}
				auto item = pump<E>( reader, st );
				if ( !item )
					return acc;
				if constexpr ( Raw )
					acc = f( std::move( acc ), std::move( *item ) );
				else
					acc = f( std::move( acc ), as_io_item( *item ) );
			}
		}

		iterator<chars> begin() { return iterator<chars>{ *this }; }
		std::default_sentinel_t end() const { return {}; }
	};
}

namespace xstd {
	// Iterates strict scalars, yielding read_char_error items for decoding
	// or I/O failures. Normally the reader stops after the last yielded item.
	// A UTF-16 surrogate pair that straddles the buffer can hold a non-low
	// follower internally; keep the range alive to read that pending unit.
	//
	template<buffered_reader R, typename Enc = char>
	class utf_chars_raw : public impl::utf::read::chars<R, Enc, true> {
		using base = impl::utf::read::chars<R, Enc, true>;

	   public:
		using base::base;
	};
	template<buffered_reader R>
	utf_chars_raw( R& ) -> utf_chars_raw<R>;

	// Like utf_chars_raw, but converts errors to the I/O-compatible form.
	//
	template<buffered_reader R, typename Enc = char>
	class utf_chars : public impl::utf::read::chars<R, Enc, false> {
		using base = impl::utf::read::chars<R, Enc, false>;

	   public:
		using base::base;
	};
	template<buffered_reader R>
	utf_chars( R& ) -> utf_chars<R>;

	template<typename Enc = char, buffered_reader R>
	utf_chars<R, Enc> utf_read_chars( R& reader ) {
		return utf_chars<R, Enc>{ reader };
	}
	template<typename Enc = char, buffered_reader R>
	utf_chars_raw<R, Enc> utf_read_chars_raw( R& reader ) {
		return utf_chars_raw<R, Enc>{ reader };
	}

	// The explicit-encoding forms also accept all native and foreign encodings.
	//
	template<typename Enc = char, buffered_reader R>
	utf_chars<R, Enc> utf_decode_chars( R& reader ) {
		return utf_read_chars<Enc>( reader );
	}
	template<typename Enc = char, buffered_reader R>
	utf_chars_raw<R, Enc> utf_decode_chars_raw( R& reader ) {
		return utf_read_chars_raw<Enc>( reader );
	}

	// Reads exactly one scalar or malformed sequence; nullopt denotes EOF.
	// As with a dropped UTF-16 range, a straddling non-low follower may be
	// consumed when rejecting an isolated high surrogate.
	//
	template<typename Enc = char, buffered_reader R>
	std::optional<impl::utf::read::raw_item> utf_read_char_raw( R& reader ) {
		namespace read = impl::utf::read;
		using E        = typename utf_encoding<Enc>::encoding;
		if constexpr ( E::KIND == impl::utf::codec::kind::utf8 ) {
			return read::utf8_step( reader );
		} else {
			read::state st;
			return read::pump<E, true>( reader, st );
		}
	}
	template<typename Enc = char, buffered_reader R>
	std::optional<impl::utf::read::io_item> utf_read_char( R& reader ) {
		if ( const auto item = utf_read_char_raw<Enc>( reader ) )
			return impl::utf::read::as_io_item( *item );
		return std::nullopt;
	}

	// A malformed or truncated UTF-8 sequence, or a reader failure. Any
	// sequence bytes are borrowed until the next decode call.
	//
	class utf8_reader_decoder_error {
		std::variant<std::span<const uint8_t>, std::system_error> error;

	   public:
		using lossy_result = std::variant<std::string_view, std::system_error>;

		explicit utf8_reader_decoder_error( std::span<const uint8_t> bytes ) : error( bytes ) {}
		explicit utf8_reader_decoder_error( const std::system_error& error ) : error( error ) {}

		std::span<const uint8_t> as_bytes() const noexcept {
			if ( const auto* bytes = std::get_if<std::span<const uint8_t>>( &error ) )
				return *bytes;
			return {};
		}
		const std::system_error* as_io_error() const noexcept { return std::get_if<std::system_error>( &error ); }

		lossy_result lossy() const {
			if ( const auto* error = as_io_error() )
				return *error;
			return utf8_replacement_character;
		}
	};

	// Decodes UTF-8 into text pieces borrowed directly from the reader when
	// possible. Use or copy each piece before calling again. Bytes it accounts
	// for are consumed on the next call, never while a view into them is live.
	//
	template<buffered_reader R>
	class utf8_reader_decoder {
		R& buf_read;
		size_t bytes_consumed = 0;
		size_t malformed      = 0;
		utf8_incomplete incomplete{};

	   public:
		using strict_result = std::variant<std::string_view, utf8_reader_decoder_error>;
		using lossy_result  = utf8_reader_decoder_error::lossy_result;

		explicit utf8_reader_decoder( R& reader ) : buf_read( reader ) {}
		utf8_reader_decoder( const utf8_reader_decoder& )            = delete;
		utf8_reader_decoder& operator=( const utf8_reader_decoder& ) = delete;

		// Reads to EOF, replacing malformed sequences and throwing the first
		// I/O error, if any.
		//
		static std::string read_to_string_lossy( R& reader ) {
			std::string text;
			bool failed = false;
			auto append = [ & ]( std::string_view s ) {
				if ( !failed )
					text.append( s );
			};
			{
				utf8_lossy_decoder<decltype( append )> decoder{ append };
				try {
					for ( ;; ) {
						const auto buf = reader.fill_buf();
						if ( buf.empty() )
							break;
						decoder.feed( buf );
						reader.consume( buf.size() );
					}
				} catch ( ... ) {
					// The output is discarded on failure; don't append to
					// it from the decoder's destructor during unwinding.
					failed = true;
					throw;
				}
			}
			return text;
		}

		std::optional<lossy_result> next_lossy() {
			const auto item = next_strict();
			if ( !item )
				return std::nullopt;
			if ( const auto* text = std::get_if<std::string_view>( &*item ) )
				return *text;
			return std::get<utf8_reader_decoder_error>( *item ).lossy();
		}

		std::optional<strict_result> next_strict() {
			using impl::utf::valid::valid_run;
			// Resolve a character split across buffers before borrowing a
			// text run directly from the reader.
			for ( ;; ) {
				if ( bytes_consumed != 0 ) {
					buf_read.consume( bytes_consumed );
					bytes_consumed = 0;
				}
				const auto result = impl::utf::read::fill( buf_read );
				if ( const auto* error = std::get_if<std::system_error>( &result ) )
					return utf8_reader_decoder_error{ *error };
				const auto buf = std::get<std::span<const uint8_t>>( result );
				if ( incomplete.is_empty() ) {
					if ( buf.empty() )
						return std::nullopt;
					if ( malformed != 0 || buf.size() >= incomplete.buffer.size() )
						break;
					const auto [ valid, invalid ] = valid_run( buf );
					if ( !valid.empty() || invalid != 0 )
						break;
					incomplete     = utf8_incomplete{ buf };
					bytes_consumed = buf.size();
					continue;
				}
				if ( buf.empty() )
					return utf8_reader_decoder_error{ incomplete.take_buffer() };
				const auto [ consumed, valid ] = incomplete.try_complete_offsets( buf );
				bytes_consumed                 = consumed;
				if ( !valid )
					continue;
				const auto bytes = incomplete.take_buffer();
				if ( *valid )
					return std::string_view{ reinterpret_cast<const char*>( bytes.data() ), bytes.size() };
				return utf8_reader_decoder_error{ bytes };
			}

			const auto result = impl::utf::read::fill( buf_read );
			if ( const auto* error = std::get_if<std::system_error>( &result ) )
				return utf8_reader_decoder_error{ *error };
			const auto buf     = std::get<std::span<const uint8_t>>( result );
			const size_t known = std::exchange( malformed, 0 );
			if ( known != 0 && known <= buf.size() ) {
				bytes_consumed = known;
				return utf8_reader_decoder_error{ buf.first( known ) };
			}
			const auto [ valid, invalid ] = valid_run( buf );
			if ( !valid.empty() ) {
				bytes_consumed = valid.size();
				malformed      = invalid;
				return valid;
			}
			// If the buffer changed between calls, it can now be empty or
			// contain only a cut-off character. Treat the latter as malformed.
			const size_t len = invalid != 0 ? invalid : buf.size();
			if ( len == 0 )
				return std::nullopt;
			bytes_consumed = len;
			return utf8_reader_decoder_error{ buf.first( len ) };
		}
	};
}
