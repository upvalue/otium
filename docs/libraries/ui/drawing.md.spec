---
title: "Drawing and events"
prompt: |
  Write the page about custom drawing in a guide to building user interfaces with `otium.ui`,
  for a programmer who has read [Widgets with state](widgets.md). They should come away able to
  write a widget that measures and draws itself with `ext.gfx`, and that responds to the mouse
  and the keyboard.
---

## Theme

Continue the packing list. Read `docs/libraries/ui.md` and `docs/libraries/ui/keyboard.md`
first, and use the names of their functions exactly. Make two widgets: `ProgressBar`, which
shows how much is packed, and `DaySlider`, which sets how many days the trip lasts, from 1 to
30, kept as `:days` in `state`. Start from the finished `packing.ot` of the keyboard page, and say
that the widgets of the last page are left out to keep the program short.

## Cover

Open with when this is worth it: when no arrangement of existing widgets looks or behaves as
you want.

1. `ProgressBar`: `ui/measure` says how large it wants to be, given the room there is, and
   `ui/paint` draws it. The bounds are in the coordinates of the window, so a widget draws at
   their `:x` and `:y`, not at 0. Later drawing covers earlier drawing. Colors for drawing are
   integers, so look up a palette name with `ui/color`.
2. What there is to draw with: rectangles with round corners, text, and an SVG file in one
   color. There are no lines or curves. Show how each is called.
3. `DaySlider`: `ui/handle-event`. Pressing, dragging and letting go, and where the mouse is
   within the widget. What returning `:handled` means, and that the widget which handles a
   press gets the drag that follows. It sits in a row beside its label, so it
   asks for at most 200 pixels, not all the room there is, which would cut the label off. The value stays in the program's data, as with a text
   field.
4. Making the slider work from the keyboard: letting it have the focus, showing that it has
   it, and the arrow keys.
5. A short list of the kinds of events a widget can get, and what each is for. A click alone
   needs none of this, since rows and columns take `:on-press`.
6. Drawing less often with `ui/paint-key`, for a widget that draws a lot, and the danger of a
   key that leaves something out.

The program may be running with a `state` from before `:days`, and `defonce` keeps it, so say
how to add the field to the running program with `tools/otium-dev eval`.

Say that these widgets work in windows, not in the terminal. Link to the next page,
[Testing an interface](testing.md). Leave out paint caches in `ext.gfx`, the renderer, and
animation.

`ui/measure` and `ui/handle-event` can be checked with a tree made by `ui/root` and
`ui/send!`, but `:local-x` is only filled in when a widget has been laid out, so pass it in the
event. Loading `ext.gfx` doesn't open a window, and painting needs one: check that `ui/paint`
calls `ext.gfx` as its source says instead. Never open a window.
