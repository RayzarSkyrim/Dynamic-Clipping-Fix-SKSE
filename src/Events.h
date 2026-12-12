#pragma once
// Game events and input: equip, 3D load, menus, morph callbacks, toggle key.

namespace DCF
{

	// ---------------------------------------------------------------- events and input

	class Events :
		public RE::BSTEventSink<RE::TESEquipEvent>,
		public RE::BSTEventSink<RE::TESObjectLoadedEvent>,
		public RE::BSTEventSink<RE::InputEvent*>,
		public RE::BSTEventSink<RE::MenuOpenCloseEvent>,
		public RE::BSTEventSink<SKSE::ModCallbackEvent>,
		public RE::BSTEventSink<SKSE::NiNodeUpdateEvent>
	{
	public:
		static Events* Get()
		{
			static Events e;
			return &e;
		}

		// Inventory-type menus: equipping or taking items there makes RaceMenu rebuild the body
		// morphs when the menu closes.
		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			if (!a_event || a_event->opening) {
				return RE::BSEventNotifyControl::kContinue;
			}
			static const std::set<std::string_view> menus{ "InventoryMenu", "ContainerMenu", "LootMenu", "BarterMenu", "GiftMenu",
				"FavoritesMenu", "RaceSex Menu", "TweenMenu", "MagicMenu" };
			if (menus.contains(a_event->menuName.c_str())) {
				std::vector<RE::FormID> ids;
				{
					std::scoped_lock l(g_trackedLock);
					ids.assign(g_tracked.begin(), g_tracked.end());
				}
				for (auto id : ids) {
					CheckAfterEvent(id);
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		// OBody sends this after every body morph update it makes.
		RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* a_event, RE::BSTEventSource<SKSE::ModCallbackEvent>*) override
		{
			if (a_event && a_event->sender && a_event->eventName == "Obody_ApplyMorph") {
				CheckAfterEvent(a_event->sender->GetFormID());
				ScheduleRefresh(a_event->sender->GetFormID());
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		// Sent when an actor's 3D is updated, which other morph mods use.
		RE::BSEventNotifyControl ProcessEvent(const SKSE::NiNodeUpdateEvent* a_event, RE::BSTEventSource<SKSE::NiNodeUpdateEvent>*) override
		{
			if (a_event && a_event->reference) {
				CheckAfterEvent(a_event->reference->GetFormID());
				ScheduleRefresh(a_event->reference->GetFormID());
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
		{
			if (a_event && a_event->actor) {
				MarkEvent(a_event->actor->GetFormID());
				Schedule(a_event->actor->GetFormID(), 1500);  // after the new 3D and its body morphs are in place
				CheckAfterEvent(a_event->actor->GetFormID());  // pieces kept on may be rebuilt too
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::TESObjectLoadedEvent* a_event, RE::BSTEventSource<RE::TESObjectLoadedEvent>*) override
		{
			if (a_event && a_event->loaded) {
				MarkEvent(a_event->formID);
				Schedule(a_event->formID, 1500);
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			if (!a_event) {
				return RE::BSEventNotifyControl::kContinue;
			}
			int hotkey;
			{
				std::scoped_lock l(g_cfgLock);
				hotkey = g_cfg.hotkey;
			}
			for (auto e = *a_event; e; e = e->next) {
				auto button = e->AsButtonEvent();
				if (!button || !button->IsDown() || button->GetDevice() != RE::INPUT_DEVICE::kKeyboard ||
					static_cast<int>(button->GetIDCode()) != hotkey) {
					continue;
				}
				auto ui = RE::UI::GetSingleton();
				if (!ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME)) {
					continue;
				}
				SKSE::GetTaskInterface()->AddTask([]() { ToggleCrosshairActor(); });
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		static void ToggleCrosshairActor()
		{
			auto pick = RE::CrosshairPickData::GetSingleton();
			auto ref = pick ? pick->GetActiveTarget().get() : RE::NiPointer<RE::TESObjectREFR>();
			auto actor = ref ? ref->As<RE::Actor>() : nullptr;
			if (!actor || actor->IsPlayerRef()) {
				RE::SendHUDMessage::ShowHUDMessage("Dynamic Clipping Fix: no actor under the crosshair");
				return;
			}
			bool on;
			{
				std::scoped_lock l(g_selLock);
				on = g_selected.insert(actor->GetFormID()).second;
				if (!on) {
					g_selected.erase(actor->GetFormID());
				}
			}
			const auto msg = std::format("Dynamic Clipping Fix: {} for {}", on ? "on" : "off", actor->GetDisplayFullName());
			RE::SendHUDMessage::ShowHUDMessage(msg.c_str());
			if (on && CopySettings().mode == 0) {
				RE::SendHUDMessage::ShowHUDMessage("Dynamic Clipping Fix: mode is 'player only' - selected actors are ignored");
			}
			Schedule(actor->GetFormID(), 0, true);
		}
	};
}
