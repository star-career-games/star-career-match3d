#include "StarMatchGameMode.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Canvas.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetMathLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	const TCHAR* CubeMesh = TEXT("/Engine/BasicShapes/Cube.Cube");
	const TCHAR* SphereMesh = TEXT("/Engine/BasicShapes/Sphere.Sphere");
	const TCHAR* CylinderMesh = TEXT("/Engine/BasicShapes/Cylinder.Cylinder");
	const TCHAR* ConeMesh = TEXT("/Engine/BasicShapes/Cone.Cone");
	const TCHAR* ShapeMaterial =
		TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");

	// Pitch dimensions in centimetres (105m x 68m).
	constexpr float PitchHalfX = 5250.f;
	constexpr float PitchHalfY = 3400.f;
	constexpr float GoalHalfWidth = 366.f;
	constexpr float GoalHeight = 244.f;
	constexpr float BallRadius = 22.f;

	const FLinearColor PitchLight(0.07f, 0.42f, 0.10f);
	const FLinearColor PitchDark(0.04f, 0.32f, 0.07f);
	const FLinearColor LineWhite(0.95f, 0.95f, 0.95f);
	const FLinearColor HomeShirt(0.80f, 0.06f, 0.06f);
	const FLinearColor AwayShirt(0.06f, 0.18f, 0.80f);
	const FLinearColor KeeperShirt(0.95f, 0.75f, 0.05f);
	const FLinearColor ShortsWhite(0.92f, 0.92f, 0.92f);
	const FLinearColor ShortsBlack(0.05f, 0.05f, 0.08f);
	const FLinearColor SkinTone(0.85f, 0.62f, 0.45f);
	const FLinearColor HairBlack(0.04f, 0.03f, 0.03f);
	const FLinearColor BootsBlack(0.03f, 0.03f, 0.03f);
}

AStarMatchGameMode::AStarMatchGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	// No default pawn: the player drives a team member directly,
	// and the engine's default virtual joysticks (which appeared
	// as two big circles and moved the pawn reversed) are removed
	// via DefaultInput.ini plus ActivateTouchInterface(nullptr).
	DefaultPawnClass = nullptr;
	HUDClass = AStarMatchHUD::StaticClass();
	ButtonHeld.Init(false, 5);
	ButtonWasHeld.Init(false, 5);
}

bool AStarMatchGameMode::HasPossession() const
{
	return OwnerIndex >= 0 && Players.IsValidIndex(OwnerIndex)
		&& Players[OwnerIndex].bHomeTeam;
}

FString AStarMatchGameMode::GetCameraModeName() const
{
	static const TCHAR* Names[5] = {
		TEXT("Broadcast"), TEXT("Dynamic Wide"), TEXT("Wide"),
		TEXT("Long"), TEXT("Close"),
	};
	return Names[FMath::Clamp(CameraMode, 0, 4)];
}

void AStarMatchGameMode::CycleCameraMode()
{
	CameraMode = (CameraMode + 1) % 5;
	Message = FString::Printf(TEXT("Camera: %s"), *GetCameraModeName());
	MessageTimer = 1.2f;
}

void AStarMatchGameMode::GetTouchLayout(float Width, float Height,
	FVector2D& StickCentre, float& StickRadius,
	TArray<FVector2D>& ButtonCentres, TArray<float>& ButtonRadii)
{
	const float H = Height;
	StickCentre = FVector2D(Width * 0.135f, Height * 0.72f);
	StickRadius = H * 0.16f;
	ButtonCentres = {
		FVector2D(Width * 0.785f, Height * 0.84f), // PASS
		FVector2D(Width * 0.785f, Height * 0.64f), // THROUGH
		FVector2D(Width * 0.905f, Height * 0.74f), // SHOOT
		FVector2D(Width * 0.92f,  Height * 0.50f), // SPRINT
		FVector2D(Width * 0.675f, Height * 0.74f), // SKILL
	};
	ButtonRadii = { H * 0.078f, H * 0.068f, H * 0.088f, H * 0.060f, H * 0.056f };
}

AStaticMeshActor* AStarMatchGameMode::SpawnShape(const TCHAR* MeshPath,
	const FVector& Location, const FVector& Scale,
	const FLinearColor& Colour, const FRotator& Rotation) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}
	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(Location, Rotation);
	if (!Actor)
	{
		return nullptr;
	}
	if (MeshPath)
	{
		if (UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, MeshPath))
		{
			Actor->GetStaticMeshComponent()->SetStaticMesh(Mesh);
		}
	}
	if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, ShapeMaterial))
	{
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Base, Actor);
		Material->SetVectorParameterValue(TEXT("Color"), Colour);
		Actor->GetStaticMeshComponent()->SetMaterial(0, Material);
	}
	Actor->SetActorScale3D(Scale);
	Actor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
	Actor->GetStaticMeshComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	return Actor;
}

