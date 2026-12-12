#include "CloudShaderCollectorLibrary.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CloudShaderPrecacheManifest.h"
#include "CloudUpdateEditorModule.h"
#include "CloudUpdateSettings.h"
#include "Materials/MaterialInterface.h"
#include "Misc/DateTime.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
	bool IsExcludedPath(const FString& PackageName, const TArray<FString>& ExcludePrefixes)
	{
		for (const FString& RawPrefix : ExcludePrefixes)
		{
			const FString Prefix = RawPrefix.TrimStartAndEnd();
			if (!Prefix.IsEmpty() && PackageName.StartsWith(Prefix))
			{
				return true;
			}
		}
		return false;
	}

	void GatherRecursiveDependencies(IAssetRegistry& AssetRegistry, FName RootPackage, TSet<FName>& VisitedPackages)
	{
		TArray<FName> Stack;
		Stack.Add(RootPackage);
		VisitedPackages.Add(RootPackage);

		while (Stack.Num() > 0)
		{
			const FName Current = Stack.Pop(EAllowShrinking::No);
			TArray<FName> Deps;
			AssetRegistry.GetDependencies(Current, Deps, UE::AssetRegistry::EDependencyCategory::Package);
			for (const FName Dep : Deps)
			{
				if (!VisitedPackages.Contains(Dep))
				{
					VisitedPackages.Add(Dep);
					Stack.Add(Dep);
				}
			}
		}
	}
}

FCloudShaderCollectResult UCloudShaderCollectorLibrary::CollectShadersToManifest(const FCloudShaderCollectParams& Params)
{
	FCloudShaderCollectResult Result;

	FString TargetPkgName = Params.ManifestPackagePath.TrimStartAndEnd();
	if (TargetPkgName.IsEmpty() || !FPackageName::IsValidLongPackageName(TargetPkgName))
	{
		Result.Message = FString::Printf(TEXT("无效的清单包路径：%s（应形如 /CloudUpdate/ShaderPrecache/DA_ShaderPrecacheManifest）"), *TargetPkgName);
		return Result;
	}

	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

	TArray<FAssetData> CandidateMaterials;
	FARFilter Filter;
	Filter.ClassPaths.Add(UMaterialInterface::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;

	if (Params.bCollectFromMapsOnly)
	{
		TSet<FName> DependentPackages;
		for (const FString& RawMap : Params.ScanMaps)
		{
			const FString MapPkg = FPackageName::ObjectPathToPackageName(RawMap.TrimStartAndEnd());
			if (!MapPkg.IsEmpty())
			{
				GatherRecursiveDependencies(AssetRegistry, FName(*MapPkg), DependentPackages);
			}
		}
		if (DependentPackages.Num() == 0)
		{
			Result.Message = TEXT("未指定有效关卡或未发现依赖包。");
			return Result;
		}
		for (const FName Pkg : DependentPackages)
		{
			Filter.PackageNames.Add(Pkg);
		}
		AssetRegistry.GetAssets(Filter, CandidateMaterials);
	}
	else
	{
		Filter.bRecursivePaths = true;
		for (const FString& RawDir : Params.ScanDirectories)
		{
			const FString Dir = RawDir.TrimStartAndEnd();
			if (!Dir.IsEmpty())
			{
				Filter.PackagePaths.Add(FName(*Dir));
			}
		}
		if (Filter.PackagePaths.Num() == 0)
		{
			Result.Message = TEXT("请至少指定一个扫描目录（例如 /Game）。");
			return Result;
		}
		AssetRegistry.GetAssets(Filter, CandidateMaterials);
	}

	TSet<FSoftObjectPath> UniqueMaterialPaths;
	for (const FAssetData& AssetData : CandidateMaterials)
	{
		const FString PkgName = AssetData.PackageName.ToString();
		if (IsExcludedPath(PkgName, Params.ExcludePathPrefixes))
		{
			continue;
		}
		UniqueMaterialPaths.Add(AssetData.GetSoftObjectPath());
	}

	TArray<FSoftObjectPath> SortedPaths = UniqueMaterialPaths.Array();
	SortedPaths.Sort([](const FSoftObjectPath& A, const FSoftObjectPath& B)
	{
		return A.ToString() < B.ToString();
	});

	const FString AssetName = FPackageName::GetLongPackageAssetName(TargetPkgName);
	UPackage* Package = CreatePackage(*TargetPkgName);
	if (!Package)
	{
		Result.Message = FString::Printf(TEXT("无法创建包：%s"), *TargetPkgName);
		return Result;
	}
	Package->FullyLoad();

	UCloudShaderPrecacheManifest* Manifest = FindObject<UCloudShaderPrecacheManifest>(Package, *AssetName);
	if (!Manifest)
	{
		Manifest = NewObject<UCloudShaderPrecacheManifest>(Package, FName(*AssetName), RF_Public | RF_Standalone);
		FAssetRegistryModule::AssetCreated(Manifest);
	}

	Manifest->Modify();
	Manifest->Materials.Reset(SortedPaths.Num());
	for (const FSoftObjectPath& SoftPath : SortedPaths)
	{
		Manifest->Materials.Add(TSoftObjectPtr<UMaterialInterface>(SoftPath));
	}
	Manifest->ScanDirectories = Params.ScanDirectories;
	Manifest->ExcludePathPrefixes = Params.ExcludePathPrefixes;
	Manifest->bCollectFromMapsOnly = Params.bCollectFromMapsOnly;
	Manifest->ScanMaps.Reset();
	for (const FString& MapStr : Params.ScanMaps)
	{
		const FString Trimmed = MapStr.TrimStartAndEnd();
		if (!Trimmed.IsEmpty())
		{
			Manifest->ScanMaps.Add(FSoftObjectPath(Trimmed));
		}
	}
	Manifest->LastCollectedUtc = FDateTime::UtcNow().ToIso8601();
	Manifest->RecomputeFingerprint();
	Manifest->MarkPackageDirty();

	const FString PackageFilename = FPackageName::LongPackageNameToFilename(TargetPkgName, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	const bool bSaved = UPackage::SavePackage(Package, Manifest, *PackageFilename, SaveArgs);

	if (Params.bApplyToProjectSettings)
	{
		if (UCloudUpdateSettings* MutableSettings = GetMutableDefault<UCloudUpdateSettings>())
		{
			MutableSettings->ShaderPrecacheManifest = TSoftObjectPtr<UCloudShaderPrecacheManifest>(FSoftObjectPath(Manifest));
			MutableSettings->SaveConfig();
			MutableSettings->TryUpdateDefaultConfigFile();
		}
	}

	Result.bSuccess = bSaved;
	Result.CollectedCount = Manifest->Materials.Num();
	Result.ManifestObjectPath = Manifest->GetPathName();
	Result.Fingerprint = Manifest->ManifestFingerprint;
	Result.Message = bSaved
		? FString::Printf(TEXT("收集完成：共 %d 个材质/材质实例，指纹 %s，已保存到 %s"), Result.CollectedCount, *Result.Fingerprint, *TargetPkgName)
		: FString::Printf(TEXT("收集到 %d 个材质，但保存资产 %s 失败。"), Result.CollectedCount, *PackageFilename);

	UE_LOG(LogCloudUpdateEditor, Log, TEXT("%s"), *Result.Message);
	return Result;
}
