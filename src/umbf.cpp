#ifndef ACUL_ZSTD_ENABLE
    #error "umbf requires zstd support. Build acul with ACUL_ZSTD_ENABLE=on."
#endif

#include <acul/algorithm.hpp>
#include <acul/exception/exception.hpp>
#include <acul/io/fs/file.hpp>
#include <acul/io/fs/cstdio.hpp>
#include <acul/log.hpp>
#include <acul/memory/shared_ptr.hpp>
#include <acul/memory/unique_ptr.hpp>
#include <acul/utility.hpp>
#include <inttypes.h>
#include <umbf/umbf.hpp>
#include "read.hpp"

log_context g_log_context{nullptr, nullptr};

namespace umbf
{
    namespace
    {
        class scoped_stream_size
        {
        public:
            scoped_stream_size(acul::bin_stream &stream, size_t size) : _stream(stream), _size(stream.size())
            {
                _stream.size(size);
            }

            ~scoped_stream_size() noexcept { _stream.size(_size); }

            scoped_stream_size(const scoped_stream_size &) = delete;
            scoped_stream_size &operator=(const scoped_stream_size &) = delete;

        private:
            acul::bin_stream &_stream;
            size_t _size;
        };

        bool read_block_header(const char *data, u64 available, u32 &signature, u32 &tag, u64 &size)
        {
            if (!data || available < detail::block_header_size) return false;
            acul::bin_stream stream(data, static_cast<u32>(detail::block_header_size));
            stream.read(signature).read(tag).read(size);
            return signature != 0u || (tag == 0u && size == 0u);
        }

        bool read_block_view(byte_view segment, u32 block_count, u32 requested, payload_view &view,
                             u64 *header_offset = nullptr, u64 *block_end = nullptr)
        {
            if (requested >= block_count) return false;
            u64 offset = 0u;
            for (u32 index = 0u; index < block_count; ++index)
            {
                const u64 current_header = offset;
                u32 signature = 0u;
                u32 tag = 0u;
                u64 size = 0u;
                if (offset > segment.size || detail::block_header_size > segment.size - offset ||
                    !read_block_header(segment.data + offset, segment.size - offset, signature, tag, size))
                    return false;
                offset += detail::block_header_size;
                if (size > segment.size - offset) return false;
                if (index == requested)
                {
                    view = {signature, tag, segment.data + offset, size};
                    if (header_offset) *header_offset = current_header;
                    if (block_end) *block_end = offset + size;
                    return true;
                }
                offset += size;
            }
            return false;
        }

        bool validate_segment_data(const acul::vector<char> &bytes, u32 block_count)
        {
            u64 offset = 0u;
            for (u32 index = 0u; index < block_count; ++index)
            {
                u32 signature = 0u;
                u32 tag = 0u;
                u64 size = 0u;
                if (offset > bytes.size() || detail::block_header_size > bytes.size() - offset ||
                    !read_block_header(bytes.data() + offset, bytes.size() - offset, signature, tag, size))
                    return false;
                offset += detail::block_header_size;
                if (size > bytes.size() - offset) return false;
                offset += size;
            }
            return offset == bytes.size();
        }

        acul::op_result encode_compressed_segment(const segment_buffer &segment, u32, int compression,
                                                  acul::vector<char> &dst)
        {
            return acul::fs::compress(segment.data(), segment.size(), dst, compression);
        }

        acul::op_result decode_compressed_segment(const char *data, u64 size, u32, acul::vector<char> &dst)
        {
            if (size != 0u && !data) return acul::make_op_error(ACUL_OP_INVALID_SIZE);
            return acul::fs::decompress(data, static_cast<size_t>(size), dst);
        }

        bool locate_block(const struct file &file, u64 index, u32 &segment_index, u32 &block_index)
        {
            for (u32 segment = 0u; segment < file.sg_table.size(); ++segment)
            {
                const u32 count = file.sg_table[segment].block_count;
                if (index < count)
                {
                    segment_index = segment;
                    block_index = static_cast<u32>(index);
                    return true;
                }
                index -= count;
            }
            return false;
        }

        void write_file_header(acul::bin_stream &stream, const struct file &file, bool with_magic)
        {
            if (with_magic) stream.write(static_cast<u32>(UMBF_MAGIC));
            stream.write(file.vendor_sign).write(file.vendor_version).write(file.spec_version).write(file.type_sign);
        }

        void write_segment_table(acul::bin_stream &stream, const struct file &file)
        {
            for (const auto &segment : file.sg_table)
                stream.write(segment.offset)
                    .write(segment.size)
                    .write(segment.block_count)
                    .write(segment.signature)
                    .write(segment.checksum);
        }

    } // namespace

    UMBF_EXPORT void attach_logger(acul::log::log_service *log_service, acul::log::logger_base *logger) noexcept
    {
        g_log_context.log_service = log_service;
        g_log_context.logger = logger;
    }

    static bool write_bytes(FILE *fd, const void *data, size_t size)
    {
        return size == 0u || (data && acul::fwrite(data, 1u, size, fd) == size);
    }

