#include "CloudShaderPrecompileSubsystem.h"
#include "CloudShaderPrecacheManifest.h"
#include "CloudUpdate.h"
#include "CloudUpdateSettings.h"
#include "CloudUpdateSubsystem.h"
#include "Engine/Engine.h"
#include "LocalVertexFactory.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PipelineStateCache.h"
#include "RHI.h"
#include "ShaderPipelineCache.h"

namespace
{
	FString ResolveResourceVersion(const FString& InVersion)
	{
		if (!InVersion.IsEmpty())
		{
			return InVersion;
		}
		if (UCloudUpdateSubsystem* UpdateSub = UCloudUpdateSubsystem::GetCloudUpdateSubsystem())
		{
			return UpdateSub->GetLocalResourceVersion();
		}
		return FString();
	}
}

void UCloudShaderPrecompileSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	CachedProgress = FCloudShaderPrecompileProgress();
}

void UCloudShaderPrecompileSubsystem::Deinitialize()
{
	CancelPrecompile();
	Super::Deinitialize();
}

UCloudShaderPrecompileSubsystem* UCloudShaderPrecompileSubsystem::GetShaderPrecompileSubsystem()
{
	return GEngine ? GEngine->GetEngineSubsystem<UCloudShaderPrecompileSubsystem>() : nullptr;
}

FString UCloudShaderPrecompileSubsystem::GetGraphicsEnvironmentKey()
{
	const FString Adapter = GRHIAdapterName.IsEmpty() ? TEXT("UnknownGPU") : GRHIAdapterName;
	const FString Driver = GRHIAdapterUserDriverVersion.IsEmpty() ? TEXT("UnknownDriver") : GRHIAdapterUserDriverVersion;
	const FString RhiName = GDynamicRHI ? FString(GDynamicRHI->GetName()) : TEXT("NoRHI");
	return FString::Printf(TEXT("%s|%s|%s|%d"), *RhiName, *Adapter, *Driver, static_cast<int32>(GMaxRHIFeatureLevel));
}

FString UCloudShaderPrecompileSubsystem::GetCacheMarkerFilePath()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("CloudUpdate"), TEXT("shader_precache_state.txt"));
}

FString UCloudShaderPrecompileSubsystem::BuildCacheKey(const FString& ResourceVersion, const FString& ManifestFingerprint) const
{
	return FString::Printf(TEXT("v1|%s|%s|%s"), *ResourceVersion, *ManifestFingerprint, *GetGraphicsEnvironmentKey());
}

FString UCloudShaderPrecompileSubsystem::ReadStoredCacheKey() const
{
	FString Content;
	if (FFileHelper::LoadFileToString(Content, *GetCacheMarkerFilePath()))
	{
		return Content.TrimStartAndEnd();
	}
	return FString();
}

