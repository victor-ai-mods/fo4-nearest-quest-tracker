#include "Window.h"

#include <cctype>
#include <numeric>

#include "Bobbleheads.h"
#include "Interiors.h"
#include "MapMarkers.h"
#include "QuestCategories.h"
#include "QuestDistance.h"
#include "QuestStarts.h"
#include "QuestText.h"

namespace NQT::Window
{
	namespace
	{
		using RE::Scaleform::GFx::FunctionHandler;
		using RE::Scaleform::GFx::Movie;
		using GFxValue = RE::Scaleform::GFx::Value;

		// NearestQuestTracker.esp (tools/gen_esp.py).
		constexpr auto          kPlugin = "NearestQuestTracker.esp"sv;
		constexpr std::uint32_t kExcludedQuestsID = 0x803;     // NQT_ExcludedList
		constexpr std::uint32_t kStartQuestID = 0x805;         // NQT_StartMarkerQuest
		constexpr std::uint32_t kLocationQuestID = 0x809;      // NQT_LocationMarkerQuest
		constexpr std::uint32_t kExcludedLocationsID = 0x80B;  // NQT_ExcludedLocationList
		constexpr std::uint32_t kSkipOwnedLockedID = 0x80F;    // NQT_SkipOwnedLocked
		constexpr std::uint32_t kMarkerAlias = 0;              // NQT_MainScript StartAlias, LocationRefAlias

		// NQT_MainScript Kind*.
		enum class Kind : std::int32_t
		{
			kNone = 0,
			kQuest = 1,
			kNoMarker = 2,
			kStart = 3,
			kLocation = 4,
			kInterior = 5,
			kBobblehead = 6,
		};

		enum class QuestState : std::int32_t
		{
			kPipboy = 1,
			kCanStart = 2,
			kNotStarted = 3,
			kCompleted = 4,
			kNotOffered = 5,  // IsStartNotOffered: the giver is near but does not offer it now
			kClosed = 6,      // FindStartClosure: its faction is hostile (kicked the player out)
			kGiverHostile = 7,  // IsStartGiverHostile: the giver would fight the player
			kRunningNotTaken = 8,  // the game runs it (e.g. a radiant waiting for its giver), not in the Pip-Boy
			kBobbleheadNotFound = 9,  // a bobblehead row (found ones: kCompleted)
		};

		// Category of the bobblehead rows: a top-level node of the quest tree (BuildCategories).
		constexpr auto kBobbleheadCategory = "bobbleheads"sv;

		// Row distances that are not distances.
		constexpr double kNoDistance = -1.0;
		constexpr double kOtherSpace = -2.0;

		template <class T>
		T* Lookup(std::uint32_t a_id)
		{
			const auto dataHandler = RE::TESDataHandler::GetSingleton();
			return dataHandler ? dataHandler->LookupForm<T>(a_id, kPlugin) : nullptr;
		}