void AStarMatchGameMode::SpawnPitch()
{
	// Mowing stripes along the length of the pitch.
	const int32 Stripes = 14;
	const float StripeWidth = (PitchHalfX * 2.f) / Stripes;
	for (int32 i = 0; i < Stripes; ++i)
	{
		const float X = -PitchHalfX + StripeWidth * (i + 0.5f);
		SpawnShape(CubeMesh, FVector(X, 0.f, -50.f),
			FVector(StripeWidth / 100.f, PitchHalfY * 2.f / 100.f, 1.f),
			(i % 2 == 0) ? PitchLight : PitchDark);
	}
	// Apron around the pitch so the world does not end at the lines.
	SpawnShape(CubeMesh, FVector(0.f, 0.f, -60.f),
		FVector(140.f, 100.f, 1.f), PitchDark);

	auto Line = [this](float X, float Y, float LenX, float LenY)
	{
		SpawnShape(CubeMesh, FVector(X, Y, 2.f),
			FVector(LenX / 100.f, LenY / 100.f, 0.04f), LineWhite);
	};
	Line(0.f, 0.f, 15.f, PitchHalfY * 2.f);                 // halfway
	Line(0.f, -PitchHalfY, PitchHalfX * 2.f, 15.f);          // touchlines
	Line(0.f, PitchHalfY, PitchHalfX * 2.f, 15.f);
	Line(-PitchHalfX, 0.f, 15.f, PitchHalfY * 2.f);          // goal lines
	Line(PitchHalfX, 0.f, 15.f, PitchHalfY * 2.f);
	SpawnShape(CylinderMesh, FVector(0.f, 0.f, 2.f),
		FVector(0.3f, 0.3f, 0.04f), LineWhite);              // centre spot

	// Centre circle and penalty boxes, drawn as line segments.
	auto Circle = [this](const FVector& Centre, float Radius,
		float StartDeg, float EndDeg)
	{
		const int32 Segments = 40;
		for (int32 i = 0; i < Segments; ++i)
		{
			const float A0 = FMath::DegreesToRadians(
				FMath::Lerp(StartDeg, EndDeg, float(i) / Segments));
			const float A1 = FMath::DegreesToRadians(
				FMath::Lerp(StartDeg, EndDeg, float(i + 1) / Segments));
			const FVector P0 = Centre + FVector(FMath::Cos(A0), FMath::Sin(A0), 0.f) * Radius;
			const FVector P1 = Centre + FVector(FMath::Cos(A1), FMath::Sin(A1), 0.f) * Radius;
			const FVector Mid = (P0 + P1) * 0.5f;
			const float Len = FVector::Dist(P0, P1);
			const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(P1.Y - P0.Y, P1.X - P0.X));
			SpawnShape(CubeMesh, FVector(Mid.X, Mid.Y, 2.f),
				FVector(Len / 100.f, 0.12f, 0.04f), LineWhite,
				FRotator(0.f, Yaw, 0.f));
		}
	};
	Circle(FVector::ZeroVector, 915.f, 0.f, 360.f);

	for (const float Side : {-1.f, 1.f})
	{
		const float GoalX = Side * PitchHalfX;
		// Penalty box (40.3m wide, 16.5m deep) and six-yard box.
		Line(GoalX - Side * 1650.f, 0.f, 15.f, 4030.f);
		Line(GoalX - Side * 825.f, -2015.f, 1650.f, 15.f);
		Line(GoalX - Side * 825.f, 2015.f, 1650.f, 15.f);
		Line(GoalX - Side * 550.f, 0.f, 15.f, 1830.f);
		Line(GoalX - Side * 275.f, -915.f, 550.f, 15.f);
		Line(GoalX - Side * 275.f, 915.f, 550.f, 15.f);
		SpawnShape(CylinderMesh, FVector(GoalX - Side * 1100.f, 0.f, 2.f),
			FVector(0.25f, 0.25f, 0.04f), LineWhite);        // penalty spot
		Circle(FVector(GoalX - Side * 1100.f, 0.f, 0.f), 915.f,
			Side < 0.f ? -53.f : 127.f, Side < 0.f ? 53.f : 233.f);

		// Goal frame with a simple net box behind it.
		for (const float PostY : {-GoalHalfWidth, GoalHalfWidth})
		{
			SpawnShape(CylinderMesh, FVector(GoalX, PostY, GoalHeight * 0.5f),
				FVector(0.12f, 0.12f, GoalHeight / 100.f), LineWhite);
			SpawnShape(CylinderMesh,
				FVector(GoalX + Side * 90.f, PostY, GoalHeight * 0.5f),
				FVector(0.06f, 0.06f, GoalHeight / 100.f), LineWhite);
		}
		SpawnShape(CubeMesh, FVector(GoalX, 0.f, GoalHeight),
			FVector(0.12f, (GoalHalfWidth * 2.f + 12.f) / 100.f, 0.12f), LineWhite);
		SpawnShape(CubeMesh, FVector(GoalX + Side * 45.f, 0.f, GoalHeight),
			FVector(0.9f, (GoalHalfWidth * 2.f) / 100.f, 0.05f), LineWhite);
		SpawnShape(CubeMesh, FVector(GoalX + Side * 90.f, 0.f, GoalHeight * 0.5f),
			FVector(0.05f, (GoalHalfWidth * 2.f) / 100.f, GoalHeight / 100.f),
			FLinearColor(0.85f, 0.85f, 0.85f));
	}
}

FStarPlayer AStarMatchGameMode::SpawnPlayer(const FVector& Spot,
	bool bHomeTeam, bool bGoalkeeper)
{
	FStarPlayer Player;
	Player.HomeSpot = Spot;
	Player.bHomeTeam = bHomeTeam;
	Player.bGoalkeeper = bGoalkeeper;
	Player.Root = SpawnShape(nullptr, Spot, FVector::OneVector, LineWhite);
	if (!Player.Root)
	{
		return Player;
	}

	const FLinearColor Shirt = bGoalkeeper ? KeeperShirt
		: (bHomeTeam ? HomeShirt : AwayShirt);
	const FLinearColor Shorts = bHomeTeam ? ShortsWhite : ShortsBlack;
	const FLinearColor Socks = bHomeTeam ? HomeShirt : AwayShirt;

	// Body parts in local space, facing +X. Total height ~185cm so
	// players read clearly from the broadcast camera (the previous
	// build's thin cylinders looked like dots, per device feedback).
	struct FPart { const TCHAR* Mesh; FVector Offset; FVector Scale; FLinearColor Colour; };
	const FPart Parts[] = {
		{ CylinderMesh, FVector(0.f, 0.f, 122.f), FVector(0.42f, 0.34f, 0.66f), Shirt },   // torso
		{ CubeMesh,     FVector(0.f, 0.f, 86.f),  FVector(0.34f, 0.40f, 0.30f), Shorts },  // shorts
		{ SphereMesh,   FVector(0.f, 0.f, 172.f), FVector(0.27f, 0.27f, 0.30f), SkinTone },// head
		{ SphereMesh,   FVector(-3.f, 0.f, 182.f),FVector(0.28f, 0.28f, 0.20f), HairBlack },// hair
		{ CubeMesh,     FVector(0.f, -14.f, 42.f),FVector(0.17f, 0.17f, 0.78f), SkinTone },// left leg
		{ CubeMesh,     FVector(0.f, 14.f, 42.f), FVector(0.17f, 0.17f, 0.78f), SkinTone },// right leg
		{ CubeMesh,     FVector(0.f, -14.f, 18.f),FVector(0.19f, 0.19f, 0.34f), Socks },   // left sock
		{ CubeMesh,     FVector(0.f, 14.f, 18.f), FVector(0.19f, 0.19f, 0.34f), Socks },   // right sock
		{ CubeMesh,     FVector(6.f, -14.f, 4.f), FVector(0.30f, 0.16f, 0.09f), BootsBlack },// left boot
		{ CubeMesh,     FVector(6.f, 14.f, 4.f),  FVector(0.30f, 0.16f, 0.09f), BootsBlack },// right boot
		{ CubeMesh,     FVector(0.f, -30.f, 118.f),FVector(0.14f, 0.14f, 0.62f), Shirt },  // left arm
		{ CubeMesh,     FVector(0.f, 30.f, 118.f), FVector(0.14f, 0.14f, 0.62f), Shirt },  // right arm
		{ SphereMesh,   FVector(0.f, -30.f, 84.f), FVector(0.13f, 0.13f, 0.13f), SkinTone },// left hand
		{ SphereMesh,   FVector(0.f, 30.f, 84.f),  FVector(0.13f, 0.13f, 0.13f), SkinTone },// right hand
	};
	for (const FPart& Part : Parts)
	{
		AStaticMeshActor* Actor = SpawnShape(Part.Mesh, Spot + Part.Offset,
			Part.Scale, Part.Colour);
		if (Actor)
		{
			Actor->AttachToActor(Player.Root,
				FAttachmentTransformRules::KeepWorldTransform);
			Player.Parts.Add(Actor);
			Player.PartOffsets.Add(Part.Offset);
		}
	}
	Player.Root->SetActorRotation(FRotator(0.f, bHomeTeam ? 0.f : 180.f, 0.f));
	return Player;
}

