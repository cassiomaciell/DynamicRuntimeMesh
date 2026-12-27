#pragma once

#include "Containers/Ticker.h"
#include "Modules/ModuleInterface.h"

/** Owns the game-thread ticker that dispatches runtime lighting builds. */
class FDynamicRuntimeMeshModule final : public IModuleInterface
{
    FTSTicker::FDelegateHandle LightingTicker;

public:
    void StartupModule() override;
    void ShutdownModule() override;
};
