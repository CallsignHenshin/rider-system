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
// IFormFactory::Factories and PlayerCharacter::Singleton — data, not code, so they can't be
//   compared by bytes. Data IDs are not carried over from NG to AE (the NG IDs are absent
//   from the AE database); CommonLibF4's AE IDs are present there. Checked at runtime instead:
//   the IDLE factory must exist and the player's vtable must match PlayerCharacter's.

namespace rcats::plugin::ids
{
	inline constexpr REL::ID AIProcess_SetupSpecialIdle{ 1446774, 2231704, 2231704 };
	inline constexpr REL::ID IFormFactory_Factories{ 228366, 2689177, 4796464 };
	inline constexpr REL::ID PlayerCharacter_Singleton{ 412034, 2690919, 4798212 };

	// First bytes of SetupSpecialIdle, identical on OG and AE:
	//   mov [rsp+10h],rbx / mov [rsp+18h],r8d / push rbp,rsi,rdi,r12-r15 / lea rbp,[rsp-17h]
	//   sub rsp,0B0h / cmp qword [rcx+10h],0 / mov r15,r9 / mov r14,rdx
	inline constexpr std::string_view kSetupSpecialIdlePrologue =
		"48 89 5C 24 10 44 89 44 24 18 55 56 57 41 54 41 55 41 56 41 57 "
		"48 8D 6C 24 E9 48 81 EC B0 00 00 00 48 83 79 10 00 4D 8B F9 4C 8B F2";
}
