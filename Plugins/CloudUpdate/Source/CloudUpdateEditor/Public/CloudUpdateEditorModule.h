#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

DECLARE_LOG_CATEGORY_EXTERN(LogCloudUpdateEditor, Log, All);

class FCloudUpdateEditorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	static const FName ShaderCollectorTabName;

private:
	void RegisterMenus();
	TSharedRef<class SDockTab> OnSpawnShaderCollectorTab(const class FSpawnTabArgs& SpawnTabArgs);
	void OpenShaderCollectorTab();
};
