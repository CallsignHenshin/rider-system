#pragma once

// Address Library IDs R-CATS calls directly, as REL::ID{ OG 1.10.163, NG 1.10.984, AE 1.11.240 }.
// Always resolve through TryAddress (SafeID.h); never let REL resolve these fatally.
//
// How each one was checked (2026-12-06, Address Library "All In One", OG and AE executables;
// no NG executable was available, so NG relies on the NG database plus the runtime check):
//
// AIProcess::SetupSpecialIdle — what Papyrus Actor.PlayIdle ends up in.
//   The pinned CommonLibF4 (8bf55d74) has NG/AE = 2231705, but that is StopCurrentIdle;
//   upstream fixed it to 2231704 later. Verified by comparing code: OG ID 1446774 and AE ID
//   2231704 have identical first 44 bytes (same 0xB0 frame, same [rcx+10h] null check, same
//   argument moves), while 2231705 has a different frame and argument use. The AE database
//   keeps NG function IDs, so 2231704 serves both NG and AE.
//
// AIProcess::StopCurrentIdle is deliberately not used to end our looping clips. In-game on AE
//   (2026-12-21) calling it left the clip looping; why is not known. It returns early when
//   HighProcessData::lastExtDoorActivated is set, and the human idle it runs (RaiderIdleStop) needs
//   the graph's bDoNotInterrupt to be 0, but in the next session neither was in the way on any of
//   22 releases. What it would send, "IdleStop", leaves the looping state from anywhere in
//   MeleeBehavior, MTBehavior and WeaponBehavior. DynamicIdleBackend sends that to the graph
//   itself, which was confirmed in-game to end the loop.
//
// CancelDynamicIdleLoad (our name) (actor, filename) - what StopCurrentIdle calls, before
//   emptying HighProcessData::loadingDynamicIdleFilename, to drop a clip that is still loading.
//   Compared by disassembly (2026-12-21): same on OG and AE apart from instruction order. NG has
//   the ID.
//
// IFormFactory::Factories and PlayerCharacter::Singleton — data, not code, so they can't be
//   compared by bytes. Data IDs are not carried over from NG to AE (the NG IDs are absent
//   from the AE database); CommonLibF4's AE IDs are present there. Checked at runtime instead:
//   the IDLE factory must exist and the player's vtable must match PlayerCharacter's.
//
// TESForm::AllForms and its lock — data; present in all three databases. Checked at runtime:
//   looking up form 0x14 must return the player. BSReadWriteLock::lock_read was compared by
//   code: same function on OG and AE apart from instruction order.
//
// PlayerControls::DoAction — the call target of every action MeleeThrowHandler and
//   AttackBlockHandler start, on OG and AE (2026-12-21). NG has the ID.
//
// Actor::IsSneaking, Actor::GetEquippedItem, PowerArmor::ActorInPowerArmor — compared by
//   disassembly on OG and AE (2026-12-21): same fields read, same calls made. NG has the IDs.
//
// Transform (equip, effects, sound, UI) - CommonLibF4's IDs, repeated here so they can be checked
//   before its wrappers use them. The functions were compared by disassembly on OG and AE
//   (2026-12-22): same arguments, same work. NG has the IDs. Papyrus EquipItem / UnequipItem
//   show how to pass the equip arguments (queued, stack -1 when unequipping).
//
// BSStringPool::GetEntry / Entry::Release (used by every BSFixedString, including the idle
//   fields we write) come from CommonLibF4 unchanged: Release (OG 1204430, AE 2268720) has the same
//   prologue, null check and pool-lock test; GetEntry takes the same (Entry*&, const char*,
//   bool) arguments on both.

namespace rcats::plugin::ids
{
	inline constexpr REL::ID AIProcess_SetupSpecialIdle{ 1446774, 2231704, 2231704 };
	inline constexpr REL::ID CancelDynamicIdleLoad{ 1470783, 2236392, 2236392 };
	inline constexpr REL::ID IFormFactory_Factories{ 228366, 2689177, 4796464 };
	inline constexpr REL::ID PlayerCharacter_Singleton{ 412034, 2690919, 4798212 };
	inline constexpr REL::ID TESForm_AllForms{ 422985, 2689178, 4796465 };
	inline constexpr REL::ID TESForm_AllFormsMapLock{ 691815, 2689189, 4796476 };
	inline constexpr REL::ID BSReadWriteLock_LockRead{ 1573164, 2267897, 2267897 };