void AStarMatchGameMode::BeginPlay()
{
	Super::BeginPlay();

	SpawnPitch();

	// 5-a-side: GK, two defenders, midfielder, striker.
	const FVector HomeSpots[] = {
		FVector(-4800.f, 0.f, 0.f), FVector(-3100.f, -1500.f, 0.f),
		FVector(-3100.f, 1500.f, 0.f), FVector(-1300.f, 0.f, 0.f),
		FVector(-280.f, 0.f, 0.f),
	};
	const FVector AwaySpots[] = {
		FVector(4800.f, 0.f, 0.f), FVector(3100.f, 1500.f, 0.f),
		FVector(3100.f, -1500.f, 0.f), FVector(1300.f, 0.f, 0.f),
		FVector(280.f, 0.f, 0.f),
	};
	for (int32 i = 0; i < 5; ++i)
	{
		Players.Add(SpawnPlayer(HomeSpots[i], true, i == 0));
	}
	for (int32 i = 0; i < 5; ++i)
	{
		Players.Add(SpawnPlayer(AwaySpots[i], false, i == 0));
	}

	BallActor = SpawnShape(SphereMesh, FVector(0.f, 0.f, BallRadius),
		FVector(BallRadius * 2.f / 100.f), LineWhite);
	BallShadow = SpawnShape(CylinderMesh, FVector(0.f, 0.f, 3.f),
		FVector(0.5f, 0.5f, 0.03f), FLinearColor(0.02f, 0.10f, 0.02f));
	HighlightRing = SpawnShape(CylinderMesh, FVector::ZeroVector,
		FVector(1.1f, 1.1f, 0.05f), FLinearColor(1.f, 0.85f, 0.1f));

	if (UWorld* World = GetWorld())
	{
		if (ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(
			FVector(0.f, 0.f, 9000.f), FRotator(-55.f, -30.f, 0.f)))
		{
			Sun->GetLightComponent()->SetIntensity(3.f);
		}
		if (ASkyLight* Sky = World->SpawnActor<ASkyLight>(
			FVector(0.f, 0.f, 5000.f), FRotator::ZeroRotator))
		{
			Sky->GetLightComponent()->SetIntensity(0.7f);
		}

		// Broadcast camera on the +Y side looking toward -Y, so
		// screen-right is +X (the home attacking direction). The
		// previous build put the camera on -Y, which mirrored the
		// pitch and made controls feel reversed on device.
		BroadcastCamera = World->SpawnActor<ACameraActor>(
			FVector(0.f, 5800.f, 2600.f), FRotator(-24.f, -90.f, 0.f));
		if (BroadcastCamera)
		{
			BroadcastCamera->GetCameraComponent()->SetFieldOfView(50.f);
		}
		if (APlayerController* Controller =
			UGameplayStatics::GetPlayerController(this, 0))
		{
			Controller->ActivateTouchInterface(nullptr);
			Controller->bShowMouseCursor = false;
			if (BroadcastCamera)
			{
				Controller->SetViewTarget(BroadcastCamera);
			}
		}
	}

	ResetKickoff(true);
	Message = TEXT("KICK OFF");
	MessageTimer = 2.f;
}

void AStarMatchGameMode::ResetKickoff(bool bHomeBall)
{
	for (FStarPlayer& Player : Players)
	{
		if (Player.Root)
		{
			Player.Root->SetActorLocation(Player.HomeSpot);
			Player.Root->SetActorRotation(
				FRotator(0.f, Player.bHomeTeam ? 0.f : 180.f, 0.f));
		}
		Player.Velocity = FVector::ZeroVector;
	}
	if (BallActor)
	{
		BallActor->SetActorLocation(FVector(0.f, 0.f, BallRadius));
	}
	BallVelocity = FVector::ZeroVector;
	ReceiverIndex = -1;
	// Home striker (4) or away striker (9) takes the kickoff.
	SetBallOwner(bHomeBall ? 4 : 9);
	ControlledIndex = 4;
	CameraX = 0.f;
}

FVector AStarMatchGameMode::PlayerPos(int32 Index) const
{
	return Players.IsValidIndex(Index) && Players[Index].Root
		? Players[Index].Root->GetActorLocation() : FVector::ZeroVector;
}

FVector AStarMatchGameMode::BallPos() const
{
	return BallActor ? BallActor->GetActorLocation() : FVector::ZeroVector;
}

void AStarMatchGameMode::SetBallOwner(int32 Index)
{
	OwnerIndex = Index;
	if (Index >= 0 && Players.IsValidIndex(Index))
	{
		bLastTouchHome = Players[Index].bHomeTeam;
		if (Players[Index].bHomeTeam)
		{
			ControlledIndex = Index;
		}
		BallVelocity = FVector::ZeroVector;
	}
}

void AStarMatchGameMode::ReadInput(float DeltaSeconds)
{
	JoystickVector = FVector2D::ZeroVector;
	JoystickKnob = FVector2D::ZeroVector;
	ButtonWasHeld = ButtonHeld;
	ButtonHeld.Init(false, 5);

	APlayerController* Controller = UGameplayStatics::GetPlayerController(this, 0);
	if (!Controller)
	{
		return;
	}
	int32 SizeX = 1920, SizeY = 1080;
	Controller->GetViewportSize(SizeX, SizeY);
	const float W = float(FMath::Max(SizeX, 1));
	const float H = float(FMath::Max(SizeY, 1));

	FVector2D StickCentre; float StickRadius;
	TArray<FVector2D> Centres; TArray<float> Radii;
	GetTouchLayout(W, H, StickCentre, StickRadius, Centres, Radii);

	// Gather touches (plus mouse, for desktop testing).
	struct FTouchPoint { FVector2D Pos; int32 Id; };
	TArray<FTouchPoint> Touches;
	for (int32 i = 0; i < 10; ++i)
	{
		float X = 0.f, Y = 0.f; bool bPressed = false;
		Controller->GetInputTouchState(
			static_cast<ETouchIndex::Type>(i), X, Y, bPressed);
		if (bPressed)
		{
			// Viewport-relative pixels; tolerate normalised values.
			if (FMath::Abs(X) <= 2.f && FMath::Abs(Y) <= 2.f)
			{
				X *= W; Y *= H;
			}
			Touches.Add({ FVector2D(X, Y), i });
		}
	}
	if (Controller->IsInputKeyDown(EKeys::LeftMouseButton))
	{
		float X = 0.f, Y = 0.f;
		if (Controller->GetMousePosition(X, Y))
		{
			Touches.Add({ FVector2D(X, Y), 99 });
		}
	}

	bool bStickActive = false;
	for (const FTouchPoint& Touch : Touches)
	{
		if (Touch.Pos.X < W * 0.45f)
		{
			// Left side drives the stick wherever the thumb lands
			// near it; vector is measured from the stick centre.
			if (FVector2D::Distance(Touch.Pos, StickCentre) < StickRadius * 2.2f)
			{
				FVector2D Offset = Touch.Pos - StickCentre;
				const float Len = Offset.Size();
				if (Len > StickRadius)
				{
					Offset *= StickRadius / Len;
				}
				JoystickKnob = Offset;
				JoystickVector = Offset / StickRadius;
				if (JoystickVector.Size() < 0.12f)
				{
					JoystickVector = FVector2D::ZeroVector;
				}
				bStickActive = true;
				JoystickTouch = Touch.Id;
			}
		}
		else if (Touch.Pos.X > W * 0.86f && Touch.Pos.Y < H * 0.14f)
		{
			// CAM button (top-right): cycle camera mode on press.
			if (!bCameraButtonWasHeld)
			{
				CycleCameraMode();
			}
			bCameraButtonWasHeld = true;
		}
		else
		{
			for (int32 b = 0; b < Centres.Num(); ++b)
			{
				if (FVector2D::Distance(Touch.Pos, Centres[b]) < Radii[b] * 1.25f)
				{
					ButtonHeld[b] = true;
				}
			}
		}
	}
	if (!bStickActive)
	{
		JoystickTouch = -1;
	}
	{
		bool bCamTouched = false;
		for (const FTouchPoint& Touch : Touches)
		{
			if (Touch.Pos.X > W * 0.86f && Touch.Pos.Y < H * 0.14f)
			{
				bCamTouched = true;
			}
		}
		if (!bCamTouched)
		{
			bCameraButtonWasHeld = false;
		}
	}

	// Keyboard fallback (W = up-screen = far touchline = -Y,
	// D = screen-right = +X, matching the broadcast camera).
	FVector2D Keys = FVector2D::ZeroVector;
	if (Controller->IsInputKeyDown(EKeys::A) || Controller->IsInputKeyDown(EKeys::Left)) Keys.X -= 1.f;
	if (Controller->IsInputKeyDown(EKeys::D) || Controller->IsInputKeyDown(EKeys::Right)) Keys.X += 1.f;
	if (Controller->IsInputKeyDown(EKeys::W) || Controller->IsInputKeyDown(EKeys::Up)) Keys.Y -= 1.f;
	if (Controller->IsInputKeyDown(EKeys::S) || Controller->IsInputKeyDown(EKeys::Down)) Keys.Y += 1.f;
	if (!Keys.IsNearlyZero())
	{
		JoystickVector = Keys.GetSafeNormal();
		JoystickKnob = JoystickVector * StickRadius * 0.8f;
	}
	if (Controller->IsInputKeyDown(EKeys::LeftShift)) ButtonHeld[3] = true;
	if (Controller->WasInputKeyJustPressed(EKeys::J)) ButtonHeld[0] = true;
	if (Controller->WasInputKeyJustPressed(EKeys::K)) ButtonHeld[1] = true;
	if (Controller->WasInputKeyJustPressed(EKeys::L)) ButtonHeld[2] = true;
	if (Controller->WasInputKeyJustPressed(EKeys::U)) ButtonHeld[4] = true;
	if (Controller->WasInputKeyJustPressed(EKeys::C)) CycleCameraMode();

	// Button actions fire on the press edge, sprint is held.
	auto Pressed = [this](int32 b) { return ButtonHeld[b] && !ButtonWasHeld[b]; };
	if (bResetPending)
	{
		return;
	}
	if (HasPossession())
	{
		if (Pressed(0)) DoPass(false);
		else if (Pressed(1)) DoPass(true);
		else if (Pressed(2)) DoShoot();
		else if (Pressed(4)) DoSkill();
	}
	else
	{
		if (Pressed(0)) DoDefensiveAction(0);       // switch player
		else if (Pressed(1)) DoDefensiveAction(1);  // call press
		else if (Pressed(2)) DoDefensiveAction(2);  // tackle
		else if (Pressed(4)) DoDefensiveAction(4);  // slide
	}
}

