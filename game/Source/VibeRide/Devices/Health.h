#pragma once
#include "Devices/RideSession.h"

/** Apple Health, on the iPad only. Nothing here waits or can fail a ride: problems only go to the log. */
namespace Health
{
	/** Asks once for permission to write. Later calls show nothing. */
	void Ask();
	/** Adds a cycling workout with what was measured. Gaps between the points are pauses. */
	void Save(const TArray<FRidePoint>& Points, float Kilocalories);
}