    static bool write_layout(write_descriptor &wd, u64 table_size, u64 payload_size, i64 restore)
    {
        if (!wd.fd || acul::fseek(wd.fd, wd.file_offset + sizeof(header), SEEK_SET) != 0) return false;
        acul::bin_stream layout;
        layout.write(table_size).write(payload_size);
        return write_bytes(wd.fd, layout.data(), layout.size()) && acul::fseek(wd.fd, restore, SEEK_SET) == 0;
    }

    static bool finalize_segment(write_descriptor &wd)
    {
        if (!wd.has_active_segment) return true;
        FILE *fd = wd.fd;
        if (!fd || !wd.file) return false;
        if (wd.active_segment.block_count == 0u)
        {
            wd.active_segment = {};
            wd.active_segment_data.clear();
            wd.has_active_segment = false;
            return true;
        }
        struct segment segment;
        segment.signature = wd.active_segment.signature;
        segment.block_count = wd.active_segment.block_count;
        segment.checksum = wd.active_segment.checksum;
        segment.offset = wd.active_segment_offset - wd.payload_offset;
        if (segment.signature == UMBF_SEGMENT_RAW)
        {
            const i64 end = acul::ftell(fd);
            if (end < 0 || static_cast<u64>(end) < wd.active_segment_offset) return false;
            segment.size = static_cast<u64>(end) - wd.active_segment_offset;
        }
        else
        {
            if (!validate_segment_data(wd.active_segment_data, segment.block_count) || !registry::resolver)
                return false;
            const auto *codec = registry::resolver->get_segment_codec(segment.signature);
            if (!codec) return false;
            acul::vector<char> encoded;
            if (!codec->encode(wd.active_segment_data, segment.block_count, wd.compression, encoded).success())
                return false;
            segment.size = encoded.size();
            if (!write_bytes(fd, encoded.data(), encoded.size())) return false;
        }
        wd.file->sg_table.push_back(segment);
        wd.active_segment = {};
        wd.active_segment_data.clear();
        wd.has_active_segment = false;
        return true;
    }

    static FILE *open_write_file(const acul::string &path, bool readback)
    {
        return acul::fopen(path.c_str(), readback ? "wb+" : "wb");
    }

    static acul::op_result initialize_write_descriptor(FILE *fd, const acul::path &path, const header &header,
                                                       write_descriptor &wd, int compression, bool with_magic,
                                                       bool external_table = false)
    {
        close_write_descriptor(wd);
        wd.fd = fd;
        if (!fd) return acul::make_op_error(ACUL_OP_WRITE_ERROR);
        wd.path = path;
        wd.file = acul::make_shared<file>();
        static_cast<struct header &>(*wd.file) = header;
        wd.compression = compression;
        wd.finalized = false;
        wd.external_table = external_table;
        acul::bin_stream stream;
        write_file_header(stream, *wd.file, with_magic);
        stream.write(external_table ? 0u : static_cast<u64>(UMBF_INVALID_SIZE))
            .write(external_table ? 0u : static_cast<u64>(UMBF_INVALID_SIZE));
        if (!write_bytes(fd, stream.data(), stream.size()))
        {
            close_write_descriptor(wd);
            return acul::make_op_error(ACUL_OP_WRITE_ERROR);
        }
        wd.file_offset = with_magic ? sizeof(u32) : 0u;
        wd.payload_offset = stream.size();
        return acul::make_op_success();
    }

    acul::op_result create_write_descriptor(const header &header, write_descriptor &wd, int compression)
    {
        close_write_descriptor(wd);
        return initialize_write_descriptor(acul::tmpfile(), {}, header, wd, compression, false);
    }

    acul::op_result create_write_descriptor(const acul::path &path, const header &header, write_descriptor &wd,
                                            int compression)
    {
        close_write_descriptor(wd);
        return initialize_write_descriptor(open_write_file(path.str(), true), path, header, wd, compression, true);
    }

    acul::op_result create_external_write_descriptor(const acul::path &path, const header &header, write_descriptor &wd,
                                                     int compression)
    {
        close_write_descriptor(wd);
        if (!acul::fs::exists(path.str().c_str()))
            return initialize_write_descriptor(open_write_file(path.str(), true), path, header, wd, compression, true,
                                               true);

        read_descriptor existing;
        ACUL_TRY(create_read_descriptor(path, existing));
        if (!existing.file || existing.table_size != 0u || existing.file->vendor_sign != header.vendor_sign ||
            existing.file->vendor_version != header.vendor_version ||
            existing.file->spec_version != header.spec_version || existing.file->type_sign != header.type_sign)
            return acul::make_op_error(ACUL_OP_READ_ERROR);
        const u64 payload_size = existing.payload_size;
        close_read_descriptor(existing);
        FILE *fd = acul::fopen(path.str().c_str(), "rb+");
        if (!fd) return acul::make_op_error(ACUL_OP_WRITE_ERROR);
        wd.fd = fd;
        wd.path = path;
        wd.file = acul::make_shared<file>();
        static_cast<struct header &>(*wd.file) = header;
        wd.file_offset = sizeof(u32);
        wd.payload_offset = sizeof(u32) + sizeof(header) + detail::layout_header_size;
        wd.payload_size = payload_size;
        wd.table_size = 0u;
        wd.file_size = sizeof(header) + detail::layout_header_size + payload_size;
        wd.compression = compression;
        wd.external_table = true;
        if (acul::fseek(fd, wd.payload_offset + payload_size, SEEK_SET) != 0)
        {
            close_write_descriptor(wd);
            return acul::make_op_error(ACUL_OP_SEEK_ERROR);
        }
        return acul::make_op_success();
    }

