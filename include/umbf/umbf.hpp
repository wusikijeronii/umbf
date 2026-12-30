#pragma once

#include <acul/hash/hashmap.hpp>
#include <acul/hash/utils.hpp>
#include <acul/io/fs/file.hpp>
#include <acul/io/path.hpp>
#include <acul/iterator.hpp>
#include <acul/list.hpp>
#include <acul/memory/shared_ptr.hpp>
#include <acul/memory/unique_ptr.hpp>
#include <acul/op_result.hpp>
#include <acul/scalars.hpp>
#include <acul/span.hpp>
#include <acul/string/utils.hpp>
#include <amal/bin_stream.hpp>
#include <amal/rect.hpp>
#include <umbf/symbol_export.h>

#define UMBF_MAGIC     0xCA9FB393
#define UMBF_VENDOR_ID 0xBC037D

#define UMBF_READ_FLAG_BIT_NATIVE_BLOCKS 0x00000001u

#define UMBF_SEGMENT_RAW              0u
#define UMBF_SEGMENT_COMPRESSED       0x4454535Au
#define UMBF_SEGMENT_COMPRESSED_IMAGE 0x474D495Au
#define UMBF_INVALID_SIZE             UINT64_MAX

namespace umbf
{
    struct read_descriptor;
    class block_iterator;

    struct segment
    {
        u64 offset = 0;
        u64 size = 0;
        u32 block_count = 0;
        u32 signature = UMBF_SEGMENT_RAW;
        u32 checksum = 0;
    };

    // Borrowed bytes. Lifetime is controlled by the mapping or range delivery owner.
    struct byte_view
    {
        const char *data = nullptr;
        u64 size = 0;
    };

    struct payload_view
    {
        u32 signature = 0;
        u32 tag = 0;
        const char *data = nullptr;
        u64 size = 0;

        explicit operator bool() const noexcept { return data != nullptr; }
    };

    using segment_buffer = acul::vector<char>;

    struct block
    {
        u32 tag = 0;
        virtual ~block() = default;
        virtual u32 signature() const noexcept = 0;
    };

    using block_list = acul::vector<acul::unique_ptr<block>>;

    inline const block *find_block(const block_list &blocks, u32 signature) noexcept
    {
        for (const auto &block : blocks)
            if (block && block->signature() == signature) return block.get();
        return nullptr;
    }

    inline block *find_block(block_list &blocks, u32 signature) noexcept
    {
        return const_cast<block *>(find_block(static_cast<const block_list &>(blocks), signature));
    }

    inline const block *find_block(const block_list &blocks, u32 signature, u32 tag) noexcept
    {
        for (const auto &block : blocks)
            if (block && block->signature() == signature && block->tag == tag) return block.get();
        return nullptr;
    }

    inline block *find_block(block_list &blocks, u32 signature, u32 tag) noexcept
    {
        return const_cast<block *>(find_block(static_cast<const block_list &>(blocks), signature, tag));
    }

    struct header
    {
        u32 vendor_sign = 0;
        u32 vendor_version = 0;
        u32 spec_version = 0;
        u32 type_sign = 0;
    };

    struct block_range
    {
        u64 first_block = 0u;
        u32 block_count = 0u;
    };

    inline block_range append_blocks(block_list &dst, block_list &src)
    {
        ACUL_REQUIRE(&dst != &src && src.size() <= UINT32_MAX);
        const block_range range{dst.size(), static_cast<u32>(src.size())};
        for (auto &value : src) dst.push_back(acul::move(value));
        src.clear();
        return range;
    }

    struct resource_range
    {
        struct header header;
        block_range blocks;
    };

    /**
     * @brief Represents a generic asset in the system.
     *
     * Persistent UMBF metadata. segment bytes are deliberately not owned by File.
     */
    struct file : header
    {
        acul::vector<segment> sg_table;
        u32 checksum = 0; // Runtime resource checksum folded from the ordered segment checksums.
    };

    struct segment_writer
    {
        u32 signature = UMBF_SEGMENT_RAW;
        u32 block_count = 0u;
        u32 checksum = 0u;
    };

    namespace sign_block
    {
        namespace format
        {
            enum : u32
            {
                none = 0x0,
                target = 0xC7DCA0DA,
                library = 0x3500BDEA,
                raw = 0xA031000C
            };
        } // namespace format

        enum : u32
        {
            raw = 0xF82E95C8,
            target = 0x0491F4E9,
            library = 0x8D7824FA
        };
    } // namespace sign_block

