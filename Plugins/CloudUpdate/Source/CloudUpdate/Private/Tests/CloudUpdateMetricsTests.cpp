#if WITH_DEV_AUTOMATION_TESTS
#include "CloudUpdateService.h"
#include "CloudUpdateSettings.h"
#include "GeneralProjectSettings.h"
#include "CloudUpdateUtil.h"
#include "CloudUpdateBinaryMerge.h"
#include "Misc/AutomationTest.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Guid.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Features/IModularFeatures.h"
#include "BinariesPatchFeature.h"
#include "Interfaces/IPluginManager.h"

struct FCloudUpdateMetricsTestAccess
{
 static bool TestPlatformVersionIsolation(const FString& Root)
 {
  FCloudUpdateService Service(nullptr);
  const FString Channel = Service.GetPlatform();
  const bool Scoped = Service.GetVersionRecordPath().Contains(TEXT("/CloudUpdate/") + Channel + TEXT("/local_version.json"));
  const FString Initial = UCloudUpdateSettings::Get()->InitialResourceVersionId;
  const FString Game = Service.GetLocalGameVersion();
  Service.LocalVersionRecordPath = Root / TEXT("scoped-version.json");
  Service.SaveLocalVersion(TEXT("platform-specific-42"));
  FString Text;
  TSharedPtr<FJsonObject> Record;
  FFileHelper::LoadFileToString(Text, *Service.LocalVersionRecordPath);
  FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Record);
  if (!Record.IsValid()) return false;
  const bool Saved = Record->GetStringField(TEXT("platform")) == Channel && Service.GetLocalVersion() == TEXT("platform-specific-42");
  Record->SetStringField(TEXT("platform"), Channel == TEXT("Windows") ? TEXT("Android_ASTC") : TEXT("Windows"));
  Record->SetStringField(TEXT("pendingResourceVersionId"), TEXT("other-platform-pending"));
  FJsonSerializer::Serialize(Record.ToSharedRef(), TJsonWriterFactory<>::Create(&Text));
  FFileHelper::SaveStringToFile(Text, *Service.LocalVersionRecordPath);
  const bool Isolated = Service.GetLocalVersion() != TEXT("platform-specific-42") && Service.GetPendingResourceVersion().IsEmpty();
  return Scoped && Saved && Isolated && Game == Service.GetLocalGameVersion()
   && Initial == UCloudUpdateSettings::Get()->InitialResourceVersionId;
 }
 static void DownloadVerified(FCloudUpdateService& Service, const FString& Path, const FString& Hash, int64 Size, TFunction<void(bool)> Callback)
 { Service.DownloadFileTo(Service.GetServerUrl() / TEXT("files/first.bin"), Path, 0, MoveTemp(Callback), nullptr, Hash, Size); }
 static void DownloadResume(FCloudUpdateService& Service, const FString& Url, const FString& Path, int32 Retries,
  const FString& Hash, int64 Size, TFunction<void(bool)> Callback, TFunction<void(int64,int64)> Progress)
 { Service.DownloadFileTo(Url, Path, Retries, MoveTemp(Callback),
   [Progress = MoveTemp(Progress)](int64 Done, int64 Total, int64) { if (Progress) Progress(Done, Total); }, Hash, Size); }
 static bool CheckStagedRepair(FCloudUpdateService& Service, const FString& Root)
 {
  FFileHelper::SaveStringToFile(TEXT("old"), *(Root / TEXT("repair.bin")));
  FFileHelper::SaveStringToFile(TEXT("repaired"), *(Root / TEXT("repair.bin.pending")));
  FCloudFileIssue Issue; Issue.RelativePath = TEXT("repair.bin");
  CloudUpdatePrivate::ComputeFileHash(Root / TEXT("repair.bin.pending"), Issue.ExpectedSize, Issue.ExpectedHash);
  Service.CompletedFiles = Service.FailedFiles = Service.CurrentFileIndex = 0;
  Service.PendingIssues = {Issue}; Service.bRestartRequired = true;
  Service.OnRepairFileDownloaded(true, Issue);
  return Service.CompletedFiles == 1 && Service.FailedFiles == 0;
 }
 static void UseVersionFile(FCloudUpdateService& Service, const FString& Path) { Service.LocalVersionRecordPath = Path; }
 static FCloudMergeProgressInfo Merge(const FCloudUpdateService& Service) { return Service.MergeProgress; }
 static bool TestBytes()
 {
  FCloudUpdateService Service(nullptr);
  FCloudUpdateService::FPlannedVersion Version;
  Version.Info.VersionId = TEXT("1.1");
  FCloudDownloadFile Small; Small.FileSize = 10; Small.bSizeKnown = true; Small.TargetRelativePath = TEXT("small");
  FCloudDownloadFile Large; Large.FileSize = 90; Large.bSizeKnown = true; Large.TargetRelativePath = TEXT("large");
  Version.Files = {Small, Large};
  Service.InitializeTransferSession({Version});
  Service.ActiveTransfer = 0;
  Service.UpdateTransferProgress(Service.TransferGeneration, 10, 10);
  Service.CompleteTransfer(Service.TransferGeneration, true);
  Service.ActiveTransfer = 1;
  Service.TransferRateSampleTime = FPlatformTime::Seconds() - 2.0;
  Service.UpdateTransferProgress(Service.TransferGeneration, 35, 90);
  const auto Resumed = Service.GetDownloadProgress();
  Service.TransferRateSampleTime = FPlatformTime::Seconds() - 2.0;
  Service.UpdateTransferProgress(Service.TransferGeneration, 45, 90, 10);
  const auto P = Service.GetDownloadProgress();
  const bool bWeighted = P.CompletedFiles == 1 && P.TotalFiles == 2 && P.DownloadedBytes == 55 && P.TotalBytes == 100 && FMath::IsNearlyEqual(P.FilePercent, 50.0f) && FMath::IsNearlyEqual(P.BytePercent, 55.0f);
  Service.UpdateTransferProgress(Service.TransferGeneration - 1, 90, 90);
  const bool bRate = Resumed.DownloadBytesPerSecond == 0.0 && Resumed.EstimatedRemainingSeconds < 0.0 &&
   FMath::IsNearlyEqual(P.DownloadBytesPerSecond, 5.0, 0.1) && FMath::IsNearlyEqual(P.EstimatedRemainingSeconds, 9.0, 0.2);
  return bWeighted && bRate && Service.GetDownloadProgress().DownloadedBytes == 55;
 }
 static bool TestUnknownAndZero()
 {
  FCloudUpdateService Service(nullptr);
  FCloudUpdateService::FPlannedVersion Version;
  FCloudDownloadFile File; File.TargetRelativePath = TEXT("zero");
  Version.Files.Add(File); Service.InitializeTransferSession({Version});
  const bool bUnknown = !Service.GetDownloadProgress().bTotalBytesKnown && Service.GetDownloadProgress().BytePercent == -1.0f;
  Service.ActiveTransfer = 0;
  Service.UpdateTransferProgress(Service.TransferGeneration, 0, 0);
  Service.CompleteTransfer(Service.TransferGeneration, true);
  const auto P = Service.GetDownloadProgress();
  return bUnknown && P.bTotalBytesKnown && P.TotalBytes == 0 && P.BytePercent == 100.0f && P.FilePercent == 100.0f;
 }
 static bool TestDescriptor()
 {
  FCloudUpdateService Service(nullptr);
  auto Json = MakeShared<FJsonObject>();
  auto Entry = MakeShared<FJsonObject>();
  Entry->SetStringField(TEXT("fileName"), TEXT("safe.bin"));
  Entry->SetStringField(TEXT("url"), TEXT("/files/safe.bin"));
  Entry->SetNumberField(TEXT("size"), 0);
  TArray<TSharedPtr<FJsonValue>> Values = {MakeShared<FJsonValueObject>(Entry)};
  Json->SetArrayField(TEXT("files"), Values);
  TArray<FCloudDownloadFile> Files;
  const bool bValidZero = Service.ReadDescriptorFiles(Json, Files) && Files.Num() == 1 && Files[0].bSizeKnown && Files[0].FileSize == 0;
  Values.Add(MakeShared<FJsonValueObject>(Entry)); Json->SetArrayField(TEXT("files"), Values);
  return bValidZero && !Service.ReadDescriptorFiles(Json, Files);
 }
 static bool TestPendingActivation(const FString& Root)
 {
  FCloudUpdateService Service(nullptr);
  Service.LocalVersionRecordPath = Root / TEXT("versions.json");
  Service.SaveLocalVersion(TEXT("1.0"));
  const FString DataPath = Root / TEXT("resource.bin");
  FFileHelper::SaveStringToFile(TEXT("new"), *DataPath);
  FCloudDownloadFile File; File.Kind = ECloudDownloadKind::ExternFile; File.TargetRelativePath = DataPath;
  // Generate the same local record shape without changing the global install root.
  auto Json = MakeShared<FJsonObject>();
  Json->SetStringField(TEXT("resourceVersionId"), TEXT("1.0"));
  Json->SetStringField(TEXT("installedGameVersion"), Service.GetLocalGameVersion());
  Json->SetStringField(TEXT("pendingResourceVersionId"), TEXT("1.1"));
  auto Entry = MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("path"), DataPath);
  Json->SetArrayField(TEXT("pendingFiles"), {MakeShared<FJsonValueObject>(Entry)});
  FString Text; FJsonSerializer::Serialize(Json, TJsonWriterFactory<>::Create(&Text));
  FFileHelper::SaveStringToFile(Text, *Service.LocalVersionRecordPath);
  FFileHelper::SaveStringToFile(TEXT("staged"), *(DataPath + TEXT(".pending")));
  Service.PromotePendingResourceVersion();
  const bool bStaged = Service.GetLocalVersion() == TEXT("1.0") && Service.GetPendingResourceVersion() == TEXT("1.1");
  IFileManager::Get().Delete(*(DataPath + TEXT(".pending")));
  Service.PromotePendingResourceVersion();
  return bStaged && Service.GetLocalVersion() == TEXT("1.1") && Service.GetPendingResourceVersion().IsEmpty();
 }
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCloudUpdateMetricsTest, "CloudUpdate.Service.VersionAndProgress", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCloudUpdateMetricsTest::RunTest(const FString& Parameters)
{
 TestTrue(TEXT("Native binary increments are excluded from resource patches"), CloudUpdatePrivate::IsGameBinaryPath(TEXT("Game.exe.patch")) && CloudUpdatePrivate::IsGameBinaryPath(TEXT("Module.dll")) && !CloudUpdatePrivate::IsGameBinaryPath(TEXT("Game.pak.patch")));
 TestTrue(TEXT("File count and byte percent have independent denominators; stale callback ignored"), FCloudUpdateMetricsTestAccess::TestBytes());
 TestTrue(TEXT("Unknown byte total distinguished from a completed zero byte file"), FCloudUpdateMetricsTestAccess::TestUnknownAndZero());
 TestTrue(TEXT("File list accepts known zero size and rejects duplicate targets"), FCloudUpdateMetricsTestAccess::TestDescriptor());
 const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Automation/CloudUpdate") / FGuid::NewGuid().ToString());
 IFileManager::Get().MakeDirectory(*Root, true);
 TestTrue(TEXT("Runtime channel scopes records; other platform active/pending versions ignored; project initial versions never rewritten"), FCloudUpdateMetricsTestAccess::TestPlatformVersionIsolation(Root));
 TestTrue(TEXT("Pending resource release remains inactive while .pending exists"), FCloudUpdateMetricsTestAccess::TestPendingActivation(Root));
 IFileManager::Get().DeleteDirectory(*Root, false, true);
 return true;
}