int32 AStarMatchGameMode::FindReceiver(bool bThrough) const
{
	if (OwnerIndex < 0)
	{
		return -1;
	}
	const FVector From = PlayerPos(OwnerIndex);
	// Aim with the stick if pushed, otherwise pass forward (+X).
	FVector Aim(JoystickVector.X, JoystickVector.Y, 0.f);
	if (Aim.SizeSquared() < 0.04f)
	{
		Aim = FVector(1.f, 0.f, 0.f);
	}
	Aim = Aim.GetSafeNormal();

	int32 Best = -1;
	float BestScore = -1e9f;
	for (int32 i = 0; i < Players.Num(); ++i)
	{
		if (i == OwnerIndex || !Players[i].bHomeTeam || Players[i].bGoalkeeper)
		{
			continue;
		}
		const FVector To = PlayerPos(i) - From;
		const float Dist = To.Size2D();
		if (Dist < 200.f)
		{
			continue;
		}
		const float Alignment = FVector::DotProduct(To.GetSafeNormal2D(), Aim);
		float Score = Alignment * 3000.f - Dist * 0.35f;
		if (bThrough)
		{
			Score += PlayerPos(i).X * 0.25f; // favour advanced runners
		}
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = i;
		}
	}
	return Best;
}

void AStarMatchGameMode::DoPass(bool bThrough)
{
	const int32 Receiver = FindReceiver(bThrough);
	if (Receiver < 0 || !BallActor)
	{
		return;
	}
	FVector Target = PlayerPos(Receiver);
	if (bThrough)
	{
		// Play it into the space ahead of the runner.
		Target += FVector(900.f, Players[Receiver].Velocity.Y * 0.4f, 0.f);
		Target.X = FMath::Min(Target.X, PitchHalfX - 300.f);
	}
	const FVector From = BallPos();
	const float Dist = FVector::Dist2D(From, Target);
	const float Speed = FMath::Clamp(Dist * 1.6f, 1100.f, bThrough ? 2400.f : 2000.f);
	BallVelocity = (Target - From).GetSafeNormal2D() * Speed;
	BallVelocity.Z = 0.f;
	ReceiverIndex = Receiver;
	OwnerIndex = -1;
	bLastTouchHome = true;
	ControlledIndex = Receiver; // switch to the receiver, eFootball-style
}

void AStarMatchGameMode::DoShoot()
{
	if (!BallActor || OwnerIndex < 0)
	{
		return;
	}
	const FVector From = BallPos();
	// Aim at a corner away from the keeper, steered by the stick.
	const float KeeperY = PlayerPos(5).Y;
	float AimY = (KeeperY > 0.f ? -260.f : 260.f) + JoystickVector.Y * 220.f;
	AimY = FMath::Clamp(AimY, -330.f, 330.f);
	const FVector Target(PitchHalfX + 100.f, AimY, 90.f);
	const float Dist = FVector::Dist2D(From, Target);
	const float Speed = FMath::Clamp(1900.f + Dist * 0.22f, 2100.f, 3200.f);
	BallVelocity = (Target - From).GetSafeNormal2D() * Speed;
	BallVelocity.Z = FMath::Clamp(Dist * 0.10f, 220.f, 620.f);
	OwnerIndex = -1;
	ReceiverIndex = -1;
	bLastTouchHome = true;
}

void AStarMatchGameMode::DoSkill()
{
	if (SkillCooldown > 0.f || OwnerIndex < 0)
	{
		return;
	}
	SkillCooldown = 0.9f;
	FStarPlayer& Player = Players[OwnerIndex];
	FVector Burst(JoystickVector.X, JoystickVector.Y, 0.f);
	if (Burst.SizeSquared() < 0.04f && Player.Root)
	{
		Burst = Player.Root->GetActorForwardVector();
		Burst.Z = 0.f;
	}
	Player.Velocity += Burst.GetSafeNormal2D() * 950.f;
}

void AStarMatchGameMode::DoDefensiveAction(int32 ButtonIndex)
{
	if (ButtonIndex == 0)
	{
		// Switch to the home player nearest the ball.
		float BestDist = 1e9f;
		for (int32 i = 1; i < 5; ++i)
		{
			const float Dist = FVector::Dist2D(PlayerPos(i), BallPos());
			if (Dist < BestDist)
			{
				BestDist = Dist;
				ControlledIndex = i;
			}
		}
		return;
	}
	if (ButtonIndex == 1)
	{
		// Call the nearest teammate to press the carrier for 3s.
		float BestDist = 1e9f;
		PresserIndex = -1;
		for (int32 i = 1; i < 5; ++i)
		{
			if (i == ControlledIndex) continue;
			const float Dist = FVector::Dist2D(PlayerPos(i), BallPos());
			if (Dist < BestDist) { BestDist = Dist; PresserIndex = i; }
		}
		PressTimer = 3.f;
		Message = TEXT("PRESS!");
		MessageTimer = 0.8f;
		return;
	}
	// Tackle / slide: lunge at the ball, steal if close enough.
	if (TackleCooldown > 0.f || !Players.IsValidIndex(ControlledIndex))
	{
		return;
	}
	TackleCooldown = ButtonIndex == 4 ? 1.1f : 0.7f;
	FStarPlayer& Player = Players[ControlledIndex];
	const FVector ToBall = BallPos() - PlayerPos(ControlledIndex);
	Player.Velocity += ToBall.GetSafeNormal2D() * (ButtonIndex == 4 ? 1150.f : 800.f);
	const float Reach = ButtonIndex == 4 ? 190.f : 140.f;
	if (ToBall.Size2D() < Reach && OwnerIndex >= 0 && !Players[OwnerIndex].bHomeTeam)
	{
		SetBallOwner(ControlledIndex);
		Message = TEXT("BALL WON");
		MessageTimer = 1.f;
	}
}

