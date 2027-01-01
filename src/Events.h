#pragma once
// Game events and input: equip, 3D load, menus, morph callbacks, toggle key.

namespace DCF
{

	// Settings page "Set key": the next keyboard key pressed becomes the actor toggle key (1) or the
	// global on/off key (2). 0: not waiting.
	inline std::atomic<int> g_keyCapture{ 0 };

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
			if (a_event->menuName == RE::LoadingMenu::MENU_NAME) {
				RestartWaits();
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
				if (auto armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_event->baseObject)) {
					// Body armor swaps the body shape itself: left to the normal pass. Other pieces put on
					// don't stop the early pass of the one they replace: it counts them once attached.
					const bool body = armor->HasPartOf(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
					if (a_event->equipped && body) {
						CancelEarly(a_event->actor->GetFormID());
					} else if (!a_event->equipped && !body && IsTracked(a_event->actor->GetFormID())) {
						ScheduleEarly(a_event->actor->GetFormID());  // the body it hid is still attached
					}
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::TESObjectLoadedEvent* a_event, RE::BSTEventSource<RE::TESObjectLoadedEvent>*) override
		{
			// sent for every object in a cell, so actors are picked out here
			if (a_event && (RE::TESForm::LookupByID<RE::Actor>(a_event->formID) || IsTracked(a_event->formID))) {
				if (a_event->loaded) {
					MarkEvent(a_event->formID);
					Schedule(a_event->formID, 1500);
				} else {
					Schedule(a_event->formID, 500);  // drops the record and its mesh copies once the 3D is gone
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			if (!a_event) {
				return RE::BSEventNotifyControl::kContinue;
			}
			int hotkey, globalKey;
			{
				std::scoped_lock l(g_cfgLock);
				hotkey = g_cfg.hotkey;
				globalKey = g_cfg.globalHotkey;
			}
			for (auto e = *a_event; e; e = e->next) {
				auto button = e->AsButtonEvent();
				if (!button || !button->IsDown() || button->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
					continue;
				}
				const int code = static_cast<int>(button->GetIDCode());
				if (const int cap = g_keyCapture.load(); cap != 0) {
					if (code != 0x01) {  // Esc cancels
						std::scoped_lock l(g_cfgLock);
						(cap == 1 ? g_cfg.hotkey : g_cfg.globalHotkey) = code;
						IniSet(cap == 1 ? "Hotkey" : "GlobalToggleHotkey", std::format("0x{:02X}", code));
					}
					g_keyCapture = 0;
					continue;
				}
				if (code == 0 || (code != hotkey && code != globalKey)) {
					continue;
				}
				auto ui = RE::UI::GetSingleton();
				if (!ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME)) {
					continue;
				}
				if (code == globalKey) {
					SKSE::GetTaskInterface()->AddTask([]() { SetFixEnabled(!g_fixEnabled.load(), true); });
				} else {
					SKSE::GetTaskInterface()->AddTask([]() { ToggleCrosshairActor(); });
				}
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
			// switches the actor between handled and not handled, in this save: an own entry that
			// makes it handled is dropped first, and only if that is not enough is the opposite set
			const auto cfg = CopySettings();
			if (cfg.mode == 0) {
				const auto own = SaveActorFix(actor->GetFormID());
				const bool on = !(own && *own);
				SetSaveActorFix(actor->GetFormID(), on ? std::optional<bool>(true) : std::nullopt);
				const auto msg = std::format("Dynamic Clipping Fix: {} set to {} - mode is 'player only', so actors are not handled", actor->GetDisplayFullName(), on ? "on" : "default");
				RE::SendHUDMessage::ShowHUDMessage(msg.c_str());
				return;
			}
			const bool was = IsEligible(actor, cfg);
			const auto own = SaveActorFix(actor->GetFormID());
			if (own && *own == was) {
				SetSaveActorFix(actor->GetFormID(), std::nullopt);
			}
			if (IsEligible(actor, cfg) == was) {
				SetSaveActorFix(actor->GetFormID(), !was);
			}
			const bool on = IsEligible(actor, cfg);
			const auto msg = std::format("Dynamic Clipping Fix: {} for {}", on ? "on" : "off", actor->GetDisplayFullName());
			RE::SendHUDMessage::ShowHUDMessage(msg.c_str());
			Schedule(actor->GetFormID(), 0, true);
		}
	};
}
