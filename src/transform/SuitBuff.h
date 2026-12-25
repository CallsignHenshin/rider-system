#pragma once

namespace rcats::transform
{
	// What wearing the suit does for the player: [Buff] in R-CATS_Transform.ini.
	struct SuitBuff
	{
		float attack{ 1.5f };       // times the damage the player deals
		float health{ 1.5f };       // times maximum health
		float stamina{ 1.5f };      // times maximum action points
		float toughness{ 100.0f };  // added to damage resistance
		float resistances{ 100.0f };  // added to every other resistance
		bool carryAnything{ true };   // never overencumbered

		bool operator==(const SuitBuff&) const = default;
	};

	// How a stat is changed while the buff is on.
	//
	// Health and action points are scaled as a whole: maximum, current value and whatever is taken
	// from or given back to them. The game only stores the damage taken, so that stays in unbuffed
	// terms and the same share is left when the buff goes. Adding to the maximum instead would leave
	// damage behind that the unbuffed player could not survive: dead on taking the suit off, or on
	// loading a save made in it without R-CATS.
	struct StatChange
	{
		float scale{ 1.0f };
		float add{ 0.0f };

		[[nodiscard]] float Shown(float a_stored) const noexcept { return a_stored * scale + add; }
		// For a change to the damage taken.
		[[nodiscard]] float Stored(float a_shown) const noexcept { return a_shown / scale; }
	};
}
