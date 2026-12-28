#include "Interiors.h"

#include <bit>
#include <numeric>
#include <set>

#include "QuestDistance.h"

namespace NQT
{
	namespace
	{
		// SeenData (ctor OG rva D56B70, 0x28 bytes): vtable + 16x16 bits, bit index y * 16 + x
		// (SeenData::IsSeenBitTrue, OG rva D56BC0). IntSeenData (ctor OG rva D57110, 0x38 bytes) adds the section
		// coordinates ((pos - 0x800) >> 12, TESObjectCELL::UpdateSeenData OG rva 3C13F0) and the next section.
		struct IntSeenData
		{
			void*         vtable;    // 00
			std::uint32_t bits[8];   // 08
			std::int8_t   x;         // 28
			std::int8_t   y;         // 29
			std::uint8_t  pad2A[6];  // 2A
			IntSeenData*  next;      // 30
		};
		static_assert(offsetof(IntSeenData, x) == 0x28);
		static_assert(offsetof(IntSeenData, next) == 0x30);
		static_assert(sizeof(IntSeenData) == 0x38);

		// REFR_LOCK (REFR_LOCK::GetLevel / SetLocked, OG rva B7DB0 / B7E10): numeric level u8 at +0x00 (0-100, or
		// 251 barred, 252 chained, 253 requires terminal, 254 inaccessible, 255 requires key - xEdit XLOC), flags
		// u8 at +0x10: bit 0 locked, bit 2 leveled.
		constexpr std::uint8_t kLockBarred = 251;
		constexpr std::uint8_t kLockChained = 252;
		constexpr std::uint8_t kLockTerminal = 253;
		constexpr std::uint8_t kLockInaccessible = 254;
		constexpr std::uint8_t kLockRequiresKey = 255;
		constexpr std::uint8_t kLockLocked = 1u << 0;

		// Vanilla chain activators used on removable chained doors (also reused by Fallout: London).
		constexpr RE::TESFormID kChainSingleBase = 0x06D133;  // PfbBarredDoorChains01
		constexpr RE::TESFormID kChainDoubleBase = 0x022210;  // PfbBarredDoorChainsDbl01

		// TESForm::formFlags of a REFR: 0x100 "Inaccessible" (xEdit: the door leads nowhere usable).
		constexpr std::uint32_t kRefInaccessible = 0x100;

		// TESObjectREFR::GetLinkedRef (OG id 897287, NG/AE id 2202683). Called through GameID because alandtse's
		// CommonLibF4 only carries the OG id.
		RE::TESObjectREFR* GetLinkedRef(RE::TESObjectREFR& a_ref, RE::BGSKeyword* a_keyword)
		{
			using func_t = RE::TESObjectREFR*(RE::TESObjectREFR*, RE::BGSKeyword*);
			static REL::Relocation<func_t> func{ GameID(897287, 2202683) };
			return func(&a_ref, a_keyword);
		}

		// TESObjectREFR::GetItemCount (OG id 635042, NG/AE id 2200996). Same reason as GetLinkedRef above.
		bool PlayerHasItem(RE::PlayerCharacter& a_player, RE::TESForm* a_item)
		{
			if (!a_item) {
				return false;
			}
			using func_t = bool(RE::TESObjectREFR*, std::uint32_t&, RE::TESForm*, bool);
			static REL::Relocation<func_t> func{ GameID(635042, 2200996) };
			std::uint32_t                  count = 0;
			return func(&a_player, count, a_item, false) && count > 0;
		}

		// CTEST "Quick test cell" (Fallout4.esm 0242A2): four doors in Boston lead into it.
		constexpr RE::TESFormID kTestCell = 0x0242A2;

		// Bethesda's editor IDs of abandoned cells start with a lower-case "z": zInstituteRotunda (seven enabled doors
		// around the C.I.T. ruins, enable parent CITPreBoomMarker), zWaystation, zVitalePumphouse01.
		bool IsAbandonedCell(const RE::TESObjectCELL& a_cell)
		{
			const auto editorID = a_cell.GetFormEditorID();
			return editorID && editorID[0] == 'z';
		}