    /**
     * Structure representing a Target asset.
     * The Target class represents a type of asset that doesn't store the resource itself but only
     * information about where the resource is located and its location in the cache.
     */
    struct target final : block
    {
        acul::string url;     // URL of the target resource
        struct header header; // Metadata of the destination resource, without physical layout.
        u32 checksum = 0;     // Expected checksum of the target resource.

        u32 signature() const noexcept override { return sign_block::target; }

        /**
         * @brief Returns the signature of the block.
         * @return The signature of the block.
         */
    };

    // The library class serves as a storage for other assets. These assets can either be embedded or act as
    // targets.
    struct library final : block
    {
        // Represents a node in the file structure of the asset library.
        struct node
        {
            static constexpr u64 invalid_index = ~0ULL;
            static constexpr u64 directory_index = ~0ULL - 1u;

            acul::string name;           // Name of the file node.
            acul::vector<node> children; // Child nodes of this file node.
            u64 index = invalid_index;

            bool is_directory() const noexcept { return index == directory_index; }
        } file_tree;

        u32 signature() const noexcept override { return sign_block::library; }

        /**
         * @brief Returns the signature of the block.
         * @return The signature of the block.
         */

        /**
         * @brief Retrieves a list of assets associated with a specified path.
         * @param path Filesystem path to query for assets.
         * @return File search result
         */
        UMBF_EXPORT node *get_node(const acul::path &path);
        UMBF_EXPORT const node *get_node(const acul::path &path) const;
    };

    struct file_descriptor_base
    {
        acul::path path;
        acul::shared_ptr<struct file> file;
        u64 file_offset = 0;
        u64 file_size = 0;
        u64 payload_offset = 0;
        u64 payload_size = 0;
        u64 table_size = 0;
    };

    struct read_descriptor : file_descriptor_base
    {
        acul::shared_ptr<acul::fs::file_stream_base> content;
        u32 flags = 0;

        bool has_native_blocks() const noexcept { return (flags & UMBF_READ_FLAG_BIT_NATIVE_BLOCKS) != 0; }

        UMBF_EXPORT block_iterator begin() const;
        UMBF_EXPORT block_iterator end() const;
    };

    struct write_descriptor : file_descriptor_base
    {
        write_descriptor() = default;
        UMBF_EXPORT ~write_descriptor() noexcept;
        write_descriptor(const write_descriptor &) = delete;
        write_descriptor &operator=(const write_descriptor &) = delete;
        UMBF_EXPORT write_descriptor(write_descriptor &&other) noexcept;
        UMBF_EXPORT write_descriptor &operator=(write_descriptor &&other) noexcept;

        FILE *fd = nullptr;
        u32 default_segment_signature = UMBF_SEGMENT_RAW;
        int compression = 5;
        bool finalized = false;
        bool external_table = false;
        bool has_active_segment = false;
        u64 active_segment_offset = 0u;
        segment_writer active_segment;
        segment_buffer active_segment_data;

    private:
        void swap(write_descriptor &other) noexcept;
    };

    UMBF_EXPORT acul::op_result create_write_descriptor(const struct header &header, write_descriptor &wd,
                                                        int compression = 5);
    UMBF_EXPORT acul::op_result create_write_descriptor(const acul::path &path, const struct header &header,
                                                        write_descriptor &wd, int compression = 5);
    UMBF_EXPORT acul::op_result create_external_write_descriptor(const acul::path &path, const struct header &header,
                                                                 write_descriptor &wd, int compression = 5);
    UMBF_EXPORT segment_writer *add_segment(write_descriptor &wd, u32 signature = UMBF_SEGMENT_RAW);
    UMBF_EXPORT u32 add_payload(write_descriptor &wd, u32 signature, const void *data, u64 size,
                                segment_writer *segment = nullptr, u32 tag = 0u);
    UMBF_EXPORT u32 add_file(write_descriptor &wd, write_descriptor &nested, segment_writer *segment = nullptr);
    UMBF_EXPORT acul::op_result commit_segment(write_descriptor &wd, segment &segment);
    UMBF_EXPORT bool finalize_file(write_descriptor &wd);
    UMBF_EXPORT bool save_file(write_descriptor &wd, const acul::string &path);

    UMBF_EXPORT acul::op_result create_read_descriptor(const read_descriptor &parent, const block_iterator &block,
                                                       read_descriptor &rd, u32 type_sign = 0u);

    /**
     * Single-pass iterator over all blocks or a supplied range of segments.
     * The descriptor and range must outlive iteration. A single segment is consumed immediately.
     * Global traversal logs and skips unreadable segments. Explicit ranges report the first error.
     * A payload_view remains valid until the iterator leaves its segment.
     */
    class block_iterator
    {
    public:
        using value_type = payload_view;
        using difference_type = ptrdiff_t;
        using pointer = const payload_view *;
        using reference = const payload_view &;
        using iterator_category = acul::input_iterator_tag;

