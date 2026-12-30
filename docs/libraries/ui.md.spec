---
title: "User interface"
prompt: |
  Write the first page of a guide to building a user interface with `otium.ui`, for a
  programmer who knows some Lisp and is learning Otium. They should come away
  understanding how a UI program is put together (what a widget is, where state lives and
  how an update reaches the screen), with a small working program that they can change while
  it runs.
---

## Theme

The guide builds one program, a packing list for a trip: a field to add an item, a row for
each item with a button to mark it packed, and a count of what is left. Later pages add to
the program from this one, so use these names exactly:

- `packing.ot`, namespace `packing`, has the data and the view. `packing-window.ot` opens the
  window and shows it with `(fn () (packing/view))`. They stay two files, so that `packing.ot`
  can be loaded again, or used in a test, without opening a window.
- `state` is a table made with `defonce`: `:next-id`, `:draft`, and `:items`, an array of
  tables with `:id`, `:name` and `:packed?`. It starts with a passport, 1, and a rain jacket, 2.
- `remaining-count`, `add-item!`, `(toggle-packed! item)`, `(entry-row)` with the field and
  the Add button, `(item-row item)`, and `(view)`.
- The keys are `:draft` for the field, `:add` for its button, the item's id for its row, and
  `:pack` for the button in a row.

## Cover

Open with the idea: the program keeps its data in ordinary values, and a function describes
what the window should show for that data. The library compares the description with what
is on screen and updates it. Then list the other pages of this guide, a line for each:

- [Layout and text](ui/layout.md)
- [Keyboard and focus](ui/keyboard.md)
- [Widgets with state](ui/widgets.md)
- [Drawing and events](ui/drawing.md)
- [Testing an interface](ui/testing.md)

[Terminal interface](tui.md) uses the same widgets in a terminal.

Then, in order:

1. The smallest window: a label, both files, and the command,
   `./otium --dev -L . packing-window.ot`. Introduce the words widget, view and window as
   they come up. Say what `-L .` is for.
2. Changing it while it runs: edit the view, load the file with `tools/otium-dev`, and see
   the window change. Say how to notice an error in the new view. Suggest leaving the program
   running and loading each step from here on. Link to
   [Live programming](../guide/live-programming.md).
3. Data and a view of it. Why the data is in a `defonce`.
4. Input: a text field and a button that change the data.
5. A row for each item, and why each needs a `:key`.
6. How the window finds out that it has to draw again, including when something other than
   input changed the data.

End with `packing.ot` in full. Keep layout options to the few it takes to be usable, since the
next page is about them.

Link to [How to run](../how-to-run.md) for building, and don't list the libraries a build needs.
Check the code with a tree made by `ui/root`, as `tests/ui/` does, and never open a window.
