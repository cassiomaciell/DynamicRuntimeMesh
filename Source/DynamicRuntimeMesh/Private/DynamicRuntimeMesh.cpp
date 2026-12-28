#include "DynamicRuntimeMesh.h"
#include "RuntimeLighting.h"
#include "Async/Async.h"
#include "Modules/ModuleManager.h"
#include "Hash/xxhash.h"
#include "Algo/BinarySearch.h"

FPrimitiveSceneProxy* MakeRuntimeMeshProxy(UDynamicRuntimeMeshComponent*, TSharedPtr<FRuntimeLightingResult>);

namespace
{
TAutoConsoleVariable<int32> Workers(TEXT("drm.Workers"), 2, TEXT("Concurrent mesh lighting builds (1-16)"));
TAutoConsoleVariable<float> DispatchMs(TEXT("drm.DispatchMs"), 2, TEXT("Soft game thread dispatch budget in ms"));

uint64 GeometryKey(const UDynamicRuntimeMeshComponent& C)
{
    FXxHash64Builder Hash;
    const auto* Mesh = C.GetRenderMesh();
    for (int T : Mesh->TriangleIndicesItr())
    {
        FVector Points[3];
        Mesh->GetTriVertices(T, Points[0], Points[1], Points[2]);
        Hash.Update(Points, sizeof(Points));
    }
    const int32 Settings[] = {C.MaximumResolution, C.FieldBudgetMiB, C.MaxCards,
        C.bGenerateCards, C.bGenerateField, C.bUnsignedSurface, C.bInteriorCards};
    Hash.Update(Settings, sizeof(Settings));
    Hash.Update(&C.ResolutionScale, sizeof(float));
    return Hash.Finalize().Hash;
}
}

struct FRuntimeLightingQueue
{
    struct FRequest
    {
        TWeakObjectPtr<UDynamicRuntimeMeshComponent> Owner;
        uint64 Generation;
        double Start;
        int32 Priority;
    };
    struct FActive
    {
        FRequest Request;
        TSharedPtr<std::atomic<bool>> Cancel;
        TFuture<TSharedPtr<FRuntimeLightingResult>> Future;
    };
    TArray<FRequest> Pending;
    TArray<FActive> Active;


    void Enqueue(UDynamicRuntimeMeshComponent* C)
    {
        // Pop from the high end. Insert before equal priorities so older
        // requests can't be starved by a repeatedly edited neighbour.
        const int32 Index = Algo::LowerBoundBy(Pending, C->BuildPriority, &FRequest::Priority);
        Pending.Insert(FRequest{C, C->Generation, FPlatformTime::Seconds(), C->BuildPriority}, Index);
    }

    void Remove(UDynamicRuntimeMeshComponent* C, bool bPreserveLighting = false)
    {
        ++C->Generation;
        if (C->Cancel) C->Cancel->store(true);
        C->Cancel.Reset();
        if (!bPreserveLighting || !C->bRetainLightingDuringRebuild || !C->bAsyncLighting ||
            !C->bDensityInput || !C->bGenerateField || !C->bGenerateCards)
        {
            C->Lighting.Reset();
        }
        Pending.RemoveAll([C](const FRequest& R){ return !R.Owner.IsValid() || R.Owner.Get()==C; });
    }

    bool Tick(float)
    {
        for (int32 I=Active.Num()-1; I>=0; --I)
        {
            auto& A = Active[I];
            if (!A.Future.IsReady()) continue;
            auto* C = A.Request.Owner.Get();
            if (C && C->IsRegistered() && C->Generation == A.Request.Generation)
            {
                C->Lighting = A.Future.Get();
                C->Lighting->ReadyMs = (FPlatformTime::Seconds()-A.Request.Start)*1000;
                const auto& R = *C->Lighting;
                UE_LOG(LogTemp, Log, TEXT("DRM %s triangles=%d field=%.2fms bytes=%d cards=%.2fms count=%d pending=%d request-to-ready=%.2fms"),
                    *C->GetName(), C->GetRenderMesh()->TriangleCount(), R.FieldMs,
                    R.Field ? R.Field->AlwaysLoadedMip.Num() : 0, R.CardMs,
                    R.Cards ? R.Cards->MeshCardsBuildData.CardBuildData.Num() : 0,
                    Pending.Num(), R.ReadyMs);
                C->MarkRenderStateDirty();
            }
            Active.RemoveAtSwap(I);
        }
        const double Start = FPlatformTime::Seconds();
        while (!Pending.IsEmpty() && Active.Num() < FMath::Clamp(Workers.GetValueOnGameThread(),1,16))
        {
            const auto Request = Pending.Pop(EAllowShrinking::No);
            auto* C = Request.Owner.Get();
            if (!C || !C->IsRegistered() || C->Generation != Request.Generation) continue;
            if (!C->GetRenderMesh() || !C->GetRenderMesh()->TriangleCount() || GeometryKey(*C)!=C->LightingKey)
            {
                C->Cancel.Reset();
                C->MarkRenderStateDirty();
                continue;
            }
            auto Job = MakeShared<FRuntimeLightingBuild>(*C);
            Job->Cancel = C->Cancel;
            Job->Sampler = C->DistanceSampler;
            Job->bDensity = C->bDensityInput;
            Active.Add({Request, Job->Cancel, Async(EAsyncExecution::ThreadPool, [Job]{ return Job->Run(); })});
            if ((FPlatformTime::Seconds()-Start)*1000 >= DispatchMs.GetValueOnGameThread()) break;
        }
        return true;
    }
};

