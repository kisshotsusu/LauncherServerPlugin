// ======================================================================
// CloudUpdate HTTP 层：JSON 拉取 / 文件下载
// (由 CloudUpdateService.cpp 按职责拆分，逻辑与原文一致)
// ======================================================================
#include "CloudUpdateService.h"
#include "CloudUpdateSubsystem.h"
#include "CloudUpdateSettings.h"
#include "CloudUpdate.h"

#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "GenericPlatform/GenericPlatformHttp.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonWriter.h"
#include "JsonObjectConverter.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Misc/DateTime.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "Async/Async.h"
#include "Misc/App.h"
#include "FlibPakHelper.h"

#include "CloudUpdateUtil.h"
#include "CloudUpdateDownload.h"
#include "Containers/Ticker.h"
using namespace CloudUpdatePrivate;

void FCloudUpdateService::FetchJson(const FString& InUrl, TFunction<void(EFetchJsonResult, const TSharedPtr<FJsonObject>&)> InCallback, bool bAllowLanRetry)
{
 const FString OriginalUrl = ResolveRemoteUrl(InUrl);
 const FString AttemptUrl = bAllowLanRetry ? ApplyLanFallback(OriginalUrl) : OriginalUrl;
	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(AttemptUrl);
	Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnGameThread);
	Request->SetVerb(TEXT("GET"));
	Request->SetHeader(TEXT("Accept"), TEXT("application/json"));
	const UCloudUpdateSettings* Settings = UCloudUpdateSettings::Get();
	Request->SetTimeout(Settings ? Settings->HttpTimeoutSeconds : 60);
	if (Settings)
	{
		if (!Settings->ServerToken.IsEmpty())
		{
			Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Settings->ServerToken));
		}
		for (const FCloudUpdateHttpHeader& H : Settings->CustomHeaders)
		{
			if (!H.Key.IsEmpty())
			{
				Request->SetHeader(H.Key, H.Value);
			}
		}
	}
	const TSharedRef<bool> Completed = MakeShared<bool>(false);
	const TWeakPtr<FCloudUpdateService> WeakThis = AsShared();
	const auto Complete = [WeakThis, OriginalUrl, AttemptUrl, InCallback = MoveTemp(InCallback), Completed, bAllowLanRetry]
		(EFetchJsonResult Result, const TSharedPtr<FJsonObject>& Json)
	{
		if (*Completed) return;
		*Completed = true;

		const auto Service = WeakThis.Pin();
		FString LanUrl;
  if (Result == EFetchJsonResult::ServerUnavailable && bAllowLanRetry && Service.IsValid())
  {
   if (AttemptUrl != OriginalUrl) LanUrl = OriginalUrl;
   else Service->GetLanFallbackUrl(OriginalUrl, LanUrl);
  }
  if (!LanUrl.IsEmpty())
  {
   UE_LOG(LogCloudUpdate, Warning, TEXT("更新请求连接失败，尝试备用地址：%s"), *LanUrl);
   Service->FetchJson(LanUrl, [WeakThis, OriginalUrl, LanUrl, InCallback, Result]
				(EFetchJsonResult LanResult, const TSharedPtr<FJsonObject>& LanJson)
			{
				const auto Self = WeakThis.Pin();
				if (LanResult == EFetchJsonResult::Success && Self.IsValid())
    {
     if (LanUrl != OriginalUrl) Self->RememberLanFallback(OriginalUrl);
     else Self->InvalidateLanFallbackCache();
    }

				// An unavailable alternate route must not mask a definitive failure on the primary route.
				if (InCallback) InCallback(LanResult == EFetchJsonResult::ServerUnavailable ? Result : LanResult, LanJson);
			}, /*bAllowLanRetry=*/false);
			return;
		}
		if (InCallback) InCallback(Result, Json);
	};

	Request->OnProcessRequestComplete().BindLambda([Complete](FHttpRequestPtr Req, FHttpResponsePtr Resp, bool bConnectedSuccessfully)
	{
		const int32 Code = Resp.IsValid() ? Resp->GetResponseCode() : 0;
		const EHttpFailureReason Failure = Req->GetFailureReason();
		if (Failure != EHttpFailureReason::Cancelled &&
			(Code == EHttpResponseCodes::RequestTimeout || Code == EHttpResponseCodes::BadGateway ||
			 Code == EHttpResponseCodes::ServiceUnavail || Code == EHttpResponseCodes::GatewayTimeout ||
			 ((Code <= 0 || EHttpResponseCodes::IsOk(Code)) &&
			  (Failure == EHttpFailureReason::ConnectionError || Failure == EHttpFailureReason::TimedOut))))
		{
			Complete(EFetchJsonResult::ServerUnavailable, nullptr);
			return;
		}

		TSharedPtr<FJsonObject> Json;
		if (bConnectedSuccessfully && Resp.IsValid() && EHttpResponseCodes::IsOk(Code))
		{
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Resp->GetContentAsString());
			if (FJsonSerializer::Deserialize(Reader, Json) && Json.IsValid())
			{
				Complete(EFetchJsonResult::Success, Json);
				return;
			}
		}
		Complete(EFetchJsonResult::Failed, nullptr);
	});
	if (!Request->ProcessRequest())
	{
		const EHttpFailureReason Failure = Request->GetFailureReason();
		Complete(Failure == EHttpFailureReason::ConnectionError || Failure == EHttpFailureReason::TimedOut
			? EFetchJsonResult::ServerUnavailable : EFetchJsonResult::Failed, nullptr);
	}
}