		// Creation Club interiors that Fallout4.esm itself carries as stubs, with enabled unlocked world doors into them
		// (2026-10-18, NG: door 0024A1B1 in Goodneighbor -> ccTOSFO4002Interior01 "Quick Test Cell", the Neon Flats
		// entrance; also Shroud Manor ccZSEFO4002Interior01 and three Vault-Tec homes ccxxxFO4VLTInterior01). Their CC
		// plugins (cctosfo4002_neonflats.esm, cczsefo4002-smanor.esm, ccvltfo4001-homes.esm) override the cell, so a cc*
		// cell is real only when one of its files is a cc plugin. TESForm::GetFile clamps the index, hence the array.
		bool IsCreationClubStub(const RE::TESObjectCELL& a_cell)
		{
			const auto editorID = a_cell.GetFormEditorID();
			if (!editorID || _strnicmp(editorID, "cc", 2) != 0) {
				return false;
			}
			if (const auto files = a_cell.sourceFiles.array) {
				for (const auto file : *files) {
					const auto name = file ? file->GetFilename() : ""sv;
					if (name.size() >= 2 && _strnicmp(name.data(), "cc", 2) == 0) {
						return false;
					}
				}
			}
			return true;
		}

		// ExtraDataList::GetSeenData (OG rva 94600): extra type 5, pointer at +0x18.
		const IntSeenData* GetSeenData(const RE::TESObjectCELL& a_cell)
		{
			const auto list = a_cell.extraList.get();
			const auto extra = list ? list->GetByType(RE::EXTRA_DATA_TYPE::kSeenData) : nullptr;
			return extra ? *reinterpret_cast<IntSeenData* const*>(reinterpret_cast<const std::byte*>(extra) + 0x18) : nullptr;
		}

		// The cell a ref is in; for a persistent ref whose cell is not loaded, ExtraPersistentCell (see QuestDistance.cpp).
		// All 522 doors from the worldspaces into interiors find their cell this way (2026-10-04 dump).
		const RE::TESObjectCELL* CellOf(const RE::TESObjectREFR& a_ref)
		{
			const auto cell = a_ref.GetParentCell();
			return cell ? cell : a_ref.GetSaveParentCell();
		}

		std::string CellLabel(const RE::TESObjectCELL& a_cell)
		{
			const auto editorID = a_cell.GetFormEditorID();
			const auto name = a_cell.GetFullName();
			return std::format("{:08X} {} \"{}\""sv, a_cell.GetFormID(), editorID ? editorID : "", name ? name : "");
		}

		bool ContainsInsensitive(std::string_view a_haystack, std::string_view a_needle)
		{
			if (a_needle.size() > a_haystack.size()) {
				return false;
			}
			for (std::size_t i = 0; i + a_needle.size() <= a_haystack.size(); ++i) {
				if (_strnicmp(a_haystack.data() + i, a_needle.data(), a_needle.size()) == 0) {
					return true;
				}
			}
			return false;
		}

		// True if a_door links to an enabled chain activator sitting in the same (outside) cell, e.g. New Cross Gate
		// Retail Park (073326E3 <-> 073326E2) or The Shard (07300D9B <-> 07300D9A).
		bool HasOutsideChainActivator(RE::TESObjectREFR& a_door)
		{
			const auto linked = GetLinkedRef(a_door, nullptr);
			if (!linked || linked->IsDisabled()) {
				return false;
			}
			const auto doorCell = CellOf(a_door);
			if (!doorCell || CellOf(*linked) != doorCell) {
				return false;
			}
			const auto base = linked->GetObjectReference();
			if (!base) {
				return false;
			}
			const auto id = base->GetFormID();
			if (id == kChainSingleBase || id == kChainDoubleBase) {
				return true;
			}
			const auto editorID = base->GetFormEditorID();
			return editorID && ContainsInsensitive(editorID, "Chain"sv);
		}

