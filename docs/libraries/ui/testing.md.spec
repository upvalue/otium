---
title: "Testing an interface"
prompt: |
  Write the page about testing in a guide to building user interfaces with `otium.ui`, for a
  programmer who has read [User interface](../ui.md) and [Keyboard and focus](keyboard.md). They
  should come away able to test what their interface does without opening a window.
---

## Theme

Test the finished packing list from [Keyboard and focus](keyboard.md). Read
`docs/libraries/ui/keyboard.md` first and test its `packing.ot` as it is there, in a file
called `packing-test.ot`. Pass `packing.ot` to run_otium as a file, with `-L .`.

## Cover

1. Why this works: a view is a function from data to descriptions, and the window is in a file
   of its own, so a test can load the view alone. No graphics library is needed.
2. Mount the view in a tree with `ui/root`, find a widget by its key, type into the field,
   press Add, and check the data. Bring the tree up to date after each step, which a window
   does by itself.
3. Pressing the button in one row, when every row has a button with the same key.
4. A shortcut: send the key through the tree as a window does, with `otium.ui.input`.
5. Checking what shows, by reading the widget's slots, and why to prefer checking the data.
6. Seeing it: save a picture of the running program with `tools/otium-dev capture`, since a
   test can't tell whether it looks right.

Build it up as one test file and give the command that runs it. Link to
[Testing](../../guide/testing.md) for checks and reports. For a terminal program, link to
[Terminal interface](../tui.md), which can draw a screen to text. Never open a window.