    segment_writer *add_segment(write_descriptor &wd, u32 signature)
    {
        if (wd.finalized || (wd.external_table && wd.has_active_segment) || !finalize_segment(wd)) return nullptr;
        FILE *fd = wd.fd;
        if (!fd) return nullptr;
        const i64 offset = acul::ftell(fd);
        if (offset < 0) return nullptr;
        wd.active_segment = {signature, 0u, 0u};
        wd.active_segment_offset = static_cast<u64>(offset);
        wd.has_active_segment = true;
        return &wd.active_segment;
    }

    u32 add_payload(write_descriptor &wd, u32 signature, const void *data, u64 size, segment_writer *segment, u32 tag)
    {
        if ((!signature && (tag != 0u || size != 0u || data)) || (size != 0u && !data))
            throw acul::runtime_error("Invalid umbf payload");
        if (!segment) segment = add_segment(wd, wd.default_segment_signature);
        if (!segment || segment != &wd.active_segment || !wd.has_active_segment)
            throw acul::runtime_error("Invalid umbf segment writer");
        acul::bin_stream header;
        header.write(signature).write(tag).write(size);
        const u32 index = segment->block_count++;
        if (segment->signature == UMBF_SEGMENT_RAW)
        {
            FILE *fd = wd.fd;
            if (!fd || !write_bytes(fd, header.data(), header.size()) ||
                !write_bytes(fd, data, static_cast<size_t>(size)))
                throw acul::runtime_error("Failed to write umbf block");
            segment->checksum = acul::crc32(segment->checksum, header.data(), header.size());
            if (size != 0u)
                segment->checksum =
                    acul::crc32(segment->checksum, static_cast<const char *>(data), static_cast<size_t>(size));
        }
        else
        {
            segment->checksum = acul::crc32(segment->checksum, header.data(), header.size());
            if (size != 0u)
                segment->checksum =
                    acul::crc32(segment->checksum, static_cast<const char *>(data), static_cast<size_t>(size));
            wd.active_segment_data.insert(wd.active_segment_data.end(), header.begin(), header.end());
            if (size != 0u)
            {
                const auto *src = static_cast<const char *>(data);
                wd.active_segment_data.insert(wd.active_segment_data.end(), src, src + static_cast<size_t>(size));
            }
        }
        return index;
    }

    bool add_block(write_descriptor &wd, block *block, segment_writer *segment)
    {
        const u32 signature = block ? block->signature() : 0u;
        try
        {
            if (!block)
            {
                add_payload(wd, 0u, nullptr, 0u, segment, 0u);
                return true;
            }
            ACUL_ASSERT(registry::resolver && "Registry is not initialized");
            const auto *block_stream = registry::resolver->get_block_stream(signature);
            if (!block_stream) throw acul::runtime_error("No umbf writer for block");
            acul::bin_stream stream;
            block_stream->write(stream, block);
            add_payload(wd, signature, stream.data(), stream.size(), segment, block->tag);
            return true;
        }
        catch (const acul::std_exception &e)
        {
            UMBF_LOG_ERROR("failed to serialize umbf block 0x%08x: %s", signature, e.what());
        }
        catch (...)
        {
            UMBF_LOG_ERROR("failed to serialize umbf block 0x%08x", signature);
        }
        return false;
    }

    u32 add_file(write_descriptor &wd, write_descriptor &nested, segment_writer *segment)
    {
        if (!nested.file || !nested.file->type_sign || !finalize_file(nested))
            throw acul::runtime_error("invalid nested umbf file");
        if (!segment) segment = add_segment(wd, UMBF_SEGMENT_RAW);
        if (!segment || segment != &wd.active_segment || segment->signature != UMBF_SEGMENT_RAW)
            throw acul::runtime_error("nested umbf files require a raw parent segment");
        acul::bin_stream header;
        header.write(nested.file->type_sign).write(u32{0}).write(nested.file_size);
        FILE *fd = wd.fd;
        FILE *nested_fd = nested.fd;
        if (!fd || !nested_fd || !write_bytes(fd, header.data(), header.size()) ||
            acul::fseek(nested_fd, nested.file_offset, SEEK_SET) != 0)
            throw acul::runtime_error("failed to write nested umbf header");
        segment->checksum = acul::crc32(segment->checksum, header.data(), header.size());
        char buffer[64 * 1024];
        u64 remaining = nested.file_size;
        while (remaining != 0u)
        {
            const size_t chunk = static_cast<size_t>(remaining < sizeof(buffer) ? remaining : sizeof(buffer));
            if (acul::fread(buffer, 1u, chunk, nested_fd) != chunk || !write_bytes(fd, buffer, chunk))
                throw acul::runtime_error("Failed to copy nested umbf file");
            segment->checksum = acul::crc32(segment->checksum, buffer, chunk);
            remaining -= chunk;
        }
        return segment->block_count++;
    }

