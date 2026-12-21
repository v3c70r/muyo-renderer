#include "SceneManager.h"

#include "LightSceneNode.h"
#include "MeshResourceManager.h"
#include "PerObjResourceManager.h"
#include "RenderResourceManager.h"
#include "SceneImporter.h"

namespace Muyo
{

static SceneManager s_sceneManager;

SceneManager* GetSceneManager() { return &s_sceneManager; }

void SceneManager::LoadScenesFromFiles(const std::vector<std::string>& paths, const SceneImportOptions& options)
{
    for (std::size_t fileIndex = 0; fileIndex < paths.size(); ++fileIndex)
    {
        const std::string& sPath = paths[fileIndex];
        GLTFImporter importer(options);
        std::vector<Scene> scenes = importer.ImportScene(sPath, static_cast<std::uint32_t>(fileIndex));
        const std::filesystem::path scenePath(sPath);
        for (Scene& scene : scenes)
        {
            std::string baseName = scene.GetName();
            if (baseName.empty()) baseName = scenePath.stem().string();
            std::string uniqueName = baseName;
            std::uint32_t suffix = 1;
            while (m_mScenes.find(uniqueName) != m_mScenes.end())
            {
                uniqueName = baseName + " #" + std::to_string(++suffix);
            }
            scene.SetName(uniqueName);
            m_mScenes.emplace(uniqueName, std::move(scene));
        }
    }
    GetMeshResourceManager()->PrepareSimpleMeshes();
    GetMeshResourceManager()->UploadMeshData();
}

void SceneManager::LoadSceneFromFile(const std::string& sPath) { LoadScenesFromFiles({sPath}); }

DrawLists SceneManager::GatherDrawLists()
{
    DrawLists dls;
    for (auto& scenePair : m_mScenes)
    {
        Scene& scene = scenePair.second;
        const DrawLists& sceneDLs = scene.GatherDrawLists();
        for (size_t i = 0; i < sceneDLs.m_aDrawLists.size(); i++)
        {
            auto& sceneDL = sceneDLs.m_aDrawLists[i];
            dls.m_aDrawLists[i].insert(dls.m_aDrawLists[i].end(), sceneDL.begin(), sceneDL.end());
        }
    }
    if (!GetPerObjResourceManager()->HasUploaded())
    {
        GetPerObjResourceManager()->Upload();
    }
    return dls;
}

std::optional<AABB> SceneManager::GetWorldAABB() const
{
    std::optional<AABB> bounds;
    for (const auto& [name, scene] : m_mScenes)
    {
        const std::optional<AABB> sceneBounds = scene.GetWorldAABB();
        if (!sceneBounds.has_value())
        {
            continue;
        }
        if (!bounds.has_value())
        {
            bounds = sceneBounds;
        }
        else
        {
            bounds->vMin = glm::min(bounds->vMin, sceneBounds->vMin);
            bounds->vMax = glm::max(bounds->vMax, sceneBounds->vMax);
        }
    }
    return bounds;
}

StorageBuffer<LightData>* SceneManager::ConstructLightBufferFromDrawLists(
    const DrawLists& dl, std::optional<float> directionalIntensityOverride)
{
    const std::vector<const SceneNode*> lightNodes = dl.m_aDrawLists[DrawLists::DL_LIGHT];
    std::vector<LightData> lightData;
    lightData.reserve(lightNodes.size());
    for (const SceneNode* pNode : lightNodes)
    {
        const LightSceneNode* pLightNode = static_cast<const LightSceneNode*>(pNode);
        LightData data = pLightNode->ConstructLightData();
        if (directionalIntensityOverride.has_value() && pLightNode->GetLightType() == LIGHT_TYPE_DIRECTIONAL)
        {
            data.fIntensity = *directionalIntensityOverride;
        }
        lightData.push_back(data);
    }
    // Add a dummy light
    if (lightData.size() == 0)
    {
        lightData.push_back(LightData());
    }

    // Set light count uniform buffer
    GetRenderResourceManager()->GetUniformBuffer<uint32_t>("light count")->SetData(lightData.size());
    return GetRenderResourceManager()->GetStorageBuffer("light data", lightData);
}

}  // namespace Muyo