void AStarMatchGameMode::MovePlayer(FStarPlayer& Player,
	const FVector& DesiredVelocity, float DeltaSeconds)
{
	if (!Player.Root)
	{
		return;
	}
	const float Accel = 2600.f;
	Player.Velocity = FMath::VInterpConstantTo(
		Player.Velocity, DesiredVelocity, DeltaSeconds, Accel);
	FVector Pos = Player.Root->GetActorLocation()
		+ Player.Velocity * DeltaSeconds;
	Pos.X = FMath::Clamp(Pos.X, -PitchHalfX - 250.f, PitchHalfX + 250.f);
	Pos.Y = FMath::Clamp(Pos.Y, -PitchHalfY - 150.f, PitchHalfY + 150.f);
	Pos.Z = 0.f;
	Player.Root->SetActorLocation(Pos);
	if (Player.Velocity.SizeSquared2D() > 400.f)
	{
		const float TargetYaw = FMath::RadiansToDegrees(
			FMath::Atan2(Player.Velocity.Y, Player.Velocity.X));
		const FRotator Current = Player.Root->GetActorRotation();
		Player.Root->SetActorRotation(FRotator(0.f,
			FMath::FixedTurn(Current.Yaw, TargetYaw, 540.f * DeltaSeconds), 0.f));
	}
	Player.RunPhase += Player.Velocity.Size2D() * DeltaSeconds * 0.012f;
}

void AStarMatchGameMode::UpdateControlled(float DeltaSeconds)
{
	if (!Players.IsValidIndex(ControlledIndex) || bResetPending)
	{
		return;
	}
	const bool bSprinting = ButtonHeld[3] && Stamina > 0.02f;
	if (bSprinting && !JoystickVector.IsNearlyZero())
	{
		Stamina = FMath::Max(0.f, Stamina - DeltaSeconds * 0.22f);
	}
	else
	{
		Stamina = FMath::Min(1.f, Stamina + DeltaSeconds * 0.10f);
	}
	const bool bHasBall = OwnerIndex == ControlledIndex;
	float Speed = bSprinting ? 980.f : 640.f;
	if (bHasBall && !bSprinting)
	{
		Speed = 560.f; // dribbling is a touch slower
	}
	// Screen-right = +X, screen-up (stick Y negative) = -Y.
	const FVector Desired(JoystickVector.X * Speed,
		JoystickVector.Y * Speed, 0.f);
	MovePlayer(Players[ControlledIndex], Desired, DeltaSeconds);
}

void AStarMatchGameMode::UpdateAI(float DeltaSeconds)
{
	const FVector Ball = BallPos();
	const float ShiftX = Ball.X * 0.22f;

	// Nearest opponent presses the ball carrier / loose ball.
	int32 Presser = -1;
	float PressDist = 1e9f;
	for (int32 i = 6; i < Players.Num(); ++i)
	{
		const float Dist = FVector::Dist2D(PlayerPos(i), Ball);
		if (Dist < PressDist)
		{
			PressDist = Dist;
			Presser = i;
		}
	}

	for (int32 i = 0; i < Players.Num(); ++i)
	{
		if (i == ControlledIndex && Players[i].bHomeTeam)
		{
			continue;
		}
		FStarPlayer& Player = Players[i];
		FVector Target = Player.HomeSpot + FVector(ShiftX, Ball.Y * 0.10f, 0.f);
		float Speed = 520.f;

		if (Player.bGoalkeeper)
		{
			Target.X = Player.bHomeTeam ? -PitchHalfX + 420.f : PitchHalfX - 420.f;
			Target.Y = FMath::Clamp(Ball.Y * 0.35f, -420.f, 420.f);
			Speed = 620.f;
			// Keeper rushes a loose ball rolling into the box.
			if (OwnerIndex < 0
				&& FMath::Abs(Ball.X - Target.X) < 1500.f
				&& BallVelocity.Size2D() < 700.f)
			{
				Target = Ball;
				Speed = 760.f;
			}
		}
		else if (i == OwnerIndex && !Player.bHomeTeam)
		{
			// Opponent carrier dribbles at the home goal, veering
			// away from the controlled player.
			Target = FVector(-PitchHalfX, Ball.Y * 0.4f, 0.f);
			const FVector Away = PlayerPos(i) - PlayerPos(ControlledIndex);
			if (Away.Size2D() < 700.f)
			{
				Target += FVector(0.f, Away.Y > 0.f ? 900.f : -900.f, 0.f);
			}
			Speed = 600.f;
		}
		else if (i == ReceiverIndex)
		{
			Target = Ball;
			Speed = 700.f;
		}
		else if (Player.bHomeTeam && i == PresserIndex && PressTimer > 0.f)
		{
			Target = Ball;
			Speed = 720.f;
		}
		else if (!Player.bHomeTeam && i == Presser
			&& (OwnerIndex < 0 || Players[OwnerIndex].bHomeTeam))
		{
			Target = Ball;
			Speed = 660.f;
		}
		else if (OwnerIndex < 0 && ReceiverIndex < 0)
		{
			// Loose ball: nearest two from each side chase it.
			if (FVector::Dist2D(PlayerPos(i), Ball) < 1800.f)
			{
				Target = Ball;
				Speed = 680.f;
			}
		}

		const FVector To = Target - PlayerPos(i);
		const float Dist = To.Size2D();
		const FVector Desired = Dist > 60.f
			? To.GetSafeNormal2D() * FMath::Min(Speed, Dist * 2.2f)
			: FVector::ZeroVector;
		MovePlayer(Player, Desired, DeltaSeconds);
	}

	// Pressing steals: sustained close pressure wins the ball.
	if (OwnerIndex >= 0 && !bResetPending)
	{
		const bool bHomeOwner = Players[OwnerIndex].bHomeTeam;
		float Closest = 1e9f; int32 ClosestIndex = -1;
		for (int32 i = 0; i < Players.Num(); ++i)
		{
			if (Players[i].bHomeTeam == bHomeOwner || Players[i].bGoalkeeper) continue;
			if (Players[i].bHomeTeam && i == ControlledIndex) continue;
			const float Dist = FVector::Dist2D(PlayerPos(i), PlayerPos(OwnerIndex));
			if (Dist < Closest) { Closest = Dist; ClosestIndex = i; }
		}
		if (ClosestIndex >= 0 && Closest < 95.f)
		{
			StealTimer += DeltaSeconds;
			if (StealTimer > 0.5f)
			{
				StealTimer = 0.f;
				SetBallOwner(ClosestIndex);
				Message = Players[ClosestIndex].bHomeTeam
					? TEXT("BALL WON") : TEXT("BALL LOST");
				MessageTimer = 1.f;
			}
		}
		else
		{
			StealTimer = 0.f;
		}
	}

	// Opponent carrier decision-making.
	if (OwnerIndex == 5 && !bResetPending)
	{
		// Away keeper distributes to a teammate after a short hold.
		OpponentThinkTimer -= DeltaSeconds;
		if (OpponentThinkTimer <= 0.f)
		{
			const int32 Target = 8; // away midfielder
			BallVelocity = (PlayerPos(Target) - BallPos()).GetSafeNormal2D() * 1900.f;
			BallVelocity.Z = 650.f;
			ReceiverIndex = Target;
			OwnerIndex = -1;
			bLastTouchHome = false;
			OpponentThinkTimer = 1.5f;
		}
	}
	else if (OwnerIndex > 5 && !bResetPending)
	{
		OpponentThinkTimer -= DeltaSeconds;
		const FVector Carrier = PlayerPos(OwnerIndex);
		const float DistToGoal = FVector::Dist2D(Carrier, FVector(-PitchHalfX, 0.f, 0.f));
		if (DistToGoal < 2300.f && OpponentThinkTimer <= 0.f)
		{
			// Shoot at the home goal.
			const float AimY = PlayerPos(0).Y > 0.f ? -250.f : 250.f;
			const FVector Target(-PitchHalfX - 100.f, AimY, 80.f);
			BallVelocity = (Target - BallPos()).GetSafeNormal2D() * 2400.f;
			BallVelocity.Z = 380.f;
			OwnerIndex = -1;
			ReceiverIndex = -1;
			bLastTouchHome = false;
			OpponentThinkTimer = 1.5f;
		}
		else if (OpponentThinkTimer <= 0.f
			&& FVector::Dist2D(Carrier, PlayerPos(ControlledIndex)) < 650.f)
		{
			// Pass away from pressure.
			int32 Best = -1; float BestScore = -1e9f;
			for (int32 i = 6; i < Players.Num(); ++i)
			{
				if (i == OwnerIndex) continue;
				const float Score = -PlayerPos(i).X
					+ FVector::Dist2D(PlayerPos(i), PlayerPos(ControlledIndex)) * 0.5f;
				if (Score > BestScore) { BestScore = Score; Best = i; }
			}
			if (Best >= 0)
			{
				const FVector Target = PlayerPos(Best);
				BallVelocity = (Target - BallPos()).GetSafeNormal2D()
					* FMath::Clamp(FVector::Dist2D(BallPos(), Target) * 1.6f, 1100.f, 1900.f);
				BallVelocity.Z = 0.f;
				ReceiverIndex = Best;
				OwnerIndex = -1;
				bLastTouchHome = false;
			}
			OpponentThinkTimer = 1.2f;
		}
	}
}