    acul::op_result commit_segment(write_descriptor &wd, segment &segment)
    {
        if (!wd.external_table || wd.finalized || !wd.has_active_segment)
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        if (!finalize_segment(wd) || wd.file->sg_table.empty()) return acul::make_op_error(ACUL_OP_WRITE_ERROR);
        segment = wd.file->sg_table.back();
        wd.file->sg_table.clear();
        const i64 end = acul::ftell(wd.fd);
        if (end < 0 || static_cast<u64>(end) < wd.payload_offset) return acul::make_op_error(ACUL_OP_SEEK_ERROR);
        wd.payload_size = static_cast<u64>(end) - wd.payload_offset;
        wd.file_size = sizeof(header) + detail::layout_header_size + wd.payload_size;
        if (!write_layout(wd, 0u, wd.payload_size, end) || acul::fflush(wd.fd) != 0)
            return acul::make_op_error(ACUL_OP_WRITE_ERROR);
        return acul::make_op_success();
    }

    bool finalize_file(write_descriptor &wd)
    {
        FILE *fd = wd.fd;
        if (!fd || !wd.file) return false;
        if (wd.finalized) return true;
        if (wd.external_table && wd.has_active_segment) return false;
        if (!finalize_segment(wd)) return false;
        if (wd.external_table)
        {
            const i64 end = acul::ftell(fd);
            if (end < 0 || static_cast<u64>(end) < wd.payload_offset) return false;
            wd.payload_size = static_cast<u64>(end) - wd.payload_offset;
            wd.table_size = 0u;
            wd.file_size = sizeof(header) + detail::layout_header_size + wd.payload_size;
            wd.file->sg_table.clear();
            if (!write_layout(wd, 0u, wd.payload_size, end) || acul::fflush(fd) != 0) return false;
            wd.finalized = true;
            return true;
        }
        const i64 table_position = acul::ftell(fd);
        if (table_position < 0 || static_cast<u64>(table_position) < wd.payload_offset) return false;
        acul::bin_stream table;
        write_segment_table(table, *wd.file);
        if (!write_bytes(fd, table.data(), table.size())) return false;
        const i64 end = acul::ftell(fd);
        if (end < 0) return false;
        wd.file_size = static_cast<u64>(end) - wd.file_offset;
        wd.payload_size = static_cast<u64>(table_position) - wd.payload_offset;
        wd.table_size = table.size();
        wd.file->checksum = calculate_checksum(wd.file->sg_table);
        if (!write_layout(wd, wd.table_size, wd.payload_size, end)) return false;
        if (acul::fflush(fd) != 0) return false;
        wd.finalized = true;
        return true;
    }

    bool save_file(write_descriptor &wd, const acul::string &path)
    {
        if (!finalize_file(wd)) return false;
        if (wd.file_offset == sizeof(u32) && wd.path.str() == acul::path(path).str()) return true;
        FILE *fd = wd.fd;
        if (!fd || acul::fseek(fd, wd.file_offset, SEEK_SET) != 0) return false;
        FILE *output = open_write_file(path, false);
        if (!output) return false;
        const u32 magic = UMBF_MAGIC;
        bool success = write_bytes(output, &magic, sizeof(magic));
        char buffer[64 * 1024];
        u64 remaining = wd.file_size;
        while (success && remaining != 0u)
        {
            const size_t chunk = static_cast<size_t>(remaining < sizeof(buffer) ? remaining : sizeof(buffer));
            success = acul::fread(buffer, 1u, chunk, fd) == chunk && write_bytes(output, buffer, chunk);
            remaining -= chunk;
        }
        return acul::fclose(output) == 0 && success;
    }

    void close_read_descriptor(read_descriptor &view) noexcept
    {
        view = {};
    }

    void close_write_descriptor(write_descriptor &view) noexcept
    {
        if (view.fd) acul::fclose(view.fd);
        view.fd = nullptr;
        static_cast<file_descriptor_base &>(view) = {};
        view.default_segment_signature = UMBF_SEGMENT_RAW;
        view.compression = 5;
        view.finalized = false;
        view.external_table = false;
        view.has_active_segment = false;
        view.active_segment_offset = 0u;
        view.active_segment = {};
        view.active_segment_data.clear();
    }

    write_descriptor::~write_descriptor() noexcept { close_write_descriptor(*this); }

    void write_descriptor::swap(write_descriptor &other) noexcept
    {
        using acul::swap;
        swap(static_cast<file_descriptor_base &>(*this), static_cast<file_descriptor_base &>(other));
        swap(fd, other.fd);
        swap(default_segment_signature, other.default_segment_signature);
        swap(compression, other.compression);
        swap(finalized, other.finalized);
        swap(external_table, other.external_table);
        swap(has_active_segment, other.has_active_segment);
        swap(active_segment_offset, other.active_segment_offset);
        swap(active_segment, other.active_segment);
        swap(active_segment_data, other.active_segment_data);
    }

    write_descriptor::write_descriptor(write_descriptor &&other) noexcept { swap(other); }

    write_descriptor &write_descriptor::operator=(write_descriptor &&other) noexcept
    {
        if (this != &other)
        {
            close_write_descriptor(*this);
            swap(other);
        }
        return *this;
    }

