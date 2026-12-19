// Single implementation TU for tinygltf, the counterpart of stb_image_impl.cpp beside it.
//
// Upstream's `tiny_gltf.cc` is three lines: TINYGLTF_IMPLEMENTATION *and* STB_IMAGE_IMPLEMENTATION and
// STB_IMAGE_WRITE_IMPLEMENTATION. Those last two instantiate a second full copy of stb_image inside
// the tinygltf library, which collided with stb_image_impl.cpp at link time - measured as LNK1169 plus
// one LNK2005 per exported symbol (`stbi_load`, `stbi_info`, ...) when helloVulkan pulled tiny_gltf.obj
// in through SceneImporter. stb is a single-header library and this repository keeps exactly one
// implementation TU, so the definitions stay here and tinygltf only gets the declarations from
// `stb_image.h`. stb_image_write is not used by this repository at all.
//
// Muyo's own copy of `tiny_gltf.cc` had the same two defines removed. Doing it here rather than in the
// submodule is the choice already made for imgui, which gets a project-local `ImGuiUserConfig.h`
// instead of a patched submodule.
//
// External images are not read here (#29): both consumers (the scene importer and the meshlet compiler)
// only use a texture's URI to locate it themselves. TinyGLTF's default path reads and decodes every
// external image into `model.images`, which for Sponza would be gigabytes of image data decoded and
// then thrown away before the importer loads the same file again. The URI is retained; embedded image
// bufferViews are still parsed by TinyGLTF and are the scene importer's responsibility.
#define TINYGLTF_NO_EXTERNAL_IMAGE
#define TINYGLTF_IMPLEMENTATION
#include "tiny_gltf.h"
