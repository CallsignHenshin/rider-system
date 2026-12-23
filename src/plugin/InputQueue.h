#pragma once

namespace rcats::plugin
{
	// Calls a_use with this frame's event list minus the events a_hide returns true for, then puts
	// them back: the game hands the same list to several receivers in turn, and others still need them.
	template <class Hide, class Use>
	void WithoutEvents(const RE::InputEvent* a_head, Hide a_hide, Use a_use)
	{
		auto* head = const_cast<RE::InputEvent*>(a_head);
		std::vector<std::pair<RE::InputEvent*, RE::InputEvent*>> changed;  // event, its real next
		RE::InputEvent* previous = nullptr;
		for (auto* event = head; event;) {
			auto* next = event->next;
			if (a_hide(*event)) {
				if (previous) {
					changed.emplace_back(previous, previous->next);
					previous->next = next;
				} else {
					head = next;
				}
			} else {
				previous = event;
			}
			event = next;
		}
		a_use(static_cast<const RE::InputEvent*>(head));
		for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
			it->first->next = it->second;
		}
	}
}
