# DynamicRuntimeMesh

Extends `UDynamicMeshComponent` to generate mesh distance fields and Lumen cards at runtime.

## Installation

1. Copy the plugin into `YourProject/Plugins/DynamicRuntimeMesh`.
2. Enable **DynamicRuntimeMesh** and rebuild your C++ project.
3. Enable **Lumen** for global illumination and reflections. For software ray tracing, also enable **Generate Mesh Distance Fields**.

## C++ usage

Add `DynamicRuntimeMesh` and `GeometryCore` to your module dependencies in `Build.cs`.

```cpp
#include "DynamicRuntimeMeshComponent.h"
#include "GameFramework/Actor.h"

UDynamicRuntimeMeshComponent* AddSurface(
    AActor* Owner, UE::Geometry::FDynamicMesh3&& Geometry, UMaterialInterface* Material)
{
    auto* Surface = NewObject<UDynamicRuntimeMeshComponent>(Owner);
    Owner->AddInstanceComponent(Surface);
    Surface->SetupAttachment(Owner->GetRootComponent());
    Surface->SetMaterial(0, Material);
    Surface->SetDistanceFieldResolutionScale(1.f);
    Surface->SetMaxLumenCards(32);
    Surface->SetMesh(MoveTemp(Geometry));
    Surface->RegisterComponent();
    return Surface;
}
```

Call `NotifyMeshUpdated()` after editing the mesh directly.

## License

[MIT](LICENSE) © 2026 Cássio A. Maciel.
