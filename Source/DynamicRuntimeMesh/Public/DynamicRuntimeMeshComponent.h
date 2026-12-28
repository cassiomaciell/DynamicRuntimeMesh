#pragma once

#include "CoreMinimal.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicRuntimeMeshComponent.generated.h"

struct FRuntimeLightingResult;

USTRUCT(BlueprintType)
struct DYNAMICRUNTIMEMESH_API FRuntimeMeshLightingStats
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    int32 TriangleCount = 0;
    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    int32 FieldBytes = 0;
    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    int32 CardCount = 0;
    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    double FieldMilliseconds = 0;
    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    double CardMilliseconds = 0;
    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    double RequestToReadyMilliseconds = 0;
    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    int32 PendingBuilds = 0;
    UPROPERTY(BlueprintReadOnly, Category="Dynamic Runtime Mesh")
    int32 ActiveBuilds = 0;
};

UCLASS(ClassGroup=Rendering, BlueprintType, meta=(BlueprintSpawnableComponent))
class DYNAMICRUNTIMEMESH_API UDynamicRuntimeMeshComponent : public UDynamicMeshComponent
{
    GENERATED_BODY()
public:
    UDynamicRuntimeMeshComponent(const FObjectInitializer& Initializer);

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Distance Fields")
    bool bGenerateField = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Distance Fields")
    bool bUnsignedSurface = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Distance Fields", meta=(ClampMin="0.01",ClampMax="8"))
    float ResolutionScale = 1;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Distance Fields", meta=(ClampMin="7",ClampMax="224"))
    int32 MaximumResolution = 56;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Distance Fields", meta=(ClampMin="1",ClampMax="64"))
    int32 FieldBudgetMiB = 2;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Lumen")
    bool bGenerateCards = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Lumen")
    bool bInteriorCards = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Dynamic Runtime Mesh|Lumen", meta=(ClampMin="6",ClampMax="64"))
    int32 MaxCards = 32;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Dynamic Runtime Mesh|Updates")
    int32 BuildPriority = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Dynamic Runtime Mesh|Updates")
    bool bAsyncLighting = true;

    // Keep the previous field and cards during asynchronous density mesh updates.
    // Enable only for local edits where the old lighting remains a useful approximation.
    bool bRetainLightingDuringRebuild = false;

    // World-space margin for occlusion queries only. Set before registration.
    float OcclusionPadding = 0;

    // Set before publishing geometry that can expose previously hidden surfaces.
    bool bSkipOcclusionQueries = false;

    UFUNCTION(BlueprintCallable, Category="Dynamic Runtime Mesh")
    void SetDistanceFieldGenerationEnabled(bool bEnabled);
    UFUNCTION(BlueprintCallable, Category="Dynamic Runtime Mesh")
    void SetLumenCardGenerationEnabled(bool bEnabled);
    UFUNCTION(BlueprintCallable, Category="Dynamic Runtime Mesh")
    void SetDistanceFieldResolutionScale(float Scale);
    UFUNCTION(BlueprintCallable, Category="Dynamic Runtime Mesh")
    void SetMaxLumenCards(int32 Count);
    UFUNCTION(BlueprintCallable, Category="Dynamic Runtime Mesh")
    void RequestLightingRepresentationUpdate();

    /** CPU data for this component and module-wide queue counts. Excludes renderer capture time. */
    UFUNCTION(BlueprintPure, Category="Dynamic Runtime Mesh|Debug")
    FRuntimeMeshLightingStats GetLightingBuildStatistics() const;

    /** Thread-safe, immutable local-space distance in cm, negative inside. Empty restores triangle sampling. */
    void SetDistanceSampler(TFunction<double(const FVector&)> Sampler);

    /** Reinitialize using distance to the current triangle isosurface. Density above IsoValue is solid. */
    void SetDensitySampler(TFunction<double(const FVector&)> Sampler, double IsoValue = 0);

    virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
    virtual void OnUnregister() override;
    virtual void NotifyMaterialSetUpdated() override { MarkRenderStateDirty(); }

private:
    friend struct FRuntimeLightingQueue;
    TFunction<double(const FVector&)> DistanceSampler;
    bool bDensityInput = false;
    TSharedPtr<FRuntimeLightingResult> Lighting;
    TSharedPtr<std::atomic<bool>> Cancel;
    uint64 Generation = 0;
    uint64 LightingKey = 0;
};
