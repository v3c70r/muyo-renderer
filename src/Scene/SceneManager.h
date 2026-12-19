#pragma once
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Scene.h"
#include "SceneImporter.h"

namespace Muyo
{

struct LightData;
class SceneManager
{
    using SceneMap = std::unordered_map<std::string, Scene>;

public:
    const Scene& GetScene(const std::string& sSceneName) const { return m_mScenes.at(sSceneName); }
    const SceneMap& GetAllScenes() const { return m_mScenes; }
    /// Load one or more glTF files as separate scenes. Scene keys are made unique across files so
    /// add-on packages, whose glTF scenes are unnamed, cannot overwrite one another. All files are
    /// imported before the shared mesh buffers are uploaded.
    void LoadScenesFromFiles(const std::vector<std::string>& paths, const SceneImportOptions& options = {});
    void LoadSceneFromFile(const std::string& sPath);
    DrawLists GatherDrawLists();

    /// @return The world-space bounds of every loaded scene, or `std::nullopt` if none holds geometry.
    ///
    /// The app frames its camera from this, so a scene's scale stops being a constant in the app.
    std::optional<AABB> GetWorldAABB() const;
    /// Build the GPU light list. `directionalIntensityOverride`, when set, replaces the intensity of
    /// every directional light without changing the scene; the app uses it to preview scenes whose
    /// authored directional light ships at zero intensity (Sponza Base).
    static StorageBuffer<LightData>* ConstructLightBufferFromDrawLists(
        const DrawLists& dl, std::optional<float> directionalIntensityOverride = std::nullopt);

private:
    SceneMap m_mScenes;
};

struct DrawData
{
};

SceneManager* GetSceneManager();
}  // namespace Muyo
