#include <umbf/ext/image/image.hpp>

int main()
{
    umbf::ImageCube cube;
    cube.face_size = 3;
    cube.mip_count = 2;
    cube.channels = {"R", "G"};
    cube.format = {umbf::ImageFormat::Type::sfloat, 2};
    cube.pixels.resize(cube.pixel_byte_count());
    for (size_t i = 0; i < cube.pixels.size(); ++i) cube.pixels[i] = static_cast<u8>(i);
    if (cube.pixels.size() != (9 + 1) * 6 * 4) return 1;
    acul::bin_stream stream;
    umbf::registry::image_cube.write(stream, &cube);
    stream.pos(0);
    auto loaded = acul::unique_ptr<umbf::ImageCube>(static_cast<umbf::ImageCube *>(umbf::registry::image_cube.read(stream)));
    if (loaded->channels != cube.channels || loaded->format != cube.format || loaded->mip_count != 2 ||
        loaded->face_size != 3 || loaded->pixels != cube.pixels) return 2;
    stream.pos(0);
    stream.size(stream.size() - 1);
    try { acul::unique_ptr<umbf::Block> bad(umbf::registry::image_cube.read(stream)); return 3; }
    catch (const std::exception &) {}
    cube.mip_count = 3;
    try { cube.pixel_byte_count(); return 4; }
    catch (const std::exception &) {}
    cube.face_size = UINT32_MAX;
    try { cube.pixel_byte_count(); return 5; }
    catch (const std::exception &) {}
    return 0;
}