struct FCloudUpdateMockPatchFeature : IBinariesDiffPatchFeature
{
 virtual FString GetFeatureName() const override { return TEXT("CloudUpdateTest"); }
 virtual bool CreateDiff(const TArray<uint8>& NewData, const TArray<uint8>& OldData, TArray<uint8>& OutPatch) override { OutPatch = NewData; return true; }
 virtual bool PatchDiff(const TArray<uint8>& OldData, const TArray<uint8>& PatchData, TArray<uint8>& OutNewData) override
 {
  FPlatformProcess::Sleep(0.05f);
  if (PatchData.Num() >= 4 && PatchData[0] == 'F' && PatchData[1] == 'A') return false;
  OutNewData = PatchData; return true;
 }
};
static FCloudUpdateMockPatchFeature CloudUpdateMockFeature;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCloudUpdateIoStoreMergeTest, "CloudUpdate.Service.IoStoreMergeRestart",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCloudUpdateIoStoreMergeTest::RunTest(const FString& Parameters)
{
 const FString Root = FPaths::ProjectSavedDir() / TEXT("Automation/IoStoreMerge") / FGuid::NewGuid().ToString();
 IFileManager::Get().MakeDirectory(*Root, true);
 FCloudUpdateMockPatchFeature Feature;
 IModularFeatures::Get().RegisterModularFeature(BINARIES_DIFF_PATCH_FEATURE_NAME, &Feature);
 const FString Patch = Root / TEXT("update.patch");
 FFileHelper::SaveStringToFile(TEXT("replacement"), *Patch, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
 for (const FString& Extension : {FString(TEXT("utoc")), FString(TEXT("ucas")), FString(TEXT("pak"))})
 {
  const FString Base = Root / (TEXT("container.") + Extension);
  FFileHelper::SaveStringToFile(TEXT("original"), *Base, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
  FString Merged, Content;
  const auto Result = FCloudBinaryMerge::ApplyPatchToFileEx(Base, Patch, Merged, Feature.GetFeatureName());
  const bool IoStore = Extension != TEXT("pak");
  TestTrue(TEXT("IoStore always defers, ordinary unlocked pak replaces immediately"),
   Result == (IoStore ? EBinaryMergeResult::StagedForRestart : EBinaryMergeResult::Success));
  FFileHelper::LoadFileToString(Content, *Base);
  TestEqual(TEXT("Active IoStore remains unchanged"), Content, IoStore ? FString(TEXT("original")) : FString(TEXT("replacement")));
  if (IoStore) {
   FFileHelper::LoadFileToString(Content, *(Base + TEXT(".pending")));
   TestEqual(TEXT("Pending container contains merged data"), Content, FString(TEXT("replacement")));
  }
 }
 TestEqual(TEXT("Two IoStore containers exchanged before mount"), FCloudBinaryMerge::FinalizePendingMerges(Root), 2);
 // Split IoStore data belongs to the same transaction group as its index.
 FFileHelper::SaveStringToFile(TEXT("index"), *(Root / TEXT("split.utoc.pending")));
 FFileHelper::SaveStringToFile(TEXT("data"), *(Root / TEXT("split_s0.ucas.pending")));
 TestEqual(TEXT("Split container index and shard exchange together"), FCloudBinaryMerge::FinalizePendingMerges(Root), 2);
 FFileHelper::SaveStringToFile(TEXT("global index"), *(Root / TEXT("global.utoc.pending")));
 TestEqual(TEXT("Global index may have no data partition"), FCloudBinaryMerge::FinalizePendingMerges(Root), 1);

 IModularFeatures::Get().UnregisterModularFeature(BINARIES_DIFF_PATCH_FEATURE_NAME, &Feature);
 IFileManager::Get().DeleteDirectory(*Root, false, true);
 return true;
}


class FCloudUpdateHTTPTestCommand : public IAutomationLatentCommand
{
public:
 explicit FCloudUpdateHTTPTestCommand(FAutomationTestBase* InTest, bool InTyped = false) : Test(InTest), bTyped(InTyped)
 {
  Settings = GetMutableDefault<UCloudUpdateSettings>();
  OldServer = Settings->ServerUrl; OldGame = GetDefault<UGeneralProjectSettings>()->ProjectVersion; OldRoot = Settings->LocalRootOverride; OldFeature = Settings->BinaryPatchFeatureName; OldMerge = Settings->bEnableBinaryMerge; OldVerify = Settings->bVerifyDownloadHash;
  Settings->bVerifyDownloadHash = true;
  GetMutableDefault<UGeneralProjectSettings>()->ProjectVersion = TEXT("1.0"); Settings->BinaryPatchFeatureName = TEXT("CloudUpdateTest"); Settings->bEnableBinaryMerge = true;
  Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Automation/CloudUpdateHTTP") / FGuid::NewGuid().ToString());
  Settings->LocalRootOverride = Root; IFileManager::Get().MakeDirectory(*Root, true);
  FFileHelper::SaveStringToFile(TEXT("base"), *(Root / TEXT("base.bin")));
  FFileHelper::SaveStringToFile(TEXT("base"), *(Root / TEXT("fallback.bin")));
  IModularFeatures::Get().RegisterModularFeature(BINARIES_DIFF_PATCH_FEATURE_NAME, &CloudUpdateMockFeature);
  Service = MakeShared<FCloudUpdateService>(nullptr);
  FCloudUpdateMetricsTestAccess::UseVersionFile(*Service, Root / TEXT("version.json"));
  Service->SetLocalVersion(TEXT("0.0"));
  const FString Python = FPaths::ConvertRelativePathToFull(FPaths::EngineDir() / TEXT("Binaries/ThirdParty/Python3/Win64/python.exe"));
  const FString Script = IPluginManager::Get().FindPlugin(TEXT("CloudUpdate"))->GetBaseDir() / TEXT("Source/CloudUpdate/Private/Tests/Fixtures/mock_update_server.py");
  PortFile = Root / TEXT("port.txt");
  const FString Args = FString::Printf(TEXT("\"%s\" \"%s\""), *Script, *PortFile);
  ServerProcess = FPlatformProcess::CreateProc(*Python, *Args, true, true, true, nullptr, 0, nullptr, nullptr);
  Started = FPlatformTime::Seconds();
 }
 virtual ~FCloudUpdateHTTPTestCommand()
 {
  Service->Abort();
  Settings->bVerifyDownloadHash = OldVerify;
  if (ServerProcess.IsValid()) { FPlatformProcess::TerminateProc(ServerProcess, true); FPlatformProcess::CloseProc(ServerProcess); }
  Settings->ServerUrl = OldServer; GetMutableDefault<UGeneralProjectSettings>()->ProjectVersion = OldGame; Settings->LocalRootOverride = OldRoot; Settings->BinaryPatchFeatureName = OldFeature; Settings->bEnableBinaryMerge = OldMerge;
  IModularFeatures::Get().UnregisterModularFeature(BINARIES_DIFF_PATCH_FEATURE_NAME, &CloudUpdateMockFeature);
  IFileManager::Get().DeleteDirectory(*Root, false, true);
 }
 virtual bool Update() override
 {
  if (FPlatformTime::Seconds() - Started > 45.0) { Test->AddError(TEXT("Mock HTTP update timed out")); return true; }
  if (Stage >= 2)
  {
   if (!bIntegrityDone) return false;
   FString Protected;
   FFileHelper::LoadFileToString(Protected, *(Root / TEXT("protected.bin")));
   Test->TestFalse(Stage == 2 ? TEXT("Bad hash rejected") : TEXT("Bad size rejected"), bIntegritySuccess);
   Test->TestEqual(TEXT("Rejected download preserves installed file"), Protected, FString(TEXT("protected")));
   Test->TestFalse(TEXT("Rejected download removes temporary file"), IFileManager::Get().FileExists(*(Root / TEXT("protected.bin.download"))));
   if (Stage == 3) { Test->TestTrue(TEXT("Staged repair verifies pending bytes instead of old installed bytes"), FCloudUpdateMetricsTestAccess::CheckStagedRepair(*Service, Root)); return true; }
   Stage = 3; bIntegrityDone = false;
   FCloudUpdateMetricsTestAccess::DownloadVerified(*Service, Root / TEXT("protected.bin"), TEXT(""), 16385,
     [this](bool Success) { bIntegritySuccess = Success; bIntegrityDone = true; });
   return false;
  }
  if (Stage == -1)
  {
   FString Port;
   if (!ServerProcess.IsValid()) { Test->AddError(TEXT("Unable to launch bundled Python HTTP fixture")); return true; }
   if (!FFileHelper::LoadFileToString(Port, *PortFile)) return false;
   Settings->ServerUrl = TEXT("http://127.0.0.1:") + Port.TrimStartAndEnd();
   if (bTyped) Settings->ServerUrl += TEXT("/typed");
   Service->QueryUpdatePlan(); Stage = 0; return false;
  }
  if (Stage == 0)
  {
   if (Service->IsBusy()) return false;
   const auto Plan = Service->GetUpdatePlan();
   Test->TestTrue(TEXT("HTTP plan resolved"), Plan.bValid);
   if (!Plan.bValid) return true;
   if (bTyped)
   {
    Test->TestEqual(TEXT("Independent game channel"), Plan.ServerGameVersion, FString(TEXT("2.0")));
    Test->TestEqual(TEXT("Independent resource channel"), Plan.ServerResourceVersion, FString(TEXT("10.0")));
    Test->TestEqual(TEXT("Resource base count excludes same-ID application"), Plan.RequiredFileCount, 1);
    Test->TestEqual(TEXT("Same-ID application has separate download count"), Plan.GamePackageFileCount, 2);
    Stage = 1; Service->ApplyLatestUpdate(); return false;
   }
   Test->TestEqual(TEXT("Server game version"), Plan.ServerGameVersion, FString(TEXT("2.0")));
   Test->TestEqual(TEXT("Server resource version"), Plan.ServerResourceVersion, FString(TEXT("1.3")));
   Test->TestEqual(TEXT("Four compatible resource files across two versions"), Plan.RequiredFileCount, 4);
   Test->TestEqual(TEXT("Resource descriptor byte sum"), Plan.RequiredBytes, static_cast<int64>(49192));
   Test->TestEqual(TEXT("Game package count kept separate"), Plan.GamePackageFileCount, 2);
   Test->TestTrue(TEXT("Incompatible C++ release flagged"), Plan.bResourceUpdateRequiresGame);
   Stage = 1; Service->ApplyLatestUpdate(); return false;
  }
  const auto Progress = Service->GetDownloadProgress();
  bSawIntermediate |= Progress.DownloadedBytes > 0 && Progress.BytePercent > 0.0f && Progress.BytePercent < 100.0f;
  if (Service->IsBusy()) return false;
  if (bTyped)
  {
   Test->TestEqual(TEXT("Resource base applied using its typed descriptor URL"), Service->GetLocalVersion(), FString(TEXT("10.0")));
   Test->TestEqual(TEXT("Application version is never changed by resource base"), Service->GetLocalGameVersion(), FString(TEXT("1.0")));
   Test->TestFalse(TEXT("Same-ID application was never installed as a resource"), IFileManager::Get().FileExists(*(Root / TEXT("game.exe"))));
   return true;
  }
  Test->TestTrue(TEXT("Byte progress visible before completion"), bSawIntermediate);
  Test->TestEqual(TEXT("Game build unchanged by resource update"), Service->GetLocalGameVersion(), FString(TEXT("1.0")));
  Test->TestEqual(TEXT("Local resource version advanced independently"), Service->GetLocalVersion(), FString(TEXT("1.2")));
  Test->TestEqual(TEXT("Completed logical files"), Progress.CompletedFiles, 4);
  Test->TestEqual(TEXT("Fallback changes byte budget without adding logical file"), Progress.TotalBytes, static_cast<int64>(49312));
  Test->TestEqual(TEXT("Completed byte count"), Progress.DownloadedBytes, Progress.TotalBytes);
  Test->TestEqual(TEXT("File percent"), Progress.FilePercent, 100.0f);
  Test->TestEqual(TEXT("Byte percent"), Progress.BytePercent, 100.0f);
  const auto Merge = FCloudUpdateMetricsTestAccess::Merge(*Service);
  Test->TestEqual(TEXT("Two actual merge attempts"), Merge.CompletedFiles, 2);
  Test->TestEqual(TEXT("Successful merge"), Merge.SucceededFiles, 1);
  Test->TestEqual(TEXT("Failed merge with successful download fallback"), Merge.FailedFiles, 1);
  Test->TestEqual(TEXT("Merge percent"), Merge.Percent, 100.0f);
  Test->TestEqual(TEXT("Fallback output installed"), IFileManager::Get().FileSize(*(Root / TEXT("fallback.bin"))), static_cast<int64>(128));
  Test->TestFalse(TEXT("Game binary was not downloaded into running game"), IFileManager::Get().FileExists(*(Root / TEXT("game.exe"))));
  Stage = 2;
  FFileHelper::SaveStringToFile(TEXT("protected"), *(Root / TEXT("protected.bin")));
  bIntegrityDone = false;
  FCloudUpdateMetricsTestAccess::DownloadVerified(*Service, Root / TEXT("protected.bin"), TEXT("00000000000000000000000000000000"), 16384,
    [this](bool Success) { bIntegritySuccess = Success; bIntegrityDone = true; });
  return false;
 }
private:
 FAutomationTestBase* Test;
 bool bTyped = false;
 UCloudUpdateSettings* Settings;
 TSharedPtr<FCloudUpdateService> Service;
 FString OldServer, OldGame, OldRoot, OldFeature, Root, PortFile;
 FProcHandle ServerProcess;
  bool OldMerge = false, bSawIntermediate = false, OldVerify = false, bIntegrityDone = false, bIntegritySuccess = false;
 int32 Stage = -1;
 double Started = 0;
};
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCloudUpdateHTTPTest, "CloudUpdate.Service.MockHTTPIntegration", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCloudUpdateHTTPTest::RunTest(const FString& Parameters)
{
 AddExpectedMessage(TEXT("PatchDiffToFile 返回 false"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
 ADD_LATENT_AUTOMATION_COMMAND(FCloudUpdateHTTPTestCommand(this));
 return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCloudUpdateTypedChannelsHTTPTest, "CloudUpdate.Service.TypedPackageChannels", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCloudUpdateTypedChannelsHTTPTest::RunTest(const FString& Parameters)
{
 ADD_LATENT_AUTOMATION_COMMAND(FCloudUpdateHTTPTestCommand(this, true));
 return true;
}
#include "CloudUpdateResumeTests.inl"
#endif
