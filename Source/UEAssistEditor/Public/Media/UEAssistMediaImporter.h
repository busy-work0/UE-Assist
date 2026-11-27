#pragma once

#include "CoreMinimal.h"
#include "Media/UEAssistMediaTypes.h"
#include "Tools/UEAssistToolRegistry.h"

class UStaticMesh;

/**
 * Imports generated files under <first allowed root>/Generated: images become textures (T_AI_*),
 * videos become File Media Source + Media Player + Media Texture, 3D models (glb, gltf, fbx, obj) become
 * static meshes (SM_AI_*) with optional box collision, Nanite and scale. Every asset gets a provenance entry in ai_assets.json.
 */
class UEASSISTEDITOR_API FUEAssistMediaImporter
{
public:
    struct FImport3DOptions
    {
        bool bCollision = true;
        bool bNanite = false;
        // 0 keeps the file scale; otherwise the largest dimension becomes this size.
        float TargetSizeCm = 0.0f;
    };

    static FUEAssistToolResult Import(const FUEAssistMediaResult& Media, const FString& Prompt, const FString& ImportAs);
    // Returns a short note of what was changed ("échelle x0.5, collision boîte").
    static FString PostProcessStaticMesh(UStaticMesh* Mesh, const FImport3DOptions& Options);
};
