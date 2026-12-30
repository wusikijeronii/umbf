#include <umbf/ext/image/image.hpp>
#include <umbf/version.h>
#include <cstdio>
#include <cstring>

static bool round_trip(int compression, bool layered, u32 last_index = 3)
{
    using namespace umbf;
    image_layer_composition composition;
    composition.layers = {{"Beauty", 1}, {"Depth", 2}, {"ObjectID", last_index}};
    u16 color[]{0x3c00, 0x4000, 0, 0x3c00, 0, 0x3c00, 0, 0x3800};
    float depth[]{0.125f, 1048576.25f};
    u32 ids[]{0x1000001u, 0xffffffffu};
    image2d images[3];
    for (auto &image : images)
    {
        image.width = 2;
        image.height = 1;
    }
    images[0].channels = {"R", "G", "B", "A"};
    images[0].format = {image_type::sfloat, 2};
    images[0].pixels = color;
    images[1].channels = {"Z"};
    images[1].format = {image_type::sfloat, 4};
    images[1].pixels = depth;
    images[2].channels = {"ID"};
    images[2].format = {image_type::uint, 4};
    images[2].pixels = ids;

    header h{};
    h.vendor_sign = UMBF_VENDOR_ID;
    h.vendor_version = h.spec_version = UMBF_VERSION;
    h.type_sign = sign_block::format::image;
    const char *path = "umbf_test_image_layers.umia";
    write_descriptor out;
    if (!create_write_descriptor(h, out, compression).success()) return false;
    if (layered && !add_block(out, &composition)) return false;
    out.default_segment_signature = compression ? UMBF_SEGMENT_COMPRESSED_IMAGE : UMBF_SEGMENT_RAW;
    const size_t count = layered ? composition.layers.size() : 1;
    for (size_t i = 0; i < count; ++i)
        if (!add_block(out, &images[i])) return false;
    if (!save_file(out, path)) return false;

    read_descriptor in;
    if (!create_read_descriptor(acul::path(path), in).success()) return false;
    image_layer_composition directory;
    if (last_index != 3)
    {
        const auto status = read_image_composition(in, directory);
        close_read_descriptor(in);
        std::remove(path);
        return status == layer_directory_status::invalid && directory.layers.empty();
    }
    if (read_image_composition(in, directory) !=
        (layered ? layer_directory_status::ready : layer_directory_status::absent)) return false;
    if (layered && directory.layers != composition.layers) return false;
    auto it = in.begin();
    if (layered)
    {
        auto meta = it.read();
        if (!meta || meta->signature() != sign_block::image_layer_composition ||
            static_cast<image_layer_composition *>(meta.get())->layers != composition.layers) return false;
        ++it;
    }
    for (size_t i = 0; i < count; ++i, ++it)
    {
        if (it == in.end()) return false;
        auto item = it.read();
        if (!item || item->signature() != sign_block::image) return false;
        auto &actual = *static_cast<image2d *>(item.get());
        const auto &expected = images[i];
        const bool same = actual.width == expected.width && actual.height == expected.height &&
                          actual.format == expected.format && actual.channels == expected.channels &&
                          std::memcmp(actual.pixels, expected.pixels, expected.size()) == 0;
        actual.release_pixels();
        if (!same) return false;
    }
    const bool ok = !it.failed() && it == in.end();
    close_read_descriptor(in);
    std::remove(path);
    return ok;
}

int main()
{
    umbf::registry::hashmap_resolver resolver;
    umbf::insert_default_block_streams(resolver);
    umbf::insert_default_segment_codecs(resolver);
    umbf::insert_image_streams(resolver);
    umbf::insert_image_codecs(resolver);
    umbf::registry::resolver = &resolver;
    if (!round_trip(0, false)) return 1;
    if (!round_trip(0, true)) return 2;
    if (!round_trip(5, true)) return 3;
    // Duplicate and out-of-range references must fail before loading pixels.
    if (!round_trip(0, true, 2) || !round_trip(0, true, 4)) return 5;
    umbf::registry::resolver = nullptr;
    for (u32 count : {0u, 1u, UINT32_MAX})
    {
        acul::bin_stream stream;
        stream.write(count).write("ab", 2);
        try
        {
            acul::unique_ptr<umbf::block> bad(umbf::registry::image_layer_composition.read(stream));
            return 4;
        }
        catch (const std::exception &) {}
    }
    return 0;
}