		// Permanently hidden doors: never offered in Mark nearest or the Locations tab.
		std::string_view PermanentSkipReason(RE::TESObjectREFR& a_door, const RE::TESObjectCELL& a_interior)
		{
			if (a_door.IsDisabled()) {
				return "disabled"sv;
			}
			if (a_door.formFlags & kRefInaccessible) {
				return "inaccessible"sv;
			}
			const auto lock = a_door.GetLock();
			if (lock && (lock->flags & kLockLocked) && lock->baseLevel == kLockInaccessible) {
				return "lock inaccessible"sv;
			}
			if (a_interior.GetFormID() == kTestCell) {
				return "test cell"sv;
			}
			if (IsCreationClubStub(a_interior)) {
				return "creation club stub"sv;
			}
			if (IsAbandonedCell(a_interior)) {
				return "abandoned cell"sv;
			}
			return {};
		}

		// Why an enabled, non-permanent door is temporarily inaccessible from the outside (DoorBlock::kNone = accessible).
		// The lock: TESObjectREFR::GetLock (OG rva 47FEE0) - the door's own, else the one of the door it is linked to.
		// Most locks and owners sit on the inside door (Cooke's house, Buckingham Palace, Bank of England rear), so the
		// outside door's own ExtraLock misses them. For chained doors (252), HasOutsideChainActivator distinguishes
		// doors that can be unchained from outside (New Cross Gate Retail Park, The Shard) from inside-chained exits.
		DoorBlock GetDoorBlock(RE::TESObjectREFR& a_door, RE::PlayerCharacter& a_player, bool a_skipOwnedLocked)
		{
			const auto lock = a_door.GetLock();
			if (!lock || !(lock->flags & kLockLocked)) {
				return DoorBlock::kNone;
			}
			switch (lock->baseLevel) {
			case kLockRequiresKey:
				if (lock->key && PlayerHasItem(a_player, lock->key)) {
					break;
				}
				return DoorBlock::kRequiresKey;
			case kLockTerminal:
				return DoorBlock::kTerminal;
			case kLockBarred:
				return DoorBlock::kBarred;
			case kLockChained:
				return HasOutsideChainActivator(a_door) ? DoorBlock::kNone : DoorBlock::kChained;
			default:
				break;
			}
			if (a_skipOwnedLocked && a_door.IsCrimeToActivate()) {
				return DoorBlock::kOwnedLocked;
			}
			return DoorBlock::kNone;
		}

		std::string_view BlockName(DoorBlock a_block) noexcept
		{
			switch (a_block) {
			case DoorBlock::kRequiresKey:
				return "requires key"sv;
			case DoorBlock::kTerminal:
				return "requires terminal"sv;
			case DoorBlock::kBarred:
				return "barred"sv;
			case DoorBlock::kChained:
				return "chained"sv;
			case DoorBlock::kOwnedLocked:
				return "locked, crime to pick"sv;
			default:
				return {};
			}
		}

		std::string_view SkipReason(RE::TESObjectREFR& a_door, const RE::TESObjectCELL& a_interior,
			RE::PlayerCharacter& a_player, bool a_skipOwnedLocked)
		{
			if (const auto perm = PermanentSkipReason(a_door, a_interior); !perm.empty()) {
				return perm;
			}
			return BlockName(GetDoorBlock(a_door, a_player, a_skipOwnedLocked));
		}

		struct WorldDoor
		{
			RE::TESObjectREFR*       door;
			const RE::TESObjectCELL* interior;
			RootPoint                point;  // the door on the world map (ToRoot)
		};

		// Every door of every worldspace that leads into an interior.
		std::vector<WorldDoor> CollectWorldDoors()
		{
			std::vector<WorldDoor> result;
			const auto             dataHandler = RE::TESDataHandler::GetSingleton();
			if (!dataHandler) {
				return result;
			}
			for (const auto world : dataHandler->GetFormArray<RE::TESWorldSpace>()) {
				const auto cell = world ? world->persistentCell : nullptr;
				if (!cell) {
					continue;
				}
				RE::BSAutoLock lock{ cell->spinLock };  // TESObjectCELL::CellRefLockEnter (OG rva 3C4720)
				for (const auto& ref : cell->references) {
					const auto interior = ref ? GetDoorInterior(*ref) : nullptr;
					if (interior) {
						result.push_back({ ref.get(), interior, ToRoot(world, ref->GetPosition()) });
					}
				}
			}
			return result;
		}
	}