static FRuntimeLightingQueue Queue;

FRuntimeMeshLightingStats UDynamicRuntimeMeshComponent::GetLightingBuildStatistics() const
{
    FRuntimeMeshLightingStats Stats;
    Stats.ActiveBuilds = Queue.Active.Num();
    Stats.PendingBuilds = Queue.Pending.Num();
    Stats.TriangleCount = GetRenderMesh() ? GetRenderMesh()->TriangleCount() : 0;
    if (Lighting)
    {
        Stats.FieldBytes = Lighting->Field ? Lighting->Field->AlwaysLoadedMip.Num() : 0;
        Stats.CardCount = Lighting->Cards ? Lighting->Cards->MeshCardsBuildData.CardBuildData.Num() : 0;
        Stats.FieldMilliseconds = Lighting->FieldMs;
        Stats.CardMilliseconds = Lighting->CardMs;
        Stats.RequestToReadyMilliseconds = Lighting->ReadyMs;
    }
    return Stats;
}

void FDynamicRuntimeMeshModule::StartupModule()
{
    LightingTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(&Queue, &FRuntimeLightingQueue::Tick));
}

void FDynamicRuntimeMeshModule::ShutdownModule()
{
    FTSTicker::GetCoreTicker().RemoveTicker(LightingTicker);
    for (auto& A : Queue.Active) A.Cancel->store(true);
    for (auto& A : Queue.Active) A.Future.Wait();
    Queue.Active.Reset();
    Queue.Pending.Reset();
}

UDynamicRuntimeMeshComponent::UDynamicRuntimeMeshComponent(const FObjectInitializer& Initializer) : Super(Initializer)
{
    DrawPath = EDynamicMeshDrawPath::StaticDraw;
}

FPrimitiveSceneProxy* UDynamicRuntimeMeshComponent::CreateSceneProxy()
{
    // Never set the stock proxy-valid flag. Its fast path casts to a private final proxy.
    if (!GetRenderMesh() || !GetRenderMesh()->TriangleCount())
    {
        Queue.Remove(this);
        return nullptr;
    }
    const uint64 Key = GeometryKey(*this);
    if (!Cancel || Key != LightingKey)
    {
        Queue.Remove(this, true);
        LightingKey = Key;
        Cancel = MakeShared<std::atomic<bool>>(false);
        if (bGenerateField || bGenerateCards)
        {
            if (bAsyncLighting)
            {
                Queue.Enqueue(this);
            }
            else
            {
                const double Start = FPlatformTime::Seconds();
                FRuntimeLightingBuild Job(*this);
                Job.Cancel = Cancel;
                Job.Sampler = DistanceSampler;
                Job.bDensity = bDensityInput;
                Lighting = Job.Run();
                Lighting->ReadyMs = (FPlatformTime::Seconds()-Start)*1000;
            }
        }
    }
    return MakeRuntimeMeshProxy(this, Lighting);
}

void UDynamicRuntimeMeshComponent::OnUnregister()
{
    Queue.Remove(this);
    Super::OnUnregister();
}

void UDynamicRuntimeMeshComponent::RequestLightingRepresentationUpdate()
{
    Queue.Remove(this, true);
    MarkRenderStateDirty();
}

void UDynamicRuntimeMeshComponent::SetDistanceSampler(TFunction<double(const FVector&)> Sampler)
{
    bDensityInput = false;
    DistanceSampler = MoveTemp(Sampler);
    RequestLightingRepresentationUpdate();
}

void UDynamicRuntimeMeshComponent::SetDensitySampler(TFunction<double(const FVector&)> Sampler, double IsoValue)
{
    if (!Sampler) { SetDistanceSampler({}); return; }
    bDensityInput = true;
    DistanceSampler = [Sample=MoveTemp(Sampler), IsoValue](const FVector& P){ return Sample(P)-IsoValue; };
    RequestLightingRepresentationUpdate();
}

void UDynamicRuntimeMeshComponent::SetDistanceFieldGenerationEnabled(bool bEnabled)
{
    if (bGenerateField == bEnabled) return;
    bGenerateField = bEnabled;
    RequestLightingRepresentationUpdate();
}
void UDynamicRuntimeMeshComponent::SetLumenCardGenerationEnabled(bool bEnabled)
{
    if (bGenerateCards == bEnabled) return;
    bGenerateCards = bEnabled;
    RequestLightingRepresentationUpdate();
}
void UDynamicRuntimeMeshComponent::SetDistanceFieldResolutionScale(float Scale)
{
    if (!FMath::IsFinite(Scale)) return;
    Scale = FMath::Clamp(Scale, .01f, 8.f);
    if (ResolutionScale == Scale) return;
    ResolutionScale = Scale;
    RequestLightingRepresentationUpdate();
}
void UDynamicRuntimeMeshComponent::SetMaxLumenCards(int32 Count)
{
    Count = FMath::Clamp(Count, 6, 64);
    if (MaxCards == Count) return;
    MaxCards = Count;
    RequestLightingRepresentationUpdate();
}

IMPLEMENT_MODULE(FDynamicRuntimeMeshModule, DynamicRuntimeMesh)
