#pragma once

namespace NQT::Window
{
	// Gives the mod's window (menu/NQTMenu.as) its data: F4SE puts an object for this plugin into every SWF it
	// loads, root.f4se.plugins.NearestQuestTracker, and the functions below go into it (F4SE Scaleform interface).
	// The window calls them when it opens and after each action, so distances are measured then, not every frame.
	//   GetLanguage(): "ru", "en", ... (the game's sLanguage).
	//   GetQuests(): rows of the "Quests" tab, in the order the track hotkey picks them (see QuestDistance.h
	//     FindNearest), then the quests it cannot pick: Pip-Boy quests, start points available now, then every
	//     quest that QuestCategories.json or QuestStarts.json know and that is not started or completed. Bobbleheads
	//     (Bobbleheads.h) are rows of this tab too, in the category "bobbleheads": those not found yet among the
	//     pickable rows (kind 6, state 9), the found ones at the end (kind 0, state 4).
	//   GetLocations([includeVisited], [includeBlocked]): rows of the "Locations" tab. Both optional flags default
	//     to false (compatible with older SWFs); the updated window passes (true, true) and filters client-side.
	//   GetCategories(): the quest tree [{key, name}], parent before children, then "bobbleheads", "other" last.
	// Row members (FormIDs are signed ints: they go back to Papyrus as Int through f4se.SendExternalEvent):
	//   kind: the Kind* of NQT_MainScript to act on the row with (1 Pip-Boy quest, 2 Pip-Boy quest without a
	//     marker, 3 start point, 4 location, 5 interior, 6 bobblehead; 0 none); quest, ref: FormIDs (ref: where the start or
	//     location marker goes); name; world: name of the root world; worldRank: 0 the player's world, 1 the
	//     Commonwealth, 2 Far Harbor, 3 Nuka-World, 4 other, 5 unknown; dist: game units, -1 no distance
	//     (no marker), -2 in another worldspace with no way known; tracked: marked now (a Pip-Boy quest is active,
	//     the mod's start or location marker is on it); excluded: on the mod's exclusion list.
	//   Quest rows also: state (1 in the Pip-Boy, 2 can be started now, 3 not started, 4 completed / bobblehead
	//     found, 5-8 see QuestState in Window.cpp, 9 bobblehead not found),
	//     category (key of QuestCategories.h).
	//   Location rows also: type (icon type name, "" if unknown), onMap (named on the Pip-Boy map), seen,
	//     visited, blocked (0 accessible, 1 requires key, 2 terminal, 3 barred, 4 chained, 5 owned locked),
	//     dupOf (optional array of matching interior door FormIDs for a map marker sharing the same BGSLocation
	//     or same name within 6000 units in the same root world).
	void Register();
}
