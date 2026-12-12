#pragma once

#include <acul/iterator.hpp>
#include <acul/memory/shared_ptr.hpp>
#include <acul/memory/unique_ptr.hpp>
#include "umbf.hpp"

namespace umbf::range
{
    struct file_range
    {
        u64 offset = 0, size = 0;
    };

    // Metadata only: no transport, mapping or encoded segment storage.
    struct read_descriptor
    {
        umbf::file file;
        u64 file_offset = 0;
        u64 file_size = 0;
        u64 payload_offset = 0;
        u64 payload_size = 0;
        u64 table_size = 0;
    };

    inline constexpr u64 metadata_size(bool magic = true) noexcept
    {
        return (magic ? sizeof(u32) : 0u) + sizeof(header) + sizeof(u64) * 2u;
    }

    // Bootstrap: metadata is the contiguous magic/header/layout prefix.
    UMBF_EXPORT acul::op_result get_segment_table_range(byte_view metadata, file_range file, file_range &table,
                                                        bool magic = true);
    // All metadata is already available. The caller owns scheduling and transport.
    UMBF_EXPORT acul::op_result create_read_descriptor(byte_view metadata, byte_view table, file_range file,
                                                       read_descriptor &out, bool magic = true);

    // Iterates only decoded bytes, never fetches data. Copies retain segment storage.
    // Like bin_stream, a shared decoded segment must not be read concurrently.
    class block_iterator
    {
        friend class block_chunk_descriptor;
        acul::atomic_shared_ptr<acul::bin_stream> _stream;
        payload_view _current;
        size_t _begin = 0, _end = 0;
        u32 _remaining = 0;
        u64 _index = 0, _segment_offset = UINT64_MAX;
        UMBF_EXPORT block_iterator(acul::atomic_shared_ptr<acul::bin_stream> stream, u32 count, u64 first, u64 offset);
        bool prepare(size_t offset);

    public:
        using iterator_category = acul::input_iterator_tag;
        using value_type = payload_view;
        using difference_type = ptrdiff_t;
        using pointer = const payload_view *;
        using reference = const payload_view &;
        block_iterator() = default;
        explicit operator bool() const noexcept { return static_cast<bool>(_current); }
        reference operator*() const noexcept { return _current; }
        pointer operator->() const noexcept { return &_current; }
        u64 index() const noexcept { return _index; }
        u64 file_offset() const noexcept
        {
            return _segment_offset == UINT64_MAX ? UINT64_MAX : _segment_offset + _begin;
        }
        UMBF_EXPORT block_iterator &operator++();
        block_iterator operator++(int)
        {
            auto previous = *this;
            ++*this;
            return previous;
        }
        bool operator==(const block_iterator &other) const noexcept
        {
            if (!_current || !other._current) return !_current && !other._current;
            return _stream == other._stream && _begin == other._begin;
        }
        UMBF_EXPORT acul::unique_ptr<block> read() const;
    };
    UMBF_EXPORT acul::unique_ptr<block> get_block(const block_iterator &iterator);

    // Push reader. Keep descriptor alive and unchanged until this cursor is released.
    // Deliver chunks sequentially from any transport, on one execution context.
    // ++ releases this segment and selects the next range; it never performs I/O.
    class block_chunk_descriptor
    {
        const read_descriptor *_source = nullptr;
        u32 _segment = 0;
        u64 _first_block = 0, _received = 0;
        acul::vector<char> _encoded;
        acul::atomic_shared_ptr<acul::bin_stream> _decoded;
        bool _attempted = false;
        acul::op_result _result = acul::make_op_success();

    public:
        explicit block_chunk_descriptor(const read_descriptor &source) : _source(&source) {}
        block_chunk_descriptor(const block_chunk_descriptor &) = delete;
        block_chunk_descriptor &operator=(const block_chunk_descriptor &) = delete;
        explicit operator bool() const noexcept { return _segment < _source->file.sg_table.size(); }
        u32 segment_index() const noexcept { return _segment; }
        u64 first_block_index() const noexcept { return _first_block; }
        UMBF_EXPORT file_range range() const noexcept;
        u64 received() const noexcept { return _received; }
        bool complete() const noexcept { return *this && received() == range().size; }
        UMBF_EXPORT acul::op_result append(byte_view chunk);
        // Decode once after completion. On error logs the segment; ++ skips it.
        UMBF_EXPORT acul::op_result decode();
        UMBF_EXPORT block_chunk_descriptor &operator++();
        UMBF_EXPORT block_iterator begin() const;
        block_iterator end() const { return {}; }
    };
} // namespace umbf::range