        block_iterator() = default;
        UMBF_EXPORT explicit block_iterator(const read_descriptor &rd, u64 first_block = 0u);
        UMBF_EXPORT block_iterator(const read_descriptor &rd, const segment &sg);
        UMBF_EXPORT block_iterator(const read_descriptor &rd, acul::span<const segment> segments);

        UMBF_EXPORT acul::op_result reset(const read_descriptor &rd, u64 first_block = 0u);
        UMBF_EXPORT acul::op_result reset(const read_descriptor &rd, const segment &sg);
        UMBF_EXPORT acul::op_result reset(const read_descriptor &rd, acul::span<const segment> segments);
        UMBF_EXPORT reference operator*() const noexcept;
        UMBF_EXPORT pointer operator->() const noexcept;
        UMBF_EXPORT block_iterator &operator++();
        UMBF_EXPORT block_iterator operator++(int);
        UMBF_EXPORT bool operator==(const block_iterator &other) const noexcept;
        bool operator!=(const block_iterator &other) const noexcept { return !(*this == other); }
        explicit operator bool() const noexcept { return _source != nullptr; }
        bool failed() const noexcept { return !_result.success(); }
        const acul::op_result &result() const noexcept { return _result; }

        // Reading a native block transfers ownership once, including across descriptor copies.
        UMBF_EXPORT bool read(u32 expected_signature, block *&block) const;
        UMBF_EXPORT acul::unique_ptr<block> read() const;

    private:
        friend UMBF_EXPORT acul::op_result create_read_descriptor(const read_descriptor &, const block_iterator &,
                                                                  read_descriptor &, u32);

        enum class error_policy
        {
            stop,
            skip
        };
        block *&native_block() const noexcept
        {
            auto *memory = static_cast<acul::fs::memory_file *>(_source->content.get());
            auto **slots = reinterpret_cast<block **>(memory->data() + _segment.offset);
            return slots[_block_index];
        }

        bool advance_segment();
        UMBF_EXPORT bool prepare_current();
        UMBF_EXPORT void set_end() noexcept;

        const read_descriptor *_source = nullptr;
        acul::span<const segment> _remaining{};
        error_policy _errors = error_policy::stop;
        u32 _next_index = 0u;
        segment _segment{};
        u32 _block_index = 0u;
        acul::shared_ptr<acul::bin_stream> _stream;
        payload_view _current;
        size_t _payload_begin = 0u;
        size_t _payload_end = 0u;
        acul::op_result _result = acul::make_op_success();
    };

    // Native slots are consumed once. Copies of the descriptor share the same slots.
    UMBF_EXPORT acul::op_result create_read_descriptor(const header &metadata, block_list &&blocks,
                                                       read_descriptor &rd);
    UMBF_EXPORT acul::op_result create_read_descriptor(const acul::path &path, read_descriptor &rd);
    // Borrowed encoded file. Keep bytes alive and immutable until all descriptors and views are released.
    UMBF_EXPORT acul::op_result create_read_descriptor(byte_view bytes, read_descriptor &rd);
    UMBF_EXPORT acul::op_result set_segment_table(read_descriptor &rd, const acul::vector<segment> &segments);
    UMBF_EXPORT acul::op_result read_segment(const read_descriptor &rd, const segment &segment,
                                             acul::vector<char> &dst);
    UMBF_EXPORT acul::op_result read_segment(const read_descriptor &rd, u32 segment_index, acul::vector<char> &dst);
    UMBF_EXPORT u32 calculate_checksum(const acul::vector<segment> &segments) noexcept;
    UMBF_EXPORT acul::op_result get_encoded_segment(const read_descriptor &view, const segment &segment,
                                                    byte_view &bytes);
    UMBF_EXPORT bool get_block_view(byte_view bytes, u32 count, u32 index, payload_view &block) noexcept;
    UMBF_EXPORT bool get_block_view(const segment_buffer &segment, u32 block_count, u32 block_index,
                                    payload_view &block) noexcept;
    UMBF_EXPORT acul::op_result read_block(const read_descriptor &rd, u32 segment_index, u32 block_index,
                                           acul::vector<char> &segment_data, payload_view &block);
    UMBF_EXPORT acul::op_result read_block(const read_descriptor &rd, u64 index, acul::vector<char> &segment_data,
                                           payload_view &block);
    UMBF_EXPORT void close_read_descriptor(read_descriptor &rd) noexcept;
    UMBF_EXPORT void close_write_descriptor(write_descriptor &wd) noexcept;
    UMBF_EXPORT acul::unique_ptr<block> get_block(const block_iterator &iterator);

