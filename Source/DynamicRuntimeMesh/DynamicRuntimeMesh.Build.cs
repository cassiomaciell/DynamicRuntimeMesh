using UnrealBuildTool;

public class DynamicRuntimeMesh : ModuleRules
{
    public DynamicRuntimeMesh(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "GeometryCore", "GeometryFramework", "RenderCore", "RHI" });
        if (Target.bBuildEditor)
            PrivateDependencyModuleNames.Add("MeshUtilities"); // MeshCardBuild.h editor include
    }
}
