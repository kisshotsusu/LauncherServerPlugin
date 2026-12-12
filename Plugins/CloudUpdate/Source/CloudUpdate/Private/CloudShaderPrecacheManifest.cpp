#include "CloudShaderPrecacheManifest.h"
#include "Misc/SecureHash.h"

void UCloudShaderPrecacheManifest::RecomputeFingerprint()
{
	TArray<FString> Paths;
	Paths.Reserve(Materials.Num());
	for (const TSoftObjectPtr<UMaterialInterface>& Mat : Materials)
	{
		const FString PathStr = Mat.ToSoftObjectPath().ToString();
		if (!PathStr.IsEmpty())
		{
			Paths.Add(PathStr);
		}
	}
	Paths.Sort();

	FSHA1 Hasher;
	for (const FString& PathStr : Paths)
	{
		FTCHARToUTF8 Utf8(*PathStr);
		Hasher.Update(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
		const uint8 Sep = '\n';
		Hasher.Update(&Sep, 1);
	}
	Hasher.Final();

	FSHAHash Hash;
	Hasher.GetHash(Hash.Hash);
	ManifestFingerprint = FString::Printf(TEXT("%d_%s"), Paths.Num(), *Hash.ToString().Left(16));
}
