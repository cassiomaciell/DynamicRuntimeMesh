#include "RuntimeLighting.h"
#include "Components/BaseDynamicMeshSceneProxy.h"
#include "DynamicMesh/MeshTangents.h"
#include "Materials/Material.h"
#include "MaterialDomain.h"
#include "MaterialShared.h"
#include "SceneInterface.h"

class FDynamicRuntimeMeshSceneProxy final : public FBaseDynamicMeshSceneProxy
{
    TArray<FMeshRenderBufferSet*> Buffers;
    FMaterialRelevance Relevance;
    TSharedPtr<FRuntimeLightingResult> Payload;
    const float OcclusionPadding;
    const bool bSkipOcclusion;

public:
    FDynamicRuntimeMeshSceneProxy(UDynamicRuntimeMeshComponent* C, TSharedPtr<FRuntimeLightingResult> Data)
        : FBaseDynamicMeshSceneProxy(C), Relevance(C->GetMaterialRelevance(GetScene().GetShaderPlatform())),
          Payload(MoveTemp(Data)), OcclusionPadding(C->OcclusionPadding), bSkipOcclusion(C->bSkipOcclusionQueries)
    {
        bPreferStaticDrawPath = true;
        bSupportsDistanceFieldRepresentation = Payload && Payload->Field.IsValid();
        bAffectDistanceFieldLighting = C->bAffectDistanceFieldLighting && bSupportsDistanceFieldRepresentation;
        UpdateVisibleInLumenScene();

        const FDynamicMesh3* Mesh = C->GetRenderMesh();
        const auto* Attr = Mesh->Attributes();
        TArray<const FDynamicMeshUVOverlay*, TInlineAllocator<8>> UVs;
        if (Attr)
            for (int32 I=0; I<Attr->NumUVLayers() && I<MAX_STATIC_TEXCOORDS; ++I)
                UVs.Add(Attr->GetUVLayer(I));

        const auto* Auto = C->GetTangentsType() == EDynamicMeshComponentTangentsMode::AutoCalculated
            ? C->GetAutoCalculatedTangents() : nullptr;
        const bool bExternal = C->GetTangentsType() == EDynamicMeshComponentTangentsMode::ExternallyProvided
            && Attr && Attr->HasTangentSpace();
        TOptional<UE::Geometry::FDynamicMeshTangents> External;
        if (bExternal) External.Emplace(Mesh);
        auto Tangents = [Auto, &External](int V, int T, int Corner, const FVector3f& N, FVector3f& X, FVector3f& Y)
        {
            if (Auto) Auto->GetTriangleVertexTangentVectors(T, Corner, X, Y);
            else if (External)
                External->GetTangentVectors(T, Corner, N, X, Y);
            else UE::Geometry::VectorUtil::MakePerpVectors(N, X, Y);
        };
        TArray<TArray<int32>> Groups;
        Groups.SetNum(FMath::Max(1, GetNumMaterials()));
        const auto* IDs = Attr ? Attr->GetMaterialID() : nullptr;
        for (int32 T : Mesh->TriangleIndicesItr())
        {
            const int32 Slot = IDs ? IDs->GetValue(T) : 0;
            Groups[Groups.IsValidIndex(Slot) ? Slot : 0].Add(T);
        }
        for (int32 Slot=0; Slot<Groups.Num(); ++Slot)
        {
            if (Groups[Slot].IsEmpty()) continue;
            auto* Buffer = AllocateNewRenderBufferSet();
            Buffers.Add(Buffer);
            Buffer->Material = GetNumMaterials() ? GetMaterial(Slot) : UMaterial::GetDefaultMaterial(MD_Surface);
            InitializeBuffersFromOverlays(Buffer, Mesh, Groups[Slot].Num(), Groups[Slot], UVs,
                Attr ? Attr->PrimaryNormals() : nullptr, Attr ? Attr->PrimaryColors() : nullptr, Tangents, false, true);
            ENQUEUE_RENDER_COMMAND(RuntimeMeshUpload)([Buffer](FRHICommandListImmediate&)
            {
                TRACE_CPUPROFILER_EVENT_SCOPE(DynamicRuntimeMesh_Upload);
                Buffer->Upload();
            });
        }
    }

    void GetActiveRenderBufferSets(TArray<FMeshRenderBufferSet*>& Out) const override { Out = Buffers; }
    const FCardRepresentationData* GetMeshCardRepresentation() const override
    {
        return Payload ? Payload->Cards.Get() : nullptr;
    }
    bool HasDistanceFieldRepresentation() const override
    {
        return CastsDynamicShadow() && AffectsDistanceFieldLighting() && Payload && Payload->Field.IsValid();
    }
    void GetDistanceFieldAtlasData(const FDistanceFieldVolumeData*& Out, float& Bias) const override
    {
        Out = Payload ? Payload->Field.Get() : nullptr;
        Bias = DistanceFieldSelfShadowBias;
    }
    FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
    {
        FPrimitiveViewRelevance R;
        R.bDrawRelevance = IsShown(View);
        R.bShadowRelevance = IsShadowCast(View);
        R.bStaticRelevance = AllowStaticDrawPath(View);
        R.bDynamicRelevance = !R.bStaticRelevance;
        R.bRenderInMainPass = ShouldRenderInMainPass();
        R.bRenderCustomDepth = ShouldRenderCustomDepth();
        R.bUsesLightingChannels = GetLightingChannelMask() != GetDefaultLightingChannelMask();
        R.bTranslucentSelfShadow = bCastVolumetricTranslucentShadow;
        Relevance.SetPrimitiveViewRelevance(R);
        R.bVelocityRelevance = DrawsVelocity() && R.bOpaque && R.bRenderInMainPass;
        return R;
    }
    bool HasCustomOcclusionBounds() const override { return OcclusionPadding > 0; }
    FBoxSphereBounds GetCustomOcclusionBounds() const override { return GetBounds().ExpandBy(OcclusionPadding); }
    bool CanBeOccluded() const override { return !bSkipOcclusion && !Relevance.bDisableDepthTest; }
    uint32 GetMemoryFootprint() const override { return sizeof(*this) + GetAllocatedSize() + Buffers.GetAllocatedSize(); }
    SIZE_T GetTypeHash() const override { static uint8 Type; return reinterpret_cast<SIZE_T>(&Type); }
};

FPrimitiveSceneProxy* MakeRuntimeMeshProxy(UDynamicRuntimeMeshComponent* C, TSharedPtr<FRuntimeLightingResult> Data)
{
    return new FDynamicRuntimeMeshSceneProxy(C, MoveTemp(Data));
}
