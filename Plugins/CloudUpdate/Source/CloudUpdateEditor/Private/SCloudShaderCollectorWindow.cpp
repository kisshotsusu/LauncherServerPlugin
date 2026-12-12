#include "SCloudShaderCollectorWindow.h"
#include "CloudShaderCollectorLibrary.h"
#include "CloudShaderPrecompileSubsystem.h"
#include "CloudUpdateSettings.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "CloudShaderCollectorWindow"

void SCloudShaderCollectorWindow::Construct(const FArguments& InArgs)
{
	FString DefaultManifestPath = TEXT("/CloudUpdate/ShaderPrecache/DA_ShaderPrecacheManifest");
	if (const UCloudUpdateSettings* Settings = UCloudUpdateSettings::Get())
	{
		if (!Settings->ShaderPrecacheManifest.IsNull())
		{
			const FString ExistingPkg = Settings->ShaderPrecacheManifest.ToSoftObjectPath().GetLongPackageName();
			if (!ExistingPkg.IsEmpty())
			{
				DefaultManifestPath = ExistingPkg;
			}
		}
	}

	ChildSlot
	[
		SNew(SBorder)
		.Padding(FMargin(16.0f))
		[
			SNew(SScrollBox)
			+ SScrollBox::Slot()
			[
				SNew(SVerticalBox)

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("Title", "CloudUpdate 着色器预编译收集器"))
					.Font(FCoreStyle::GetDefaultFontStyle("Bold", 15))
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 12.0f)
				[
					SNew(STextBlock)
					.AutoWrapText(true)
					.Text(LOCTEXT("Desc", "扫描项目目录或指定关卡引用的材质与材质实例，生成 UCloudShaderPrecacheManifest 资产供启动页在下载完资源后分批预编译 PSO。"))
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("ManifestPathLabel", "目标清单资产路径（Package Path）"))
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 10.0f)
				[
					SAssignNew(ManifestPathBox, SEditableTextBox)
					.Text(FText::FromString(DefaultManifestPath))
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("ScanDirsLabel", "扫描目录（每行一个，如 /Game）"))
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 10.0f)
				[
					SNew(SBox)
					.MinDesiredHeight(64.0f)
					[
						SAssignNew(ScanDirsBox, SMultiLineEditableTextBox)
						.Text(FText::FromString(TEXT("/Game")))
					]
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("ExcludeLabel", "排除路径前缀（每行一个）"))
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 10.0f)
				[
					SNew(SBox)
					.MinDesiredHeight(64.0f)
					[
						SAssignNew(ExcludePrefixesBox, SMultiLineEditableTextBox)
						.Text(FText::FromString(TEXT("/Engine\n/Game/Developers\n/Game/Collections")))
					]
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f)
				[
					SNew(SCheckBox)
					.IsChecked_Lambda([this]() { return bCollectFromMapsOnly ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState NewState) { bCollectFromMapsOnly = (NewState == ECheckBoxState::Checked); })
					[
						SNew(STextBlock)
						.Text(LOCTEXT("MapsOnlyCheck", "仅收集下方指定关卡递归依赖到的材质"))
					]
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f, 0.0f, 10.0f)
				[
					SNew(SBox)
					.MinDesiredHeight(64.0f)
					[
						SAssignNew(ScanMapsBox, SMultiLineEditableTextBox)
						.HintText(LOCTEXT("MapsHint", "每行一个关卡包路径，例如 /Game/Maps/MainLevel"))
					]
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f, 0.0f, 12.0f)
				[
					SNew(SCheckBox)
					.IsChecked_Lambda([this]() { return bApplyToSettings ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState NewState) { bApplyToSettings = (NewState == ECheckBoxState::Checked); })
					[
						SNew(STextBlock)
						.Text(LOCTEXT("ApplySettingsCheck", "收集完成后自动写入项目设置（CloudUpdate -> 着色器预编译清单资产）"))
					]
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 12.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.Padding(0.0f, 0.0f, 10.0f, 0.0f)
					[
						SNew(SButton)
						.ButtonStyle(FAppStyle::Get(), "PrimaryButton")
						.Text(LOCTEXT("CollectBtn", "开始收集着色器清单"))
						.OnClicked(this, &SCloudShaderCollectorWindow::OnCollectClicked)
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					[
						SNew(SButton)
						.Text(LOCTEXT("ClearCacheBtn", "清除本机预编译缓存标记"))
						.OnClicked(this, &SCloudShaderCollectorWindow::OnClearCacheMarkerClicked)
					]
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f, 0.0f, 8.0f)
				[
					SNew(SSeparator)
				]

				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SAssignNew(ResultTextBlock, STextBlock)
					.AutoWrapText(true)
					.Text(LOCTEXT("ReadyHint", "就绪。点击「开始收集着色器清单」以扫描资产。"))
				]
			]
		]
	];
}

TArray<FString> SCloudShaderCollectorWindow::ParseLines(const FString& RawText)
{
	TArray<FString> Lines;
	RawText.ParseIntoArrayLines(Lines, true);
	TArray<FString> Cleaned;
	for (const FString& Line : Lines)
	{
		const FString Trimmed = Line.TrimStartAndEnd();
		if (!Trimmed.IsEmpty())
		{
			Cleaned.Add(Trimmed);
		}
	}
	return Cleaned;
}

FReply SCloudShaderCollectorWindow::OnCollectClicked()
{
	FCloudShaderCollectParams Params;
	Params.ManifestPackagePath = ManifestPathBox.IsValid() ? ManifestPathBox->GetText().ToString().TrimStartAndEnd() : FString();
	Params.ScanDirectories = ScanDirsBox.IsValid() ? ParseLines(ScanDirsBox->GetText().ToString()) : TArray<FString>();
	Params.ExcludePathPrefixes = ExcludePrefixesBox.IsValid() ? ParseLines(ExcludePrefixesBox->GetText().ToString()) : TArray<FString>();
	Params.ScanMaps = ScanMapsBox.IsValid() ? ParseLines(ScanMapsBox->GetText().ToString()) : TArray<FString>();
	Params.bCollectFromMapsOnly = bCollectFromMapsOnly;
	Params.bApplyToProjectSettings = bApplyToSettings;

	const FCloudShaderCollectResult Result = UCloudShaderCollectorLibrary::CollectShadersToManifest(Params);
	if (ResultTextBlock.IsValid())
	{
		ResultTextBlock->SetText(FText::FromString(Result.Message));
	}
	return FReply::Handled();
}

FReply SCloudShaderCollectorWindow::OnClearCacheMarkerClicked()
{
	if (UCloudShaderPrecompileSubsystem* Sub = UCloudShaderPrecompileSubsystem::GetShaderPrecompileSubsystem())
	{
		Sub->ClearPrecompileCacheMarker();
		if (ResultTextBlock.IsValid())
		{
			ResultTextBlock->SetText(LOCTEXT("ClearedCache", "已清除本机着色器预编译缓存标记，下次进入启动页将重新执行预编译。"));
		}
	}
	return FReply::Handled();
}

#undef LOCTEXT_NAMESPACE