		std::unordered_set<const RE::TESForm*> FormsOf(std::uint32_t a_listID)
		{
			std::unordered_set<const RE::TESForm*> result;
			if (const auto list = Lookup<RE::BGSListForm>(a_listID)) {
				list->ForEachForm([&](RE::TESForm* a_form) {
					result.insert(a_form);
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			return result;
		}

		// The name of a world for the window. AE 1.11.191 with Creation Club: ~50 cc plugins override the Commonwealth
		// (Fallout4.esm WRLD 3C) with the FULL string id of Fallout4.esm, and the last one loaded (ccVLTFO4001-Homes.esm)
		// has no such id in its own string table, so the engine names it "LOOKUP FAILED!" (2026-10-18).
		std::string WorldName(const RE::TESWorldSpace& a_world, std::string_view a_language)
		{
			const std::string_view name = RE::TESFullName::GetFullName(a_world);
			if (!name.empty() && !name.ends_with("LOOKUP FAILED!"sv)) {
				return std::string{ name };
			}
			if (a_world.GetFormID() == 0x00003C) {
				return a_language == "ru"sv ? "Содружество"s : "Commonwealth"s;
			}
			const auto editorID = a_world.GetFormEditorID();
			return editorID && *editorID ? std::string{ editorID } : std::format("{:08X}"sv, a_world.GetFormID());
		}

		// TESQuest::GetActive (OG rva 5D6AA0): data flags bit 11, what Quest.IsActive / SetActive use.
		bool IsActive(const RE::TESQuest& a_quest) noexcept
		{
			return (a_quest.data.flags >> 11) & 1;
		}

		// FormID of the ref the alias of a marker quest holds while the quest is active (the mod's marker is
		// shown: NQT_MainScript ClearStart / ClearLocation deactivate the quest and clear the alias); 0 if none.
		std::uint32_t ShownMarkerID(std::uint32_t a_questID)
		{
			const auto quest = Lookup<RE::TESQuest>(a_questID);
			if (!quest || !IsActive(*quest)) {
				return 0;
			}
			RE::ObjectRefHandle handle;
			{
				RE::BSAutoReadLock lock{ quest->aliasAccessLock };
#ifdef NQT_AE
				handle = quest->GetAliasedRef(kMarkerAlias);
#else
				quest->GetAliasedRef(&handle, kMarkerAlias);
#endif
			}
			const auto ref = handle.get();
			return ref ? ref->GetFormID() : 0;
		}

		// Pip-Boy quests: the Pip-Boy's name; others: their own name, else the text of the objective their start
		// point waits for (or of the first objective), else the editor ID.
		std::string QuestName(const RE::TESQuest& a_quest, bool a_pipboy)
		{
			auto name = a_pipboy ? GetQuestDisplayName(a_quest) : GetStartName(a_quest);
			if (name.empty() && !a_pipboy) {
				const auto start = FindAvailableStart(a_quest);
				const auto first = start ? start : FindQuestStart(a_quest);
				name = GetObjectiveName(a_quest, first ? first->objective : std::nullopt);
			}
			if (name.empty()) {
				const auto editorID = a_quest.formEditorID.c_str();
				name = editorID ? editorID : std::format("{:08X}"sv, a_quest.GetFormID());
			}
			return name;
		}

		double RowDistance(const Candidate& a_candidate) noexcept
		{
			if (a_candidate.noMarker) {
				return kNoDistance;
			}
			return a_candidate.distance.kind == DistanceKind::kOtherSpace ? kOtherSpace : a_candidate.distance.value;
		}

		// Makes the GFx values of one movie. Strings are made by the movie (managed), so they outlive the
		// std::string they come from.
		class Builder
		{
		public:
			explicit Builder(Movie& a_movie, const RE::TESWorldSpace* a_playerWorld) :
				_movie(a_movie),
				_playerWorld(a_playerWorld),
				_language(GetGameLanguage())
			{}

			GFxValue Object()
			{
				GFxValue value;
				_movie.CreateObject(&value);
				return value;
			}

			GFxValue Array()
			{
				GFxValue value;
				_movie.CreateArray(&value);
				return value;
			}

			GFxValue String(const std::string& a_text)
			{
				GFxValue value;
				_movie.asMovieRoot->CreateString(&value, a_text.c_str());
				return value;
			}

			GFxValue Row(Kind a_kind, const RE::TESQuest* a_quest, std::uint32_t a_refID, const std::string& a_name,
				const RE::TESWorldSpace* a_world, double a_distance, bool a_tracked, bool a_excluded)
			{
				auto row = Object();
				row.SetMember("kind", GFxValue(std::to_underlying(a_kind)));
				row.SetMember("quest", GFxValue(static_cast<std::int32_t>(a_quest ? a_quest->GetFormID() : 0u)));
				row.SetMember("ref", GFxValue(static_cast<std::int32_t>(a_refID)));
				row.SetMember("name", String(a_name));
				row.SetMember("world", String(a_world ? WorldName(*a_world, _language) : std::string{}));
				row.SetMember("worldRank", GFxValue(static_cast<std::int32_t>(WorldRank(a_world, _playerWorld))));
				row.SetMember("dist", GFxValue(a_distance));
				row.SetMember("tracked", GFxValue(a_tracked));
				row.SetMember("excluded", GFxValue(a_excluded));
				return row;
			}

		private:
			Movie&                   _movie;
			const RE::TESWorldSpace* _playerWorld;
			std::string              _language;
		};

		using Clock = std::chrono::steady_clock;

		double MillisecondsSince(Clock::time_point a_start)
		{
			return std::chrono::duration<double, std::milli>(Clock::now() - a_start).count();
		}

		GFxValue BuildQuests(Movie& a_movie)
		{
			const auto start = Clock::now();
			const auto excluded = FormsOf(kExcludedQuestsID);
			const auto shownStart = ShownMarkerID(kStartQuestID);
			Builder    builder{ a_movie, GetPlayerRootWorld() };
			auto       rows = builder.Array();

			auto candidates = CollectQuestCandidates();
			std::ranges::move(CollectNoMarkerCandidates(candidates), std::back_inserter(candidates));
			std::erase_if(candidates, [](const Candidate& a_candidate) {
				return a_candidate.quest && IsPointerBlocked(*a_candidate.quest);
			});
			std::ranges::move(CollectStartCandidates(true, true), std::back_inserter(candidates));
			std::ranges::move(CollectBobbleheadCandidates(), std::back_inserter(candidates));
			SortByTrackOrder(candidates);
			const auto shownLocation = ShownMarkerID(kLocationQuestID);
			const auto excludedLocations = FormsOf(kExcludedLocationsID);

			// A quest with several start points: its nearest one (the first in track order).
			std::unordered_set<const RE::TESQuest*>             listed;
			std::vector<std::pair<const Candidate*, std::string>> picked;
			for (const auto& candidate : candidates) {
				if (candidate.bobblehead && candidate.location) {
					picked.emplace_back(&candidate, GetBobbleheadName(*candidate.location));
				} else if (candidate.quest && listed.insert(candidate.quest).second) {
					picked.emplace_back(&candidate, QuestName(*candidate.quest, !candidate.start));
				}
			}

			// The rest of the known quests: not started (or running with nothing to show) first, then completed;
			// by category, then by name.
			struct Rest
			{
				RE::TESQuest* quest;
				bool          completed;
				std::string   category;
				std::string   name;
			};
			std::vector<Rest> rest;
			auto              known = GetCategorizedQuests();
			std::ranges::move(GetQuestsWithStarts(), std::back_inserter(known));
			for (const auto quest : known) {
				if (quest && listed.insert(quest).second) {
					rest.push_back({ quest, IsQuestCompleted(*quest), GetQuestCategory(*quest), QuestName(*quest, false) });
				}
			}

			// Quests sharing a name (the twelve Creation Club "Dog Rescue", one per breed) get their first objective
			// added - only when that tells all of them apart (the eight Automatron "Rogue Robot" have the same one).
			std::unordered_map<std::string, std::vector<const RE::TESQuest*>> byName;
			for (const auto& [candidate, name] : picked) {
				if (candidate->quest) {
					byName[name].push_back(candidate->quest);
				}
			}
			for (const auto& entry : rest) {
				byName[entry.name].push_back(entry.quest);
			}
			std::unordered_map<const RE::TESQuest*, std::string> objectiveSuffix;
			for (const auto& [name, quests] : byName) {
				if (quests.size() < 2) {
					continue;
				}
				std::unordered_set<std::string> seen;
				std::vector<std::string>        objectives;
				for (const auto quest : quests) {
					auto objective = GetObjectiveName(*quest, std::nullopt);
					if (objective.empty() || objective == name || !seen.insert(objective).second) {
						objectives.clear();
						break;
					}
					objectives.push_back(std::move(objective));
				}
				for (std::size_t i = 0; i < objectives.size(); ++i) {
					objectiveSuffix[quests[i]] = " – "s + objectives[i];  // en dash: in $MAIN_Font (an em dash may not be)
				}
			}
			const auto distinct = [&](const RE::TESQuest& a_quest, std::string& a_name) {
				if (const auto it = objectiveSuffix.find(&a_quest); it != objectiveSuffix.end()) {
					a_name += it->second;
				}
			};

			for (auto& [candidate, name] : picked) {
				if (candidate->bobblehead) {
					const auto refID = candidate->location->GetFormID();
					auto       row = builder.Row(Kind::kBobblehead, nullptr, refID, name, candidate->world, RowDistance(*candidate),
						shownLocation != 0 && shownLocation == refID, excludedLocations.contains(candidate->location));
					row.SetMember("state", GFxValue(std::to_underlying(QuestState::kBobbleheadNotFound)));
					row.SetMember("category", builder.String(std::string{ kBobbleheadCategory }));
					rows.PushBack(row);
					continue;
				}
				const auto& quest = *candidate->quest;
				distinct(quest, name);
				const auto kind = candidate->start ? Kind::kStart : candidate->noMarker ? Kind::kNoMarker : Kind::kQuest;
				const bool tracked = candidate->start ? shownStart != 0 && shownStart == candidate->markerID : IsActive(quest);
				auto       row = builder.Row(kind, &quest, candidate->markerID, name, candidate->world, RowDistance(*candidate),
					tracked, excluded.contains(&quest));
				row.SetMember("state", GFxValue(std::to_underlying(candidate->start ? QuestState::kCanStart : QuestState::kPipboy)));
				row.SetMember("category", builder.String(GetQuestCategory(quest)));
				rows.PushBack(row);
			}
			const auto pickable = picked.size();

			for (auto& entry : rest) {
				distinct(*entry.quest, entry.name);
			}
			std::ranges::sort(rest, std::less{}, [](const Rest& a_rest) {
				return std::tie(a_rest.completed, a_rest.category, a_rest.name);
			});
			for (const auto& entry : rest) {
				auto row = builder.Row(Kind::kNone, entry.quest, 0, entry.name, PluginWorld(*entry.quest), kNoDistance,
					false, excluded.contains(entry.quest));
				const auto closure = entry.completed ? nullptr : FindStartClosure(*entry.quest);
				const auto state = entry.completed           ? QuestState::kCompleted :
				                   closure                   ? QuestState::kClosed :
				                   IsStartGiverHostile(*entry.quest) ? QuestState::kGiverHostile :
				                   IsQuestRunning(*entry.quest) ? QuestState::kRunningNotTaken :
				                   IsStartNotOffered(*entry.quest) ? QuestState::kNotOffered :
				                                                     QuestState::kNotStarted;
				row.SetMember("state", GFxValue(std::to_underlying(state)));
				if (state == QuestState::kRunningNotTaken) {
					if (const auto held = FindHeldLocation(*entry.quest)) {
						row.SetMember("heldAt", builder.String(std::string{ RE::TESFullName::GetFullName(*held) }));
					}
				}
				if (closure) {
					row.SetMember("closedRu", builder.String(closure->ru));
					row.SetMember("closedEn", builder.String(closure->en));
				}
				if (state == QuestState::kNotOffered) {
					if (const auto blocker = FindStartBlocker(*entry.quest)) {
						// Pip-Boy name only while it shows an objective (a radiant at its first stage may not): else its own name.
						auto by = GetQuestDisplayName(*blocker->holder);
						if (by.empty()) {
							by = QuestName(*blocker->holder, false);
						}
						row.SetMember("blockedBy", builder.String(by));
						row.SetMember("blockedAt", builder.String(std::string{ RE::TESFullName::GetFullName(*blocker->location) }));
					}
				}
				row.SetMember("category", builder.String(entry.category));
				rows.PushBack(row);
			}
			// Found bobbleheads, after the completed quests.
			std::size_t found = 0;
			for (const auto& bobblehead : GetBobbleheads()) {
				if (!IsBobbleheadFound(bobblehead)) {
					continue;
				}
				const auto root = RootOf(*bobblehead.ref);
				auto       row = builder.Row(Kind::kNone, nullptr, bobblehead.ref->GetFormID(), GetBobbleheadName(*bobblehead.ref),
					root ? root->world : nullptr, kNoDistance, false, false);
				row.SetMember("state", GFxValue(std::to_underlying(QuestState::kCompleted)));
				row.SetMember("category", builder.String(std::string{ kBobbleheadCategory }));
				rows.PushBack(row);
				++found;
			}
			logger::info("window: GetQuests -> {} rows ({} pickable, {} bobbleheads found) in {:.1f} ms"sv,
				pickable + rest.size() + found, pickable, found, MillisecondsSince(start));
			return rows;
		}

		// Round unit radius for same-name marker/interior deduplication (~86 m at 0.01428 m/unit).
		constexpr float kDedupDistance = 6000.0f;

		// Aggressive place-name normalization for marker <-> interior deduplication (S5 + space-stripping):
		// lowercase, strip possessive 's / punctuation, drop leading "the", strip trailing 's' on words len >= 4,
		// then drop spaces. Zero false positives within 6000 u across FOLON and vanilla FO4 + DLCs.
		std::string NormalizePlaceName(std::string_view a_name)
		{
			std::string clean;
			clean.reserve(a_name.size());
			for (std::size_t i = 0; i < a_name.size(); ++i) {
				const auto ch = static_cast<unsigned char>(a_name[i]);
				// UTF-8 right single quotation mark U+2019 (E2 80 99) -> apostrophe.
				if (ch == 0xE2 && i + 2 < a_name.size() &&
					static_cast<unsigned char>(a_name[i + 1]) == 0x80 &&
					static_cast<unsigned char>(a_name[i + 2]) == 0x99) {
					clean.push_back('\'');
					i += 2;
					continue;
				}
				clean.push_back(static_cast<char>(std::tolower(ch)));
			}

			std::vector<std::string> words;
			std::string              word;
			const auto               flush = [&]() {
				if (!word.empty()) {
					if (word.size() >= 4 && word.back() == 's') {
						word.pop_back();
					}
					words.push_back(std::move(word));
					word.clear();
				}
			};
			for (std::size_t i = 0; i < clean.size(); ++i) {
				const char c = clean[i];
				if (c == '\'') {
					// Strip possessive "'s" at word end (e.g. "children's" -> "children", "plumber's" -> "plumber").
					if (i + 1 < clean.size() && clean[i + 1] == 's' &&
						(i + 2 == clean.size() || !std::isalnum(static_cast<unsigned char>(clean[i + 2])))) {
						++i;
					}
					continue;
				}
				if (std::isalnum(static_cast<unsigned char>(c))) {
					word.push_back(c);
				} else if (c == ' ' || c == '\t' || c == '-') {
					flush();
				}
			}
			flush();

			std::size_t start = 0;
			if (words.size() > 1 && words[0] == "the") {
				start = 1;
			}
			std::string out;
			for (std::size_t i = start; i < words.size(); ++i) {
				out += words[i];
			}
			return out;
		}

		float Distance3D(const RE::NiPoint3& a_lhs, const RE::NiPoint3& a_rhs) noexcept
		{
			const auto dx = a_lhs.x - a_rhs.x;
			const auto dy = a_lhs.y - a_rhs.y;
			const auto dz = a_lhs.z - a_rhs.z;
			return std::sqrt(dx * dx + dy * dy + dz * dz);
		}

		GFxValue BuildLocations(Movie& a_movie, const FunctionHandler::Params& a_params)
		{
			const bool includeVisited = a_params.argCount >= 1 && a_params.args[0].IsBoolean() && a_params.args[0].GetBoolean();
			const bool includeBlocked = a_params.argCount >= 2 && a_params.args[1].IsBoolean() && a_params.args[1].GetBoolean();
			const auto start = Clock::now();
			const auto language = GetGameLanguage();
			const auto excluded = FormsOf(kExcludedLocationsID);
			std::unordered_set<const RE::TESObjectCELL*> excludedInteriors;
			for (const auto form : excluded) {
				const auto ref = form ? form->As<RE::TESObjectREFR>() : nullptr;
				if (const auto interior = ref ? GetDoorInterior(*ref) : nullptr) {
					excludedInteriors.insert(interior);
				}
			}
			const auto shown = ShownMarkerID(kLocationQuestID);
			const auto skipOwnedLocked = Lookup<RE::TESGlobal>(kSkipOwnedLockedID);
			Builder    builder{ a_movie, GetPlayerRootWorld() };
			auto       rows = builder.Array();

			// Index active map markers' BGSLocation and root coordinates for marker <-> interior deduplication.
			std::unordered_map<const RE::TESObjectREFR*, const RE::BGSLocation*> markerLocs;
			std::unordered_map<const RE::TESObjectREFR*, RootPoint>              markerRoots;
			for (const auto& marker : CollectMapMarkers()) {
				if (marker.ref) {
					markerLocs.emplace(marker.ref, marker.location);
					markerRoots.emplace(marker.ref, ToRoot(marker.world, marker.ref->GetPosition()));
				}
			}

			std::unordered_set<const RE::TESObjectREFR*> seen;
			for (const auto& candidate : CollectLocationCandidates(false, false)) {
				seen.insert(candidate.location);
			}
			struct LocRow
			{
				Candidate               candidate;
				bool                    visited{ false };
				DoorBlock               block{ DoorBlock::kNone };
				std::string             name;
				std::string             normName;
				const RE::BGSLocation*  loc{ nullptr };
				std::optional<RootPoint> root;
			};
			std::vector<LocRow> entries;
			std::vector<std::size_t> interiorIndices;
			for (auto& candidate : CollectLocationCandidates(true, includeVisited)) {
				if (!candidate.location) {
					continue;
				}
				const bool visited = GetMapMarkerState(*candidate.location) == MarkerState::kVisited;
				auto       name = GetMapMarkerName(*candidate.location);
				auto       norm = NormalizePlaceName(name);
				const auto locIt = markerLocs.find(candidate.location);
				const auto rootIt = markerRoots.find(candidate.location);
				entries.push_back({ std::move(candidate), visited, DoorBlock::kNone, std::move(name), std::move(norm),
					locIt != markerLocs.end() ? locIt->second : nullptr,
					rootIt != markerRoots.end() ? std::make_optional(rootIt->second) : std::nullopt });
			}
			const bool skipOwned = skipOwnedLocked && skipOwnedLocked->GetValue() != 0.0f;
			for (auto& entry : CollectInteriorEntries(skipOwned, includeVisited, includeBlocked)) {
				if (!entry.candidate.location) {
					continue;
				}
				auto       name = GetDoorInteriorName(*entry.candidate.location);
				auto       norm = NormalizePlaceName(name);
				const auto loc = entry.candidate.interior ? entry.candidate.interior->GetLocation() : nullptr;
				const auto root = RootOf(*entry.candidate.location);
				interiorIndices.push_back(entries.size());
				entries.push_back({ std::move(entry.candidate), entry.visited, entry.block, std::move(name), std::move(norm),
					loc, root });
			}
			// Index interiors by BGSLocation and normalized name for fast dedup + marker-seen correlation.
			std::unordered_map<const RE::BGSLocation*, std::vector<std::size_t>> interiorsByLoc;
			std::unordered_map<std::string, std::vector<std::size_t>>            interiorsByName;
			for (const auto idx : interiorIndices) {
				if (entries[idx].loc) {
					interiorsByLoc[entries[idx].loc].push_back(idx);
				}
				if (!entries[idx].normName.empty()) {
					interiorsByName[entries[idx].normName].push_back(idx);
				}
			}

			// Correlate interior `seen` state with matched map markers: an interior matched only to unseen (kUnknown)
			// markers stays hidden under the "Seen" filter; standalone interiors with no map marker stay seen=true.
			std::unordered_map<std::size_t, bool> intHasMarker;
			std::unordered_map<std::size_t, bool> intMarkerSeen;
			for (const auto& entry : entries) {
				if (entry.candidate.interior != nullptr) {
					continue;
				}
				const bool mSeen = seen.contains(entry.candidate.location) || entry.visited;
				auto       markInterior = [&](std::size_t a_iIdx) {
					intHasMarker[a_iIdx] = true;
					intMarkerSeen[a_iIdx] = intMarkerSeen[a_iIdx] || mSeen;
				};
				if (entry.loc) {
					if (const auto it = interiorsByLoc.find(entry.loc); it != interiorsByLoc.end()) {
						for (const auto iIdx : it->second) {
							markInterior(iIdx);
						}
					}
				}
				if (!entry.normName.empty() && entry.root) {
					if (const auto it = interiorsByName.find(entry.normName); it != interiorsByName.end()) {
						for (const auto iIdx : it->second) {
							const auto& iRoot = entries[iIdx].root;
							if (iRoot && iRoot->world == entry.root->world &&
								Distance3D(iRoot->pos, entry.root->pos) <= kDedupDistance) {
								markInterior(iIdx);
							}
						}
					}
				}
			}

			const auto playerWorld = GetPlayerRootWorld();
			std::vector<std::size_t> order(entries.size());
			std::iota(order.begin(), order.end(), 0);
			std::ranges::stable_sort(order, [&](std::size_t a_lhs, std::size_t a_rhs) {
				const auto rankA = WorldRank(entries[a_lhs].candidate.world, playerWorld);
				const auto rankB = WorldRank(entries[a_rhs].candidate.world, playerWorld);
				if (rankA != rankB) {
					return rankA < rankB;
				}
				return entries[a_lhs].candidate.distance.SortKey() < entries[a_rhs].candidate.distance.SortKey();
			});

			for (const auto idx : order) {
				const auto& entry = entries[idx];
				const auto& candidate = entry.candidate;
				const auto& ref = *candidate.location;
				const bool  interior = candidate.interior != nullptr;
				const auto  refID = ref.GetFormID();
				auto        row = builder.Row(interior ? Kind::kInterior : Kind::kLocation, nullptr, refID,
					entry.name, candidate.world, RowDistance(candidate),
					shown != 0 && shown == refID, interior ? excludedInteriors.contains(candidate.interior) : excluded.contains(&ref));
				row.SetMember("type", builder.String(interior ? ""s : GetMapMarkerTypeName(ref, language)));
				row.SetMember("onMap", GFxValue(interior || GetMapMarkerState(ref) != MarkerState::kUnknown));
				const bool isSeen = interior ? (entry.visited || !intHasMarker[idx] || intMarkerSeen[idx]) : seen.contains(&ref);
				row.SetMember("seen", GFxValue(isSeen));
				row.SetMember("visited", GFxValue(entry.visited));
				row.SetMember("blocked", GFxValue(std::to_underlying(entry.block)));
				if (!interior) {
					std::unordered_set<std::uint32_t> dupIDs;
					if (entry.loc) {
						if (const auto it = interiorsByLoc.find(entry.loc); it != interiorsByLoc.end()) {
							for (const auto iIdx : it->second) {
								dupIDs.insert(entries[iIdx].candidate.location->GetFormID());
							}
						}
					}
					if (!entry.normName.empty() && entry.root) {
						if (const auto it = interiorsByName.find(entry.normName); it != interiorsByName.end()) {
							for (const auto iIdx : it->second) {
								const auto& iRoot = entries[iIdx].root;
								if (iRoot && iRoot->world == entry.root->world &&
									Distance3D(iRoot->pos, entry.root->pos) <= kDedupDistance) {
									dupIDs.insert(entries[iIdx].candidate.location->GetFormID());
								}
							}
						}
					}
					if (!dupIDs.empty()) {
						auto dupArr = builder.Array();
						for (const auto id : dupIDs) {
							dupArr.PushBack(GFxValue(static_cast<std::int32_t>(id)));
						}
						row.SetMember("dupOf", dupArr);
					}
				}
				rows.PushBack(row);
			}
			logger::info("window: GetLocations(visited {}, blocked {}) -> {} rows ({} seen) in {:.1f} ms"sv,
				includeVisited, includeBlocked, entries.size(), seen.size(), MillisecondsSince(start));
			return rows;
		}

		GFxValue BuildCategories(Movie& a_movie)
		{
			const auto language = GetGameLanguage();
			Builder    builder{ a_movie, nullptr };
			auto       rows = builder.Array();
			const auto add = [&](const std::string& a_key) {
				auto row = builder.Object();
				row.SetMember("key", builder.String(a_key));
				row.SetMember("name", builder.String(GetQuestCategoryName(a_key, language)));
				rows.PushBack(row);
			};
			for (const auto& category : GetQuestCategories()) {
				add(category.key);
			}
			if (!GetBobbleheads().empty()) {
				auto row = builder.Object();
				row.SetMember("key", builder.String(std::string{ kBobbleheadCategory }));
				row.SetMember("name", builder.String(language == "ru"sv ? "Пупсы"s : "Bobbleheads"s));
				rows.PushBack(row);
			}
			add(std::string{ kOtherCategory });
			return rows;
		}

		// One handler object per function for the whole game: `new` takes it from the Scaleform heap
		// (SF_HEAP_REDEFINE_NEW) with one reference that is never released, so the movies' references never
		// delete it.
		template <GFxValue (*Build)(Movie&)>
		class Handler final : public FunctionHandler
		{
		public:
			void Call(const Params& a_params) override
			{
				if (a_params.retVal && a_params.movie) {
					*a_params.retVal = Build(*a_params.movie);
				}
			}
		};

		template <GFxValue (*Build)(Movie&, const FunctionHandler::Params&)>
		class HandlerWithParams final : public FunctionHandler
		{
		public:
			void Call(const Params& a_params) override
			{
				if (a_params.retVal && a_params.movie) {
					*a_params.retVal = Build(*a_params.movie, a_params);
				}
			}
		};

		GFxValue BuildLanguage(Movie& a_movie)
		{
			GFxValue value;
			a_movie.asMovieRoot->CreateString(&value, GetGameLanguage().c_str());
			return value;
		}

		template <GFxValue (*Build)(Movie&)>
		void AddFunction(Movie& a_movie, GFxValue& a_object, const char* a_name)
		{
			static const auto handler = new Handler<Build>();
			GFxValue          function;
			a_movie.CreateFunction(&function, handler);
			a_object.SetMember(a_name, function);
		}

		template <GFxValue (*Build)(Movie&, const FunctionHandler::Params&)>
		void AddFunctionWithParams(Movie& a_movie, GFxValue& a_object, const char* a_name)
		{
			static const auto handler = new HandlerWithParams<Build>();
			GFxValue          function;
			a_movie.CreateFunction(&function, handler);
			a_object.SetMember(a_name, function);
		}

		// F4SE calls this for every SWF it loads with the movie's root.f4se.plugins.NearestQuestTracker object.
		bool F4SEAPI OnMovie(Movie* a_movie, GFxValue* a_object)
		{
			if (!a_movie || !a_object || !a_object->IsObject()) {
				return false;
			}
			AddFunction<BuildLanguage>(*a_movie, *a_object, "GetLanguage");
			AddFunction<BuildQuests>(*a_movie, *a_object, "GetQuests");
			AddFunctionWithParams<BuildLocations>(*a_movie, *a_object, "GetLocations");
			AddFunction<BuildCategories>(*a_movie, *a_object, "GetCategories");
			return true;
		}
	}

	void Register()
	{
		const auto scaleform = F4SE::GetScaleformInterface();
		// The window finds the functions under this name: f4se.plugins.NearestQuestTracker (menu/NQTMenu.as).
		const bool registered = scaleform && scaleform->Register("NearestQuestTracker", OnMovie);
		logger::info("Scaleform functions for the window {}"sv, registered ? "registered"sv : "NOT registered"sv);
	}
}
