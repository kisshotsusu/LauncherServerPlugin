#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "CloudUpdateTypes.h"

class UCloudUpdateSubsystem;
class FJsonObject;

/** 云更新核心逻辑（非 UObject，生命周期跟随子系统） */
class FCloudUpdateService : public TSharedFromThis<FCloudUpdateService>
{
public:
	/** 完整性检查的后台哈希计算结果（由 RunLocalComparison 产出，CompareLocalResults 消费） */
	struct FCompareResult
	{
		int32 Index = 0;
		bool bExists = false;
		int64 Size = 0;
		FString Hash;
	};

	explicit FCloudUpdateService(UCloudUpdateSubsystem* InOwner);
	~FCloudUpdateService();

	bool IsBusy() const { return bBusy; }

	void CheckIntegrity(ECloudCheckMode InMode);
	void RepairIssues();
	void CheckForUpdates();
	void ApplyUpdate(const FString& InVersionId);
	void ApplyLatestUpdate();
	void QueryPendingUpdateSize();
 void QueryUpdatePlan();
 FString GetLocalGameVersion() const;
 FString GetPendingResourceVersion() const;
 void PromotePendingResourceVersion();
 const FCloudUpdatePlan& GetUpdatePlan() const { return UpdatePlan; }
 const FCloudDownloadProgressInfo& GetDownloadProgress() const { return DownloadProgress; }
	void Abort();
	void DetachOwner() { Owner = nullptr; Abort(); }

	FString GetLocalVersion() const;
	void SetLocalVersion(const FString& InVersionId);
	FString GetServerUrl() const;
	void SetServerUrl(const FString& InUrl);

	/** 应用局域网回退后实际生效的服务器地址（供 UI / 日志展示）。 */
	FString GetEffectiveServerUrl() const;
	/** 本进程内是否真的发生过局域网回退。 */
	bool IsLanFallbackActive() const;
	/** 最近一次回退判定的说明（含命中的本机 IP）。 */
	FString GetLanFallbackReason() const;
	/** 切换网络/服务器后清空判定缓存，使下次请求重新解析。 */
	void InvalidateLanFallbackCache();

private:
#if WITH_DEV_AUTOMATION_TESTS
	friend struct FCloudUpdateServiceTestAccess;
 friend struct FCloudUpdateMetricsTestAccess;
#endif
	UCloudUpdateSubsystem* Owner = nullptr;

	bool bBusy = false;
	bool bAbortRequested = false;

	ECloudCheckMode IntegrityMode = ECloudCheckMode::FullHash;
	TArray<FCloudFileIssue> PendingIssues;
	FCloudUpdateManifest ServerManifest;

	FString PendingVersionId;
	TArray<FCloudDownloadFile> PendingFiles;
	int32 CurrentFileIndex = 0;
	int32 CompletedFiles = 0;
	int32 FailedFiles = 0;
	/** 本次任务失败的文件名，用于把"哪个文件失败"带进给用户的提示里 */
	TArray<FString> FailedFileNames;
	bool bIoStoreApplied = false;
	bool bDirectIoStore = false;
	bool bRestartRequired = false;
	/** 查询更新大小时的待更新列表（复用 CheckForUpdates 解析结果） */
	bool bQueryingUpdateSize = false;
	bool bResolvingLatestUpdate = false;
 TArray<FString> LatestUpdateQueue;
 struct FPlannedVersion
 {
  FCloudUpdateVersionInfo Info;
  TArray<FCloudDownloadFile> Files;
  bool bRestartRequired = false;
 };
 FCloudUpdatePlan UpdatePlan;
 FCloudDownloadProgressInfo DownloadProgress;
 FCloudMergeProgressInfo MergeProgress;
 TArray<FPlannedVersion> PlannedVersions;
 TArray<FCloudUpdateVersionInfo> PlanPendingVersions;
 FString PlanLatestVersion;
 FString PlanMessage;
 int32 PlanDescriptorIndex = 0;
 bool bQueryingPlan = false;
 bool bTransferSessionActive = false;
 struct FTransfer
 {
  FString Key;
  int64 Size = 0;
  int64 Bytes = 0;
  bool bSizeKnown = false;
  bool bCompleted = false;
  bool bFailed = false;
 };
 TArray<FTransfer> Transfers;
 int32 ActiveTransfer = INDEX_NONE;
 uint32 TransferGeneration = 0;
 double TransferRateSampleTime = 0.0;
 int64 TransferRateSampleBytes = 0;
 FString PendingResourceVersion;
 FString LocalVersionRecordPath;
 FString GetVersionRecordPath() const;
 bool ReadLocalVersionRecord(TSharedPtr<FJsonObject>& OutRecord) const;
 bool SavePendingResourceVersion(const FString& Version);