namespace
{
class FCloudResponseArchive : public FArchive
{
public:
 explicit FCloudResponseArchive(TSharedRef<FCloudDownloadStream, ESPMode::ThreadSafe> InState) : State(InState) {}
 virtual void Serialize(void* Data, int64 Length) override
 { State->Serialize(Data, Length); if (State->IsError()) SetError(); }
private:
 TSharedRef<FCloudDownloadStream, ESPMode::ThreadSafe> State;
};
}

void FCloudUpdateService::DownloadFileTo(const FString& InUrl, const FString& InTargetPath, int32 InRetriesLeft,
 TFunction<void(bool)> InCallback, TFunction<void(int64, int64, int64)> InProgress, const FString& ExpectedHash, int64 ExpectedSize,
 bool bAllowLanRetry, bool bSkipInstalledCheck)
{
 if (bAbortRequested) { if (InCallback) InCallback(false); return; }
 IFileManager::Get().MakeDirectory(*FPaths::GetPath(InTargetPath), true);
 const FString TempPath = InTargetPath + TEXT(".download");
 const UCloudUpdateSettings* Settings = UCloudUpdateSettings::Get();
 const bool bVerifyHash = !Settings || Settings->bVerifyDownloadHash;

 // ---------------------------------------------------------------------
 // 跨进程续传：上一轮启动时已经下载并落地（或暂存为 .pending）的文件，
 // 只要大小+哈希匹配就直接确认完成，不再重新下载一遍。
 // 否则"退出再进入"会从第一个文件开始重下，看起来就像完全没有续传。
 // ---------------------------------------------------------------------
 if (!bSkipInstalledCheck && bVerifyHash && !ExpectedHash.IsEmpty() && ExpectedSize >= 0)
 {
  const FString StagedPath = InTargetPath + TEXT(".pending");
  FString Existing;
  if (IFileManager::Get().FileSize(*InTargetPath) == ExpectedSize) Existing = InTargetPath;
  else if (IFileManager::Get().FileSize(*StagedPath) == ExpectedSize) Existing = StagedPath;
  if (!Existing.IsEmpty())
  {
   TWeakPtr<FCloudUpdateService> WeakThis = AsShared();
   const bool bStaged = Existing.EndsWith(TEXT(".pending"));
   Async(EAsyncExecution::ThreadPool, [WeakThis, InUrl, InTargetPath, InRetriesLeft, InCallback, InProgress,
    ExpectedHash, ExpectedSize, bAllowLanRetry, Existing, bStaged, TempPath]() mutable
   {
    int64 Size = 0; FString Hash;
    const bool bMatched = ComputeFileHash(Existing, Size, Hash)
     && Hash.Equals(ExpectedHash, ESearchCase::IgnoreCase) && Size == ExpectedSize;
    AsyncTask(ENamedThreads::GameThread, [WeakThis, InUrl, InTargetPath, InRetriesLeft, InCallback, InProgress,
     ExpectedHash, ExpectedSize, bAllowLanRetry, bMatched, bStaged, TempPath]() mutable
    {
     const auto Service = WeakThis.Pin();
     if (!Service || Service->bAbortRequested) { if (InCallback) InCallback(false); return; }
     if (bMatched)
     {
      // 已经是目标内容：.pending 说明只差启动前交换，仍需重启生效。
      if (bStaged) Service->bRestartRequired = true;
      // 清掉上一轮遗留的残片，避免下次被误判为"未完成"。
      IFileManager::Get().Delete(*TempPath, false, true);
      IFileManager::Get().Delete(*(TempPath + TEXT(".json")), false, true);
      UE_LOG(LogCloudUpdate, Log, TEXT("已存在且校验通过，跳过下载：%s"), *InTargetPath);
      if (InProgress) InProgress(ExpectedSize, ExpectedSize, 0);
      if (InCallback) InCallback(true);
      return;
     }
     // 旧版本/损坏的同尺寸文件：继续正常下载覆盖。
     Service->DownloadFileTo(InUrl, InTargetPath, InRetriesLeft, InCallback, InProgress, ExpectedHash, ExpectedSize,
      bAllowLanRetry, /*bSkipInstalledCheck=*/true);
    });
   });
   return;
  }
 }

 const FString OriginalUrl = ResolveRemoteUrl(InUrl);
 const FString AttemptUrl = bAllowLanRetry ? ApplyLanFallback(OriginalUrl) : OriginalUrl;
 // Hash-based identity also survives signed URL renewal. Without a hash, require If-Range validation.
 // 无哈希时身份用 URL 路径（不含主机/端口）：局域网回退换掉主机后，已下载的残片仍能续传。
 const FString Identity = FString::Printf(TEXT("%s\n%lld"),
  ExpectedHash.IsEmpty() ? *GetUrlPathIdentity(OriginalUrl) : *ExpectedHash.ToLower(), ExpectedSize);
 auto Stream = MakeShared<FCloudDownloadStream, ESPMode::ThreadSafe>(TempPath, Identity, ExpectedSize);
 if (ExpectedHash.IsEmpty() && Stream->Offset > 0 && Stream->Validator.IsEmpty())
 { Stream->Discard(); Stream = MakeShared<FCloudDownloadStream, ESPMode::ThreadSafe>(TempPath, Identity, ExpectedSize); }
 // ExpectedSize 未知时，用上一次响应里记下的总大小判断"分片已经完整"；
 // 否则会发出 bytes=<N>- 触发 416，把一份已经下完的分片整个重下。
 const int64 EffectiveTotal = ExpectedSize >= 0 ? ExpectedSize : Stream->KnownTotal;
 const bool bCached = !ExpectedHash.IsEmpty() && EffectiveTotal >= 0 && Stream->Offset == EffectiveTotal && IFileManager::Get().FileSize(*TempPath) == EffectiveTotal;
 auto Request = FHttpModule::Get().CreateRequest();
 Request->SetURL(AttemptUrl);
 Request->SetVerb(TEXT("GET"));
 // Headers must be validated on the HTTP thread before a single response byte is appended.
 Request->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
 if (Settings)
 {
  if (!Settings->ServerToken.IsEmpty()) Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Settings->ServerToken));
  for (const FCloudUpdateHttpHeader& H : Settings->CustomHeaders)
   if (!H.Key.IsEmpty()) Request->SetHeader(H.Key, H.Value);
 }
 Request->SetHeader(TEXT("Accept-Encoding"), TEXT("identity"));
 if (Stream->Offset > 0)
 {
  Request->SetHeader(TEXT("Range"), FString::Printf(TEXT("bytes=%lld-"), Stream->Offset));
  if (!Stream->Validator.IsEmpty()) Request->SetHeader(TEXT("If-Range"), Stream->Validator);
  UE_LOG(LogCloudUpdate, Display, TEXT("断点续传 %s，从 %lld 字节继续"), *InTargetPath, Stream->Offset);
 }
 // UE 的 SetTimeout 是"整个请求"的总超时（HttpRequestCommon.cpp 的 TotalTimeoutTimer），不是空闲超时。
 // 固定 60s 会让大 pak/utoc 在慢网络下必然被掐断（重试也只有 DownloadRetryCount 次），
 // 表现就是"进度到 100% 却报失败"。所以按"还差多少字节 / 最低速率"估算，
 // 取 HttpTimeoutSeconds 之上、DownloadTimeoutMaxSeconds 之下。
 {
  double Timeout = Settings ? static_cast<double>(Settings->HttpTimeoutSeconds) : 60.0;
  if (Settings && Settings->DownloadMinBytesPerSecond > 0 && ExpectedSize >= 0)
  {
   const int64 Remaining = FMath::Max<int64>(ExpectedSize - Stream->Offset, 0);
   Timeout = FMath::Max(Timeout, static_cast<double>(Remaining) / static_cast<double>(Settings->DownloadMinBytesPerSecond));
  }
  if (Settings && Settings->DownloadTimeoutMaxSeconds > 0)
  {
   Timeout = FMath::Min(Timeout, static_cast<double>(Settings->DownloadTimeoutMaxSeconds));
  }
  Request->SetTimeout(Timeout);
 }
 // 传输级失败后的局域网回退目标（每个 URL 只兜底一次；已经是局域网地址时为空）。
 FString LanFallbackUrl;
 if (bAllowLanRetry)
 {
  if (AttemptUrl != OriginalUrl) LanFallbackUrl = OriginalUrl;
  else GetLanFallbackUrl(OriginalUrl, LanFallbackUrl);
 }
 Request->OnStatusCodeReceived().BindLambda([Stream](FHttpRequestPtr, int32 Code) { Stream->Status(Code); });
 Request->OnHeaderReceived().BindLambda([Stream](FHttpRequestPtr, const FString& Name, const FString& Value) { Stream->Header(Name, Value); });
 Request->OnProcessRequestComplete().BindLambda([Stream](FHttpRequestPtr, FHttpResponsePtr, bool Connected) { Stream->Finish(Connected); });
 TWeakPtr<FCloudUpdateService> WeakThis = AsShared();
 auto Finish = [WeakThis, InUrl, InTargetPath, TempPath, InRetriesLeft, InCallback, InProgress, ExpectedHash, ExpectedSize,
  Stream, bAllowLanRetry, bSkipInstalledCheck, OriginalUrl, LanFallbackUrl](bool bOk, bool bDiscard)
 {
  const auto Service = WeakThis.Pin();
  if (!Service || Service->bAbortRequested) { if (InCallback) InCallback(false); return; }
  if (bDiscard) { Stream->Discard(); if (InProgress) InProgress(0, ExpectedSize, 0); }
  const int64 Size = IFileManager::Get().FileSize(*TempPath);
  if (bOk)
  {
   if (InProgress) InProgress(Size, Size, 0);
   // Stage IoStore and mobile pak sidecars until the completed manifest can be
   // committed before mounting. Android's Java transaction owns backup/recovery;
   // downloading only part of an update must never replace the active container.
   const bool bIoStore = InTargetPath.EndsWith(TEXT(".utoc")) || InTargetPath.EndsWith(TEXT(".ucas"));
   bool bPending = bIoStore;
#if PLATFORM_ANDROID || PLATFORM_IOS
   bPending |= InTargetPath.EndsWith(TEXT(".pak"), ESearchCase::IgnoreCase);
#endif
   bool bMoved = IFileManager::Get().Move(*(bPending ? InTargetPath + TEXT(".pending") : InTargetPath), *TempPath, true, true);
   if (!bMoved && !bPending)
   { bPending = true; bMoved = IFileManager::Get().Move(*(InTargetPath + TEXT(".pending")), *TempPath, true, true); }
   if (bMoved)
   {
    IFileManager::Get().Delete(*(TempPath + TEXT(".json")), false, true);
    Service->bRestartRequired |= bPending;
    if (InCallback) InCallback(true);
    return;
   }
  }
  // 传输/HTTP 失败（非区间错误、非哈希不符）：先尝试局域网地址。
  // 域名在本机被解析成 127.0.0.1 / fake-IP，或服务器只在局域网内可达时，
  // 这是唯一能让下载继续的路径。
  if (!bDiscard && bAllowLanRetry && !LanFallbackUrl.IsEmpty())
  {
   UE_LOG(LogCloudUpdate, Warning, TEXT("下载失败，改用局域网地址重试：%s -> %s"), *InUrl, *LanFallbackUrl);
   TWeakPtr<FCloudUpdateService> WeakService = WeakThis;
   Service->DownloadFileTo(LanFallbackUrl, InTargetPath, FMath::Max(InRetriesLeft, 1),
    [WeakService, OriginalUrl, LanFallbackUrl, InCallback](bool bLanOk)
    {
     const auto Self = WeakService.Pin();
     if (bLanOk && Self.IsValid())
     {
      if (LanFallbackUrl != OriginalUrl) Self->RememberLanFallback(OriginalUrl);
      else Self->InvalidateLanFallbackCache();
     }
     if (InCallback) InCallback(bLanOk);
    }, InProgress, ExpectedHash, ExpectedSize, /*bAllowLanRetry=*/false, /*bSkipInstalledCheck=*/true);
   return;
  }
  if (InRetriesLeft > 0)
  {
   UE_LOG(LogCloudUpdate, Warning, TEXT("下载未完成 %s，保留 %lld 字节，剩余重试 %d 次"), *InUrl,
    FMath::Max<int64>(IFileManager::Get().FileSize(*TempPath), 0), InRetriesLeft);
   Service->DownloadFileTo(InUrl, InTargetPath, InRetriesLeft - 1, InCallback, InProgress, ExpectedHash, ExpectedSize,
    bAllowLanRetry, bSkipInstalledCheck);
  }
  else if (InCallback) InCallback(false);
 };
 // Poll actual stream writes, not platform-specific HTTP progress notifications (which may stall).
 // Holding the request here also keeps its delegates alive until completion has been observed.
 FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
  [Stream, Request, WeakThis, InProgress, ExpectedHash, ExpectedSize, bVerifyHash, bCached, TempPath, LastResponseBytes = int64{0}, Finish = MoveTemp(Finish)](float) mutable
  {
   int64 Done, Total, ResponseBytes; bool Finished, Success;
   Stream->Snapshot(Done, Total, Finished, Success, &ResponseBytes);
   const auto Service = WeakThis.Pin();
   if (!Service || Service->bAbortRequested) Request->CancelRequest();
   else if (InProgress)
   {
    InProgress(Done, Total, ResponseBytes - LastResponseBytes);
    LastResponseBytes = ResponseBytes;
   }
   if (!Finished && !bCached) return true;
   const bool bTransportOk = bCached || Success;
   const bool bBadRange = Stream->bInvalidRange;
   // Disk reads and MD5 of large containers must never block game-thread UI/progress updates.
   Async(EAsyncExecution::ThreadPool, [Stream, ExpectedHash, ExpectedSize, bVerifyHash, bTransportOk, bBadRange,
    TempPath, Finish = MoveTemp(Finish)]() mutable
   {
    bool Ok = bTransportOk;
    bool Discard = bBadRange;
    if (Ok)
    {
     const int64 Size = IFileManager::Get().FileSize(*TempPath);
     Ok = Size >= 0 && (ExpectedSize < 0 || Size == ExpectedSize);
     if (Ok && bVerifyHash && !ExpectedHash.IsEmpty())
     { int64 HashSize = 0; FString Hash; Ok = ComputeFileHash(TempPath, HashSize, Hash) && Hash.Equals(ExpectedHash, ESearchCase::IgnoreCase); }
     Discard |= !Ok;
    }
    AsyncTask(ENamedThreads::GameThread, [Finish = MoveTemp(Finish), Ok, Discard]() mutable { Finish(Ok, Discard); });
   });
   return false;
  }), 0.1f);
 if (!bCached)
 {
  if (!Request->SetResponseBodyReceiveStream(MakeShared<FCloudResponseArchive>(Stream)) || !Request->ProcessRequest())
   Stream->Finish(false);
 }
}
