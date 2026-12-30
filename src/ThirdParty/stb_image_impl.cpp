// Single implementation TU for stb. stb is a single-header library: the declarations come from
// `stb_image.h` / `stb_image_write.h` in the `thirdparty/stb` submodule (nothings/stb), and exactly one
// translation unit must define the IMPLEMENTATION macros to instantiate the function definitions. This
// file is compiled into the `muyo_gltf_support` library, which the renderer and the offline asset
// compiler share; tinygltf v3 keeps its own C implementation in tiny_gltf_v3.c and does not include stb.
//
// stb_image_write is not called by this repository; it is kept in the same single implementation TU
// so the stb configuration remains unchanged while migrating the loaders.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include "stb_image_write.h"
