#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/HUD.h"
#include "StarMatchGameMode.generated.h"

class AStaticMeshActor;
class ACameraActor;

/** One procedurally-built player: a root actor plus body-part shapes. */
struct FStarPlayer
{
	AStaticMeshActor* Root = nullptr;
	TArray<AStaticMeshActor*> Parts;
	TArray<FVector> PartOffsets;
	FVector HomeSpot = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	bool bHomeTeam = true;
	bool bGoalkeeper = false;
	float RunPhase = 0.f;
};

/**
 * Star Career playable match prototype.
 *
 * Everything is spawned from engine basic shapes (no cooked Content
 * maps yet): striped pitch with markings and goals, two 5-a-side
 * teams built from body parts (head/torso/arms/legs/boots) so they
 * read as players, a ball with manual physics, a broadcast camera
 * that follows the ball, and eFootball-style touch controls
 * (left stick, PASS / THROUGH / SHOOT / SPRINT / SKILL on the
 * right) drawn by AStarMatchHUD. Passing, through balls, shooting,
 * sprinting, skills, tackling, switching, AI opponents, goals and
 * kickoff resets are all real gameplay code in Tick.
 */
UCLASS()
class AStarMatchGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AStarMatchGameMode();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	// ---- State read by the HUD ----
	FVector2D GetJoystickVector() const { return JoystickVector; }
	FVector2D GetJoystickKnob() const { return JoystickKnob; }
	bool IsButtonHeld(int32 Index) const
	{
		return ButtonHeld.IsValidIndex(Index) && ButtonHeld[Index];
	}
	bool HasPossession() const;
	int32 GetHomeScore() const { return HomeScore; }
	int32 GetAwayScore() const { return AwayScore; }
	float GetMatchTime() const { return MatchTime; }
	float GetStamina() const { return Stamina; }
	/** eFootball-style camera modes, cycled with the CAM button
	 *  (top-right) or the C key: Broadcast, Dynamic Wide, Wide,
	 *  Long, Close. */
	int32 GetCameraMode() const { return CameraMode; }
	FString GetCameraModeName() const;
	FString GetMessage() const { return MessageTimer > 0.f ? Message : FString(); }

	/** Shared touch layout so input and HUD drawing always agree.
	 *  Buttons: 0 PASS, 1 THROUGH, 2 SHOOT, 3 SPRINT, 4 SKILL. */
	static void GetTouchLayout(float Width, float Height,
		FVector2D& StickCentre, float& StickRadius,
		TArray<FVector2D>& ButtonCentres, TArray<float>& ButtonRadii);

private:
	AStaticMeshActor* SpawnShape(const TCHAR* MeshPath,
		const FVector& Location, const FVector& Scale,
		const FLinearColor& Colour,
		const FRotator& Rotation = FRotator::ZeroRotator) const;

	void SpawnPitch();
	FStarPlayer SpawnPlayer(const FVector& Spot, bool bHomeTeam,
		bool bGoalkeeper);
	void ResetKickoff(bool bHomeBall);

	void ReadInput(float DeltaSeconds);
	void UpdateControlled(float DeltaSeconds);
	void UpdateAI(float DeltaSeconds);
	void UpdateBall(float DeltaSeconds);
	void UpdateCamera(float DeltaSeconds);
	void CycleCameraMode();
	void AnimatePlayers(float DeltaSeconds);

	void MovePlayer(FStarPlayer& Player, const FVector& DesiredVelocity,
		float DeltaSeconds);
	FVector PlayerPos(int32 Index) const;
	FVector BallPos() const;

	void DoPass(bool bThrough);
	void DoShoot();
	void DoSkill();
	void DoDefensiveAction(int32 ButtonIndex);
	int32 FindReceiver(bool bThrough) const;
	void SetBallOwner(int32 Index);
	void OnGoal(bool bHomeScored);
	void OnOutOfBounds();

	TArray<FStarPlayer> Players;
	AStaticMeshActor* BallActor = nullptr;
	AStaticMeshActor* BallShadow = nullptr;
	AStaticMeshActor* HighlightRing = nullptr;
	ACameraActor* BroadcastCamera = nullptr;

	FVector BallVelocity = FVector::ZeroVector;
	int32 ControlledIndex = 4;
	int32 OwnerIndex = -1;
	int32 ReceiverIndex = -1;
	bool bLastTouchHome = true;

	FVector2D JoystickVector = FVector2D::ZeroVector;
	FVector2D JoystickKnob = FVector2D::ZeroVector;
	int32 JoystickTouch = -1;
	TArray<bool> ButtonHeld;
	TArray<bool> ButtonWasHeld;

	int32 HomeScore = 0;
	int32 AwayScore = 0;
	float MatchTime = 0.f;
	float Stamina = 1.f;
	float SkillCooldown = 0.f;
	float TackleCooldown = 0.f;
	float OpponentThinkTimer = 0.f;
	float PressTimer = 0.f;
	int32 PresserIndex = -1;
	float StealTimer = 0.f;
	float CameraX = 0.f;
	int32 CameraMode = 0; // 0 Broadcast (default, like eFootball)
	FVector CameraPos = FVector(0.f, 5800.f, 2600.f);
	float CameraFov = 50.f;
	bool bCameraButtonWasHeld = false;
	FString Message;
	float MessageTimer = 0.f;
	bool bResetPending = false;
	bool bResetHomeBall = true;
};

/** Draws the eFootball-style touch controls and score. */
UCLASS()
class AStarMatchHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	void DrawFilledCircle(const FVector2D& Centre, float Radius,
		const FLinearColor& Colour);
	void DrawCircleOutline(const FVector2D& Centre, float Radius,
		const FLinearColor& Colour, float Thickness);
	void DrawCentredText(const FString& Text, const FVector2D& Centre,
		const FLinearColor& Colour, float Scale);
};
