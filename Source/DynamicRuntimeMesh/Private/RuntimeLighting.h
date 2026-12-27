#pragma once
#include "DynamicRuntimeMeshComponent.h"
#include "MeshCardBuild.h"

struct FRuntimeLightingResult
{
    TSharedPtr<FDistanceFieldVolumeData> Field;
    TSharedPtr<FCardRepresentationData> Cards;
    double FieldMs = 0, CardMs = 0;
    double ReadyMs = 0;
};

struct FRuntimeLightingBuild
{
    UE::Geometry::FDynamicMesh3 Mesh;
    TFunction<double(const FVector&)> Sampler;
    TSharedPtr<std::atomic<bool>> Cancel;
    bool bDensity = false;
    float Scale;
    int32 MaxResolution, Budget, MaxCards;
    bool bUnsigned, bField, bCards, bInterior;
    explicit FRuntimeLightingBuild(UDynamicRuntimeMeshComponent& Component);
    TSharedPtr<FRuntimeLightingResult> Run() const;
};