	inline constexpr REL::ID Actor_IsSneaking{ 1173627, 2207655, 2207655 };
	inline constexpr REL::ID Actor_GetEquippedItem{ 1318331, 2231089, 2231089 };
	inline constexpr REL::ID PowerArmor_ActorInPowerArmor{ 1176757, 2219437, 2219437 };
	inline constexpr REL::ID PlayerControls_DoAction{ 818081, 2234796, 2234796 };
	inline constexpr REL::ID PlayerCamera_Singleton{ 1171980, 2688801, 4796065 };

	inline constexpr REL::ID ActorEquipManager_Singleton{ 1174340, 2690994, 4798287 };
	inline constexpr REL::ID ActorEquipManager_EquipObject{ 988029, 2231392, 2231392 };
	inline constexpr REL::ID ActorEquipManager_UnequipObject{ 1292493, 2231395, 2231395 };
	inline constexpr REL::ID BGSObjectInstance_ctor{ 1095748, 2197563, 2197563 };
	inline constexpr REL::ID TESObjectREFR_ApplyArtObject{ 357908, 2205200, 2205200 };
	inline constexpr REL::ID TESObjectREFR_ApplyEffectShader{ 652173, 2205201, 2205201 };
	inline constexpr REL::ID ImageSpaceModifier_Trigger{ 179769, 2199906, 2199906 };
	inline constexpr REL::ID BSAudioManager_Singleton{ 1321158, 2703058, 2703058 };
	inline constexpr REL::ID BSAudioManager_GetSoundHandleByFile{ 37039, 2267103, 2267103 };
	inline constexpr REL::ID BSSoundHandle_Play{ 384073, 2267042, 2267042 };
	inline constexpr REL::ID BSSoundHandle_IsValid{ 1154607, 2267048, 2267048 };
	inline constexpr REL::ID BSResourceID_GenerateFromPath{ 570861, 2269259, 2269259 };
	inline constexpr REL::ID TESDataHandler_Singleton{ 711558, 2688883, 4796135 };
	inline constexpr REL::ID UI_Singleton{ 548587, 2689028, 4796314 };
	// The game's own "enemies are nearby" test (hostile actors within its distance settings);
	// same checks on OG and AE, and callers pass null when they don't want the list.
	inline constexpr REL::ID ProcessLists_Singleton{ 1569706, 2688869, 4796160 };
	inline constexpr REL::ID ProcessLists_AreHostileActorsNear{ 1053584, 2234105, 2234105 };

	// First bytes of SetupSpecialIdle, identical on OG and AE:
	//   mov [rsp+10h],rbx / mov [rsp+18h],r8d / push rbp,rsi,rdi,r12-r15 / lea rbp,[rsp-17h]
	//   sub rsp,0B0h / cmp qword [rcx+10h],0 / mov r15,r9 / mov r14,rdx
	inline constexpr std::string_view kSetupSpecialIdlePrologue =
		"48 89 5C 24 10 44 89 44 24 18 55 56 57 41 54 41 55 41 56 41 57 "
		"48 8D 6C 24 E9 48 81 EC B0 00 00 00 48 83 79 10 00 4D 8B F9 4C 8B F2";

	// First bytes of CancelDynamicIdleLoad, up to its first call. OG orders two moves differently;
	// NG is expected to match AE (not checked: if it doesn't, held clips are off).
	inline constexpr std::string_view kCancelDynamicIdleLoadPrologueOG =
		"48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B F1 48 8B CA 48 8B FA 32 DB "
		"48 C7 44 24 40 00 00 00 00 E8";
	inline constexpr std::string_view kCancelDynamicIdleLoadPrologueAE =
		"48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B F1 48 C7 44 24 40 00 00 00 00 "
		"48 8B CA 48 8B FA 32 DB E8";
}
