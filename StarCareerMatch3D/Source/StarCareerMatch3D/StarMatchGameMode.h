#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "StarMatchGameMode.generated.h"

/**
 * Star Career match prototype game mode.
 *
 * The project has no cooked Content maps yet, so the first visible
 * scene (pitch, lines, goals, ball, two teams, broadcast camera,
 * daylight) is spawned procedurally from engine basic shapes in
 * BeginPlay. This proves the packaged game actually opens and
 * renders on device, and is the base the real match grows from.
 */
UCLASS()
class AStarMatchGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	virtual void BeginPlay() override;

private:
	/** Spawn one scaled basic-shape actor with a flat colour. */
	class AStaticMeshActor* SpawnShape(const TCHAR* MeshPath,
		const FVector& Location, const FVector& Scale,
		const FLinearColor& Colour) const;
};
