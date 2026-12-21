#include <umbf/ext/material/material.hpp>
#include <cmath>

namespace umbf::registry
{
    namespace
    {
        void validate_coverage(const struct material &m)
        {
            for (float v : {m.absorption.x, m.absorption.y, m.absorption.z})
                if (!(v >= 0 && std::isfinite(v))) throw acul::runtime_error("Invalid PBR absorption");
            if ((m.alpha_mode != alpha_mode::opaque && m.alpha_mode != alpha_mode::mask) ||
                !(m.transmission >= 0 && m.transmission <= 1 && m.opacity >= 0.0f && m.opacity <= 1.0f &&
                  m.alpha_cutoff >= 0.0f && m.alpha_cutoff <= 1.0f))
                throw acul::runtime_error("Invalid PBR material coverage");
        }

        void validate_coat(const struct material &m)
        {
            if (!(m.coat_weight >= 0 && m.coat_weight <= 1 && m.coat_roughness >= 0 && m.coat_roughness <= 1))
                throw acul::runtime_error("Invalid PBR clearcoat parameters");
        }

        void validate_sheen(const struct material &m)
        {
            for (float v : {m.sheen_color.x, m.sheen_color.y, m.sheen_color.z, m.sheen_roughness})
                if (!(v >= 0 && v <= 1)) throw acul::runtime_error("Invalid PBR sheen parameters");
        }

        void validate_water(const struct material &m)
        {
            if (!(m.water_frequency >= 0.0f) || !std::isfinite(m.water_frequency))
                throw acul::runtime_error("Invalid water wave frequency");
        }

        void validate_fresnel(const struct material &m)
        {
            if (!(m.ior >= 1 && std::isfinite(m.ior)) || m.complex_ior > 1)
                throw acul::runtime_error("Invalid PBR IOR");
            for (float v : {m.specular_weight, m.specular_color.x, m.specular_color.y, m.specular_color.z,
                            m.metallic_edge_tint.x, m.metallic_edge_tint.y, m.metallic_edge_tint.z})
                if (!(v >= 0 && v <= 1)) throw acul::runtime_error("Invalid PBR Fresnel weight or tint");
            for (float v : {m.eta.x, m.eta.y, m.eta.z, m.kappa.x, m.kappa.y, m.kappa.z})
                if (!(v >= 0 && std::isfinite(v))) throw acul::runtime_error("Invalid PBR complex IOR");
        }

        void validate_subsurface(const struct material &m)
        {
            if (!(m.subsurface_scale_mm >= 0 && std::isfinite(m.subsurface_scale_mm)))
                throw acul::runtime_error("Invalid subsurface scale");
            for (float v : {m.subsurface_weight, m.subsurface_radius.x, m.subsurface_radius.y, m.subsurface_radius.z})
                if (!(v >= 0 && v <= 1)) throw acul::runtime_error("Invalid subsurface weight or radius");
        }

        void write_material(acul::bin_stream &stream, struct block *block)
        {
            const auto &m = *static_cast<const struct material *>(block);
            validate_coverage(m);
            validate_coat(m);
            validate_sheen(m);
            validate_water(m);
            validate_fresnel(m);
            validate_subsurface(m);
            stream.write(m.albedo).write(u8{9});
            stream.write(m.metallic).write(m.roughness).write(m.normal_scale).write(m.occlusion_strength)
                .write(m.emission).write(m.metallic_roughness_texture).write(m.normal_texture)
                .write(m.emission_texture).write(m.occlusion_texture)
                .write(m.alpha_mode).write(m.opacity).write(m.alpha_cutoff).write(m.coat_weight).write(m.coat_roughness)
                .write(m.sheen_color).write(m.sheen_roughness).write(m.water_frequency);
            stream.write(m.ior).write(m.specular_weight).write(m.specular_color).write(m.metallic_edge_tint)
                .write(m.complex_ior).write(m.eta).write(m.kappa);
            stream.write(m.subsurface_weight).write(m.subsurface_scale_mm).write(m.subsurface_radius).write(m.transmission);
            stream.write(m.absorption);
        }

