#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/StreamableManager.h"
#include "Subsystems/EngineSubsystem.h"
#include "CloudShaderPrecompileSubsystem.generated.h"

class UCloudShaderPrecacheManifest;
class UMaterialInterface;

/** 着色器 / PSO 预编译实时进度（供蓝图与 UMG 展示） */
USTRUCT(BlueprintType)
struct CLOUDUPDATE_API FCloudShaderPrecompileProgress
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	bool bActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	bool bCompleted = false;

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	bool bSkippedCached = false;

	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	bool bCancelled = false;

	/** 总任务项（打包 PSO 初始剩余数 + 清单材质总数） */
	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	int32 TotalCount = 0;

	/** 已完成项 */
	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	int32 CompletedCount = 0;

	/** 引擎 Bundled PSO 剩余数（FShaderPipelineCache） */
	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	int32 BundledPSORemaining = 0;

	/** 当前驱动层活跃的 PSO 预缓存请求数（PipelineStateCache） */
	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	int32 ActiveDriverPSORequests = 0;

	/** 0.0 ~ 1.0 */
	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	float Progress = 0.0f;

	/** 当前正在处理的材质名 */
	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	FString CurrentAssetName;

	/** 阶段描述（便于 UI 直接展示） */
	UPROPERTY(BlueprintReadOnly, Category = "CloudUpdate|ShaderPrecompile")
	FString StageText;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnCloudShaderPrecompileProgress, const FCloudShaderPrecompileProgress&, Progress);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FOnCloudShaderPrecompileFinished, bool, bSuccess, bool, bSkipped, int32, CompiledCount, const FString&, Message);

/**
 * 运行时着色器 / PSO 预编译子系统。
 * 结合 UE5 Bundled ShaderPipelineCache (Fast BatchMode) 与清单驱动的材质 PSO 预缓存，
 * 分帧异步加载并触发 PrecachePSOs，同时按“资源版本 + 清单指纹 + GPU/RHI”记录完成标记，避免重复预编译。
 */
UCLASS(BlueprintType)
class CLOUDUPDATE_API UCloudShaderPrecompileSubsystem : public UEngineSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	UFUNCTION(BlueprintPure, Category = "CloudUpdate|ShaderPrecompile")
	static UCloudShaderPrecompileSubsystem* GetShaderPrecompileSubsystem();

	/**
	 * 启动着色器预编译。
	 * @param ResourceVersion 当前本地资源版本号（用于缓存键，留空会自动尝试读取 CloudUpdateSubsystem）
	 * @param bForceRecompile 忽略本地缓存标记强制重编
	 * @return true 表示已启动异步预编译；false 表示无需预编译或已立即完成（同时会广播 OnFinished）
	 */
	UFUNCTION(BlueprintCallable, Category = "CloudUpdate|ShaderPrecompile")
	bool StartPrecompile(const FString& ResourceVersion = TEXT(""), bool bForceRecompile = false);

	/** 取消当前预编译并恢复后台低优先级模式 */
	UFUNCTION(BlueprintCallable, Category = "CloudUpdate|ShaderPrecompile")
	void CancelPrecompile();

	UFUNCTION(BlueprintPure, Category = "CloudUpdate|ShaderPrecompile")
	bool IsPrecompiling() const { return bRunning; }

	UFUNCTION(BlueprintPure, Category = "CloudUpdate|ShaderPrecompile")
	FCloudShaderPrecompileProgress GetPrecompileProgress() const { return CachedProgress; }

	/** 检查是否需要预编译（例如配置开启、存在待编 PSO 或清单指纹/资源版本变化） */
	UFUNCTION(BlueprintPure, Category = "CloudUpdate|ShaderPrecompile")
	bool IsPrecompileNeeded(const FString& ResourceVersion = TEXT("")) const;

	/** 清除本地预编译完成标记，下次启动会重新执行预编译 */
	UFUNCTION(BlueprintCallable, Category = "CloudUpdate|ShaderPrecompile")
	void ClearPrecompileCacheMarker();

	/** 获取当前设备 RHI 与显卡指纹描述（供诊断/缓存键使用） */
	UFUNCTION(BlueprintPure, Category = "CloudUpdate|ShaderPrecompile")
	static FString GetGraphicsEnvironmentKey();

	UPROPERTY(BlueprintAssignable, Category = "CloudUpdate|ShaderPrecompile")
	FOnCloudShaderPrecompileProgress OnPrecompileProgress;

	UPROPERTY(BlueprintAssignable, Category = "CloudUpdate|ShaderPrecompile")
	FOnCloudShaderPrecompileFinished OnPrecompileFinished;

private:
	enum class EStage : uint8
	{
		Idle,
		LoadingManifest,
		CompilingBundledPSO,
		PrecompilingMaterials,
		WaitingDriverRequests
	};

	bool TickPrecompile(float DeltaTime);
	void OnManifestLoaded();
	void AdvanceMaterialBatch();
	void FinishPrecompile(bool bSuccess, bool bSkipped, bool bCancelled, const FString& Message);
	void RestoreBatchMode();
	void UpdateProgressSnapshot();

	static FString GetCacheMarkerFilePath();
	FString BuildCacheKey(const FString& ResourceVersion, const FString& ManifestFingerprint) const;
	FString ReadStoredCacheKey() const;
	void WriteStoredCacheKey(const FString& CacheKey) const;

	FStreamableManager StreamableManager;
	TSharedPtr<FStreamableHandle> ManifestHandle;
	TSharedPtr<FStreamableHandle> BatchHandle;

	UPROPERTY(Transient)
	TObjectPtr<UCloudShaderPrecacheManifest> LoadedManifest = nullptr;

	TArray<FSoftObjectPath> PendingMaterialPaths;
	int32 NextMaterialIndex = 0;
	int32 ProcessedMaterialCount = 0;
	int32 InitialBundledPSOCount = 0;
	int32 BatchSize = 8;
	bool bRunning = false;
	bool bBatchLoadInFlight = false;
	bool bBoostedBatchMode = false;
	bool bForceRun = false;
	float WaitDriverElapsed = 0.0f;
	float MaxWaitDriverSeconds = 15.0f;
	EStage Stage = EStage::Idle;

	FString ActiveResourceVersion;
	FString ActiveManifestFingerprint;
	FString CurrentAssetDisplayName;
	FCloudShaderPrecompileProgress CachedProgress;
	FTSTicker::FDelegateHandle TickerHandle;
};
