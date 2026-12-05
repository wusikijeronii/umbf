#pragma once

#include <umbf/umbf.hpp>
#include <utility>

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

    struct MaterialNode
    {
        amal::vec3 rgb;
        bool textured = false;
        i16 texture_id = -1;
    };

    enum class AlphaMode : u8 { opaque, mask };

    /** Material properties only. Embedded textures live in a following images-list file. */
    struct Material final : Block
    {
        MaterialNode albedo{{1.0f, 1.0f, 1.0f}};
        f32 metallic = 0.0f;
        f32 roughness = 1.0f;
        f32 normal_scale = 1.0f;
        f32 occlusion_strength = 1.0f;
        amal::vec3 emission{0.0f};
        // Indices into the scene image list. Metallic and roughness use B and G respectively.
        i32 metallic_roughness_texture = -1;
        i32 normal_texture = -1;
        i32 emission_texture = -1;
        i32 occlusion_texture = -1;

        AlphaMode alpha_mode = AlphaMode::opaque;
        f32 opacity = 1.0f;
        f32 alpha_cutoff = 0.5f;
        f32 coat_weight = 0.0f;
        f32 coat_roughness = 0.1f;
        amal::vec3 sheen_color{0};
        f32 sheen_roughness = 0.5f;
        // Positive values enable a deep water surface, with one base wavelength per UV period.
        f32 water_frequency = 0.0f;

        u32 signature() const noexcept override { return sign_block::material; }
    };

    struct MaterialBinding : Block
    {
        u64 id = 0u;
        acul::string name;
        acul::vector<u64> assignments;

        MaterialBinding() = default;
        MaterialBinding(u64 id, const acul::string &name, acul::vector<u64> assignments = {})
            : id(id), name(name), assignments(std::move(assignments))
        {
        }

        u32 signature() const noexcept override { return sign_block::material_info; }
    };

    struct MaterialRange : Block
    {
        u64 mat_id;
        acul::vector<u32> faces;

        u32 signature() const noexcept override { return sign_block::material_range; }
    };

    struct MaterialList final : Block
    {
        acul::vector<ResourceRange> materials;

        u32 signature() const noexcept override { return sign_block::materials_list; }
    };

    namespace registry
    {
        extern UMBF_EXPORT const BlockStream material;
        extern UMBF_EXPORT const BlockStream material_info;
        extern UMBF_EXPORT const BlockStream material_range;
        extern UMBF_EXPORT const BlockStream material_list;
    } // namespace registry

    UMBF_EXPORT void insert_material_streams(registry::HashResolver &resolver);
} // namespace umbf

namespace acul
{
    template <>
    inline bin_stream &bin_stream::write(const umbf::MaterialNode &src)
    {
        const u16 data = src.textured ? ((1u << 15u) | (static_cast<u16>(src.texture_id) & 0x7FFFu)) : 0u;
        return write(src.rgb).write(data);
    }

    template <>
    bin_stream &bin_stream::read(umbf::MaterialNode &dst);
} // namespace acul