        block *read_material(acul::bin_stream &stream)
        {
            auto m = acul::make_unique<struct material>();
            stream.read(m->albedo);
            // The original payload ended with the albedo node. The stream is bounded to this block.
            if (stream.pos() != stream.size())
            {
                u8 version = 0;
                stream.read(version);
                if (version < 1 || version > 9) throw acul::runtime_error("Unsupported PBR material version");
                stream.read(m->metallic).read(m->roughness).read(m->normal_scale).read(m->occlusion_strength)
                    .read(m->emission).read(m->metallic_roughness_texture).read(m->normal_texture)
                    .read(m->emission_texture).read(m->occlusion_texture);
                if (version >= 2)
                {
                    stream.read(m->alpha_mode).read(m->opacity).read(m->alpha_cutoff);
                }
                if (version >= 3)
                {
                    stream.read(m->coat_weight).read(m->coat_roughness);
                    validate_coat(*m);
                }
                if (version >= 4)
                {
                    stream.read(m->sheen_color).read(m->sheen_roughness);
                    validate_sheen(*m);
                }
                if (version >= 5)
                {
                    stream.read(m->water_frequency);
                    validate_water(*m);
                }
                if (version >= 6)
                {
                    stream.read(m->ior).read(m->specular_weight).read(m->specular_color).read(m->metallic_edge_tint)
                        .read(m->complex_ior).read(m->eta).read(m->kappa);
                    validate_fresnel(*m);
                }
                if (version >= 7)
                {
                    stream.read(m->subsurface_weight).read(m->subsurface_scale_mm).read(m->subsurface_radius);
                    validate_subsurface(*m);
                }
                if (version >= 8) stream.read(m->transmission);
                if (version >= 9) stream.read(m->absorption);
                validate_coverage(*m);
            }
            else if (m->albedo.textured)
                m->albedo.rgb = amal::vec3{1.0f}; // Legacy textured shaders used the sampled color directly.
            return m.release();
        }

        void write_material_info(acul::bin_stream &stream, struct block *block)
        {
            auto *material = static_cast<material_binding *>(block);
            stream.write(material->id).write(material->name).write(static_cast<u32>(material->assignments.size()));
            if (!material->assignments.empty())
                stream.write(material->assignments.data(), material->assignments.size());
        }

        block *read_material_info(acul::bin_stream &stream)
        {
            auto *block = acul::alloc<material_binding>();
            u32 count = 0u;
            stream.read(block->id).read(block->name).read(count);
            block->assignments.resize(count);
            if (count != 0u) stream.read(block->assignments.data(), count);
            return block;
        }

        void write_material_range(acul::bin_stream &stream, struct block *block)
        {
            auto *range = static_cast<struct material_range *>(block);
            stream.write(range->mat_id).write(static_cast<u32>(range->faces.size()));
            if (!range->faces.empty()) stream.write(range->faces.data(), range->faces.size());
        }

        block *read_material_range(acul::bin_stream &stream)
        {
            auto *block = acul::alloc<struct material_range>();
            u32 count = 0u;
            stream.read(block->mat_id).read(count);
            block->faces.resize(count);
            if (count != 0u) stream.read(block->faces.data(), count);
            return block;
        }

        void write_material_list(acul::bin_stream &stream, struct block *block)
        {
            const auto &materials = static_cast<struct material_list *>(block)->materials;
            if (materials.size() > UINT32_MAX) throw acul::runtime_error("too many materials");
            stream.write(static_cast<u32>(materials.size()));
            for (const auto &entry : materials)
                stream.write(entry.header.vendor_sign)
                    .write(entry.header.vendor_version)
                    .write(entry.header.spec_version)
                    .write(entry.header.type_sign)
                    .write(entry.blocks.first_block)
                    .write(entry.blocks.block_count);
        }

        block *read_material_list(acul::bin_stream &stream)
        {
            auto *list = acul::alloc<struct material_list>();
            u32 count = 0u;
            stream.read(count);
            list->materials.resize(count);
            for (auto &entry : list->materials)
                stream.read(entry.header.vendor_sign)
                    .read(entry.header.vendor_version)
                    .read(entry.header.spec_version)
                    .read(entry.header.type_sign)
                    .read(entry.blocks.first_block)
                    .read(entry.blocks.block_count);
            return list;
        }
    } // namespace

    const block_stream material{read_material, write_material};
    const block_stream material_info{read_material_info, write_material_info};
    const block_stream material_range{read_material_range, write_material_range};
    const block_stream material_list{read_material_list, write_material_list};
} // namespace umbf::registry

namespace acul
{
    template <>
    bin_stream &bin_stream::read(umbf::material_node &dst)
    {
        u16 data = 0u;
        read(dst.rgb).read(data);
        dst.textured = data >> 15u;
        dst.texture_id = dst.textured ? static_cast<i16>(data & 0x7FFFu) : -1;
        return *this;
    }
} // namespace acul

namespace umbf
{
    void insert_material_streams(registry::hashmap_resolver &resolver)
    {
        resolver.block_streams[sign_block::material] = &registry::material;
        resolver.block_streams[sign_block::material_info] = &registry::material_info;
        resolver.block_streams[sign_block::material_range] = &registry::material_range;
        resolver.block_streams[sign_block::materials_list] = &registry::material_list;
    }
} // namespace umbf
