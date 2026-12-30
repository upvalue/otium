---
title: "Widgets with state"
prompt: |
  Write the page about making widgets from other widgets in a guide to building user
  interfaces with `otium.ui`, for a programmer who has read [User interface](../ui.md). They
  should come away knowing when a function is enough and when to define a widget class, and
  able to write one that remembers something.
---

## Theme

Continue the packing list. Read `docs/libraries/ui.md` and `docs/libraries/ui/keyboard.md`
first, and use the names of their functions and keys exactly. The main example is
`ConfirmButton`, a button that asks before it runs `clear-packed!`.

## Cover

1. A function that returns descriptions, such as `item-row`, is the first thing to reach for.
   What it can't do is remember something of its own, such as whether a menu is open. Why that
   doesn't belong in the program's data.
2. `ConfirmButton`: a class with properties, which come from the view each time, and state,
   which stays with the live widget. `ui/build` returns what is inside it. Add it to the view
   with `ui/new`.
3. How long state lasts: as long as the widget is matched, by its place or its `:key`. Using a
   new key to start again on purpose.
4. A widget that holds others: a titled section, with `ui/building-children`.
5. Changing the class while the program runs: widgets on screen keep their state. Link to
   [Records and classes](../../guide/classes.md) for classes and methods in general.

Link to the next page, [Drawing and events](drawing.md), for widgets that draw themselves.
Check the code with a tree made by `ui/root`, and never open a window.