    static acul::op_result create_read_descriptor_at(acul::shared_ptr<acul::fs::file_stream_base> mapping, acul::path path,
                                                     u64 offset, u64 size, bool magic, read_descriptor &view)
    {
        close_read_descriptor(view);
        const u64 header_size = magic ? 20u : 16u;
        if (!mapping || offset > mapping->size() || size > mapping->size() - offset ||
            size < header_size + detail::layout_header_size)
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        read_descriptor parsed;
        parsed.content = acul::move(mapping);
        parsed.path = acul::move(path);
        parsed.file = acul::make_shared<file>();
        const char *data = parsed.content->data();
        detail::layout layout;
        ACUL_TRY(detail::parse_header({data + offset, header_size}, magic, *parsed.file));
        ACUL_TRY(detail::parse_layout({data + offset + header_size, detail::layout_header_size}, offset, size, magic,
                                      layout));
        ACUL_TRY(detail::parse_table({data + layout.table_offset, layout.table_size}, *parsed.file, layout));
        parsed.file_offset = offset;
        parsed.file_size = layout.file_size;
        parsed.payload_offset = layout.payload_offset;
        parsed.payload_size = layout.payload_size;
        parsed.table_size = layout.table_size;
        parsed.file->checksum = calculate_checksum(parsed.file->sg_table);
        view = acul::move(parsed);
        return acul::make_op_success();
    }

    static void destroy_native_blocks(void *buffer, size_t size) noexcept
    {
        auto **slots = static_cast<block **>(buffer);
        for (size_t i = 0; i < size / sizeof(block *); ++i)
            if (slots[i]) acul::release(slots[i]);
        acul::mem_allocator<block *>::deallocate(slots);
    }

    acul::op_result create_read_descriptor(const header &metadata, block_list &&blocks, read_descriptor &rd)
    {
        if (blocks.size() > UINT32_MAX) return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        read_descriptor result;
        result.file = acul::make_shared<file>();
        static_cast<header &>(*result.file) = metadata;
        acul::vector<block *> slots;
        slots.reserve(blocks.size());
        for (const auto &value : blocks) slots.push_back(value.get());
        const auto count = static_cast<u32>(slots.size());
        result.payload_size = result.file_size = slots.size() * sizeof(block *);
        if (count) result.file->sg_table.push_back({0u, result.payload_size, count, UMBF_SEGMENT_RAW, 0u});
        result.content = acul::make_shared<acul::fs::memory_file>(acul::move(slots), destroy_native_blocks);
        result.flags = UMBF_READ_FLAG_BIT_NATIVE_BLOCKS;
        for (auto &value : blocks) value.release();
        blocks.clear();
        rd = acul::move(result);
        return acul::make_op_success();
    }

    acul::op_result create_read_descriptor(byte_view bytes, read_descriptor &view)
    {
        if (!bytes.data || bytes.size > SIZE_MAX)
        {
            close_read_descriptor(view);
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        }
        auto mapping = acul::make_shared<acul::fs::borrowed_file>(bytes.data, static_cast<size_t>(bytes.size));
        return create_read_descriptor_at(acul::move(mapping), {}, 0, bytes.size, true, view);
    }

    acul::op_result create_read_descriptor(const acul::path &path, read_descriptor &view)
    {
        auto mapping = acul::make_shared<acul::fs::mapped_file>();
        const auto result = mapping->open(path.str());
        if (!result.success())
        {
            close_read_descriptor(view);
            return result;
        }
        const u64 size = mapping->size();
        return create_read_descriptor_at(acul::move(mapping), path, 0, size, true, view);
    }

    acul::op_result create_read_descriptor(const read_descriptor &parent, const block_iterator &block,
                                           read_descriptor &view, u32 type_sign)
    {
        if (&parent == &view || block._source != &parent || !block._current || !parent.file ||
            !parent.content || parent.has_native_blocks())
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        const auto &segment = block._segment;
        if (segment.signature != UMBF_SEGMENT_RAW || block._payload_begin > segment.size ||
            block._current.size > segment.size - block._payload_begin ||
            (type_sign && block._current.signature != type_sign))
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        const u64 offset = parent.payload_offset + segment.offset + block._payload_begin;
        ACUL_TRY(create_read_descriptor_at(parent.content, parent.path, offset, block._current.size, false, view));
        if (view.file->type_sign != block._current.signature || (type_sign && view.file->type_sign != type_sign))
        {
            close_read_descriptor(view);
            return acul::make_op_error(ACUL_OP_ERROR_GENERIC);
        }
        return acul::make_op_success();
    }

    acul::op_result read_segment(const read_descriptor &view, u32 segment_index, acul::vector<char> &dst)
    {
        dst.clear();
        if (!view.file || segment_index >= view.file->sg_table.size())
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        return read_segment(view, view.file->sg_table[segment_index], dst);
    }

    acul::op_result set_segment_table(read_descriptor &view, const acul::vector<segment> &segments)
    {
        if (!view.file || !view.content) return acul::make_op_error(ACUL_OP_NULLPTR);
        if (view.has_native_blocks()) return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        acul::bin_stream bytes;
        for (const auto &segment : segments) bytes.write(segment);
        detail::layout layout{view.file_offset,
                              view.file_size,
                              view.payload_offset,
                              view.payload_size,
                              0u,
                              static_cast<u64>(bytes.size())};
        file parsed;
        ACUL_TRY(detail::parse_table({bytes.data(), bytes.size()}, parsed, layout));
        view.file->sg_table = acul::move(parsed.sg_table);
        view.file->checksum = calculate_checksum(view.file->sg_table);
        return acul::make_op_success();
    }

