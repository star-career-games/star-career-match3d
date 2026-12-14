#include "StarMatchGameMode.h"

#include "Camera/CameraActor.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	const TCHAR* CubeMesh = TEXT("/Engine/BasicShapes/Cube.Cube");
	const TCHAR* SphereMesh = TEXT("/Engine/BasicShapes/Sphere.Sphere");
	const TCHAR* CylinderMesh = TEXT("/Engine/BasicShapes/Cylinder.Cylinder");
	const TCHAR* ShapeMaterial =
		TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");
}

AStaticMeshActor* AStarMatchGameMode::SpawnShape(const TCHAR* MeshPath,
	const FVector& Location, const FVector& Scale,
	const FLinearColor& Colour) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(
		Location, FRotator::ZeroRotator);
	if (!Actor)
	{
		return nullptr;
	}

	if (UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, MeshPath))
	{
		Actor->GetStaticMeshComponent()->SetStaticMesh(Mesh);
	}
	if (UMaterialInterface* Base =
		LoadObject<UMaterialInterface>(nullptr, ShapeMaterial))
	{
		UMaterialInstanceDynamic* Material =
			UMaterialInstanceDynamic::Create(Base, Actor);
		Material->SetVectorParameterValue(TEXT("Color"), Colour);
		Actor->GetStaticMeshComponent()->SetMaterial(0, Material);
	}
	Actor->SetActorScale3D(Scale);
	Actor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
	return Actor;
}

void AStarMatchGameMode::BeginPlay()
{
	Super::BeginPlay();

	const FLinearColor PitchGreen(0.05f, 0.35f, 0.08f);
	const FLinearColor LineWhite(0.95f, 0.95f, 0.95f);
	const FLinearColor HomeRed(0.75f, 0.05f, 0.05f);
	const FLinearColor AwayBlue(0.05f, 0.15f, 0.75f);

	// Pitch: basic cube is 100cm, so scale is metres. 105m x 68m,
	// top surface at Z=0.
	SpawnShape(CubeMesh, FVector(0.f, 0.f, -50.f),
		FVector(105.f, 68.f, 1.f), PitchGreen);

	// Halfway line and centre spot.
	SpawnShape(CubeMesh, FVector(0.f, 0.f, 2.f),
		FVector(0.15f, 68.f, 0.04f), LineWhite);
	SpawnShape(CylinderMesh, FVector(0.f, 0.f, 2.f),
		FVector(0.3f, 0.3f, 0.04f), LineWhite);

	// Touchlines and goal lines.
	for (const float Y : {-34.f, 34.f})
	{
		SpawnShape(CubeMesh, FVector(0.f, Y * 100.f, 2.f),
			FVector(105.f, 0.15f, 0.04f), LineWhite);
	}
	for (const float X : {-52.5f, 52.5f})
	{
		SpawnShape(CubeMesh, FVector(X * 100.f, 0.f, 2.f),
			FVector(0.15f, 68.f, 0.04f), LineWhite);

		// Goal frame: two posts and a crossbar (7.32m x 2.44m).
		for (const float PostY : {-366.f, 366.f})
		{
			SpawnShape(CylinderMesh, FVector(X * 100.f, PostY, 122.f),
				FVector(0.12f, 0.12f, 2.44f), LineWhite);
		}
		SpawnShape(CubeMesh, FVector(X * 100.f, 0.f, 244.f),
			FVector(0.12f, 7.44f, 0.12f), LineWhite);
	}

	// Ball on the centre spot.
	SpawnShape(SphereMesh, FVector(0.f, 0.f, 22.f),
		FVector(0.22f, 0.22f, 0.22f), LineWhite);

	// Two teams of five (prototype formation), home in red
	// defending -X, away in blue defending +X.
	const FVector HomeSpots[] = {
		FVector(-4800.f, 0.f, 90.f), FVector(-3000.f, -1500.f, 90.f),
		FVector(-3000.f, 1500.f, 90.f), FVector(-1200.f, 0.f, 90.f),
		FVector(-300.f, 600.f, 90.f),
	};
	const FVector AwaySpots[] = {
		FVector(4800.f, 0.f, 90.f), FVector(3000.f, -1500.f, 90.f),
		FVector(3000.f, 1500.f, 90.f), FVector(1200.f, 0.f, 90.f),
		FVector(300.f, -600.f, 90.f),
	};
	for (const FVector& Spot : HomeSpots)
	{
		SpawnShape(CylinderMesh, Spot, FVector(0.45f, 0.45f, 1.8f), HomeRed);
	}
	for (const FVector& Spot : AwaySpots)
	{
		SpawnShape(CylinderMesh, Spot, FVector(0.45f, 0.45f, 1.8f), AwayBlue);
	}

	// Daylight.
	if (UWorld* World = GetWorld())
	{
		if (ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(
			FVector(0.f, 0.f, 8000.f), FRotator(-50.f, -35.f, 0.f)))
		{
			Sun->GetLightComponent()->SetIntensity(3.f);
		}

		// Broadcast camera on the halfway line, high in the stand.
		ACameraActor* Camera = World->SpawnActor<ACameraActor>(
			FVector(0.f, -7500.f, 3200.f), FRotator(-22.f, 90.f, 0.f));
		if (Camera)
		{
			if (APlayerController* Controller =
				UGameplayStatics::GetPlayerController(this, 0))
			{
				Controller->SetViewTarget(Camera);
			}
		}
	}

	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(-1, 10.f, FColor::Green,
			TEXT("Star Career Match3D - prototype pitch"));
	}
}
