#include <umbf/ext/material/material.hpp>
#include <limits>

int main()
{
    umbf::material material;
    material.albedo = {{0.1f, 0.2f, 0.3f}, true, 9};
    material.metallic = 0.25f;
    material.roughness = 0.5f;
    material.normal_scale = 0.75f;
    material.occlusion_strength = 0.6f;
    material.emission = {2.0f, 3.0f, 4.0f};
    material.metallic_roughness_texture = 2;
    material.normal_texture = 1;
    material.emission_texture = 3;
    material.occlusion_texture = 2;

    material.alpha_mode = umbf::alpha_mode::mask;
    material.opacity = 0.75f;
    material.alpha_cutoff = 0.375f;

    acul::bin_stream legacy;
    legacy.write(material.albedo);
    auto read = [](acul::bin_stream &bytes) {
        bytes.pos(0);
        return acul::unique_ptr<umbf::material>(
            static_cast<umbf::material *>(umbf::registry::material.read(bytes)));
    };
    auto old = read(legacy);
    if (!old->albedo.textured || old->albedo.texture_id != 9 || old->metallic != 0.0f ||
        old->roughness != 1.0f || old->metallic_roughness_texture != -1 || old->normal_texture != -1)
        return 1;

    auto opaque_defaults = [](const umbf::material &m) {
        return m.alpha_mode == umbf::alpha_mode::opaque && m.opacity == 1.0f && m.alpha_cutoff == 0.5f;
    };
    if (!opaque_defaults(*old)) return 4;
    acul::bin_stream v1;
    v1.write(material.albedo).write(u8{1}).write(material.metallic).write(material.roughness)
      .write(material.normal_scale).write(material.occlusion_strength).write(material.emission)
      .write(material.metallic_roughness_texture).write(material.normal_texture)
      .write(material.emission_texture).write(material.occlusion_texture);
    auto previous = read(v1);
    if (!opaque_defaults(*previous) || previous->albedo.rgb != material.albedo.rgb) return 5;

    acul::bin_stream v2;
    v2.write(material.albedo).write(u8{2}).write(material.metallic).write(material.roughness)
      .write(material.normal_scale).write(material.occlusion_strength).write(material.emission)
      .write(material.metallic_roughness_texture).write(material.normal_texture)
      .write(material.emission_texture).write(material.occlusion_texture).write(material.alpha_mode)
      .write(material.opacity).write(material.alpha_cutoff);
    if (read(v2)->coat_weight != 0 || previous->coat_weight != 0 || old->coat_weight != 0) return 7;
    material.coat_weight = 0.75f;
    material.coat_roughness = 0.19f;
    material.sheen_color = {0.1f, 0.4f, 0.9f};
    material.sheen_roughness = 0.64f;
    material.water_frequency = 2.4f;
    acul::bin_stream v5;
    v5.write(material.albedo).write(u8{5}).write(material.metallic).write(material.roughness)
      .write(material.normal_scale).write(material.occlusion_strength).write(material.emission)
      .write(material.metallic_roughness_texture).write(material.normal_texture)
      .write(material.emission_texture).write(material.occlusion_texture).write(material.alpha_mode)
      .write(material.opacity).write(material.alpha_cutoff).write(material.coat_weight).write(material.coat_roughness)
      .write(material.sheen_color).write(material.sheen_roughness).write(material.water_frequency);
    auto water = read(v5);
    if (water->water_frequency != material.water_frequency || water->ior != 1.5f || water->specular_weight != 1 ||
        water->specular_color != amal::vec3{1} || water->metallic_edge_tint != amal::vec3{1} || water->complex_ior)
        return 14;
    material.ior = 2.4f;
    material.specular_weight = 0.6f;
    material.specular_color = {1, 0.8f, 0.6f};
    material.metallic_edge_tint = {0.5f, 1, 0.9f};
    material.complex_ior = 1;
    material.eta = {0.2f, 0.4f, 1};
    material.kappa = {3, 2, 1};
    acul::bin_stream v6;
    v6.write(material.albedo).write(u8{6}).write(material.metallic).write(material.roughness)
      .write(material.normal_scale).write(material.occlusion_strength).write(material.emission)
      .write(material.metallic_roughness_texture).write(material.normal_texture)
      .write(material.emission_texture).write(material.occlusion_texture).write(material.alpha_mode)
      .write(material.opacity).write(material.alpha_cutoff).write(material.coat_weight).write(material.coat_roughness)
      .write(material.sheen_color).write(material.sheen_roughness).write(material.water_frequency);
    v6.write(material.ior).write(material.specular_weight).write(material.specular_color)
      .write(material.metallic_edge_tint).write(material.complex_ior).write(material.eta).write(material.kappa);
    auto conductor = read(v6);
    if (conductor->kappa != material.kappa || conductor->subsurface_weight != 0) return 16;

    material.subsurface_weight = 0.8f;
    material.subsurface_scale_mm = 12;
    material.subsurface_radius = {1, 0.6f, 0.25f};
    material.transmission = 0.625f;
    material.absorption = {0, 0.5f, 4};
    material.anisotropy = 0.8f;
    material.anisotropy_rotation = -1.25f;
    material.specular_texture = 13;
    material.uv[2] = {4,8,-0.5f,0.25f};
    material.layers.push_back({78, umbf::layer_mode::mix});
    material.layers.push_back({23, umbf::layer_mode::detail, 0.6f, umbf::layer_normal, {2,3,0,1}, 5});
    auto rejected = [&] {
        acul::bin_stream bytes;
        try { umbf::registry::material.write(bytes, &material); }
        catch (const std::exception &) { return true; }
        return false;
    };
    material.layers[0].strength = 1.5f;
    if (!rejected()) return 31;
    material.layers[0].strength = 1;
    material.layers[0].mask_uv.x = std::numeric_limits<float>::quiet_NaN();
    if (!rejected()) return 32;
    material.layers[0].mask_uv.x = 1;
    material.surface.select(umbf::scalar_input::roughness, umbf::component::alpha);
    material.surface.select(umbf::scalar_input::mask, umbf::component::blue);
    material.extra_textures[0] = 14;
    material.extra_textures[5] = 15;
    material.uv[11] = {4,2,1,0};
    acul::bin_stream current;
    umbf::registry::material.write(current, &material);
    auto loaded = read(current);
    if (loaded->surface.components != (14u | (2u << 16)) || loaded->extra_textures[0] != 14 ||
        loaded->extra_textures[5] != 15 || loaded->uv[11] != material.uv[11]) return 33;
    auto hair = umbf::material{};
    hair.surface.model = umbf::shading_model::hair;
    hair.surface.hair_bounds = {2,3,4,10};
    acul::bin_stream cards;
    umbf::registry::material.write(cards, &hair);
    auto restored = read(cards);
    if (restored->surface.model != hair.surface.model || restored->surface.hair_bounds != hair.surface.hair_bounds)
        return 34;
    if (loaded->specular_texture != 13 || loaded->uv[2] != material.uv[2] || loaded->layers.size() != 2 ||
        loaded->layers[0].material_id != 78 || loaded->layers[1].material_id != 23 ||
        loaded->layers[1].mode != umbf::layer_mode::detail || loaded->layers[1].strength != 0.6f ||
        loaded->layers[1].mask_texture != 5 || loaded->layers[1].mask_uv != material.layers[1].mask_uv ||
        loaded->layers[1].channels != umbf::layer_normal) return 30;
    if (loaded->albedo.rgb != material.albedo.rgb || loaded->metallic != material.metallic ||
        loaded->roughness != material.roughness || loaded->normal_scale != material.normal_scale ||
        loaded->occlusion_strength != material.occlusion_strength || loaded->emission != material.emission ||
        loaded->metallic_roughness_texture != 2 || loaded->normal_texture != 1 ||
        loaded->emission_texture != 3 || loaded->occlusion_texture != 2)
        return 2;
    if (loaded->alpha_mode != material.alpha_mode || loaded->opacity != material.opacity ||
        loaded->alpha_cutoff != material.alpha_cutoff) return 6;
    if (loaded->coat_weight != material.coat_weight || loaded->coat_roughness != material.coat_roughness) return 8;
    if (loaded->sheen_color != material.sheen_color || loaded->sheen_roughness != material.sheen_roughness || old->sheen_color != amal::vec3{0}) return 9;
    if (loaded->water_frequency != material.water_frequency || old->water_frequency != 0.f) return 10;
    if (loaded->ior != material.ior || loaded->specular_weight != material.specular_weight ||
        loaded->specular_color != material.specular_color || loaded->metallic_edge_tint != material.metallic_edge_tint ||
        loaded->complex_ior != 1 || loaded->eta != material.eta || loaded->kappa != material.kappa) return 11;
    if (previous->ior != 1.5f || previous->specular_weight != 1 || previous->complex_ior != 0) return 12;
    if (loaded->subsurface_weight != material.subsurface_weight ||
        loaded->subsurface_scale_mm != material.subsurface_scale_mm ||
        loaded->subsurface_radius != material.subsurface_radius || previous->subsurface_weight != 0) return 17;
    if (loaded->transmission != material.transmission || previous->transmission != 0) return 18;
    if (loaded->absorption != material.absorption || previous->absorption != amal::vec3(0)) return 20;
    if (loaded->anisotropy != material.anisotropy || loaded->anisotropy_rotation != material.anisotropy_rotation ||
        previous->anisotropy != 0 || previous->anisotropy_rotation != 0) return 22;
    for (auto mode : {umbf::alpha_mode::soft_mask, umbf::alpha_mode::blend})
    {
        auto card = material;
        card.transmission = 0;
        card.opacity = 1;
        card.alpha_mode = mode;
        acul::bin_stream bytes;
        umbf::registry::material.write(bytes, &card);
        auto restored = read(bytes);
        if (restored->alpha_mode != mode || restored->opacity != 1 || restored->alpha_cutoff != card.alpha_cutoff)
            return 24;
    }
    material.anisotropy = 1.1f;
    try
    {
        acul::bin_stream bad;
        umbf::registry::material.write(bad, &material);
        return 23;
    }
    catch (const acul::runtime_error &) {}
    material.anisotropy = 0;
    material.absorption.x = -1;
    try
    {
        acul::bin_stream invalid;
        umbf::registry::material.write(invalid, &material);
        return 21;
    }
    catch (const std::exception &) {}
    material.absorption.x = 0;
    material.transmission = 1.1f;
    try
    {
        acul::bin_stream invalid;
        umbf::registry::material.write(invalid, &material);
        return 19;
    }
    catch (const std::exception &) {}
    material.transmission = 0;
    material.subsurface_weight = 2;
    try
    {
        acul::bin_stream invalid;
        umbf::registry::material.write(invalid, &material);
        return 15;
    }
    catch (const std::exception &) {}
    material.subsurface_weight = 0;
    material.kappa.y = -1;
    try
    {
        acul::bin_stream invalid;
        umbf::registry::material.write(invalid, &material);
        return 13;
    }
    catch (const std::exception &) {}
    current.pos(0);
    current.size(current.size() - 1);
    try { read(current); }
    catch (const std::exception &) { return 0; }
    return 3;
}
