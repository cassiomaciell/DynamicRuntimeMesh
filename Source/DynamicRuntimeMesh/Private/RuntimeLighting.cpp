#include "RuntimeLighting.h"
#include "Spatial/MeshAABBTree3.h"

using namespace UE::Geometry;

FRuntimeLightingBuild::FRuntimeLightingBuild(UDynamicRuntimeMeshComponent& C)
    : Mesh(),
      Scale(FMath::Clamp(C.ResolutionScale, .01f, 8.f)),
      MaxResolution(FMath::Clamp(C.MaximumResolution, 7, 224)),
      Budget(FMath::Clamp(C.FieldBudgetMiB, 1, 64) * 1024 * 1024),
      MaxCards(FMath::Clamp(C.MaxCards, 6, 64)),
      bUnsigned(C.bUnsignedSurface), bField(C.bGenerateField),
      bCards(C.bGenerateCards), bInterior(C.bInteriorCards)
{
    Mesh.Copy(*C.GetRenderMesh(), false, false, false, false);
}

namespace
{
struct FPatch
{
    FBox Bounds{ForceInit};
    double Area = 0;
    int32 Direction = 0;
};

TSharedPtr<FCardRepresentationData> BuildCards(const FRuntimeLightingBuild& Job, FBox Bounds)
{
    auto Result = MakeShared<FCardRepresentationData>();
    auto& Data = Result->MeshCardsBuildData;
    Data.Bounds = Bounds;
    Data.bMostlyTwoSided = Job.bUnsigned || !Job.bInterior;
    MeshCardRepresentation::SetCardsFromBounds(Data);
    if (!Job.bInterior || Job.MaxCards == 6) return Result;

    // Separate parallel walls by depth, then subdivide broad planes by centroid.
    TMap<FIntVector4, FPatch> Patches;
    const double Width = FMath::Max(20., Bounds.GetSize().GetMax() / 3.);
    for (int32 T : Job.Mesh.TriangleIndicesItr())
    {
        if (Job.Cancel->load()) return nullptr;
        const FVector N = Job.Mesh.GetTriNormal(T);
        const FVector Abs = N.GetAbs();
        int32 Axis = Abs.X >= Abs.Y ? 0 : 1;
        if (Abs.Z > Abs[Axis]) Axis = 2;
        const int32 Direction = Axis * 2 + (N[Axis] > 0);
        FVector A, B, C;
        Job.Mesh.GetTriVertices(T, A, B, C);
        const FVector P = (A+B+C) / 3. - Bounds.Min;
        const FIntVector4 Key(Direction, FMath::FloorToInt(P[Axis] * 8. / Width),
            FMath::FloorToInt(P[(Axis+1)%3] / Width), FMath::FloorToInt(P[(Axis+2)%3] / Width));
        FPatch& Patch = Patches.FindOrAdd(Key);
        Patch.Direction = Direction;
        Patch.Bounds += A;
        Patch.Bounds += B;
        Patch.Bounds += C;
        Patch.Area += Job.Mesh.GetTriArea(T);
    }
    Patches.ValueStableSort([](const FPatch& A, const FPatch& B){ return A.Area > B.Area; });
    for (const auto& Pair : Patches)
    {
        const FPatch& Patch = Pair.Value;
        if (Data.CardBuildData.Num() >= Job.MaxCards || Patch.Area <= UE_SMALL_NUMBER) break;
        FLumenCardBuildData Card = Data.CardBuildData[Patch.Direction];
        auto& O = Card.OBB;
        const FVector3f E(Patch.Bounds.GetExtent());
        O.Origin = FVector3f(Patch.Bounds.GetCenter());
        O.Extent = FVector3f(O.AxisX.GetAbs().Dot(E), O.AxisY.GetAbs().Dot(E), O.AxisZ.GetAbs().Dot(E)) + FVector3f(2);
        // A card on the outermost plane duplicates the corresponding bounds capture.
        if ((FVector3f(Bounds.GetCenter()) - O.Origin).Dot(O.AxisZ) +
            FVector3f(Bounds.GetExtent()).Dot(O.AxisZ.GetAbs()) < 2.f) continue;
        if (!Data.CardBuildData.ContainsByPredicate([&](const FLumenCardBuildData& Other){
            return Other.AxisAlignedDirectionIndex == Patch.Direction &&
                Other.OBB.Origin.Equals(O.Origin, 1.f) && Other.OBB.Extent.Equals(O.Extent, 1.f);
        })) Data.CardBuildData.Add(Card);
    }
    return Result;
}

TSharedPtr<FDistanceFieldVolumeData> BuildField(const FRuntimeLightingBuild& Job, FBox Bounds)
{
    using namespace DistanceField;
    static_assert(BrickSize == 8 && UniqueDataBrickSize == 7 && MeshDistanceFieldObjectBorder == 1);
    constexpr int32 Samples = BrickSize * BrickSize * BrickSize;
    auto Field = MakeShared<FDistanceFieldVolumeData>();
    Field->LocalSpaceMeshBounds = FBox3f(Bounds);
    Field->bMostlyTwoSided = Job.bUnsigned;
    Field->bAsyncBuilding = false;
    Field->AssetName = TEXT("DynamicRuntimeMesh");
    const FVector Size = Bounds.GetSize();
    FIntVector D;
    int32 Limit = Job.MaxResolution / UniqueDataBrickSize;
    do
    {
        for (int i=0; i<3; ++i)
            D[i] = FMath::Clamp(FMath::CeilToInt(Size[i] * .2 * Job.Scale / UniqueDataBrickSize), 1, Limit);
        --Limit;
    } while (D.X * D.Y * D.Z * (Samples + 4) > Job.Budget);

    const FVector Grid(D * UniqueDataBrickSize);
    const FVector Step = Size / (Grid - FVector(2));
    const double Band = Step.Size() * BandSizeInVoxels;
    const double Radius = Bounds.GetExtent().GetMax();
    auto& Mip = Field->Mips[NumMips-1];
    Mip.IndirectionDimensions = D;
    Mip.VolumeToVirtualUVScale = FVector3f((Grid-FVector(2)) / Grid * Radius / Size);
    Mip.VolumeToVirtualUVAdd = FVector3f(.5f);
    Mip.DistanceFieldToVolumeScaleBias = FVector2f(2*Band/Radius, -Band/Radius);
    const int32 Count = D.X * D.Y * D.Z;
    auto& Bytes = Field->AlwaysLoadedMip;
    Bytes.Reserve(Count * (Samples + 4));
    Bytes.Init(255, Count * 4);
    TMeshAABBTree3<FDynamicMesh3> Tree(&Job.Mesh, !Job.Sampler || Job.bDensity);
    TArray<MeshIntersection::FHitIntersectionResult> Hits;
    TArray<MeshIntersection::FHitIntersectionResult> FallbackHits;
    const FVector FallbackDirection = FVector(1., .37139, .19371).GetSafeNormal();
    const bool bClassify = !Job.Sampler && !Job.bUnsigned;
    const IMeshSpatial::FQueryOptions NarrowBand(Band);

    // Each 8-sample brick shares a plane with its neighbour. Cache just one
    // brick layer, retaining its last Z plane for the next layer.
    const int32 Width = D.X * UniqueDataBrickSize + 1;
    const int32 Height = D.Y * UniqueDataBrickSize + 1;
    const int32 Plane = Width * Height;
    TArray<uint8> Layer;
    Layer.SetNumUninitialized(Plane * BrickSize);
    const FVector Origin = Bounds.Min - Step;
    for (int32 BZ = 0; BZ < D.Z; ++BZ)
    {
        if (BZ) FMemory::Memcpy(Layer.GetData(), Layer.GetData() + Plane * UniqueDataBrickSize, Plane);
        for (int32 Z = BZ ? 1 : 0; Z < BrickSize; ++Z)
        {
            for (int32 Y = 0; Y < Height; ++Y)
            {
                if (Job.Cancel->load()) return nullptr;
                const FVector Row = Origin + FVector(0, Y * Step.Y, (BZ * UniqueDataBrickSize + Z) * Step.Z);
                int32 Crossing = 0;
                if (bClassify)
                {
                    // The row starts outside the mesh. One sorted intersection
                    // list gives parity for every sample. Offset only the sign
                    // query to avoid counting both triangles of a face diagonal.
                    const FVector Offset(0, Step.Y * 1.37e-6, Step.Z * 2.91e-6);
                    Hits.Reset();
                    Tree.FindAllHitTriangles(FRay3d(Row + Offset, FVector::XAxisVector), Hits);
                }
                uint8* Out = Layer.GetData() + Z * Plane + Y * Width;
                for (int32 X = 0; X < Width; ++X)
                {
                    const double Along = X * Step.X;
                    const FVector P = Row + FVector(Along, 0, 0);
                    double Distance;
                    if (Job.Sampler && !Job.bDensity)
                    {
                        Distance = Job.Sampler(P);
                    }
                    else
                    {
                        // Outside the representable band the encoded value saturates.
                        double Squared;
                        Tree.FindNearestTriangle(P, Squared, NarrowBand);
                        Distance = FMath::Sqrt(Squared);
                        if (Job.bDensity && !Job.bUnsigned)
                        {
                            const double Density = Job.Sampler(P);
                            if (!FMath::IsFinite(Density)) return nullptr;
                            if (Density > 0) Distance = -Distance;
                        }
                        else if (bClassify)
                        {
                            if (Hits.Num() & 1)
                            {
                                // A closed row must exit again. Avoid propagating a
                                // missed crossing through the entire rest of the row.
                                FallbackHits.Reset();
                                Tree.FindAllHitTriangles(FRay3d(P, FallbackDirection), FallbackHits);
                                if (FallbackHits.Num() & 1) Distance = -Distance;
                            }
                            else
                            {
                                while (Crossing < Hits.Num() && Hits[Crossing].Distance < Along) ++Crossing;
                                if (Crossing & 1) Distance = -Distance;
                            }
                        }
                    }
                    if (!FMath::IsFinite(Distance)) return nullptr;
                    if (Job.bUnsigned) Distance = FMath::Abs(Distance);
                    Out[X] = uint8(FMath::RoundToInt(255. * FMath::Clamp(.5 + .5*Distance/Band, 0., 1.)));
                }
            }
        }

        for (int32 BY = 0; BY < D.Y; ++BY)
        {
            for (int32 BX = 0; BX < D.X; ++BX)
            {
                uint8 Values[Samples];
                uint8 Low = 255, High = 0;
                const uint8* Base = Layer.GetData() + (BY * Width + BX) * UniqueDataBrickSize;
                for (int32 Z = 0; Z < BrickSize; ++Z)
                {
                    for (int32 Y = 0; Y < BrickSize; ++Y)
                    {
                        const uint8* Row = Base + Z * Plane + Y * Width;
                        FMemory::Memcpy(Values + (Z * BrickSize + Y) * BrickSize, Row, BrickSize);
                        for (int32 X = 0; X < BrickSize; ++X)
                        {
                            Low = FMath::Min(Low, Row[X]);
                            High = FMath::Max(High, Row[X]);
                        }
                    }
                }
                if (Low == 255 || High == 0) continue;
                const int32 Index = (BZ * D.Y + BY) * D.X + BX;
                const uint32 Slot = Mip.NumDistanceFieldBricks++;
                FMemory::Memcpy(Bytes.GetData() + Index * sizeof(Slot), &Slot, sizeof(Slot));
                Bytes.Append(Values, Samples);
            }
        }
    }
    if (!Mip.NumDistanceFieldBricks) return nullptr;
    Bytes.Shrink();
    // Renderer addresses the resident level in reverse order. Optional levels have no IO ranges.
    for (int32 I=0; I<NumMips-1; ++I) Field->Mips[I] = Mip;
    return Field;
}
}

TSharedPtr<FRuntimeLightingResult> FRuntimeLightingBuild::Run() const
{
    auto Result = MakeShared<FRuntimeLightingResult>();
    if (Cancel->load() || Mesh.TriangleCount() == 0) return Result;
    const auto Box = Mesh.GetBounds();
    const FVector Extent = Box.Extents().ComponentMax(FVector(1));
    const FBox Bounds(Box.Center()-Extent, Box.Center()+Extent);
    const double Start = FPlatformTime::Seconds();
    if (bCards) Result->Cards = BuildCards(*this, Bounds);
    const double Middle = FPlatformTime::Seconds();
    if (bField && !Cancel->load()) Result->Field = BuildField(*this, Bounds);
    Result->CardMs = (Middle-Start)*1000;
    Result->FieldMs = (FPlatformTime::Seconds()-Middle)*1000;
    return Result;
}
