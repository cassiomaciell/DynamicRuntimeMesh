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

## Visibility and lighting during edits

These C++ options are off by default. Configure them before registration or before an update that recreates the scene proxy.

| Component member | When to use it |
| --- | --- |
| `OcclusionPadding` | Expand occlusion query bounds by a positive world-space margin in centimeters. Geometry and collision bounds stay unchanged. |
| `bSkipOcclusionQueries` | Keep newly exposed surfaces visible when old occlusion results could hide them. This can increase rendering cost. |
| `bRetainLightingDuringRebuild` | Keep the previous distance field and Lumen cards while an asynchronous density mesh rebuild runs. Requires a density sampler and both generation options. |

Retained lighting can briefly represent the old shape. Use it for local edits where the previous shape remains a reasonable approximation. Clearing the mesh or unregistering the component releases its lighting.

## License

[MIT](LICENSE) © 2026 Cássio A. Maciel.