	InteriorSeen GetInteriorSeen(const RE::TESObjectCELL& a_cell)
	{
		InteriorSeen result;
		if (!a_cell.IsInterior()) {
			return result;
		}
		constexpr std::uint32_t kMaxSections = 4096;  // guard against a broken chain
		for (auto section = GetSeenData(a_cell); section && result.sections < kMaxSections; section = section->next) {
			++result.sections;
			for (const auto word : section->bits) {
				result.bits += static_cast<std::uint32_t>(std::popcount(word));
			}
		}
		return result;
	}

	const RE::TESObjectCELL* GetDoorInterior(const RE::TESObjectREFR& a_door)
	{
		const auto extra = a_door.extraList ? a_door.extraList->GetByType<RE::ExtraTeleport>() : nullptr;
		const auto data = extra ? extra->teleportData : nullptr;
		const auto linked = data ? data->linkedDoor.get() : nullptr;
		const auto cell = linked ? CellOf(*linked) : nullptr;
		return cell && cell->IsInterior() ? cell : nullptr;
	}

	bool IsDoorInteriorVisited(const RE::TESObjectREFR& a_door)
	{
		const auto interior = GetDoorInterior(a_door);
		return !interior || GetInteriorSeen(*interior).bits > 0;
	}

	std::string GetDoorInteriorName(const RE::TESObjectREFR& a_door)
	{
		const auto interior = GetDoorInterior(a_door);
		const auto name = interior ? interior->GetFullName() : nullptr;
		return name ? std::string{ name } : std::string{};
	}