void UCloudShaderPrecompileSubsystem::WriteStoredCacheKey(const FString& CacheKey) const
{
	const FString FilePath = GetCacheMarkerFilePath();
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(FilePath), true);
	FFileHelper::SaveStringToFile(CacheKey, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

void UCloudShaderPrecompileSubsystem::ClearPrecompileCacheMarker()
{
	IFileManager::Get().Delete(*GetCacheMarkerFilePath(), false, true, true);
}

bool UCloudShaderPrecompileSubsystem::IsPrecompileNeeded(const FString& ResourceVersion) const
{
	const UCloudUpdateSettings* Settings = UCloudUpdateSettings::Get();
	if (!Settings || !Settings->bEnableShaderPrecompile)
	{
		return false;
	}
#if WITH_EDITOR
	if (Settings->bSkipShaderPrecompileInEditor)
	{
		return false;
	}
#endif
	if (FShaderPipelineCache::NumPrecompilesRemaining() > 0)
	{
		return true;
	}
	if (Settings->ShaderPrecacheManifest.IsNull())
	{
		return false;
	}
	const FString ResolvedVersion = ResolveResourceVersion(ResourceVersion);
	const FString StoredKey = ReadStoredCacheKey();
	if (StoredKey.IsEmpty())
	{
		return true;
	}
	// 如果版本前缀或图形环境发生变化，则需要重新预编译
	const FString ExpectedPrefix = FString::Printf(TEXT("v1|%s|"), *ResolvedVersion);
	const FString ExpectedSuffix = FString::Printf(TEXT("|%s"), *GetGraphicsEnvironmentKey());
	return !(StoredKey.StartsWith(ExpectedPrefix) && StoredKey.EndsWith(ExpectedSuffix));
}

bool UCloudShaderPrecompileSubsystem::StartPrecompile(const FString& ResourceVersion, bool bForceRecompile)
{
	if (bRunning)
	{
		return true;
	}

	const UCloudUpdateSettings* Settings = UCloudUpdateSettings::Get();
	if (!Settings || !Settings->bEnableShaderPrecompile)
	{
		FinishPrecompile(true, true, false, TEXT("着色器预编译未启用，已跳过。"));
		return false;
	}

#if WITH_EDITOR
	if (Settings->bSkipShaderPrecompileInEditor && !bForceRecompile)
	{
		FinishPrecompile(true, true, false, TEXT("编辑器模式下已配置跳过着色器预编译。"));
		return false;
	}
#endif

	ActiveResourceVersion = ResolveResourceVersion(ResourceVersion);
	bForceRun = bForceRecompile;
	BatchSize = FMath::Clamp(Settings->ShaderPrecompileBatchSize, 1, 64);
	PendingMaterialPaths.Reset();
	NextMaterialIndex = 0;
	ProcessedMaterialCount = 0;
	WaitDriverElapsed = 0.0f;
	bBatchLoadInFlight = false;
	LoadedManifest = nullptr;
	CurrentAssetDisplayName.Reset();

	InitialBundledPSOCount = static_cast<int32>(FShaderPipelineCache::NumPrecompilesRemaining());
	const bool bHasManifest = !Settings->ShaderPrecacheManifest.IsNull();

	if (InitialBundledPSOCount == 0 && !bHasManifest)
	{
		FinishPrecompile(true, true, false, TEXT("无待编译着色器清单或管线缓存。"));
		return false;
	}

	bRunning = true;
	bBoostedBatchMode = true;
	FShaderPipelineCache::SetBatchMode(FShaderPipelineCache::BatchMode::Fast);
	FShaderPipelineCache::ResumeBatching();
	PipelineStateCache::PrecachePSOsBoostToHighestPriority(true);

	if (bHasManifest)
	{
		Stage = EStage::LoadingManifest;
		CachedProgress = FCloudShaderPrecompileProgress();
		CachedProgress.bActive = true;
		CachedProgress.BundledPSORemaining = InitialBundledPSOCount;
		CachedProgress.StageText = TEXT("正在加载着色器清单…");
		OnPrecompileProgress.Broadcast(CachedProgress);

		const FSoftObjectPath ManifestPath = Settings->ShaderPrecacheManifest.ToSoftObjectPath();
		ManifestHandle = StreamableManager.RequestAsyncLoad(
			ManifestPath,
			FStreamableDelegate::CreateUObject(this, &UCloudShaderPrecompileSubsystem::OnManifestLoaded),
			FStreamableManager::AsyncLoadHighPriority);
	}
	else
	{
		Stage = EStage::CompilingBundledPSO;
		UpdateProgressSnapshot();
	}

	if (!TickerHandle.IsValid())
	{
		TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateUObject(this, &UCloudShaderPrecompileSubsystem::TickPrecompile), 0.05f);
	}

	return true;
}

void UCloudShaderPrecompileSubsystem::OnManifestLoaded()
{
	if (!bRunning)
	{
		return;
	}

	const UCloudUpdateSettings* Settings = UCloudUpdateSettings::Get();
	LoadedManifest = Settings ? Settings->ShaderPrecacheManifest.Get() : nullptr;

	if (LoadedManifest)
	{
		ActiveManifestFingerprint = LoadedManifest->ManifestFingerprint;
		const FString TargetKey = BuildCacheKey(ActiveResourceVersion, ActiveManifestFingerprint);
		if (!bForceRun && InitialBundledPSOCount == 0 && ReadStoredCacheKey() == TargetKey)
		{
			FinishPrecompile(true, true, false, TEXT("当前版本着色器已完成预编译缓存，自动跳过。"));
			return;
		}

		PendingMaterialPaths.Reserve(LoadedManifest->Materials.Num());
		for (const TSoftObjectPtr<UMaterialInterface>& MatRef : LoadedManifest->Materials)
		{
			const FSoftObjectPath Path = MatRef.ToSoftObjectPath();
			if (Path.IsValid())
			{
				PendingMaterialPaths.Add(Path);
			}
		}
	}
	else
	{
		UE_LOG(LogCloudUpdate, Warning, TEXT("ShaderPrecache: Failed to load configured manifest asset."));
	}

	if (InitialBundledPSOCount > 0)
	{
		Stage = EStage::CompilingBundledPSO;
	}
	else if (PendingMaterialPaths.Num() > 0)
	{
		Stage = EStage::PrecompilingMaterials;
	}
	else
	{
		FinishPrecompile(true, true, false, TEXT("着色器清单为空，无需预编译。"));
		return;
	}

	UpdateProgressSnapshot();
}

