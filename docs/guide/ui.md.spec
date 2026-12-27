---
title: "User interface"
prompt: |
  Write a guide to building a user interface with `otium.ui`, for a programmer who
  knows some Lisp and is learning Otium. They should come away understanding how a
  UI program is put together (what a widget is, where state lives and how an
  update reaches the screen), able to build a small interactive window, and able
  to change it while it runs.
---

## Theme

The examples build one program, a packing list for a trip: a field to add an
item, a row for each item with a button to mark it packed, and a count of what
is left. Each section adds to it. Give the whole program once it is finished, so
that the reader can save and run it.

## Cover

Open with the idea: the program keeps its data in ordinary values, and a
function describes what the window should show for that data. The library
compares the description with what is on screen and updates it.

Then, in order:

1. The smallest window: a label, the lines that open and run it, and the
   command. Introduce the words widget, view and window as they come up.
2. Data and a view of it. The items live in a `defonce` table or array.
3. Input: a button and a text field that change the data. How the window finds
   out that it has to draw again, including when something other than input
   changed the data.
4. A row for each item, and why each needs a `:key`.
5. Layout: rows, columns, padding, gap and grow, and a scrolling list. Text
   size and color.
6. Keyboard: moving the focus, and a shortcut that runs an action.
7. Changing it while it runs: edit the view, load the file, and see the list
   still there. Say how to notice an error in the new view. Link to
   [Live programming](live-programming.md).
8. A widget of your own with state in it, in one short example. Link to
   [Records and classes](classes.md).
9. Testing the packing list without a window: press the button and check the
   data. Link to [Testing](testing.md).

Link to [How to run](../how-to-run.md) for building, and don't list the
libraries a build needs. Check the code with a tree made by `ui/root`, as
`tests/ui/` does, and never open a window. Leave out painting, custom events,
animation and the renderer.
