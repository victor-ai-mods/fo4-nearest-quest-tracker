#pragma once

#include "QuestDistance.h"

namespace NQT
{

	// How much of an interior the Pip-Boy local map has uncovered ("fog of war"). The engine keeps it in the
	// cell's ExtraSeenData (extra type 5, SeenData* at +0x18): for an interior a chain of IntSeenData sections
	// (TESObjectCELL::GetIntSeenSection, OG rva 3C19D0), each a 4096x4096 square of the cell with 16x16 bits
	// (256x256 units each). PlayerCharacter's update calls TESObjectCELL::UpdateSeenDataForPlayerLoc (OG rva
	// 3C10F0) for the player's cell every frame; the cell saves it under change flag 0x80000000 (kCellSeenData),
	// and a loaded save has it for every interior at once (checked in game 2026-10-04).
	struct InteriorSeen
	{
		std::uint32_t sections{ 0 };  // 0: the player has never been inside
		std::uint32_t bits{ 0 };      // uncovered 256x256 squares; any bit = "visited"
	};

	[[nodiscard]] InteriorSeen GetInteriorSeen(const RE::TESObjectCELL& a_cell);

	// The interior a door teleports to (ExtraTeleport -> linked door -> its cell); null if a_door is not a door
	// into an interior.
	[[nodiscard]] const RE::TESObjectCELL* GetDoorInterior(const RE::TESObjectREFR& a_door);

	// The player has been inside the interior a_door leads to (true if a_door leads into no interior).
	[[nodiscard]] bool IsDoorInteriorVisited(const RE::TESObjectREFR& a_door);

	// The interior's name as the door prompt shows it ("Enter: <name>"); "" if none.
	[[nodiscard]] std::string GetDoorInteriorName(const RE::TESObjectREFR& a_door);

	// Why an interior door is temporarily inaccessible from the outside (kNone = accessible).
	enum class DoorBlock : std::uint8_t
	{
		kNone = 0,
		kRequiresKey = 1,
		kTerminal = 2,
		kBarred = 3,
		kChained = 4,
		kOwnedLocked = 5,
	};

	struct InteriorEntry
	{
		Candidate candidate;
		bool      visited{ false };
		DoorBlock block{ DoorBlock::kNone };
	};

	// Interiors the player has never been inside, one candidate per interior: its nearest accessible door from a
	// worldspace (doors into interiors are persistent refs in a world's persistent cell). Permanently hidden doors
	// are always skipped: disabled, "inaccessible" (0x100 or lock 254), test cell CTEST, CC stub, abandoned "z..."
	// cell. Temporarily inaccessible doors are skipped too: "Requires Key" (255, unless the player carries its key),
	// "Requires Terminal" (253), "Barred" (251), "Chained" (252, unless a chain activator sits in the outside cell),
	// and (when a_skipOwnedLocked is true) locked doors that are a crime to pick (red "Pick" prompt).
	[[nodiscard]] std::vector<Candidate> CollectInteriorCandidates(bool a_skipOwnedLocked);

	// Same scan as CollectInteriorCandidates for the Locations tab, keeping the best door per interior (preferring
	// accessible doors over temporarily inaccessible ones) and optionally including visited / blocked interiors.
	[[nodiscard]] std::vector<InteriorEntry> CollectInteriorEntries(bool a_skipOwnedLocked, bool a_includeVisited,
		bool a_includeBlocked);

	// Writes the fog of war of all interiors and the interiors that doors of the worldspaces lead into
	// (nearest first, with the reason a door is skipped, "locked, crime to pick" included) to the log.
	void DumpInteriors();
}
