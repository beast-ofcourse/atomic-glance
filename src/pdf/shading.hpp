#pragma once

#include <memory>
#include <string>

#include "pdf/file.hpp"
#include "pdf/raster.hpp"

namespace ag::pdf {

bool draw_shading(const File& file, const Object& shading_object, const Matrix& shading_to_device, Canvas& canvas,
                  float alpha, int blend_mode);

}  // namespace ag::pdf