void AStarMatchGameMode::OnGoal(bool bHomeScored)
{
	if (bHomeScored) { ++HomeScore; } else { ++AwayScore; }
	Message = bHomeScored ? TEXT("GOAL!") : TEXT("CONCEDED");
	MessageTimer = 2.6f;
	bResetPending = true;
	bResetHomeBall = !bHomeScored; // conceding team kicks off
	OwnerIndex = -1;
	ReceiverIndex = -1;
}

void AStarMatchGameMode::OnOutOfBounds()
{
	// Simple restarts: throw-in / goal-kick / corner spots, ball
	// given to the team that did not touch it last.
	FVector Ball = BallPos();
	const bool bHomeBall = !bLastTouchHome;
	if (FMath::Abs(Ball.Y) > PitchHalfY)
	{
		Ball.Y = FMath::Sign(Ball.Y) * (PitchHalfY - 120.f);
		Ball.X = FMath::Clamp(Ball.X, -PitchHalfX + 200.f, PitchHalfX - 200.f);
		Message = TEXT("THROW-IN");
	}
	else
	{
		const float Side = FMath::Sign(Ball.X);
		const bool bAttackingOut = (Side > 0.f) == bLastTouchHome;
		if (bAttackingOut)
		{
			Ball = FVector(Side * (PitchHalfX - 700.f), 0.f, BallRadius);
			Message = TEXT("GOAL KICK");
		}
		else
		{
			Ball = FVector(Side * (PitchHalfX - 150.f),
				FMath::Sign(Ball.Y == 0.f ? 1.f : Ball.Y) * (PitchHalfY - 150.f),
				BallRadius);
			Message = TEXT("CORNER");
		}
	}
	MessageTimer = 1.4f;
	Ball.Z = BallRadius;
	if (BallActor)
	{
		BallActor->SetActorLocation(Ball);
	}
	BallVelocity = FVector::ZeroVector;
	ReceiverIndex = -1;
	// Nearest player of the team awarded the ball takes it.
	int32 Best = -1; float BestDist = 1e9f;
	for (int32 i = 0; i < Players.Num(); ++i)
	{
		if (Players[i].bHomeTeam != bHomeBall || Players[i].bGoalkeeper)
		{
			continue;
		}
		const float Dist = FVector::Dist2D(PlayerPos(i), Ball);
		if (Dist < BestDist) { BestDist = Dist; Best = i; }
	}
	if (Best >= 0)
	{
		Players[Best].Root->SetActorLocation(FVector(Ball.X, Ball.Y, 0.f));
		SetBallOwner(Best);
	}
	else
	{
		OwnerIndex = -1;
	}
}

