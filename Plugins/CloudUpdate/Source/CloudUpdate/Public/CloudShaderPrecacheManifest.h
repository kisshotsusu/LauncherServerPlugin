#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Materials/MaterialInterface.h"
#include "CloudShaderPrecacheManifest.generated.h"

/**
 * 通用着色器/PSO 预编译清单数据资产。
 * 由 CloudUpdateEditor 收集工具扫描项目资源或指定关卡依赖后写入，运行时按软引用分批预缓存 PSO。
 * 不耦合具体项目路径，可随插件跨工程复用。
 */
UCLASS(BlueprintType)
class CLOUDUPDATE_API UCloudShaderPrecacheManifest : public UPrimaryDataAsset
{
	GENERATED_BODY()

public:
	/** 需要预编译 PSO 的材质与材质实例软引用列表 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ShaderPrecache")
	TArray<TSoftObjectPtr<UMaterialInterface>> Materials;

	/** 清单指纹（基于已排序材质路径计算），用于识别清单变化以触发重新预编译 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ShaderPrecache")
	FString ManifestFingerprint;

	/** 最近一次收集时间（UTC ISO8601） */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ShaderPrecache")
	FString LastCollectedUtc;

	/** 编辑器收集工具默认扫描的资产目录列表（如 /Game） */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ShaderPrecache|Collector")
	TArray<FString> ScanDirectories;

	/** 编辑器收集工具可选指定的关卡列表；开启仅收集关卡依赖时生效 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ShaderPrecache|Collector")
	TArray<FSoftObjectPath> ScanMaps;

	/** 是否仅收集 ScanMaps 中依赖到的材质 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ShaderPrecache|Collector")
	bool bCollectFromMapsOnly = false;

	/** 排除路径前缀（例如 /Engine、/Game/Developers 等） */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ShaderPrecache|Collector")
	TArray<FString> ExcludePathPrefixes;

	UFUNCTION(BlueprintPure, Category = "CloudUpdate|ShaderPrecompile")
	int32 GetMaterialCount() const { return Materials.Num(); }

	/** 根据当前 Materials 列表重新计算排序后的稳定指纹 */
	void RecomputeFingerprint();
};