    acul::op_result get_encoded_segment(const read_descriptor &view, const segment &segment, byte_view &bytes)
    {
        bytes = {};
        if (!view.file || !view.content || view.has_native_blocks() || segment.offset > view.payload_size ||
            segment.size > view.payload_size - segment.offset)
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        const u64 size = view.content->size();
        if (view.payload_offset > size || segment.offset > size - view.payload_offset ||
            segment.size > size - view.payload_offset - segment.offset)
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        bytes = {view.content->data() + view.payload_offset + segment.offset, segment.size};
        return acul::make_op_success();
    }

    acul::op_result read_segment(const read_descriptor &view, const segment &segment, acul::vector<char> &dst)
    {
        dst.clear();
        byte_view bytes;
        ACUL_TRY(get_encoded_segment(view, segment, bytes));
        return detail::decode_segment(bytes, segment, dst);
    }

    bool get_block_view(byte_view bytes, u32 count, u32 index, payload_view &block) noexcept
    {
        block = {};
        return read_block_view(bytes, count, index, block);
    }

    u32 calculate_checksum(const acul::vector<segment> &segments) noexcept
    {
        u32 checksum = 0u;
        for (const auto &segment : segments)
            checksum =
                acul::crc32(checksum, reinterpret_cast<const char *>(&segment.checksum), sizeof(segment.checksum));
        return checksum;
    }

    bool get_block_view(const segment_buffer &segment, u32 block_count, u32 block_index, payload_view &block) noexcept
    {
        block = {};
        return read_block_view({segment.data(), segment.size()}, block_count, block_index, block);
    }

    acul::op_result read_block(const read_descriptor &view, u32 segment_index, u32 block_index,
                               acul::vector<char> &data, payload_view &block)
    {
        block = {};
        if (!view.file) return acul::make_op_error(ACUL_OP_NULLPTR);
        if (segment_index >= view.file->sg_table.size() ||
            block_index >= view.file->sg_table[segment_index].block_count)
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        ACUL_TRY(read_segment(view, segment_index, data));
        if (!read_block_view({data.data(), data.size()}, view.file->sg_table[segment_index].block_count, block_index,
                             block))
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        return acul::make_op_success();
    }

    acul::op_result read_block(const read_descriptor &view, u64 index, acul::vector<char> &data, payload_view &block)
    {
        if (!view.file) return acul::make_op_error(ACUL_OP_NULLPTR);
        u32 segment_index = 0u;
        u32 block_index = 0u;
        if (!locate_block(*view.file, index, segment_index, block_index))
            return acul::make_op_error(ACUL_OP_INVALID_SIZE);
        return read_block(view, segment_index, block_index, data, block);
    }

    block_iterator::block_iterator(const read_descriptor &rd, u64 first_block) { reset(rd, first_block); }

    block_iterator::block_iterator(const read_descriptor &rd, const segment &sg) { reset(rd, sg); }

    block_iterator::block_iterator(const read_descriptor &rd, acul::span<const segment> segments)
    {
        reset(rd, segments);
    }

    acul::op_result block_iterator::reset(const read_descriptor &rd, const segment &sg)
    {
        return reset(rd, acul::span<const segment>{&sg, 1});
    }

    acul::op_result block_iterator::reset(const read_descriptor &rd, acul::span<const segment> segments)
    {
        set_end();
        _source = &rd;
        _remaining = segments;
        _errors = error_policy::stop;
        _result = acul::make_op_success();
        if (advance_segment()) prepare_current();
        return _result;
    }

    acul::op_result block_iterator::reset(const read_descriptor &rd, u64 first_block)
    {
        set_end();
        _result = acul::make_op_success();
        if (!rd.file)
        {
            _result = acul::make_op_error(ACUL_OP_NULLPTR);
            return _result;
        }
        _source = &rd;

        u32 local_block = 0u;
        if (!locate_block(*rd.file, first_block, _next_index, local_block))
        {
            u64 count = 0u;
            for (const auto &segment : rd.file->sg_table) count += segment.block_count;
            if (first_block != count) _result = acul::make_op_error(ACUL_OP_INVALID_SIZE);
            set_end();
            return _result;
        }
        const auto &table = rd.file->sg_table;
        _remaining = {table.data() + _next_index, table.size() - _next_index};
        _errors = error_policy::skip;
        const u32 requested_segment = _next_index;
        if (!advance_segment()) return _result;
        if (_source->has_native_blocks())
        {
            if (_next_index - 1 == requested_segment) _block_index = local_block;
            prepare_current();
            return _result;
        }
        if (!prepare_current()) return _result;
        if (_next_index - 1 != requested_segment) local_block = 0;
        for (u32 index = 0u; index < local_block; ++index)
        {
            ++(*this);
            if (!_source)
            {
                if (_result.success()) _result = acul::make_op_error(ACUL_OP_INVALID_SIZE);
                return _result;
            }
        }
        return _result;
    }

