#pragma once

#include "scene.hpp"

namespace umbf::scene
{
    UMBF_EXPORT void fill_vertex_groups(const struct geometry &geometry, acul::vector<vertex_group> &groups);
}