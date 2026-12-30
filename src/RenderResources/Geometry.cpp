#include "Geometry.h"

#include <cassert>

namespace Muyo
{

static GeometryManager s_geometryManager;
GeometryManager *GetGeometryManager() { return &s_geometryManager; }
}  // namespace Muyo