    bool block_iterator::advance_segment()
    {
        while (!_remaining.empty())
        {
            const auto &sg = _remaining.front();
            _remaining = _remaining.size() == 1 ? acul::span<const segment>{} : _remaining.subspan(1);
            const auto index = _next_index++;
            if (_source->has_native_blocks())
            {
                auto *memory = static_cast<acul::fs::memory_file *>(_source->content.get());
                if (!memory || sg.signature != UMBF_SEGMENT_RAW || sg.offset % sizeof(block *) != 0 ||
                    sg.size != u64(sg.block_count) * sizeof(block *) || sg.offset > memory->size() ||
                    sg.size > memory->size() - sg.offset)
                {
                    _result = acul::make_op_error(ACUL_OP_INVALID_SIZE);
                    break;
                }
                if (!sg.block_count) continue;
                _segment = sg;
                _block_index = 0;
                return true;
            }
            acul::vector<char> data;
            const auto result = read_segment(*_source, sg, data);
            if (!result.success())
            {
                if (_errors == error_policy::stop)
                {
                    _result = result;
                    break;
                }
                detail::log_segment_error(index, sg.signature, result);
                continue;
            }
            if (!sg.block_count) continue;
            _segment = sg;
            _block_index = 0;
            _stream = acul::make_shared<acul::bin_stream>(acul::move(data));
            return true;
        }
        set_end();
        return false;
    }

    bool block_iterator::prepare_current()
    {
        _current = {};
        if (_source->has_native_blocks())
        {
            const auto *value = native_block();
            if (value) _current = {value->signature(), value->tag, nullptr, 0};
            return true;
        }
        if (_stream && detail::next_block(*_stream, _current, _payload_begin, _payload_end)) return true;
        _result = acul::make_op_error(ACUL_OP_INVALID_SIZE);
        set_end();
        return false;
    }

    void block_iterator::set_end() noexcept
    {
        _source = nullptr;
        _remaining = {};
        _next_index = 0u;
        _block_index = 0u;
        _stream.reset();
        _current = {};
        _payload_begin = 0u;
        _payload_end = 0u;
    }

    block_iterator::reference block_iterator::operator*() const noexcept { return _current; }

    block_iterator::pointer block_iterator::operator->() const noexcept { return &_current; }

    block_iterator &block_iterator::operator++()
    {
        if (!_source) return *this;
        if (_stream) _stream->pos(_payload_end);
        ++_block_index;

        if (_block_index >= _segment.block_count && !advance_segment()) return *this;
        prepare_current();
        return *this;
    }

    block_iterator block_iterator::operator++(int)
    {
        block_iterator previous = *this;
        ++(*this);
        return previous;
    }

    bool block_iterator::operator==(const block_iterator &other) const noexcept
    {
        if (!_source || !other._source) return !_source && !other._source;
        return _source == other._source && _segment.offset == other._segment.offset &&
               _block_index == other._block_index && _remaining.size() == other._remaining.size() &&
               _remaining.data() == other._remaining.data();
    }

    bool block_iterator::read(u32 expected_signature, block *&block) const
    {
        block = nullptr;
        if (!_source || _current.signature != expected_signature) return false;
        if (_source->has_native_blocks())
        {
            auto &slot = native_block();
            block = slot;
            slot = nullptr;
            return block != nullptr;
        }
        return detail::read_block(*_stream, _current, _payload_begin, _payload_end, block);
    }

    acul::unique_ptr<block> block_iterator::read() const
    {
        block *data = nullptr;
        if (!read(_current.signature, data)) return nullptr;
        auto block = acul::unique_ptr<struct block>(data);
        if (block->signature() != _current.signature) return nullptr;
        return block;
    }

    block_iterator read_descriptor::begin() const { return block_iterator(*this); }

    block_iterator read_descriptor::end() const { return {}; }

    acul::unique_ptr<block> get_block(const block_iterator &iterator) { return iterator.read(); }

    library::node *library::get_node(const acul::path &path)
    {
        node *current_node = &file_tree;
        for (const auto &it : path)
        {
            auto child_it = acul::find_if(current_node->children.begin(), current_node->children.end(),
                                          [&it](const node &node) { return node.name == it; });

            if (child_it != current_node->children.end()) current_node = &(*child_it);
            else
            {
                UMBF_LOG_ERROR("path not found in the umbf library: %s", path.str().c_str());
                return nullptr;
            }
        }
        return current_node;
    }

    const library::node *library::get_node(const acul::path &path) const
    {
        return const_cast<library *>(this)->get_node(path);
    }

    void library_registry::init(const acul::path &path)
    {
        UMBF_LOG_INFO("initializing registry: %s", path.str().c_str());
        auto files = acul::fs::list_files(path.str());
        const auto &lr = files.result();
        if (!lr.success())
            throw acul::runtime_error(
                acul::format("Failed to list files. Error code: 0x%016" PRIx64, static_cast<u64>(lr)));
        for (const auto &entry : files)
        {
            if (acul::get_extension(entry) == ".umlib")
            {
                try
                {
                    UMBF_LOG_INFO("loading umbf library: %s", entry.c_str());
                    read_descriptor asset;
                    auto res = create_read_descriptor(entry, asset);
                    if (!res.success())
                    {
                        UMBF_LOG_WARN("failed to load umbf library %s. Error code: 0x%16" PRIx64, entry.c_str(),
                                      static_cast<u64>(res));
                        continue;
                    }
                    if (asset.file->type_sign != sign_block::format::library)
                    {
                        UMBF_LOG_WARN("failed to load umbf library %s. Wrong file type: 0x%x", entry.c_str(),
                                      asset.file->type_sign);
                        close_read_descriptor(asset);
                        continue;
                    }
                    acul::shared_ptr<library> library;
                    for (auto block = asset.begin(); block != asset.end(); ++block)
                    {
                        if (block->signature != sign_block::library) continue;
                        auto value = get_block(block);
                        if (value && value->signature() == sign_block::library)
                            library = acul::make_shared<struct library>(
                                acul::move(*static_cast<struct library *>(value.get())));
                        break;
                    }
                    if (!library)
                    {
                        UMBF_LOG_WARN("failed to load umbf library %s. library metadata is invalid", entry.c_str());
                        close_read_descriptor(asset);
                        continue;
                    }
                    _libraries.emplace(library->file_tree.name, library);
                    close_read_descriptor(asset);
                }
                catch (const acul::std_exception &e)
                {
                    UMBF_LOG_WARN("failed to load umbf library. Error: %s", e.what());
                    continue;
                }
            }
        }
    }

