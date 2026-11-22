#include <umbf/ext/material/material.hpp>

int main()
{
    umbf::Material material;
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

    acul::bin_stream legacy;
    legacy.write(material.albedo);
    auto read = [](acul::bin_stream &bytes) {
        bytes.pos(0);
        return acul::unique_ptr<umbf::Material>(
            static_cast<umbf::Material *>(umbf::registry::material.read(bytes)));
    };
    auto old = read(legacy);
    if (!old->albedo.textured || old->albedo.texture_id != 9 || old->metallic != 0.0f ||
        old->roughness != 1.0f || old->metallic_roughness_texture != -1 || old->normal_texture != -1)
        return 1;

    acul::bin_stream current;
    umbf::registry::material.write(current, &material);
    auto loaded = read(current);
    if (loaded->albedo.rgb != material.albedo.rgb || loaded->metallic != material.metallic ||
        loaded->roughness != material.roughness || loaded->normal_scale != material.normal_scale ||
        loaded->occlusion_strength != material.occlusion_strength || loaded->emission != material.emission ||
        loaded->metallic_roughness_texture != 2 || loaded->normal_texture != 1 ||
        loaded->emission_texture != 3 || loaded->occlusion_texture != 2)
        return 2;
    current.pos(0);
    current.size(current.size() - 1);
    try { read(current); }
    catch (const std::exception &) { return 0; }
    return 3;
}
