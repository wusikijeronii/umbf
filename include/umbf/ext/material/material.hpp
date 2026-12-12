#pragma once

#include <acul/utility.hpp>
#include <umbf/umbf.hpp>

namespace umbf
{
    namespace sign_block
    {
        namespace format
        {
            enum : u32
            {
                material = 0x7A76D019,
            };
        }

        enum : u32
        {
            material = 0xA8D0C51E,
            material_range = 0xC441E54D,
            material_info = 0x6112A229,
            materials_list = 0x7D70D2A8,
        };
    } // namespace sign_block

    struct material_node
    {
        amal::vec3 rgb;
        bool textured = false;
        i16 texture_id = -1;
    };

    /** Material properties only. Embedded textures live in a following images-list file. */
    struct material final : block
    {
        material_node albedo;

        u32 signature() const noexcept override { return sign_block::material; }
    };

    struct material_binding : block
    {
        u64 id = 0u;
        acul::string name;
        acul::vector<u64> assignments;

        material_binding() = default;
        material_binding(u64 id, const acul::string &name, acul::vector<u64> assignments = {})
            : id(id), name(name), assignments(acul::move(assignments))
        {
        }

        u32 signature() const noexcept override { return sign_block::material_info; }
    };

    struct material_range : block
    {
        u64 mat_id;
        acul::vector<u32> faces;

        u32 signature() const noexcept override { return sign_block::material_range; }
    };

    struct material_list final : block
    {
        acul::vector<resource_range> materials;

        u32 signature() const noexcept override { return sign_block::materials_list; }
    };

    namespace registry
    {
        extern UMBF_EXPORT const block_stream material;
        extern UMBF_EXPORT const block_stream material_info;
        extern UMBF_EXPORT const block_stream material_range;
        extern UMBF_EXPORT const block_stream material_list;
    } // namespace registry

    UMBF_EXPORT void insert_material_streams(registry::hashmap_resolver &resolver);
} // namespace umbf

namespace acul
{
    template <>
    inline bin_stream &bin_stream::write(const umbf::material_node &src)
    {
        const u16 data = src.textured ? ((1u << 15u) | (static_cast<u16>(src.texture_id) & 0x7FFFu)) : 0u;
        return write(src.rgb).write(data);
    }

    template <>
    bin_stream &bin_stream::read(umbf::material_node &dst);
} // namespace acul
