#pragma once

#include "core/Config.h"
#include "core/EventBus.h"

namespace rcats::plugin
{
	// Effects from clip markers: see effects/EffectsLayer.h. Install after Transform, so that the
	// shake is added on top of its camera shots.
	bool InstallEffects(EventBus& a_bus, const Config& a_config);
	// Before a save loads: drops what's pending and rereads R-CATS_Effects.ini.
	void ResetEffects();
}
