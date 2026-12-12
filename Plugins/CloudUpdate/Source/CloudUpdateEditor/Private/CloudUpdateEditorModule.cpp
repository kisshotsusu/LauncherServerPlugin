#include "CloudUpdateEditorModule.h"
#include "Framework/Docking/TabManager.h"
#include "SCloudShaderCollectorWindow.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"

DEFINE_LOG_CATEGORY(LogCloudUpdateEditor);

#define LOCTEXT_NAMESPACE "FCloudUpdateEditorModule"

const FName FCloudUpdateEditorModule::ShaderCollectorTabName(TEXT("CloudUpdateShaderCollectorTab"));

void FCloudUpdateEditorModule::StartupModule()
{
	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(
		ShaderCollectorTabName,
		FOnSpawnTab::CreateRaw(this, &FCloudUpdateEditorModule::OnSpawnShaderCollectorTab))
		.SetDisplayName(LOCTEXT("ShaderCollectorTabTitle", "着色器预编译收集器"))
		.SetMenuType(ETabSpawnerMenuType::Hidden);

	UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FCloudUpdateEditorModule::RegisterMenus));
}

void FCloudUpdateEditorModule::ShutdownModule()
{
	UToolMenus::UnRegisterStartupCallback(this);
	UToolMenus::UnregisterOwner(this);
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(ShaderCollectorTabName);
}

void FCloudUpdateEditorModule::RegisterMenus()
{
	FToolMenuOwnerScoped OwnerScoped(this);
	if (UToolMenu* ToolsMenu = UToolMenus::Get()->ExtendMenu("LevelEditor.MainMenu.Tools"))
	{
		FToolMenuSection& Section = ToolsMenu->FindOrAddSection("CloudUpdateTools", LOCTEXT("CloudUpdateToolsSection", "CloudUpdate"));
		Section.AddMenuEntry(
			"OpenCloudShaderCollector",
			LOCTEXT("OpenCloudShaderCollectorLabel", "着色器预编译收集器 (Shader Collector)"),
			LOCTEXT("OpenCloudShaderCollectorTooltip", "扫描项目材质并生成 CloudUpdate 启动期着色器预编译清单资产"),
			FSlateIcon(),
			FUIAction(FExecuteAction::CreateRaw(this, &FCloudUpdateEditorModule::OpenShaderCollectorTab)));
	}
}

TSharedRef<SDockTab> FCloudUpdateEditorModule::OnSpawnShaderCollectorTab(const FSpawnTabArgs& SpawnTabArgs)
{
	return SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		[
			SNew(SCloudShaderCollectorWindow)
		];
}

void FCloudUpdateEditorModule::OpenShaderCollectorTab()
{
	FGlobalTabmanager::Get()->TryInvokeTab(ShaderCollectorTabName);
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FCloudUpdateEditorModule, CloudUpdateEditor)
