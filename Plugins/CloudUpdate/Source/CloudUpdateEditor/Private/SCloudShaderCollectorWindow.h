#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SEditableTextBox;
class SMultiLineEditableTextBox;
class STextBlock;

/**
 * 原生 Slate 编辑器工具窗口：着色器预编译收集器
 * 支持按目录或按关卡依赖扫描材质并生成/更新 UCloudShaderPrecacheManifest 数据资产。
 */
class SCloudShaderCollectorWindow : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SCloudShaderCollectorWindow) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	FReply OnCollectClicked();
	FReply OnClearCacheMarkerClicked();

	static TArray<FString> ParseLines(const FString& RawText);

	TSharedPtr<SEditableTextBox> ManifestPathBox;
	TSharedPtr<SMultiLineEditableTextBox> ScanDirsBox;
	TSharedPtr<SMultiLineEditableTextBox> ExcludePrefixesBox;
	TSharedPtr<SMultiLineEditableTextBox> ScanMapsBox;
	TSharedPtr<STextBlock> ResultTextBlock;

	bool bCollectFromMapsOnly = false;
	bool bApplyToSettings = true;
};