    class library_registry
    {
    public:
        using iterator = acul::hashmap<acul::string, acul::shared_ptr<library>>::iterator;
        using const_iterator = acul::hashmap<acul::string, acul::shared_ptr<library>>::const_iterator;

        /**
         * @brief Get the asset libraries size
         */
        size_t size() const { return _libraries.size(); }

        acul::shared_ptr<library> operator[](const acul::string &name)
        {
            auto it = _libraries.find(name);
            if (it == _libraries.end()) return nullptr;
            return it->second;
        }

        acul::shared_ptr<library> operator[](const acul::string &name) const
        {
            auto it = _libraries.find(name);
            if (it == _libraries.end()) return nullptr;
            return it->second;
        }

        iterator begin() { return _libraries.begin(); }
        const_iterator begin() const { return _libraries.begin(); }
        const_iterator cbegin() const { return _libraries.cbegin(); }
        iterator end() { return _libraries.end(); }
        const_iterator end() const { return _libraries.end(); }
        const_iterator cend() const { return _libraries.cend(); }

        UMBF_EXPORT void init(const acul::path &path);

    private:
        acul::hashmap<acul::string, acul::shared_ptr<library>> _libraries;
    };

    namespace registry
    {
        struct block_stream
        {
            block *(*read)(acul::bin_stream &stream);
            void (*write)(acul::bin_stream &stream, block *block);
        };

        struct segment_codec
        {
            acul::op_result (*encode)(const segment_buffer &sg_buffer, u32 block_count, int compression,
                                      acul::vector<char> &dst);
            acul::op_result (*decode)(const char *data, u64 size, u32 block_count, acul::vector<char> &dst);
        };

        class resolver
        {
        public:
            virtual const block_stream *get_block_stream(u32 signature) = 0;
            virtual const segment_codec *get_segment_codec(u32 signature) = 0;
        };

        class hashmap_resolver final : public resolver
        {
        public:
            acul::hashmap<u32, const block_stream *> block_streams;
            acul::hashmap<u32, const segment_codec *> segment_codecs;

            virtual const block_stream *get_block_stream(u32 signature) override
            {
                auto it = block_streams.find(signature);
                return it == block_streams.end() ? nullptr : it->second;
            }

            virtual const segment_codec *get_segment_codec(u32 signature) override
            {
                auto it = segment_codecs.find(signature);
                return it == segment_codecs.end() ? nullptr : it->second;
            }
        };

        extern UMBF_EXPORT registry::resolver *resolver;
        extern UMBF_EXPORT const block_stream target;
        extern UMBF_EXPORT const block_stream library;
        extern UMBF_EXPORT const segment_codec segment_compress_codec;
    } // namespace registry

    inline void insert_default_block_streams(registry::hashmap_resolver &resolver)
    {
        resolver.block_streams[sign_block::target] = &registry::target;
        resolver.block_streams[sign_block::library] = &registry::library;
    }

    inline void insert_default_segment_codecs(registry::hashmap_resolver &resolver)
    {
        resolver.segment_codecs[UMBF_SEGMENT_COMPRESSED] = &registry::segment_compress_codec;
    }

    UMBF_EXPORT bool write_block_to_stream(acul::bin_stream &stream, const block &block);
    UMBF_EXPORT bool read_block_from_stream(acul::bin_stream &stream, acul::unique_ptr<block> &block);

    inline u32 add_raw_block(write_descriptor &wd, const void *data, u64 size, segment_writer *segment = nullptr,
                             u32 tag = 0u)
    {
        return add_payload(wd, sign_block::raw, data, size, segment, tag);
    }

    UMBF_EXPORT bool add_block(write_descriptor &wd, block *block, segment_writer *segment = nullptr);
} // namespace umbf

namespace acul
{
    template <>
    inline bin_stream &bin_stream::write(const umbf::segment &segment)
    {
        return write(segment.offset)
            .write(segment.size)
            .write(segment.block_count)
            .write(segment.signature)
            .write(segment.checksum);
    }

    template <>
    inline bin_stream &bin_stream::read(umbf::segment &segment)
    {
        return read(segment.offset)
            .read(segment.size)
            .read(segment.block_count)
            .read(segment.signature)
            .read(segment.checksum);
    }

    template <>
    bin_stream &bin_stream::write(const umbf::library::node &node);

    template <>
    bin_stream &bin_stream::read(umbf::library::node &node);
} // namespace acul
