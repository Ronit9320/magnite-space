#pragma once

// Every popup (menu, dropdown list, tooltip) is its own small window. This gives them all the same
// shape: the window behind the rounded, outlined panel is see-through, so no square corners show,
// and a submenu opens beside its parent with its first entry level with the row that opened it.
namespace PopupStyle {

// How far right of its row a submenu starts: past the parent's padding and border, so the two touch. Never
// further: a Wayland compositor closes a popup that does not touch its parent as soon as it opens.
inline constexpr int kSubmenuShift = 5;

// Call once, before any window is created.
void install();

}
