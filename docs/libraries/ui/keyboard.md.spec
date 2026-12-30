---
title: "Keyboard and focus"
prompt: |
  Write the page about the keyboard in a guide to building user interfaces with `otium.ui`,
  for a programmer who has read [User interface](../ui.md) and [Layout and text](layout.md).
  They should come away able to make a program usable without a mouse, with shortcuts of its
  own.
---

## Theme

Continue the packing list. Read `docs/libraries/ui.md` and `docs/libraries/ui/layout.md` first,
and use the names of their files, functions and keys exactly. This page adds a shortcut,
Ctrl+K or Command+K, that removes the items that are packed. Add `clear-packed!` and
`handle-action`, with the action `:clear-packed`; later pages use these names.

## Cover

1. What the focus is, how Tab moves it, and which keys press a button. Giving a field the
   focus when the window opens. Turning a widget off.
2. Shortcuts: `:keymap` names an action for a key, and `:on-action` carries it out. Why the
   two are separate. How keys are written.
3. Where a key goes: from the widget with the focus outwards, until something handles it. So
   where a shortcut is placed decides where it works.
4. A dialog that keeps the keyboard to itself: `:modal`. Put it over the rest with
   `:overlay`. Show a short confirmation before clearing, and keep it out of the finished
   program.

End with the finished `packing.ot` in full, with the layout from the last page. Say that
`packing-window.ot` stays as it was. Link to the next page, [Widgets with state](widgets.md).

Check the code with a tree made by `ui/root` and events sent with `otium.ui.input`, and never
open a window.