void UCloudShaderPrecompileSubsystem::AdvanceMaterialBatch()
{
	if (!bRunning || bBatchLoadInFlight)
	{
		return;
	}

	if (NextMaterialIndex >= PendingMaterialPaths.Num())
	{
		Stage = EStage::WaitingDriverRequests;
		WaitDriverElapsed = 0.0f;
		return;
	}

	const int32 EndIndex = FMath::Min(NextMaterialIndex + BatchSize, PendingMaterialPaths.Num());
	TArray<FSoftObjectPath> BatchPaths;
	BatchPaths.Reserve(EndIndex - NextMaterialIndex);
	for (int32 Idx = NextMaterialIndex; Idx < EndIndex; ++Idx)
	{
		BatchPaths.Add(PendingMaterialPaths[Idx]);
	}
	NextMaterialIndex = EndIndex;
	bBatchLoadInFlight = true;

	BatchHandle = StreamableManager.RequestAsyncLoad(
		BatchPaths,
		FStreamableDelegate::CreateWeakLambda(this, [this, BatchPaths]()
		{
			bBatchLoadInFlight = false;
			if (!bRunning)
			{
				return;
			}

			const FVertexFactoryType* LocalVF = &FLocalVertexFactory::StaticType;
			FPSOPrecacheParams PrecacheParams;
			PrecacheParams.SetMobility(EComponentMobility::Static);

			for (const FSoftObjectPath& Path : BatchPaths)
			{
				CurrentAssetDisplayName = Path.GetAssetName();
				if (UMaterialInterface* Mat = Cast<UMaterialInterface>(Path.ResolveObject()))
				{
					TArray<FMaterialPSOPrecacheRequestID> RequestIDs;
					Mat->PrecachePSOs(MakeArrayView(&LocalVF, 1), PrecacheParams, EPSOPrecachePriority::High, RequestIDs);
				}
				++ProcessedMaterialCount;
			}

			// 释放本批强引用，避免加载大量材质造成内存峰值
			if (BatchHandle.IsValid())
			{
				BatchHandle->ReleaseHandle();
				BatchHandle.Reset();
			}

			UpdateProgressSnapshot();
		}),
		FStreamableManager::DefaultAsyncLoadPriority);
}

bool UCloudShaderPrecompileSubsystem::TickPrecompile(float DeltaTime)
{
	if (!bRunning)
	{
		return false;
	}

	switch (Stage)
	{
	case EStage::LoadingManifest:
		break;

	case EStage::CompilingBundledPSO:
		if (FShaderPipelineCache::NumPrecompilesRemaining() == 0)
		{
			if (PendingMaterialPaths.Num() > 0)
			{
				Stage = EStage::PrecompilingMaterials;
			}
			else
			{
				Stage = EStage::WaitingDriverRequests;
				WaitDriverElapsed = 0.0f;
			}
		}
		break;

	case EStage::PrecompilingMaterials:
		// 如果驱动层积压过多，稍作限流，防止卡顿与显存尖峰
		if (!bBatchLoadInFlight && PipelineStateCache::NumActivePrecacheRequests() < 128)
		{
			AdvanceMaterialBatch();
		}
		break;

	case EStage::WaitingDriverRequests:
		WaitDriverElapsed += DeltaTime;
		if (PipelineStateCache::NumActivePrecacheRequests() == 0 || WaitDriverElapsed >= MaxWaitDriverSeconds)
		{
			if (!ActiveManifestFingerprint.IsEmpty())
			{
				WriteStoredCacheKey(BuildCacheKey(ActiveResourceVersion, ActiveManifestFingerprint));
			}
			FinishPrecompile(true, false, false, TEXT("着色器预编译完成。"));
			return false;
		}
		break;

	default:
		break;
	}

	UpdateProgressSnapshot();
	return bRunning;
}

