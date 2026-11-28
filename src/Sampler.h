///----------------------------------------------------------------------------------------------------
/// Name         :  Sampler.h
/// Description  :  Background sampling of GPU utilization (Windows "GPU Engine" counters, same source
///                 as Task Manager) and per-thread CPU usage of the game process.
///----------------------------------------------------------------------------------------------------

#pragma once
#include "LinuxGpu.h"

enum class EBottleneck : int
{
	Unknown = 0, // not enough data yet / GPU counters unavailable
	CPU,         // one game thread is saturated, GPU has headroom
	GPU,         // GPU 3D engine is saturated
	Limit        // neither is saturated: FPS cap, V-Sync or other waits
};

namespace Sampler
{
	void Start();
	void Stop();

	/// GPU activity in percent, or -1 if unavailable. Source() identifies process/device scope.
	float GpuUtil();
	GpuSource Source();
	const char* SourceName();

	/// CPU usage of the busiest game thread in percent of one core.
	float MaxThreadUtil();

	EBottleneck Bottleneck();

	/// Thresholds in percent, editable from the options.
	void SetThresholds(float aGpu, float aCpu);

	/// While paused, no counters or thread times are read at all.
	void SetPaused(bool aPaused);
}
