#include <umbf/ext/material/material.hpp>
#include <cmath>

namespace umbf::registry
{
    namespace
    {
        void validate_coverage(const Material &m)
        {
            if ((m.alpha_mode != AlphaMode::opaque && m.alpha_mode != AlphaMode::mask) ||
                !(m.opacity >= 0.0f && m.opacity <= 1.0f && m.alpha_cutoff >= 0.0f && m.alpha_cutoff <= 1.0f))
                throw acul::runtime_error("Invalid PBR material coverage");
        }

        void validate_coat(const Material &m)
        {
            if (!(m.coat_weight >= 0 && m.coat_weight <= 1 && m.coat_roughness >= 0 && m.coat_roughness <= 1))
                throw acul::runtime_error("Invalid PBR clearcoat parameters");
        }

        void validate_sheen(const Material &m)
        {
            for (float v : {m.sheen_color.x, m.sheen_color.y, m.sheen_color.z, m.sheen_roughness})
                if (!(v >= 0 && v <= 1)) throw acul::runtime_error("Invalid PBR sheen parameters");
        }

        void validate_water(const Material &m)
        {
            if (!(m.water_frequency >= 0.0f) || !std::isfinite(m.water_frequency))
                throw acul::runtime_error("Invalid water wave frequency");
        }

        void write_material(acul::bin_stream &stream, umbf::Block *block)
        {
            const auto &m = *static_cast<const Material *>(block);
            validate_coverage(m);
            validate_coat(m);
            validate_sheen(m);
            validate_water(m);
            stream.write(m.albedo).write(u8{5});
            stream.write(m.metallic).write(m.roughness).write(m.normal_scale).write(m.occlusion_strength)
                .write(m.emission).write(m.metallic_roughness_texture).write(m.normal_texture)
                .write(m.emission_texture).write(m.occlusion_texture)
                .write(m.alpha_mode).write(m.opacity).write(m.alpha_cutoff).write(m.coat_weight).write(m.coat_roughness)
                .write(m.sheen_color).write(m.sheen_roughness).write(m.water_frequency);
        }

        umbf::Block *read_material(acul::bin_stream &stream)
        {
            auto m = acul::make_unique<Material>();
            stream.read(m->albedo);
            // The original payload ended with the albedo node. The stream is bounded to this block.
            if (stream.pos() != stream.size())
            {
                u8 version = 0;
                stream.read(version);
                if (version < 1 || version > 5) throw acul::runtime_error("Unsupported PBR material version");
                stream.read(m->metallic).read(m->roughness).read(m->normal_scale).read(m->occlusion_strength)
                    .read(m->emission).read(m->metallic_roughness_texture).read(m->normal_texture)
                    .read(m->emission_texture).read(m->occlusion_texture);
                if (version >= 2)
                {
                    stream.read(m->alpha_mode).read(m->opacity).read(m->alpha_cutoff);
                    validate_coverage(*m);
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
            }
            else if (m->albedo.textured)
                m->albedo.rgb = amal::vec3{1.0f}; // Legacy textured shaders used the sampled color directly.
            return m.release();
        }

        void write_material_info(acul::bin_stream &stream, umbf::Block *block)
        {
            auto *material = static_cast<MaterialBinding *>(block);
            stream.write(material->id).write(material->name).write(static_cast<u32>(material->assignments.size()));
            if (!material->assignments.empty())
                stream.write(material->assignments.data(), material->assignments.size());
        }

        umbf::Block *read_material_info(acul::bin_stream &stream)
        {
            auto *block = acul::alloc<MaterialBinding>();
            u32 count = 0u;
            stream.read(block->id).read(block->name).read(count);
            block->assignments.resize(count);
            if (count != 0u) stream.read(block->assignments.data(), count);
            return block;
        }

        void write_material_range(acul::bin_stream &stream, umbf::Block *block)
        {
            auto *range = static_cast<MaterialRange *>(block);
            stream.write(range->mat_id).write(static_cast<u32>(range->faces.size()));
            if (!range->faces.empty()) stream.write(range->faces.data(), range->faces.size());
        }

        umbf::Block *read_material_range(acul::bin_stream &stream)
        {
            auto *block = acul::alloc<MaterialRange>();
            u32 count = 0u;
            stream.read(block->mat_id).read(count);
            block->faces.resize(count);
            if (count != 0u) stream.read(block->faces.data(), count);
            return block;
        }

        void write_material_list(acul::bin_stream &stream, umbf::Block *block)
        {
            const auto &materials = static_cast<MaterialList *>(block)->materials;
            if (materials.size() > UINT32_MAX) throw acul::runtime_error("Too many materials");
            stream.write(static_cast<u32>(materials.size()));
            for (const auto &entry : materials)
                stream.write(entry.header.vendor_sign)
                    .write(entry.header.vendor_version)
                    .write(entry.header.spec_version)
                    .write(entry.header.type_sign)
                    .write(entry.blocks.first_block)
                    .write(entry.blocks.block_count);
        }

        umbf::Block *read_material_list(acul::bin_stream &stream)
        {
            auto *list = acul::alloc<MaterialList>();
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

    const BlockStream material{read_material, write_material};
    const BlockStream material_info{read_material_info, write_material_info};
    const BlockStream material_range{read_material_range, write_material_range};
    const BlockStream material_list{read_material_list, write_material_list};
} // namespace umbf::registry

namespace acul
{
    template <>
    bin_stream &bin_stream::read(umbf::MaterialNode &dst)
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
    void insert_material_streams(registry::HashResolver &resolver)
    {
        resolver.block_streams[sign_block::material] = &registry::material;
        resolver.block_streams[sign_block::material_info] = &registry::material_info;
        resolver.block_streams[sign_block::material_range] = &registry::material_range;
        resolver.block_streams[sign_block::materials_list] = &registry::material_list;
    }
} // namespace umbf