 void ResolveNextPlanDescriptor();
 void FinishPlan(bool bSuccess, const FString& Message);
 bool ReadDescriptorFiles(const TSharedPtr<FJsonObject>& Json, TArray<FCloudDownloadFile>& OutFiles) const;
#if PLATFORM_ANDROID
 bool FilterPackagedContainers(TArray<FCloudDownloadFile>& Files, FString& OutConflict) const;
#endif
 FString ResolveRemoteUrl(const FString& Url) const;

 // ---------- 局域网回退 ----------
 /** 对单个 URL 应用局域网回退（按主机缓存判定，避免每次请求都做 DNS/网卡枚举）。 */
 FString ApplyLanFallback(const FString& InUrl) const;
 /** 把主机与端口换成 LanServerUrl；配置关闭/已在局域网地址上时返回 false。 */
 bool GetLanFallbackUrl(const FString& InUrl, FString& OutUrl) const;
 /** 记录"这个主机要走局域网地址"：下一次请求开始就直接命中，不必先失败一次。 */
 void RememberLanFallback(const FString& InOriginalUrl) const;

 struct FLanFallbackDecision
 {
  /** 回退目标主机；为空表示该主机不需要回退。 */
  FString ReplacementHost;
  int32 ReplacementPort = 0;
  FString Reason;
  double Time = 0.0;
  /** 实测回退成功得到的记录：不随 LanFallbackCacheSeconds 过期，避免长下载中途退回不可用地址。 */
  bool bSticky = false;
 };
 mutable FCriticalSection LanFallbackLock;
 mutable TMap<FString, FLanFallbackDecision> LanFallbackCache;
 mutable bool bLanFallbackApplied = false;
 mutable FString LanFallbackAppliedReason;
 void InitializeTransferSession(const TArray<FPlannedVersion>& Versions);
 void StartTrackedDownload(const FCloudDownloadFile& File, const FString& Path, TFunction<void(bool)> Callback, bool bFallback = false);
 void UpdateTransferProgress(uint32 Generation, int64 Done, int64 Total, int64 NetworkBytes = 0);
 void CompleteTransfer(uint32 Generation, bool bSuccess);
 void BroadcastDownloadProgress();
 void BeginMerge(const FString& File);
 void CompleteMerge(bool bSuccess, bool bSkipped = false, bool bRestart = false);
 void BroadcastMergeProgress();

	/** 经二进制补丁合并后生成/更新的 ContentPak 基础文件路径，供最终挂载 */
	TArray<FString> MergedPakPaths;

	// ---------- URL / 路径 ----------
	FString GetProjectName() const;
	FString GetPlatform() const;
	FString GetLocalRoot() const;
	FString GetPakDir() const;
    FString ResolveLocalFilePath(const FString& RelativePath, bool bForWrite = false) const;
	FString GetManifestUrl() const;
	FString GetVersionsUrl() const;
	FString GetVersionUrl(const FString& InVersionId) const;
	bool IsPathIgnored(const FString& InRelativePath) const;