    bool write_block_to_stream(acul::bin_stream &stream, const block &value)
    {
        const size_t length_offset = stream.size();
        const size_t read_pos = stream.pos();
        size_t rollback_size = length_offset;
        try
        {
            stream.write(u64{0});
            rollback_size = stream.size();
            const u32 signature = value.signature();
            if (!signature || !registry::resolver) return false;
            const auto *value_stream = registry::resolver->get_block_stream(signature);
            if (!value_stream)
            {
                UMBF_LOG_WARN("no writer is registered for umbf value 0x%08x", signature);
                return false;
            }
            stream.write(signature).write(value.tag);
            value_stream->write(stream, const_cast<block *>(&value));
            stream.write_at(length_offset, static_cast<u64>(stream.size() - rollback_size));
        }
        catch (...)
        {
            stream.pos(read_pos);
            stream.size(rollback_size);
            return false;
        }
        return true;
    }

    bool read_block_from_stream(acul::bin_stream &stream, acul::unique_ptr<block> &value)
    {
        value = nullptr;
        if (stream.size() - stream.pos() < sizeof(u64)) return false;
        u64 block_size = 0u;
        stream.read(block_size);
        if (block_size == 0u) return true;
        if (block_size < sizeof(u32) * 2u || block_size > stream.size() - stream.pos()) return false;

        u32 signature = 0u;
        u32 tag = 0u;
        stream.read(signature).read(tag);
        const u64 payload_size = block_size - sizeof(u32) * 2u;
        const auto block_end = stream.pos() + static_cast<size_t>(payload_size);
        const auto *value_stream = registry::resolver ? registry::resolver->get_block_stream(signature) : nullptr;
        if (value_stream)
        {
            scoped_stream_size scope(stream, block_end);
            value = acul::unique_ptr<block>(value_stream->read(stream));
            if (value && value->signature() != signature) value = nullptr;
            if (value) value->tag = tag;
        }
        stream.pos(block_end);
        return true;
    }

    namespace registry
    {
        const segment_codec segment_compress_codec = {encode_compressed_segment, decode_compressed_segment};

        class resolver *resolver = nullptr;

        namespace
        {
            void write_target(acul::bin_stream &stream, struct block *block)
            {
                auto *target = static_cast<struct target *>(block);
                stream.write(target->header.vendor_sign)
                    .write(target->header.vendor_version)
                    .write(target->header.spec_version)
                    .write(target->header.type_sign)
                    .write(target->url)
                    .write(target->checksum);
            }

            block *read_target(acul::bin_stream &stream)
            {
                auto target = acul::make_unique<struct target>();
                stream.read(target->header.vendor_sign)
                    .read(target->header.vendor_version)
                    .read(target->header.spec_version)
                    .read(target->header.type_sign)
                    .read(target->url)
                    .read(target->checksum);
                return target.release();
            }

            void write_library(acul::bin_stream &stream, struct block *block)
            {
                stream.write(static_cast<struct library *>(block)->file_tree);
            }

            block *read_library(acul::bin_stream &stream)
            {
                auto library = acul::make_unique<struct library>();
                stream.read(library->file_tree);
                return library.release();
            }
        } // namespace

        const block_stream target{read_target, write_target};
        const block_stream library{read_library, write_library};

    } // namespace registry
} // namespace umbf

namespace acul
{
    template <>
    bin_stream &bin_stream::write(const umbf::library::node &node)
    {
        if (node.index == umbf::library::node::invalid_index)
            throw acul::runtime_error("umbf library node index is invalid");
        if (!node.is_directory() && !node.children.empty())
            throw acul::runtime_error("umbf library asset cannot contain children");
        write(node.name).write(node.index);
        u16 child_count = static_cast<u16>(node.children.size());
        write(child_count);
        for (const auto &child : node.children) write(child);
        return *this;
    }

    template <>
    bin_stream &bin_stream::read(umbf::library::node &node)
    {
        read(node.name).read(node.index);
        if (node.index == umbf::library::node::invalid_index)
            throw acul::runtime_error("umbf library node index is invalid");
        u16 child_count;
        read(child_count);
        if (!node.is_directory() && child_count != 0u)
            throw acul::runtime_error("umbf library asset contains children");
        node.children.resize(child_count);
        for (auto &child : node.children) read(child);
        return *this;
    }

} // namespace acul