	std::vector<InteriorEntry> CollectInteriorEntries(bool a_skipOwnedLocked, bool a_includeVisited,
		bool a_includeBlocked)
	{
		std::vector<InteriorEntry> result;
		const auto                 player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return result;
		}
		const auto playerRoot = PlayerRoot(*player);
		const auto entries = CollectWorldEntries();
		std::unordered_map<const RE::TESObjectCELL*, std::size_t> byInterior;  // index in result
		std::unordered_map<const RE::TESObjectCELL*, bool>        visitedMap;
		std::size_t                                               doors = 0, skippedPerm = 0, skippedBlocked = 0;
		for (const auto& door : CollectWorldDoors()) {
			++doors;
			auto [it, added] = visitedMap.try_emplace(door.interior, false);
			if (added) {
				it->second = GetInteriorSeen(*door.interior).bits > 0;
			}
			const bool isVisited = it->second;
			if (isVisited && !a_includeVisited) {
				continue;
			}
			if (!PermanentSkipReason(*door.door, *door.interior).empty()) {
				++skippedPerm;
				continue;
			}
			const auto block = isVisited ? DoorBlock::kNone : GetDoorBlock(*door.door, *player, a_skipOwnedLocked);
			if (!isVisited && block != DoorBlock::kNone && !a_includeBlocked) {
				++skippedBlocked;
				continue;
			}
			InteriorEntry entry;
			entry.candidate.location = door.door;
			entry.candidate.interior = door.interior;
			entry.candidate.markerID = door.door->GetFormID();
			entry.candidate.world = door.point.world;
			entry.candidate.distance = MeasureBetween(playerRoot, door.point, entries);
			entry.visited = isVisited;
			entry.block = block;

			const auto [known, first] = byInterior.try_emplace(door.interior, result.size());
			if (first) {
				result.push_back(entry);
				continue;
			}
			auto& best = result[known->second];
			const bool newAccessible = entry.block == DoorBlock::kNone;
			const bool oldAccessible = best.block == DoorBlock::kNone;
			// Prefer an accessible door over a temporarily blocked one; within the same class, pick the nearest.
			if ((newAccessible && !oldAccessible) ||
				(newAccessible == oldAccessible && entry.candidate.distance.SortKey() < best.candidate.distance.SortKey())) {
				best = entry;
			}
		}
		logger::debug("  interiors: {} doors into {} interiors, {} visited, {} permanent skipped, {} blocked skipped -> {} entries"sv,
			doors, visitedMap.size(),
			std::ranges::count_if(visitedMap, [](const auto& a_pair) { return a_pair.second; }), skippedPerm,
			skippedBlocked, result.size());
		return result;
	}

	std::vector<Candidate> CollectInteriorCandidates(bool a_skipOwnedLocked)
	{
		std::vector<Candidate> result;
		for (auto& entry : CollectInteriorEntries(a_skipOwnedLocked, false, false)) {
			result.push_back(std::move(entry.candidate));
		}
		return result;
	}

	void DumpInteriors()
	{
		const auto dataHandler = RE::TESDataHandler::GetSingleton();
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!dataHandler || !player) {
			return;
		}

		std::size_t interiors = 0, seen = 0, emptySeen = 0;
		std::vector<std::string> seenLines;
		for (const auto cell : dataHandler->interiorCells) {
			if (!cell || !cell->IsInterior()) {
				continue;
			}
			++interiors;
			const auto info = GetInteriorSeen(*cell);
			if (info.sections == 0) {
				continue;
			}
			++seen;
			emptySeen += info.bits == 0;
			std::string sections;
			for (auto section = GetSeenData(*cell); section; section = section->next) {
				sections += std::format(" ({},{}){}"sv, section->x, section->y,
					std::accumulate(std::begin(section->bits), std::end(section->bits), 0,
						[](int a_sum, std::uint32_t a_word) { return a_sum + std::popcount(a_word); }));
			}
			seenLines.push_back(std::format("{} sections {} bits {}:{}"sv, CellLabel(*cell), info.sections, info.bits, sections));
		}
		const auto playerCell = player->GetParentCell();
		logger::info("=== interiors: {} cells, {} with seen data ({} with no bits); player in {} ==="sv, interiors, seen,
			emptySeen, playerCell ? CellLabel(*playerCell) : "none"s);

		const auto doors = CollectWorldDoors();
		std::set<const RE::TESObjectCELL*> reachable;
		std::size_t                        reachableSeen = 0;
		std::map<std::string_view, std::size_t> skipped;
		for (const auto& door : doors) {
			if (reachable.insert(door.interior).second) {
				reachableSeen += GetInteriorSeen(*door.interior).bits > 0;
			}
			const auto reason = SkipReason(*door.door, *door.interior, *player, true);
			if (!reason.empty()) {
				++skipped[reason];
			}
		}
		logger::info("  doors from worldspaces into interiors: {}; {} interiors, {} of them seen"sv, doors.size(),
			reachable.size(), reachableSeen);
		for (const auto& [reason, count] : skipped) {
			logger::info("  skipped doors, {}: {}"sv, reason, count);
		}

		const auto playerRoot = PlayerRoot(*player);
		const auto entries = CollectWorldEntries();
		std::vector<std::pair<double, std::string>> lines;
		for (const auto& door : doors) {
			const auto distance = MeasureBetween(playerRoot, door.point, entries);
			const auto info = GetInteriorSeen(*door.interior);
			const auto reason = SkipReason(*door.door, *door.interior, *player, true);
			lines.emplace_back(distance.SortKey(), std::format("door {:08X} -> {} sections {} bits {}{}{} -> {} {:.0f}"sv,
													   door.door->GetFormID(), CellLabel(*door.interior), info.sections, info.bits,
													   reason.empty() ? ""sv : ", skipped: "sv, reason, KindName(distance.kind),
													   distance.value));
		}
		std::ranges::sort(lines);
		constexpr std::size_t kNearest = 60;
		logger::info("  nearest {} doors:"sv, std::min(kNearest, lines.size()));
		for (std::size_t i = 0; i < lines.size() && i < kNearest; ++i) {
			logger::info("    {}"sv, lines[i].second);
		}
		logger::info("  skipped doors:"sv);
		for (const auto& [key, line] : lines) {
			if (line.contains(", skipped: "sv)) {
				logger::info("    {}"sv, line);
			}
		}

		logger::info("  interiors with seen data:"sv);
		std::ranges::sort(seenLines);
		for (const auto& line : seenLines) {
			logger::info("    {}"sv, line);
		}
		logger::info("=== end of interiors ==="sv);
	}
}
