---
title: "Layout and text"
prompt: |
  Write the page about layout in a guide to building user interfaces with `otium.ui`, for a
  programmer who has read the first page, [User interface](../ui.md). They should come away
  able to arrange widgets in a window, share out its space, make a long list scroll, and
  choose text sizes and colors.
---

## Theme

Continue the packing list from the first page. Read `docs/libraries/ui.md` first, and use the
names of its files, functions and keys exactly. The program works but looks plain, and a
long list runs off the bottom. The reader has it running, and loads each change.

## Cover

1. Rows and columns, and the space in and between them. Lining things up across a row.
2. Who gets the space that is left over: `:grow`, on the outer column and on a label in a row.
3. A list that scrolls. Its position survives changes to the list. For a log, following the
   end.
4. Text: size, weight, font, and wrapping.
5. Colors: names from the palette, or an integer, and why to prefer names.
6. Icons: how to name one, and that they are from Phosphor. Check that any icon you name is
   in `native/ui/icons/regular/`.

End with the new `item-row` and `view` for the packing list, which replace the old ones. Keep
the functions and keys that the other pages use. Link to the next page,
[Keyboard and focus](keyboard.md).

Explain each option where the packing list needs it, and leave the full list to the
reference. Check the code with a tree made by `ui/root`, and never open a window.
