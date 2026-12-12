#pragma once

#include <inttypes.h>
#include <umbf/umbf.hpp>
#include "log.hpp"

namespace umbf::detail
{
    constexpr u64 block_header_size = sizeof(u32) * 2 + sizeof(u64);
    constexpr u64 layout_header_size = sizeof(u64) * 2;
    constexpr u64 table_entry_size = sizeof(u64) * 2 + sizeof(u32) * 3;

    struct layout
    {
        u64 file_offset = 0;
        u64 file_size = 0;
        u64 payload_offset = 0;
        u64 payload_size = 0;
        u64 table_offset = 0;
        u64 table_size = 0;
    };

    acul::op_result parse_header(byte_view bytes, bool magic, struct file &file);
    acul::op_result parse_layout(byte_view bytes, u64 offset, u64 size, bool magic, detail::layout &layout);
    acul::op_result parse_table(byte_view bytes, struct file &file, const detail::layout &layout);
    acul::op_result validate_segment(byte_view bytes, u32 block_count);
    acul::op_result decode_segment(byte_view bytes, const segment &segment, acul::vector<char> &out);
    inline void log_segment_error(u32 i, u32 s, acul::op_result r)
    {
        UMBF_LOG_ERROR("skipping umbf segment %u (codec 0x%08x): error 0x%016" PRIx64, i, s, static_cast<u64>(r));
    }
    bool next_block(acul::bin_stream &stream, payload_view &view, size_t &begin, size_t &end);
    bool read_block(acul::bin_stream &stream, const payload_view &view, size_t begin, size_t end, block *&out);
} // namespace umbf::detail