void UCloudShaderPrecompileSubsystem::UpdateProgressSnapshot()
{
	const int32 BundledRemaining = static_cast<int32>(FShaderPipelineCache::NumPrecompilesRemaining());
	const int32 BundledCompleted = FMath::Max(0, InitialBundledPSOCount - BundledRemaining);
	const int32 ActiveDriver = static_cast<int32>(PipelineStateCache::NumActivePrecacheRequests());

	const int32 Total = FMath::Max(1, InitialBundledPSOCount + PendingMaterialPaths.Num());
	const int32 Completed = FMath::Clamp(BundledCompleted + ProcessedMaterialCount, 0, Total);

	CachedProgress.bActive = bRunning;
	CachedProgress.bCompleted = !bRunning && CachedProgress.bCompleted;
	CachedProgress.TotalCount = InitialBundledPSOCount + PendingMaterialPaths.Num();
	CachedProgress.CompletedCount = Completed;
	CachedProgress.BundledPSORemaining = BundledRemaining;
	CachedProgress.ActiveDriverPSORequests = ActiveDriver;
	CachedProgress.CurrentAssetName = CurrentAssetDisplayName;

	float RawProgress = static_cast<float>(Completed) / static_cast<float>(Total);
	if (Stage == EStage::WaitingDriverRequests && ActiveDriver > 0)
	{
		RawProgress = FMath::Min(0.99f, RawProgress);
	}
	CachedProgress.Progress = FMath::Clamp(RawProgress, 0.0f, 1.0f);

	switch (Stage)
	{
	case EStage::LoadingManifest:
		CachedProgress.StageText = TEXT("正在加载着色器清单…");
		break;
	case EStage::CompilingBundledPSO:
		CachedProgress.StageText = FString::Printf(TEXT("正在预编译管线缓存（剩余 %d）"), BundledRemaining);
		break;
	case EStage::PrecompilingMaterials:
		CachedProgress.StageText = FString::Printf(TEXT("正在预编译材质着色器（%d/%d）"), ProcessedMaterialCount, PendingMaterialPaths.Num());
		break;
	case EStage::WaitingDriverRequests:
		CachedProgress.StageText = ActiveDriver > 0
			? FString::Printf(TEXT("正在完成图形管线优化（剩余 %d）"), ActiveDriver)
			: TEXT("着色器预编译完成");
		break;
	default:
		break;
	}

	OnPrecompileProgress.Broadcast(CachedProgress);
}

void UCloudShaderPrecompileSubsystem::CancelPrecompile()
{
	if (!bRunning)
	{
		return;
	}
	FinishPrecompile(false, false, true, TEXT("已跳过着色器预编译。"));
}

void UCloudShaderPrecompileSubsystem::RestoreBatchMode()
{
	if (bBoostedBatchMode)
	{
		FShaderPipelineCache::SetBatchMode(FShaderPipelineCache::BatchMode::Background);
		PipelineStateCache::PrecachePSOsBoostToHighestPriority(false);
		bBoostedBatchMode = false;
	}
}

void UCloudShaderPrecompileSubsystem::FinishPrecompile(bool bSuccess, bool bSkipped, bool bCancelled, const FString& Message)
{
	bRunning = false;
	Stage = EStage::Idle;
	bBatchLoadInFlight = false;

	if (TickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		TickerHandle.Reset();
	}
	if (BatchHandle.IsValid())
	{
		BatchHandle->CancelHandle();
		BatchHandle.Reset();
	}
	if (ManifestHandle.IsValid())
	{
		ManifestHandle->CancelHandle();
		ManifestHandle.Reset();
	}
	LoadedManifest = nullptr;

	RestoreBatchMode();

	const int32 CompiledTotal = FMath::Max(0, InitialBundledPSOCount - static_cast<int32>(FShaderPipelineCache::NumPrecompilesRemaining())) + ProcessedMaterialCount;

	CachedProgress.bActive = false;
	CachedProgress.bCompleted = bSuccess;
	CachedProgress.bSkippedCached = bSkipped;
	CachedProgress.bCancelled = bCancelled;
	CachedProgress.Progress = bSuccess ? 1.0f : CachedProgress.Progress;
	CachedProgress.StageText = Message;

	OnPrecompileProgress.Broadcast(CachedProgress);
	OnPrecompileFinished.Broadcast(bSuccess, bSkipped, CompiledTotal, Message);
}