	// ---------- HTTP ----------
	/** @param bAllowLanRetry 请求失败时是否允许改走局域网地址（每个 URL 只兜底一次）。 */
	enum class EFetchJsonResult : uint8
	{
		Success,
		ServerUnavailable,
		Failed
	};
	void FetchJson(const FString& InUrl, TFunction<void(EFetchJsonResult, const TSharedPtr<FJsonObject>&)> InCallback,
		bool bAllowLanRetry = true);
	/**
	 * @param bAllowLanRetry    传输失败时是否改走局域网回退地址（只兜底一次）
	 * @param bSkipInstalledCheck 跳过"目标文件已存在且哈希匹配则视为完成"的快速确认（内部重入用）
	 */
	void DownloadFileTo(const FString& InUrl, const FString& InTargetPath, int32 InRetriesLeft,
		TFunction<void(bool)> InCallback,
		TFunction<void(int64 /*BytesDone*/, int64 /*TotalBytes*/, int64 /*NewNetworkBytes*/)> InProgress = nullptr,
        const FString& ExpectedHash = TEXT(""), int64 ExpectedSize = -1,
        bool bAllowLanRetry = true, bool bSkipInstalledCheck = false);

	// ---------- 完整性检查 ----------
	void ParseManifest(const TSharedPtr<FJsonObject>& InJson);
	void RunLocalComparison();

	void CompareLocalResults(const TArray<FCompareResult>& InResults);
	void FinishIntegrityCheck(bool bSuccess, const TArray<FCloudFileIssue>& InIssues, const FString& InMessage);

	// ---------- 修复 ----------
	void StartRepair();
	void DownloadNextRepairFile();
	void OnRepairFileDownloaded(bool bSuccess, const FCloudFileIssue& InIssue);

	// ---------- 更新检查 ----------
	void ParseVersionsIndex(const TSharedPtr<FJsonObject>& InJson);
	void HandleCheckForUpdatesFinished(bool bSuccess, bool bHasUpdate, const FString& LatestVersion,
		const TArray<FCloudUpdateVersionInfo>& Versions, const FString& Message);

	// ---------- 回滚被撤销版本 ----------
	void RollbackRevokedVersion(const FString& RevokedVersion, const TArray<FCloudDownloadFile>& Files, const FString& TargetVersion);

	// ---------- 应用更新 ----------
	void ResolveUpdateDirect();
	void OnPatchConfigFetched(const TSharedPtr<FJsonObject>& InJson);
	void OnPakFilesInfoFetched(const TSharedPtr<FJsonObject>& InJson);
	void ParseDescriptor(const TSharedPtr<FJsonObject>& InJson);
	void StartDownloadUpdateFiles();
	void DownloadNextUpdateFile();
	void OnUpdateFileDownloaded(bool bSuccess, const FCloudDownloadFile& InFile);
	bool MountPendingPaks();
	void FinishUpdate(bool bSuccess, const FString& InMessage);

	// ---------- 二进制补丁合并 ----------
	bool IsBinaryPatchEntry(const FCloudDownloadFile& InFile) const;
	/** 计算补丁条目的合并目标（基础文件）路径 */
	FString ResolveBaseTargetPath(const FCloudDownloadFile& InFile) const;
	/** 处理一个二进制补丁条目：下载 .patch 并合并，或回退整文件 */
	void HandleBinaryPatchEntry(const FCloudDownloadFile& InFile);
	/** 合并失败/无法合并时的整文件回退下载 */
	void TryBinaryPatchFallback(const FCloudDownloadFile& InFile, const FString& BasePath, const FString& PatchTemp);
	/** 补丁合并或回退下载完成后的统一收尾 */
	void OnBinaryPatchApplied(bool bSuccess, const FCloudDownloadFile& InFile, const FString& BasePath, bool bStagedForRestart = false);

	// ---------- 版本记录 ----------
	FString LoadLocalVersion() const;
	void SaveLocalVersion(const FString& InVersionId);

	void SetBusy(bool bInBusy);
};
