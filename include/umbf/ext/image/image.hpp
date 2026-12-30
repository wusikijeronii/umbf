
#pragma once

#include <acul/enum.hpp>
#include <acul/memory/shared_ptr.hpp>
#include <acul/string/utils.hpp>
#include <acul/vector.hpp>
#include <amal/rect.hpp>
#include <umbf/symbol_export.h>
#include <umbf/umbf.hpp>

namespace umbf
{
    namespace sign_block
    {
        namespace format
        {
            enum : u32
            {
                image = 0x0A5B6E8F,
            };
        }

        enum : u32
        {
            image = 0x7684573F,
            image_cube = 0xC858FA29,
            image_layer_composition = 0xD4BA923E,
            images_list = 0xB1E7C51A,
            atlas = 0xA3903A92,
        };
    } // namespace sign_block

    struct image_type_scope
    {
        enum enum_type : u8
        {
            none,
            uint,
            sfloat,
        };
    };

    using image_type = image_type_scope::enum_type;

    struct image_format
    {
        image_type type;
        u8 bytes_per_channel;

        constexpr bool operator==(const image_format &rhs) const
        {
            return type == rhs.type && bytes_per_channel == rhs.bytes_per_channel;
        }

#if !(defined(__cpp_impl_three_way_comparison) && __cpp_impl_three_way_comparison >= 201907)
        constexpr bool operator!=(const image_format &rhs) const { return !(*this == rhs); }
#endif
    };

    // Represents a 2D image asset block.
    struct image2d : block
    {
    public:
        u32 width;                           //< Width of the image in pixels.
        u32 height;                          //< Height of the image in pixels.
        acul::vector<acul::string> channels; //< Names of the channels (e.g., "Red", "Green", "Blue").
        image_format format;                 //< Format of the image data.
        void *pixels = nullptr;              //< Pointer to the raw pixel data.

        /**
         * @brief Calculates the size of the image in bytes.
         *
         * This function computes the total size of the image based on its dimensions,
         * channel count, and bytes per channel.
         *
         * @return The total size of the image in bytes.
         */
        size_t size() const { return static_cast<size_t>(width) * height * format.bytes_per_channel * channels.size(); }

        void release_pixels() noexcept
        {
            if (pixels) acul::release(pixels);
            pixels = nullptr;
        }

        u32 signature() const noexcept override { return sign_block::image; }

        /**
         * @brief Returns the signature of the block.
         *
         * Provides a unique signature for the `Image2D` block type to distinguish it
         * from other types of asset blocks.
         *
         * @return The signature of the block.
         */
    };

    // Mip-major, tightly packed rows and faces in +X, -X, +Y, -Y, +Z, -Z order.
    // Face coordinates follow the Vulkan cube map convention.
    struct image_cube final : block
    {
        u32 face_size = 0;
        u32 mip_count = 0;
        acul::vector<acul::string> channels;
        image_format format{};
        acul::vector<u8> pixels;

        UMBF_EXPORT size_t pixel_byte_count() const;
        u32 signature() const noexcept override { return sign_block::image_cube; }
    };

    struct image_layer
    {
        acul::string name;
        // File-local index into sg_table. Zero denotes an unbound in-memory layer.
        u32 segment_index = 0;
        bool operator==(const image_layer &) const = default;
    };

    // Display order is independent of segment order. The first entry is the default.
    struct image_layer_composition final : block
    {
        acul::vector<image_layer> layers;

        u32 signature() const noexcept override { return sign_block::image_layer_composition; }
    };

    enum class layer_directory_status { absent, ready, invalid };

    // Standalone UMIA stores its directory in segment zero. Keep rd open for
    // repeated lookups. The caller owns the returned pixels (release_pixels).
    UMBF_EXPORT layer_directory_status read_image_composition(const read_descriptor &rd, image_layer_composition &out);
    UMBF_EXPORT acul::unique_ptr<image2d> read_image_layer(const read_descriptor &rd, const image_layer &layer);

    struct image_list final : block
    {
        acul::vector<resource_range> images;

        u32 signature() const noexcept override { return sign_block::images_list; }
    };

    struct atlas : block
    {
        acul::vector<amal::irect> pack_data; //< Data about the placement of images within the atlas.
        i16 padding;                         //< Padding between images in the atlas.

        u32 signature() const noexcept override { return sign_block::atlas; }

        /**
         * @brief Returns the signature of the atlas block.
         *
         * Provides a unique signature for the `Atlas` block type to distinguish it
         * from other types of asset blocks, including `Image2D`.
         *
         * @return The signature of the block.
         */
    };

    namespace registry
    {
        extern UMBF_EXPORT const block_stream image;
        extern UMBF_EXPORT const block_stream image_cube;
        extern UMBF_EXPORT const block_stream image_atlas;
        extern UMBF_EXPORT const block_stream image_layer_composition;
        extern UMBF_EXPORT const block_stream image_list;
        extern UMBF_EXPORT const segment_codec segment_image_codec;
    } // namespace registry

    inline void insert_image_streams(registry::hashmap_resolver &resolver)
    {
        resolver.block_streams[sign_block::image_cube] = &registry::image_cube;
        resolver.block_streams[sign_block::image] = &registry::image;
        resolver.block_streams[sign_block::image_layer_composition] = &registry::image_layer_composition;
        resolver.block_streams[sign_block::images_list] = &registry::image_list;
        resolver.block_streams[sign_block::atlas] = &registry::image_atlas;
    }

    inline void insert_image_codecs(registry::hashmap_resolver &resolver)
    {
        resolver.segment_codecs[UMBF_SEGMENT_COMPRESSED_IMAGE] = &registry::segment_image_codec;
    }
} // namespace umbf

namespace acul
{
    inline string to_string(umbf::image_type type)
    {
        switch (type)
        {
            case umbf::image_type::uint:
                return "uint";
            case umbf::image_type::sfloat:
                return "sfloat";
            default:
                return "unknown";
        }
    }

    inline string to_string(umbf::image_format format)
    {
        return acul::format("%dbit %s", format.bytes_per_channel * 8, to_string(format.type).c_str());
    }
} // namespace acul