void AStarMatchGameMode::UpdateBall(float DeltaSeconds)
{
	if (!BallActor)
	{
		return;
	}
	FVector Ball = BallPos();

	if (OwnerIndex >= 0 && Players.IsValidIndex(OwnerIndex))
	{
		// Dribble: ball stays just ahead of the carrier's feet.
		FStarPlayer& Carrier = Players[OwnerIndex];
		FVector Facing = Carrier.Root
			? Carrier.Root->GetActorForwardVector() : FVector(1.f, 0.f, 0.f);
		Facing.Z = 0.f;
		const float Ahead = 58.f + Carrier.Velocity.Size2D() * 0.045f;
		const FVector Target = PlayerPos(OwnerIndex) + Facing.GetSafeNormal2D() * Ahead
			+ FVector(0.f, 0.f, BallRadius);
		Ball = FMath::VInterpTo(Ball, Target, DeltaSeconds, 14.f);
		Ball.Z = BallRadius;
		BallVelocity = Carrier.Velocity;
	}
	else
	{
		BallVelocity.Z -= 1400.f * DeltaSeconds; // gravity
		Ball += BallVelocity * DeltaSeconds;
		if (Ball.Z < BallRadius)
		{
			Ball.Z = BallRadius;
			BallVelocity.Z = FMath::Abs(BallVelocity.Z) > 180.f
				? -BallVelocity.Z * 0.45f : 0.f;
		}
		// Rolling friction.
		const float Friction = Ball.Z <= BallRadius + 1.f ? 520.f : 60.f;
		const float Speed2D = BallVelocity.Size2D();
		if (Speed2D > 0.f)
		{
			const float NewSpeed = FMath::Max(0.f, Speed2D - Friction * DeltaSeconds);
			BallVelocity.X *= NewSpeed / Speed2D;
			BallVelocity.Y *= NewSpeed / Speed2D;
		}

		// Goal posts bounce.
		for (const float Side : {-1.f, 1.f})
		{
			for (const float PostY : {-GoalHalfWidth, GoalHalfWidth})
			{
				const FVector Post(Side * PitchHalfX, PostY, Ball.Z);
				if (FVector::Dist2D(Ball, Post) < BallRadius + 8.f
					&& Ball.Z < GoalHeight)
				{
					BallVelocity.X = -BallVelocity.X * 0.55f;
					Ball.X = Side * PitchHalfX - Side * (BallRadius + 10.f);
				}
			}
		}

		// Keeper save: catch slow shots, parry fast ones.
		if (!bResetPending && Ball.Z < 230.f)
		{
			for (const int32 Keeper : {0, 5})
			{
				if (FVector::Dist2D(Ball, PlayerPos(Keeper)) < 135.f
					&& BallVelocity.Size2D() > 500.f)
				{
					if (BallVelocity.Size2D() < 1750.f)
					{
						ReceiverIndex = -1;
						SetBallOwner(Keeper);
						Message = TEXT("SAVED!");
						MessageTimer = 1.2f;
					}
					else
					{
						BallVelocity.X = -BallVelocity.X * 0.35f;
						BallVelocity.Y += (Ball.Y > PlayerPos(Keeper).Y ? 700.f : -700.f);
						BallVelocity.Z = 420.f;
						bLastTouchHome = Players[Keeper].bHomeTeam;
						Message = TEXT("PARRIED!");
						MessageTimer = 1.2f;
					}
					break;
				}
			}
		}

		// Pickup: receiver first, then anyone close to a slow ball.
		if (!bResetPending && Ball.Z < 120.f)
		{
			int32 Pickup = -1;
			if (ReceiverIndex >= 0
				&& FVector::Dist2D(Ball, PlayerPos(ReceiverIndex)) < 95.f)
			{
				Pickup = ReceiverIndex;
			}
			else if (BallVelocity.Size2D() < 950.f)
			{
				float BestDist = 85.f;
				for (int32 i = 0; i < Players.Num(); ++i)
				{
					const float Dist = FVector::Dist2D(Ball, PlayerPos(i));
					if (Dist < BestDist)
					{
						BestDist = Dist;
						Pickup = i;
					}
				}
			}
			if (Pickup >= 0)
			{
				ReceiverIndex = -1;
				SetBallOwner(Pickup);
				Ball = BallPos();
			}
		}
	}

	BallActor->SetActorLocation(Ball);
	// Roll the ball visually.
	if (BallVelocity.Size2D() > 10.f)
	{
		const FVector Axis = FVector::CrossProduct(
			FVector::UpVector, BallVelocity.GetSafeNormal2D());
		BallActor->AddActorWorldRotation(FQuat(Axis,
			BallVelocity.Size2D() * DeltaSeconds / BallRadius));
	}
	if (BallShadow)
	{
		BallShadow->SetActorLocation(FVector(Ball.X, Ball.Y, 3.f));
		const float ShadowScale = FMath::Clamp(0.55f - Ball.Z * 0.0006f, 0.22f, 0.55f);
		BallShadow->SetActorScale3D(FVector(ShadowScale, ShadowScale, 0.03f));
	}

	if (bResetPending)
	{
		return;
	}
	// Goals and out of bounds.
	if (FMath::Abs(Ball.X) > PitchHalfX + BallRadius)
	{
		if (FMath::Abs(Ball.Y) < GoalHalfWidth && Ball.Z < GoalHeight)
		{
			OnGoal(Ball.X > 0.f);
		}
		else
		{
			OnOutOfBounds();
		}
	}
	else if (FMath::Abs(Ball.Y) > PitchHalfY + BallRadius)
	{
		OnOutOfBounds();
	}
}

void AStarMatchGameMode::UpdateCamera(float DeltaSeconds)
{
	if (!BroadcastCamera)
	{
		return;
	}
	const FVector Ball = BallPos();
	// eFootball-style modes: distance/height/FOV and how tightly
	// the camera follows the ball along the pitch. Broadcast is
	// the default; Dynamic Wide pulls back as play nears a goal.
	struct FCamMode { float DistY; float Height; float Fov; float Follow; float ClampX; };
	static const FCamMode Modes[5] = {
		{ 5800.f, 2600.f, 50.f, 0.68f, 3000.f }, // Broadcast
		{ 7200.f, 3400.f, 55.f, 0.55f, 2600.f }, // Dynamic Wide
		{ 8600.f, 4200.f, 58.f, 0.45f, 2200.f }, // Wide
		{ 5000.f, 1800.f, 42.f, 0.80f, 3400.f }, // Long
		{ 3800.f, 1500.f, 48.f, 0.90f, 3800.f }, // Close
	};
	const FCamMode& Mode = Modes[FMath::Clamp(CameraMode, 0, 4)];
	float DistY = Mode.DistY;
	float Height = Mode.Height;
	if (CameraMode == 1)
	{
		const float NearGoal = FMath::Clamp(
			FMath::Abs(Ball.X) / PitchHalfX, 0.f, 1.f);
		DistY += NearGoal * 900.f;
		Height += NearGoal * 500.f;
	}
	const float TargetX = FMath::Clamp(Ball.X * Mode.Follow,
		-Mode.ClampX, Mode.ClampX);
	CameraX = FMath::FInterpTo(CameraX, TargetX, DeltaSeconds, 2.2f);
	const FVector TargetPos(CameraX, DistY, Height);
	CameraPos = FMath::VInterpTo(CameraPos, TargetPos, DeltaSeconds, 3.f);
	CameraFov = FMath::FInterpTo(CameraFov, Mode.Fov, DeltaSeconds, 3.f);
	const FVector LookAt(FMath::Clamp(Ball.X * 0.85f, -3800.f, 3800.f),
		Ball.Y * 0.25f, 0.f);
	BroadcastCamera->SetActorLocation(CameraPos);
	BroadcastCamera->SetActorRotation(
		UKismetMathLibrary::FindLookAtRotation(CameraPos, LookAt));
	BroadcastCamera->GetCameraComponent()->SetFieldOfView(CameraFov);
}

void AStarMatchGameMode::AnimatePlayers(float DeltaSeconds)
{
	for (FStarPlayer& Player : Players)
	{
		const float Speed = Player.Velocity.Size2D();
		const float Swing = FMath::Clamp(Speed / 700.f, 0.f, 1.f) * 26.f;
		for (int32 p = 0; p < Player.Parts.Num(); ++p)
		{
			AStaticMeshActor* Part = Player.Parts[p];
			if (!Part || !Player.PartOffsets.IsValidIndex(p))
			{
				continue;
			}
			FVector Offset = Player.PartOffsets[p];
			// Legs (4,5), socks (6,7), boots (8,9) swing with the
			// run cycle; arms (10,11) and hands (12,13) counter-swing.
			const float Phase = Player.RunPhase;
			if (p == 4 || p == 6 || p == 8) Offset.X += FMath::Sin(Phase) * Swing;
			if (p == 5 || p == 7 || p == 9) Offset.X += FMath::Sin(Phase + PI) * Swing;
			if (p == 10 || p == 12) Offset.X += FMath::Sin(Phase + PI) * Swing * 0.7f;
			if (p == 11 || p == 13) Offset.X += FMath::Sin(Phase) * Swing * 0.7f;
			if (p <= 3)
			{
				Offset.Z += FMath::Abs(FMath::Sin(Phase)) * Swing * 0.12f;
			}
			Part->SetActorRelativeLocation(Offset);
		}
	}
	if (HighlightRing && Players.IsValidIndex(ControlledIndex))
	{
		const FVector Pos = PlayerPos(ControlledIndex);
		HighlightRing->SetActorLocation(FVector(Pos.X, Pos.Y, 4.f));
		const float Pulse = 1.05f + FMath::Sin(MatchTime * 6.f) * 0.08f;
		HighlightRing->SetActorScale3D(FVector(Pulse, Pulse, 0.05f));
	}
}

void AStarMatchGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Min(DeltaSeconds, 0.05f);
	MatchTime += Dt;
	SkillCooldown = FMath::Max(0.f, SkillCooldown - Dt);
	TackleCooldown = FMath::Max(0.f, TackleCooldown - Dt);
	PressTimer = FMath::Max(0.f, PressTimer - Dt);
	if (MessageTimer > 0.f)
	{
		MessageTimer -= Dt;
		if (MessageTimer <= 0.f && bResetPending)
		{
			bResetPending = false;
			ResetKickoff(bResetHomeBall);
		}
	}

	ReadInput(Dt);
	UpdateControlled(Dt);
	UpdateAI(Dt);
	UpdateBall(Dt);
	UpdateCamera(Dt);
	AnimatePlayers(Dt);
}

// ------------------------------------------------------------------
// Touch HUD: left stick + eFootball-style action buttons.
// ------------------------------------------------------------------

void AStarMatchHUD::DrawFilledCircle(const FVector2D& Centre, float Radius,
	const FLinearColor& Colour)
{
	const int32 Rows = 24;
	for (int32 i = 0; i < Rows; ++i)
	{
		const float Y0 = -Radius + (2.f * Radius) * float(i) / Rows;
		const float Y1 = -Radius + (2.f * Radius) * float(i + 1) / Rows;
		const float HalfWidth = FMath::Sqrt(FMath::Max(0.f, Radius * Radius - Y0 * Y0));
		DrawRect(Colour, Centre.X - HalfWidth, Centre.Y + Y0,
			HalfWidth * 2.f, Y1 - Y0 + 1.f);
	}
}

void AStarMatchHUD::DrawCircleOutline(const FVector2D& Centre, float Radius,
	const FLinearColor& Colour, float Thickness)
{
	const int32 Segments = 40;
	for (int32 i = 0; i < Segments; ++i)
	{
		const float A0 = 2.f * PI * float(i) / Segments;
		const float A1 = 2.f * PI * float(i + 1) / Segments;
		DrawLine(Centre.X + FMath::Cos(A0) * Radius,
			Centre.Y + FMath::Sin(A0) * Radius,
			Centre.X + FMath::Cos(A1) * Radius,
			Centre.Y + FMath::Sin(A1) * Radius, Colour, Thickness);
	}
}

void AStarMatchHUD::DrawCentredText(const FString& Text,
	const FVector2D& Centre, const FLinearColor& Colour, float Scale)
{
	UFont* Font = GEngine ? GEngine->GetSmallFont() : nullptr;
	float XL = 0.f, YL = 0.f;
	if (Canvas && Font)
	{
		Canvas->TextSize(Font, Text, XL, YL, Scale, Scale);
	}
	DrawText(Text, Colour, Centre.X - XL * 0.5f, Centre.Y - YL * 0.5f,
		Font, Scale);
}

void AStarMatchHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas)
	{
		return;
	}
	const float W = float(Canvas->SizeX);
	const float H = float(Canvas->SizeY);
	if (W < 10.f || H < 10.f)
	{
		return;
	}
	AStarMatchGameMode* Game = GetWorld()
		? GetWorld()->GetAuthGameMode<AStarMatchGameMode>() : nullptr;
	if (!Game)
	{
		return;
	}
	const float TextScale = FMath::Clamp(H / 620.f, 1.f, 2.2f);

	// Score bar.
	const int32 Minutes = int32(Game->GetMatchTime()) / 60;
	const int32 Seconds = int32(Game->GetMatchTime()) % 60;
	const FString Score = FString::Printf(
		TEXT("HOME %d - %d AWAY   %02d:%02d"),
		Game->GetHomeScore(), Game->GetAwayScore(), Minutes, Seconds);
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.45f), W * 0.5f - H * 0.30f,
		H * 0.015f, H * 0.60f, H * 0.062f);
	DrawCentredText(Score, FVector2D(W * 0.5f, H * 0.046f),
		FLinearColor::White, TextScale);

	// CAM button (top-right): tap to cycle camera mode.
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.45f), W * 0.865f,
		H * 0.015f, W * 0.125f, H * 0.062f);
	DrawCentredText(
		FString::Printf(TEXT("CAM: %s"), *Game->GetCameraModeName()),
		FVector2D(W * 0.9275f, H * 0.046f),
		FLinearColor::White, TextScale * 0.85f);

	const FString Message = Game->GetMessage();
	if (!Message.IsEmpty())
	{
		DrawCentredText(Message, FVector2D(W * 0.5f, H * 0.30f),
			FLinearColor(1.f, 0.9f, 0.2f), TextScale * 2.6f);
	}

	FVector2D StickCentre; float StickRadius;
	TArray<FVector2D> Centres; TArray<float> Radii;
	AStarMatchGameMode::GetTouchLayout(W, H, StickCentre, StickRadius,
		Centres, Radii);

	// Left stick: base ring + knob following the thumb.
	DrawFilledCircle(StickCentre, StickRadius,
		FLinearColor(0.f, 0.f, 0.f, 0.30f));
	DrawCircleOutline(StickCentre, StickRadius,
		FLinearColor(1.f, 1.f, 1.f, 0.55f), 2.5f);
	DrawFilledCircle(StickCentre + Game->GetJoystickKnob(),
		StickRadius * 0.42f, FLinearColor(1.f, 1.f, 1.f, 0.45f));
	DrawCircleOutline(StickCentre + Game->GetJoystickKnob(),
		StickRadius * 0.42f, FLinearColor(1.f, 1.f, 1.f, 0.8f), 2.f);

	// Stamina arc substitute: bar under the stick.
	const float BarW = StickRadius * 1.7f;
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.4f),
		StickCentre.X - BarW * 0.5f, StickCentre.Y + StickRadius * 1.12f,
		BarW, H * 0.014f);
	DrawRect(FLinearColor(0.2f, 0.9f, 0.3f, 0.85f),
		StickCentre.X - BarW * 0.5f, StickCentre.Y + StickRadius * 1.12f,
		BarW * Game->GetStamina(), H * 0.014f);

	// Action buttons; labels switch when defending, like eFootball.
	const bool bAttack = Game->HasPossession();
	const TCHAR* Labels[5] = {
		bAttack ? TEXT("PASS") : TEXT("SWITCH"),
		bAttack ? TEXT("THROUGH") : TEXT("PRESS"),
		bAttack ? TEXT("SHOOT") : TEXT("TACKLE"),
		TEXT("SPRINT"),
		bAttack ? TEXT("SKILL") : TEXT("SLIDE"),
	};
	const FLinearColor Colours[5] = {
		FLinearColor(0.10f, 0.55f, 0.95f, 0.55f),
		FLinearColor(0.10f, 0.80f, 0.55f, 0.55f),
		FLinearColor(0.92f, 0.22f, 0.18f, 0.60f),
		FLinearColor(0.95f, 0.75f, 0.10f, 0.55f),
		FLinearColor(0.65f, 0.30f, 0.95f, 0.55f),
	};
	for (int32 b = 0; b < 5; ++b)
	{
		const bool bHeld = Game->IsButtonHeld(b);
		FLinearColor Colour = Colours[b];
		if (bHeld)
		{
			Colour.A = 0.9f;
		}
		const float Radius = Radii[b] * (bHeld ? 1.08f : 1.f);
		DrawFilledCircle(Centres[b], Radius, Colour);
		DrawCircleOutline(Centres[b], Radius,
			FLinearColor(1.f, 1.f, 1.f, 0.75f), 2.5f);
		DrawCentredText(Labels[b], Centres[b], FLinearColor::White,
			TextScale * (b == 1 ? 0.82f : 0.95f));
	}
}
