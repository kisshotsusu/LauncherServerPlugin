#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "CloudShaderCollectorLibrary.generated.h"

class UCloudShaderPrecacheManifest;

USTRUCT(BlueprintType)
struct CLOUDUPDATEEDITOR_API FCloudShaderCollectParams
{
	GENERATED_BODY()

	/** 目标清单资产包路径（例如 /CloudUpdate/ShaderPrecache/DA_ShaderPrecacheManifest） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CloudUpdate|ShaderCollector")
	FString ManifestPackagePath = TEXT("/CloudUpdate/ShaderPrecache/DA_ShaderPrecacheManifest");

	/** 扫描目录列表（如 /Game） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CloudUpdate|ShaderCollector")
	TArray<FString> ScanDirectories = { TEXT("/Game") };

	/** 排除路径前缀 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CloudUpdate|ShaderCollector")
	TArray<FString> ExcludePathPrefixes = { TEXT("/Engine"), TEXT("/Game/Developers"), TEXT("/Game/Collections") };

	/** 若为 true，则仅递归收集 ScanMaps 依赖到的材质 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CloudUpdate|ShaderCollector")
	bool bCollectFromMapsOnly = false;

	/** 可选指定关卡包路径（例如 /Game/Maps/MainMenu） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CloudUpdate|ShaderCollector")
	TArray<FString> ScanMaps;

	/** 是否自动将该清单写入 CloudUpdate 项目设置并保存 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CloudUpdate|ShaderCollector")
	bool bApplyToProjectSettings = true;
};

USTRUCT(BlueprintType)
struct CLOUDUPDATEEDITOR_API FCloudShaderCollectResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderCollector")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderCollector")
	int32 CollectedCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderCollector")
	FString ManifestObjectPath;

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderCollector")
	FString Fingerprint;

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderCollector")
	FString Message;
};

/**
 * 编辑器着色器收集函数库（支持 Slate 工具窗口、Python 脚本与自动化管线调用）。
 */
UCLASS()
class CLOUDUPDATEEDITOR_API UCloudShaderCollectorLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "CloudUpdate|Editor|ShaderCollector")
	static FCloudShaderCollectResult CollectShadersToManifest(const FCloudShaderCollectParams& Params);
};
